#include "TextService.h"
#include <oleauto.h>
#include <cstdint>
#include <cstdio>
#include <cwctype>

extern "C" {
#include "xiaoxiong.h"
}

#include "TextServiceInternal.h"
#include "TextServiceComHelpers.h"

// ---------- 组词会话 / 上屏 / 显示属性 ----------
// ---------- composition plumbing ----------
HRESULT CTextService::RequestEdit(ITfContext* pic, bool write,
                                  std::function<HRESULT(TfEditCookie)> fn) {
    if (!pic) return E_INVALIDARG;
    auto* session = new CEditSession(std::move(fn));
    HRESULT hrSession = S_OK;
    DWORD flags = TF_ES_SYNC | (write ? TF_ES_READWRITE : TF_ES_READ);
    HRESULT hr = pic->RequestEditSession(clientId_, session, flags, &hrSession);
    session->Release();
    return SUCCEEDED(hr) ? hrSession : hr;
}

HRESULT CTextService::StartComposition(ITfContext* pic, TfEditCookie ec) {
    TF_SELECTION sel = {};
    ULONG fetched = 0;
    HRESULT hr = pic->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &sel, &fetched);
    if (FAILED(hr) || fetched == 0) return E_FAIL;

    ITfContextComposition* ctxComp = nullptr;
    hr = pic->QueryInterface(IID_ITfContextComposition, (void**)&ctxComp);
    if (SUCCEEDED(hr)) {
        hr = ctxComp->StartComposition(ec, sel.range, (ITfCompositionSink*)this, &composition_);
        ctxComp->Release();
    }
    sel.range->Release();
    return hr;
}

HRESULT CTextService::SetCompositionText(ITfContext* pic, TfEditCookie ec,
                                         const std::wstring& text, bool applyDisplayAttr) {
    if (!composition_) return E_FAIL;
    ITfRange* range = nullptr;
    HRESULT hr = composition_->GetRange(&range);
    if (FAILED(hr)) return hr;
    hr = range->SetText(ec, 0, text.c_str(), (LONG)text.size());
    if (SUCCEEDED(hr)) {
        ITfProperty* attrProp = nullptr;
        if (SUCCEEDED(pic->GetProperty(GUID_PROP_ATTRIBUTE, &attrProp)) && attrProp) {
            if (applyDisplayAttr && displayAttrAtom_ != TF_INVALID_GUIDATOM && !text.empty()) {
                VARIANT var;
                VariantInit(&var);
                var.vt = VT_I4;
                var.lVal = (LONG)displayAttrAtom_;
                attrProp->SetValue(ec, range, &var);
                VariantClear(&var);
            } else {
                attrProp->Clear(ec, range);
            }
            attrProp->Release();
        }
        ITfRange* caret = nullptr;
        if (SUCCEEDED(range->Clone(&caret))) {
            caret->Collapse(ec, TF_ANCHOR_END);
            TF_SELECTION sel = { caret, { TF_AE_NONE, FALSE } };
            pic->SetSelection(ec, 1, &sel);
            caret->Release();
        }
    }
    range->Release();
    return hr;
}

HRESULT CTextService::EndComposition(ITfContext* pic, TfEditCookie ec,
                                     const std::wstring& finalText) {
    if (!composition_) return S_OK;
    SetCompositionText(pic, ec, finalText, false);
    composition_->EndComposition(ec);
    composition_->Release();
    composition_ = nullptr;
    return S_OK;
}

HRESULT CTextService::InsertText(ITfContext* pic, TfEditCookie ec,
                                 const std::wstring& text) {
    if (text.empty()) return S_OK;
    TF_SELECTION sel = {};
    ULONG fetched = 0;
    HRESULT hr = pic->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &sel, &fetched);
    if (FAILED(hr) || fetched == 0) return E_FAIL;
    ITfRange* range = sel.range;
    hr = range->SetText(ec, 0, text.c_str(), (LONG)text.size());
    if (SUCCEEDED(hr)) {
        range->Collapse(ec, TF_ANCHOR_END);
        TF_SELECTION newsel = { range, { TF_AE_NONE, FALSE } };
        pic->SetSelection(ec, 1, &newsel);
    }
    range->Release();
    return hr;
}

bool CTextService::TryGetTextAnchor(ITfContext* pic, TfEditCookie ec, POINT& pt) const {
    bool gotExt = false;
    ITfRange* range = nullptr;
    if (composition_) {
        if (FAILED(composition_->GetRange(&range))) range = nullptr;
    } else {
        TF_SELECTION sel = {};
        ULONG fetched = 0;
        if (SUCCEEDED(pic->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &sel, &fetched)) &&
            fetched > 0) {
            range = sel.range;
        }
    }
    if (range) {
        ITfContextView* view = nullptr;
        if (SUCCEEDED(pic->GetActiveView(&view)) && view) {
            RECT rc = {};
            BOOL clipped = FALSE;
            if (SUCCEEDED(view->GetTextExt(ec, range, &rc, &clipped)) &&
                !(rc.left == 0 && rc.top == 0 && rc.right == 0 && rc.bottom == 0)) {
                pt.x = rc.left;
                pt.y = rc.bottom + 2;
                gotExt = true;
            }
            view->Release();
        }
        range->Release();
    }
    return gotExt;
}

