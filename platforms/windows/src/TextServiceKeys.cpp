#include "TextService.h"
#include <oleauto.h>
#include <cstdint>
#include <cstdio>
#include <cwctype>

extern "C" {
#include "xiaoxiong.h"
}

#include "TextServiceInternal.h"

// ---------- 按键映射 / 模式切换 / TSF 键事件入口 ----------
// ---------- key handling ----------
bool CTextService::MapKey(WPARAM wParam, uint32_t& keyKind, uint32_t& codepoint) {
    codepoint = 0;
    switch (wParam) {
    case VK_BACK:   keyKind = XX_KEY_BACKSPACE;   return true;
    case VK_SPACE:  keyKind = XX_KEY_SPACE;       return true;
    case VK_RETURN: keyKind = XX_KEY_ENTER;       return true;
    case VK_ESCAPE: keyKind = XX_KEY_ESCAPE;      return true;
    case VK_PRIOR:  keyKind = XX_KEY_PAGE_UP;     return true;
    case VK_NEXT:   keyKind = XX_KEY_PAGE_DOWN;   return true;
    case VK_LEFT: case VK_UP:    keyKind = XX_KEY_SELECT_PREV; return true;
    case VK_RIGHT: case VK_DOWN: keyKind = XX_KEY_SELECT_NEXT; return true;
    default: break;
    }
    WCHAR ch = 0;
    if (!VkToChar(wParam, ch)) return false;
    keyKind = XX_KEY_CHAR;
    codepoint = (uint32_t)ch;
    return true;
}

bool CTextService::PredictEaten(WPARAM wParam) {
    if (IsShuangpinCycleHotkey(wParam)) return true;
    if (KeyDown(VK_CONTROL) || KeyDown(VK_MENU) ||
        KeyDown(VK_LWIN) || KeyDown(VK_RWIN))
        return false;
    if (!state_.chineseMode) return false;
    if (GetKeyState(VK_CAPITAL) & 0x0001) return false;

    EnsureServerConnected();
    if (pipe_.SessionId() == 0) return false;

    if (AssocShowing()) {
        if (wParam == VK_ESCAPE) return true;
        WCHAR ch = 0;
        if (VkToChar(wParam, ch) && ch >= L'1' && ch <= L'5') {
            return pipe_.WillConsumeKey(XX_KEY_SELECT_ASSOC, (uint32_t)(ch - L'1'));
        }
    }

    uint32_t keyKind = 0, codepoint = 0;
    if (!MapKey(wParam, keyKind, codepoint)) return false;
    if (!Composing() && !AssocShowing() && afterDigit_ &&
        keyKind == XX_KEY_CHAR && (codepoint == L'.' || codepoint == L':')) {
        return false;
    }
    return pipe_.WillConsumeKey(keyKind, codepoint);
}

void CTextService::DismissAssociations() {
    if (!state_.associations.empty()) {
        state_.associations.clear();
        if (!Composing()) {
            std::string dummy;
            pipe_.ProcessKey(XX_KEY_ESCAPE, 0, dummy);
        }
        pipe_.HideCandidate();
    }
}

void CTextService::ToggleChineseMode(ITfContext* pic) {
    EnsureServerConnected();
    if (pipe_.SessionId() == 0) return;
    DispatchKey(pic, XX_KEY_TOGGLE_ENGLISH, 0);
}

void CTextService::SetChineseModeExternal(bool chineseMode) {
    if (state_.chineseMode == chineseMode) {
        if (langBarBtn_) langBarBtn_->SetChineseMode(chineseMode);
        return;
    }
    ToggleChineseMode(activeContext_);
}

void CTextService::CycleShuangpinScheme(ITfContext* pic) {
    EnsureServerConnected();
    uint32_t nextScheme = shuangpinScheme_;
    if (!pipe_.CycleShuangpin(nextScheme)) return;
    shuangpinScheme_ = nextScheme;

    if (Composing() && pic) {
        std::string json;
        if (pipe_.GetStateJson(json)) {
            ApplyEngineJson(pic, json);
        }
        return;
    }

    POINT anchor = { 200, 200 };
    if (pic) {
        RequestEdit(pic, false, [&](TfEditCookie ec) -> HRESULT {
            anchor = AnchorPoint(pic, ec);
            return S_OK;
        });
    } else {
        GetCursorPos(&anchor);
    }
    std::wstring title = L"拼音方案已切换 (Ctrl+Shift+D / 右键候选窗)";
    std::wstring msg = std::wstring(L"当前：") + ShuangpinName(shuangpinScheme_);
    pipe_.ShowToast(title, msg, anchor);
}

