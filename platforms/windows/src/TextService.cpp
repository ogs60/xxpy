#include "TextService.h"
#include <oleauto.h>
#include <cstdint>
#include <cstdio>
#include <cwctype>

extern "C" {
#include "xiaoxiong.h"
}

#include "TextServiceInternal.h"

// ---------- 生命周期 / 语言栏 / Compartment / 激活停用 ----------
// ---------- notify window (Server -> DLL UI callback bridge) ----------

void CTextService::CreateNotifyWindow() {
    if (notifyHwnd_) return;
    WNDCLASSW wc = {};
    wc.lpfnWndProc = NotifyWndProc;
    wc.hInstance = g_hInst;
    wc.lpszClassName = kNotifyWndClass;
    RegisterClassW(&wc);

    notifyHwnd_ = CreateWindowExW(
        0, kNotifyWndClass, L"", 0,
        0, 0, 0, 0, HWND_MESSAGE, nullptr, g_hInst, this);
    pipe_.SetNotifyHwnd(notifyHwnd_);
}

void CTextService::DestroyNotifyWindow() {
    pipe_.SetNotifyHwnd(nullptr);
    if (notifyHwnd_) {
        DestroyWindow(notifyHwnd_);
        notifyHwnd_ = nullptr;
    }
}

LRESULT CALLBACK CTextService::NotifyWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* self = (CTextService*)((CREATESTRUCTW*)lp)->lpCreateParams;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)self);
        return TRUE;
    }
    auto* self = (CTextService*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);

    if (msg == WM_XX_CAND_CLICK || msg == WM_XX_CAND_RCLICK || msg == WM_XX_CAND_WHEEL) {
        uint32_t sid = (uint32_t)wp;
        if (sid != 0 && sid == self->pipe_.SessionId()) {
            if (msg == WM_XX_CAND_CLICK) {
                self->OnCandidateClicked((int)lp);
            } else if (msg == WM_XX_CAND_RCLICK) {
                self->CycleShuangpinScheme(self->activeContext_);
            } else if (msg == WM_XX_CAND_WHEEL) {
                self->OnCandidateWheel(lp != 0);
            }
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ---------- lifecycle ----------
CTextService::CTextService() { InterlockedIncrement(&g_cRefDll); }

CTextService::~CTextService() {
    pipe_.DestroySession();
    DestroyNotifyWindow();
    UninitCompartments();
    UninitLangBar();
    UnadviseTextLayoutSink();
    if (composition_) composition_->Release();
    if (activeContext_) activeContext_->Release();
    if (threadMgr_) threadMgr_->Release();
    InterlockedDecrement(&g_cRefDll);
}

STDMETHODIMP CTextService::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_INVALIDARG;
    *ppv = nullptr;
    if (IsEqualIID(riid, IID_IUnknown) ||
        IsEqualIID(riid, IID_ITfTextInputProcessor) ||
        IsEqualIID(riid, IID_ITfTextInputProcessorEx))
        *ppv = (ITfTextInputProcessorEx*)this;
    else if (IsEqualIID(riid, IID_ITfKeyEventSink))
        *ppv = (ITfKeyEventSink*)this;
    else if (IsEqualIID(riid, IID_ITfCompositionSink))
        *ppv = (ITfCompositionSink*)this;
    else if (IsEqualIID(riid, IID_ITfThreadMgrEventSink))
        *ppv = (ITfThreadMgrEventSink*)this;
    else if (IsEqualIID(riid, IID_ITfDisplayAttributeProvider))
        *ppv = (ITfDisplayAttributeProvider*)this;
    else if (IsEqualIID(riid, IID_ITfTextLayoutSink))
        *ppv = (ITfTextLayoutSink*)this;
    else if (IsEqualIID(riid, IID_ITfCompartmentEventSink))
        *ppv = (ITfCompartmentEventSink*)this;
    if (*ppv) { AddRef(); return S_OK; }
    return E_NOINTERFACE;
}

STDMETHODIMP_(ULONG) CTextService::AddRef() { return InterlockedIncrement(&refCount_); }

STDMETHODIMP_(ULONG) CTextService::Release() {
    LONG r = InterlockedDecrement(&refCount_);
    if (r == 0) delete this;
    return r;
}

void CTextService::EnsureServerConnected() {
    if (pipe_.SessionId() != 0) return;
    uint32_t scheme = shuangpinScheme_;
    bool chinese = state_.chineseMode;
    if (pipe_.EnsureSession(scheme, chinese)) {
        shuangpinScheme_ = scheme;
        if (state_.chineseMode != chinese) {
            state_.chineseMode = chinese;
            SyncCompartmentsFromMode(chinese);
        }
    }
}

// ---------- Language Bar & Compartment ----------
void CTextService::InitLangBar() {
    if (!threadMgr_ || langBarBtn_) return;
    ITfLangBarItemMgr* mgr = nullptr;
    if (SUCCEEDED(threadMgr_->QueryInterface(IID_ITfLangBarItemMgr, (void**)&mgr)) && mgr) {
        langBarBtn_ = new CLangBarItemButton(
            [this]() { ToggleChineseMode(activeContext_); },
            [this]() { CycleShuangpinScheme(activeContext_); });
        langBarBtn_->SetChineseMode(state_.chineseMode);
        if (FAILED(mgr->AddItem(langBarBtn_))) {
            langBarBtn_->DetachCallbacks();
            langBarBtn_->Release();
            langBarBtn_ = nullptr;
        }
        mgr->Release();
    }
}

void CTextService::UninitLangBar() {
    if (!langBarBtn_) return;
    langBarBtn_->DetachCallbacks();
    if (threadMgr_) {
        ITfLangBarItemMgr* mgr = nullptr;
        if (SUCCEEDED(threadMgr_->QueryInterface(IID_ITfLangBarItemMgr, (void**)&mgr)) && mgr) {
            mgr->RemoveItem(langBarBtn_);
            mgr->Release();
        }
    }
    langBarBtn_->Release();
    langBarBtn_ = nullptr;
}

bool CTextService::ReadCompartmentInt(REFGUID rguid, LONG& outVal) const {
    if (!threadMgr_) return false;
    ITfCompartmentMgr* compMgr = nullptr;
    if (FAILED(threadMgr_->QueryInterface(IID_ITfCompartmentMgr, (void**)&compMgr)) || !compMgr)
        return false;
    bool ok = false;
    ITfCompartment* comp = nullptr;
    if (SUCCEEDED(compMgr->GetCompartment(rguid, &comp)) && comp) {
        VARIANT var;
        VariantInit(&var);
        if (SUCCEEDED(comp->GetValue(&var)) && var.vt == VT_I4) {
            outVal = var.lVal;
            ok = true;
        }
        VariantClear(&var);
        comp->Release();
    }
    compMgr->Release();
    return ok;
}

void CTextService::WriteCompartmentInt(REFGUID rguid, LONG val) {
    if (!threadMgr_ || clientId_ == 0) return;
    ITfCompartmentMgr* compMgr = nullptr;
    if (FAILED(threadMgr_->QueryInterface(IID_ITfCompartmentMgr, (void**)&compMgr)) || !compMgr)
        return;
    ITfCompartment* comp = nullptr;
    if (SUCCEEDED(compMgr->GetCompartment(rguid, &comp)) && comp) {
        VARIANT var;
        VariantInit(&var);
        var.vt = VT_I4;
        var.lVal = val;
        comp->SetValue(clientId_, &var);
        VariantClear(&var);
        comp->Release();
    }
    compMgr->Release();
}

void CTextService::InitCompartments() {
    if (!threadMgr_) return;
    // 先将 Compartment 写入当前中英状态，再注册监听，避免初始化默认 0 值反向覆盖
    SyncCompartmentsFromMode(state_.chineseMode);

    ITfCompartmentMgr* compMgr = nullptr;
    if (FAILED(threadMgr_->QueryInterface(IID_ITfCompartmentMgr, (void**)&compMgr)) || !compMgr)
        return;

    ITfCompartment* comp = nullptr;
    if (SUCCEEDED(compMgr->GetCompartment(GUID_COMPARTMENT_KEYBOARD_OPENCLOSE, &comp)) && comp) {
        ITfSource* src = nullptr;
        if (SUCCEEDED(comp->QueryInterface(IID_ITfSource, (void**)&src)) && src) {
            if (FAILED(src->AdviseSink(IID_ITfCompartmentEventSink,
                                       (ITfCompartmentEventSink*)this, &openCloseSinkCookie_))) {
                openCloseSinkCookie_ = TF_INVALID_COOKIE;
            }
            src->Release();
        }
        comp->Release();
    }
    convModeSinkCookie_ = TF_INVALID_COOKIE;
    compMgr->Release();
}

void CTextService::UninitCompartments() {
    if (!threadMgr_) {
        openCloseSinkCookie_ = TF_INVALID_COOKIE;
        convModeSinkCookie_ = TF_INVALID_COOKIE;
        return;
    }
    ITfCompartmentMgr* compMgr = nullptr;
    if (SUCCEEDED(threadMgr_->QueryInterface(IID_ITfCompartmentMgr, (void**)&compMgr)) && compMgr) {
        if (openCloseSinkCookie_ != TF_INVALID_COOKIE) {
            ITfCompartment* comp = nullptr;
            if (SUCCEEDED(compMgr->GetCompartment(GUID_COMPARTMENT_KEYBOARD_OPENCLOSE, &comp)) && comp) {
                ITfSource* src = nullptr;
                if (SUCCEEDED(comp->QueryInterface(IID_ITfSource, (void**)&src)) && src) {
                    src->UnadviseSink(openCloseSinkCookie_);
                    src->Release();
                }
                comp->Release();
            }
            openCloseSinkCookie_ = TF_INVALID_COOKIE;
        }
        convModeSinkCookie_ = TF_INVALID_COOKIE;
        compMgr->Release();
    }
}

void CTextService::SyncCompartmentsFromMode(bool chineseMode) {
    if (langBarBtn_) {
        langBarBtn_->SetChineseMode(chineseMode);
    }
    if (syncingCompartment_) return;
    syncingCompartment_ = true;
    WriteCompartmentInt(GUID_COMPARTMENT_KEYBOARD_OPENCLOSE, chineseMode ? 1 : 0);
    WriteCompartmentInt(GUID_COMPARTMENT_KEYBOARD_INPUTMODE_CONVERSION,
                        chineseMode ? TF_CONVERSIONMODE_NATIVE : TF_CONVERSIONMODE_ALPHANUMERIC);
    syncingCompartment_ = false;
}

STDMETHODIMP CTextService::OnChange(REFGUID rguid) {
    if (syncingCompartment_) return S_OK;
    if (IsEqualGUID(rguid, GUID_COMPARTMENT_KEYBOARD_OPENCLOSE)) {
        LONG openVal = 1;
        if (ReadCompartmentInt(GUID_COMPARTMENT_KEYBOARD_OPENCLOSE, openVal)) {
            SetChineseModeExternal(openVal != 0);
        }
    }
    return S_OK;
}

STDMETHODIMP CTextService::Activate(ITfThreadMgr* ptm, TfClientId tid) {
    return ActivateEx(ptm, tid, 0);
}

STDMETHODIMP CTextService::ActivateEx(ITfThreadMgr* ptm, TfClientId tid, DWORD dwFlags) {
    if (!ptm) return E_INVALIDARG;
    threadMgr_ = ptm;
    threadMgr_->AddRef();
    clientId_ = tid;
    activateFlags_ = dwFlags;

    ITfKeystrokeMgr* keyMgr = nullptr;
    if (SUCCEEDED(threadMgr_->QueryInterface(IID_ITfKeystrokeMgr, (void**)&keyMgr))) {
        keyMgr->AdviseKeyEventSink(clientId_, (ITfKeyEventSink*)this, TRUE);
        keyMgr->Release();
    }
    ITfSource* source = nullptr;
    if (SUCCEEDED(threadMgr_->QueryInterface(IID_ITfSource, (void**)&source))) {
        source->AdviseSink(IID_ITfThreadMgrEventSink, (ITfThreadMgrEventSink*)this,
                           &threadMgrSinkCookie_);
        source->Release();
    }
    displayAttrAtom_ = TF_INVALID_GUIDATOM;
    ITfCategoryMgr* catMgr = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_TF_CategoryMgr, nullptr, CLSCTX_INPROC_SERVER,
                                   IID_ITfCategoryMgr, (void**)&catMgr)) && catMgr) {
        catMgr->RegisterGUID(GUID_XiaoXiongInputAttribute, &displayAttrAtom_);
        catMgr->Release();
    }

    CreateNotifyWindow();
    EnsureServerConnected();
    InitLangBar();
    InitCompartments();
    return S_OK;
}