POINT CTextService::AnchorPoint(ITfContext* pic, TfEditCookie ec) {
    POINT pt = { 100, 100 };
    GetCursorPos(&pt);

    if (TryGetTextAnchor(pic, ec, pt)) {
        return pt;
    }
    GUITHREADINFO gti = {};
    gti.cbSize = sizeof(gti);
    if (GetGUIThreadInfo(0, &gti) && gti.hwndCaret) {
        POINT caretPt = { gti.rcCaret.left, gti.rcCaret.bottom + 2 };
        if (ClientToScreen(gti.hwndCaret, &caretPt)) {
            pt = caretPt;
        }
    }
    return pt;
}

void CTextService::ApplyState(ITfContext* pic, const EngineState& st) {
    bool modeChanged = (state_.chineseMode != st.chineseMode);
    state_ = st;
    afterDigit_ = false;
    if (modeChanged) {
        SyncCompartmentsFromMode(state_.chineseMode);
    }

    POINT anchor = { 100, 100 };
    bool needAnchor = !st.preedit.empty() || AssocShowing();
    if (pic) {
        RequestEdit(pic, true, [&](TfEditCookie ec) -> HRESULT {
            if (st.hasCommitted && !st.committedText.empty()) {
                if (composition_)
                    EndComposition(pic, ec, st.committedText);
                else
                    InsertText(pic, ec, st.committedText);
            }
            if (!st.preedit.empty()) {
                if (!composition_) {
                    HRESULT hr = StartComposition(pic, ec);
                    if (FAILED(hr)) return hr;
                }
                SetCompositionText(pic, ec, st.preedit, true);
            } else if (composition_) {
                EndComposition(pic, ec, L"");
            }
            if (needAnchor) anchor = AnchorPoint(pic, ec);
            return S_OK;
        });
    } else if (needAnchor) {
        GetCursorPos(&anchor);
    }

    if (!st.preedit.empty()) {
        std::string itemsJson = SerializeCandidatesJson(st.candidates);
        pipe_.ShowCandidate(CandidateHeader(st, shuangpinScheme_), itemsJson,
                            st.highlightedIndex, st.page, st.totalPages, anchor);
    } else if (AssocShowing()) {
        std::string itemsJson = SerializeCandidatesJson(st.associations);
        pipe_.ShowCandidate(L"联想 · 按1-5选词", itemsJson, -1, 0, 1, anchor);
    } else {
        pipe_.HideCandidate();
    }
}

STDMETHODIMP CTextService::OnCompositionTerminated(TfEditCookie, ITfComposition* pComposition) {
    if (composition_ == pComposition) {
        composition_->Release();
        composition_ = nullptr;
        afterDigit_ = false;
        hasLastTestKey_ = false;
        bool prevMode = state_.chineseMode;
        state_ = EngineState{};
        state_.chineseMode = prevMode;
        std::string json;
        if (pipe_.ResetSession(json) && !json.empty()) {
            EngineState synced;
            if (ParseEngineState(json.c_str(), synced)) state_ = synced;
        }
        pipe_.HideCandidate();
    }
    return S_OK;
}

// ITfDisplayAttributeProvider
STDMETHODIMP CTextService::EnumDisplayAttributeInfo(IEnumTfDisplayAttributeInfo** ppEnum) {
    if (!ppEnum) return E_INVALIDARG;
    *ppEnum = new CEnumDisplayAttributeInfo();
    return *ppEnum ? S_OK : E_OUTOFMEMORY;
}

STDMETHODIMP CTextService::GetDisplayAttributeInfo(REFGUID guid, ITfDisplayAttributeInfo** ppInfo) {
    if (!ppInfo) return E_INVALIDARG;
    *ppInfo = nullptr;
    if (!IsEqualGUID(guid, GUID_XiaoXiongInputAttribute)) return E_INVALIDARG;
    *ppInfo = new CDisplayAttributeInfo();
    return *ppInfo ? S_OK : E_OUTOFMEMORY;
}

// ITfTextLayoutSink
STDMETHODIMP CTextService::OnLayoutChange(ITfContext* pic, TfLayoutCode lcode, ITfContextView*) {
    if (lcode != TF_LC_CHANGE || !pic || pic != activeContext_) return S_OK;
    if (!Composing() && !AssocShowing()) return S_OK;

    struct ServiceRef {
        CTextService* svc;
        explicit ServiceRef(CTextService* s) : svc(s) { if (svc) svc->AddRef(); }
        ServiceRef(const ServiceRef& o) : svc(o.svc) { if (svc) svc->AddRef(); }
        ServiceRef(ServiceRef&& o) noexcept : svc(o.svc) { o.svc = nullptr; }
        ~ServiceRef() { if (svc) svc->Release(); }
    };
    ServiceRef guard(this);
    auto* session = new CEditSession([this, pic, guard](TfEditCookie ec) -> HRESULT {
        if (pic == activeContext_ && (Composing() || AssocShowing())) {
            POINT pt = {};
            if (TryGetTextAnchor(pic, ec, pt)) {
                pipe_.UpdateAnchor(pt);
            }
        }
        return S_OK;
    });
    HRESULT hrSession = S_OK;
    pic->RequestEditSession(clientId_, session, TF_ES_ASYNC | TF_ES_READ, &hrSession);
    session->Release();
    return S_OK;
}