void CTextService::OnCandidateClicked(int index) {
    if (index < 0 || !activeContext_) return;
    EnsureServerConnected();
    if (Composing()) {
        std::string json;
        if (pipe_.SelectCandidate((uint32_t)index, json)) {
            ApplyEngineJson(activeContext_, json);
        }
    } else if (AssocShowing()) {
        DispatchKey(activeContext_, XX_KEY_SELECT_ASSOC, (uint32_t)index);
    }
}

void CTextService::OnCandidateWheel(bool nextPage) {
    if (!Composing() || !activeContext_) return;
    DispatchKey(activeContext_, nextPage ? XX_KEY_PAGE_DOWN : XX_KEY_PAGE_UP, 0);
}

bool CTextService::ApplyEngineJson(ITfContext* pic, const std::string& json) {
    if (json.empty()) return false;
    EngineState st;
    if (!ParseEngineState(json.c_str(), st)) return false;
    if (!st.handled) {
        bool modeChanged = (state_.chineseMode != st.chineseMode);
        state_ = st;
        if (modeChanged) SyncCompartmentsFromMode(state_.chineseMode);
        if (!Composing() && !AssocShowing()) pipe_.HideCandidate();
        return false;
    }
    ApplyState(pic, st);
    return true;
}

bool CTextService::DispatchKey(ITfContext* pic, uint32_t keyKind, uint32_t codepoint) {
    EnsureServerConnected();
    if (pic && pic != activeContext_) {
        SetActiveContext(pic);
    }
    std::string json;
    if (!pipe_.ProcessKey(keyKind, codepoint, json)) return false;
    return ApplyEngineJson(pic, json);
}

STDMETHODIMP CTextService::OnTestKeyDown(ITfContext* pic, WPARAM wParam, LPARAM, BOOL* pfEaten) {
    if (pic && pic != activeContext_) {
        SetActiveContext(pic);
    }
    if (IsShiftVk(wParam)) {
        if (!shiftDown_) {
            shiftDown_ = true;
            shiftTapClean_ = !KeyDown(VK_CONTROL) && !KeyDown(VK_MENU) &&
                             !KeyDown(VK_LWIN) && !KeyDown(VK_RWIN);
        }
        *pfEaten = FALSE;
        return S_OK;
    }
    shiftTapClean_ = false;

    bool eat = PredictEaten(wParam);
    if (!IsModifierVk(wParam)) {
        LONG msgTime = GetMessageTime();
        if (!hasLastTestKey_ || wParam != lastTestVk_ || msgTime != lastTestMsgTime_) {
            hasLastTestKey_ = true;
            lastTestVk_ = wParam;
            lastTestMsgTime_ = msgTime;
            if (!eat && !Composing() && !AssocShowing() && state_.chineseMode &&
                !KeyDown(VK_CONTROL) && !KeyDown(VK_MENU) &&
                !KeyDown(VK_LWIN) && !KeyDown(VK_RWIN) &&
                !(GetKeyState(VK_CAPITAL) & 0x0001)) {
                WCHAR ch = 0;
                afterDigit_ = VkToChar(wParam, ch) && ch >= L'0' && ch <= L'9';
            } else {
                afterDigit_ = false;
            }
        }
    }
    if (!eat && AssocShowing() && !IsModifierVk(wParam)) {
        DismissAssociations();
    }
    *pfEaten = eat ? TRUE : FALSE;
    return S_OK;
}