STDMETHODIMP CTextService::Deactivate() {
    UninitCompartments();
    UninitLangBar();
    pipe_.HideCandidate();
    pipe_.DestroySession();
    DestroyNotifyWindow();
    UnadviseTextLayoutSink();
    if (composition_) {
        composition_->Release();
        composition_ = nullptr;
    }
    if (activeContext_) {
        activeContext_->Release();
        activeContext_ = nullptr;
    }
    state_ = EngineState{};
    shiftDown_ = false;
    shiftTapClean_ = false;
    afterDigit_ = false;
    hasLastTestKey_ = false;
    displayAttrAtom_ = TF_INVALID_GUIDATOM;
    activateFlags_ = 0;
    if (threadMgr_) {
        ITfKeystrokeMgr* keyMgr = nullptr;
        if (SUCCEEDED(threadMgr_->QueryInterface(IID_ITfKeystrokeMgr, (void**)&keyMgr))) {
            keyMgr->UnadviseKeyEventSink(clientId_);
            keyMgr->Release();
        }
        if (threadMgrSinkCookie_ != TF_INVALID_COOKIE) {
            ITfSource* source = nullptr;
            if (SUCCEEDED(threadMgr_->QueryInterface(IID_ITfSource, (void**)&source))) {
                source->UnadviseSink(threadMgrSinkCookie_);
                source->Release();
            }
            threadMgrSinkCookie_ = TF_INVALID_COOKIE;
        }
        threadMgr_->Release();
        threadMgr_ = nullptr;
    }
    clientId_ = 0;
    return S_OK;
}

void CTextService::UnadviseTextLayoutSink() {
    if (textLayoutSinkContext_ && textLayoutSinkCookie_ != TF_INVALID_COOKIE) {
        ITfSource* source = nullptr;
        if (SUCCEEDED(textLayoutSinkContext_->QueryInterface(IID_ITfSource, (void**)&source)) && source) {
            source->UnadviseSink(textLayoutSinkCookie_);
            source->Release();
        }
    }
    textLayoutSinkCookie_ = TF_INVALID_COOKIE;
    if (textLayoutSinkContext_) {
        textLayoutSinkContext_->Release();
        textLayoutSinkContext_ = nullptr;
    }
}

void CTextService::SetActiveContext(ITfContext* pic) {
    if (pic == activeContext_) return;
    UnadviseTextLayoutSink();
    if (activeContext_) {
        activeContext_->Release();
        activeContext_ = nullptr;
    }
    if (pic) {
        activeContext_ = pic;
        activeContext_->AddRef();
        ITfSource* source = nullptr;
        if (SUCCEEDED(pic->QueryInterface(IID_ITfSource, (void**)&source)) && source) {
            if (SUCCEEDED(source->AdviseSink(IID_ITfTextLayoutSink, (ITfTextLayoutSink*)this,
                                             &textLayoutSinkCookie_))) {
                textLayoutSinkContext_ = pic;
                textLayoutSinkContext_->AddRef();
            } else {
                textLayoutSinkCookie_ = TF_INVALID_COOKIE;
            }
            source->Release();
        }
    }
}

void CTextService::CleanupStaleComposition() {
    if (composition_) {
        if (activeContext_) {
            RequestEdit(activeContext_, true, [&](TfEditCookie ec) -> HRESULT {
                return EndComposition(activeContext_, ec, L"");
            });
        }
        if (composition_) {
            composition_->Release();
            composition_ = nullptr;
        }
    }
    bool prevMode = state_.chineseMode;
    state_ = EngineState{};
    state_.chineseMode = prevMode;
    std::string json;
    if (pipe_.ResetSession(json) && !json.empty()) {
        EngineState synced;
        if (ParseEngineState(json.c_str(), synced)) state_ = synced;
    }
}