STDMETHODIMP CTextService::OnKeyDown(ITfContext* pic, WPARAM wParam, LPARAM, BOOL* pfEaten) {
    *pfEaten = FALSE;
    if (IsShiftVk(wParam)) {
        return S_OK;
    }
    shiftTapClean_ = false;
    if (pic && pic != activeContext_) {
        SetActiveContext(pic);
    }
    if (!PredictEaten(wParam)) {
        if (AssocShowing()) DismissAssociations();
        return S_OK;
    }
    if (IsShuangpinCycleHotkey(wParam)) {
        CycleShuangpinScheme(pic);
        *pfEaten = TRUE;
        return S_OK;
    }
    if (AssocShowing() && !Composing()) {
        if (wParam == VK_ESCAPE) {
            DismissAssociations();
            *pfEaten = TRUE;
            return S_OK;
        }
        WCHAR ch = 0;
        if (VkToChar(wParam, ch) && ch >= L'1' && ch <= L'5') {
            size_t idx = (size_t)(ch - L'1');
            if (idx < state_.associations.size()) {
                *pfEaten = DispatchKey(pic, XX_KEY_SELECT_ASSOC, (uint32_t)idx) ? TRUE : FALSE;
                return S_OK;
            }
        }
    }
    uint32_t keyKind = 0, codepoint = 0;
    if (!MapKey(wParam, keyKind, codepoint)) return S_OK;
    *pfEaten = DispatchKey(pic, keyKind, codepoint) ? TRUE : FALSE;
    return S_OK;
}

STDMETHODIMP CTextService::OnTestKeyUp(ITfContext*, WPARAM wParam, LPARAM, BOOL* pfEaten) {
    if (IsShiftVk(wParam)) {
        bool tap = shiftDown_ && shiftTapClean_ &&
                   !KeyDown(VK_CONTROL) && !KeyDown(VK_MENU) &&
                   !KeyDown(VK_LWIN) && !KeyDown(VK_RWIN);
        if (tap) {
            *pfEaten = TRUE;
            return S_OK;
        }
        shiftDown_ = false;
        shiftTapClean_ = false;
    }
    *pfEaten = FALSE;
    return S_OK;
}

STDMETHODIMP CTextService::OnKeyUp(ITfContext* pic, WPARAM wParam, LPARAM, BOOL* pfEaten) {
    *pfEaten = FALSE;
    if (IsShiftVk(wParam)) {
        bool tap = shiftDown_ && shiftTapClean_ &&
                   !KeyDown(VK_CONTROL) && !KeyDown(VK_MENU) &&
                   !KeyDown(VK_LWIN) && !KeyDown(VK_RWIN);
        shiftDown_ = false;
        shiftTapClean_ = false;
        if (tap) {
            ToggleChineseMode(pic);
            *pfEaten = TRUE;
        }
    }
    return S_OK;
}

STDMETHODIMP CTextService::OnPreservedKey(ITfContext*, REFGUID, BOOL* pfEaten) {
    *pfEaten = FALSE;
    return S_OK;
}

STDMETHODIMP CTextService::OnSetFocus(BOOL fForeground) {
    if (!fForeground) {
        shiftDown_ = false;
        shiftTapClean_ = false;
        afterDigit_ = false;
        hasLastTestKey_ = false;
        DismissAssociations();
        CleanupStaleComposition();
        pipe_.HideCandidate();
    } else {
        EnsureServerConnected();
        SyncCompartmentsFromMode(state_.chineseMode);
    }
    return S_OK;
}

// ITfThreadMgrEventSink
STDMETHODIMP CTextService::OnInitDocumentMgr(ITfDocumentMgr*) { return S_OK; }

STDMETHODIMP CTextService::OnUninitDocumentMgr(ITfDocumentMgr*) { return S_OK; }

STDMETHODIMP CTextService::OnSetFocus(ITfDocumentMgr* pdimFocus, ITfDocumentMgr* pdimPrevFocus) {
    if (pdimFocus != pdimPrevFocus) {
        shiftDown_ = false;
        shiftTapClean_ = false;
        afterDigit_ = false;
        hasLastTestKey_ = false;
        DismissAssociations();
        CleanupStaleComposition();
        pipe_.HideCandidate();
    }
    if (pdimFocus) {
        ITfContext* topCtx = nullptr;
        if (SUCCEEDED(pdimFocus->GetTop(&topCtx)) && topCtx) {
            SetActiveContext(topCtx);
            topCtx->Release();
        } else {
            SetActiveContext(nullptr);
        }
    } else {
        SetActiveContext(nullptr);
    }
    return S_OK;
}

STDMETHODIMP CTextService::OnPushContext(ITfContext*) { return S_OK; }

STDMETHODIMP CTextService::OnPopContext(ITfContext*) { return S_OK; }
