#include "TextService.h"
#include <algorithm>
#include <oleauto.h>
#include <shlobj.h>
#include <cstdint>
#include <cwctype>
#include <thread>

extern "C" {
#include "xiaoxiong.h"
}

// ---------- display attribute COM helpers ----------
class CDisplayAttributeInfo : public ITfDisplayAttributeInfo {
public:
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_INVALIDARG;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfDisplayAttributeInfo)) {
            *ppv = (ITfDisplayAttributeInfo*)this; AddRef(); return S_OK;
        }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&ref_); }
    STDMETHODIMP_(ULONG) Release() override {
        LONG r = InterlockedDecrement(&ref_);
        if (r == 0) delete this;
        return r;
    }
    STDMETHODIMP GetGUID(GUID* pguid) override {
        if (!pguid) return E_INVALIDARG;
        *pguid = GUID_XiaoXiongInputAttribute;
        return S_OK;
    }
    STDMETHODIMP GetDescription(BSTR* pbstrDesc) override {
        if (!pbstrDesc) return E_INVALIDARG;
        *pbstrDesc = SysAllocString(L"XiaoXiong Composition");
        return *pbstrDesc ? S_OK : E_OUTOFMEMORY;
    }
    STDMETHODIMP GetAttributeInfo(TF_DISPLAYATTRIBUTE* pda) override {
        if (!pda) return E_INVALIDARG;
        pda->crText.type = TF_CT_NONE;
        pda->crBk.type = TF_CT_NONE;
        pda->lsStyle = TF_LS_DOT;
        pda->fBoldLine = FALSE;
        pda->crLine.type = TF_CT_NONE;
        pda->bAttr = TF_ATTR_INPUT;
        return S_OK;
    }
    STDMETHODIMP SetAttributeInfo(const TF_DISPLAYATTRIBUTE*) override { return E_NOTIMPL; }
    STDMETHODIMP Reset() override { return S_OK; }
private:
    LONG ref_ = 1;
};

class CEnumDisplayAttributeInfo : public IEnumTfDisplayAttributeInfo {
public:
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_INVALIDARG;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IEnumTfDisplayAttributeInfo)) {
            *ppv = (IEnumTfDisplayAttributeInfo*)this; AddRef(); return S_OK;
        }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&ref_); }
    STDMETHODIMP_(ULONG) Release() override {
        LONG r = InterlockedDecrement(&ref_);
        if (r == 0) delete this;
        return r;
    }
    STDMETHODIMP Clone(IEnumTfDisplayAttributeInfo** ppEnum) override {
        if (!ppEnum) return E_INVALIDARG;
        auto* clone = new CEnumDisplayAttributeInfo();
        clone->index_ = index_;
        *ppEnum = clone;
        return S_OK;
    }
    STDMETHODIMP Next(ULONG ulCount, ITfDisplayAttributeInfo** rgInfo, ULONG* pcFetched) override {
        if (!rgInfo) return E_INVALIDARG;
        ULONG fetched = 0;
        if (ulCount > 0 && index_ == 0) {
            rgInfo[0] = new CDisplayAttributeInfo();
            index_ = 1;
            fetched = 1;
        }
        if (pcFetched) *pcFetched = fetched;
        return fetched == ulCount ? S_OK : S_FALSE;
    }
    STDMETHODIMP Reset() override { index_ = 0; return S_OK; }
    STDMETHODIMP Skip(ULONG ulCount) override {
        if (ulCount > 0 && index_ == 0) {
            index_ = 1;
            return ulCount == 1 ? S_OK : S_FALSE;
        }
        return ulCount == 0 ? S_OK : S_FALSE;
    }
private:
    LONG ref_ = 1;
    ULONG index_ = 0;
};

// ---------- edit session helper ----------
class CEditSession : public ITfEditSession {
public:
    CEditSession(std::function<HRESULT(TfEditCookie)> fn) : fn_(std::move(fn)) {}
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfEditSession)) {
            *ppv = this; AddRef(); return S_OK;
        }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&ref_); }
    STDMETHODIMP_(ULONG) Release() override {
        LONG r = InterlockedDecrement(&ref_);
        if (r == 0) delete this;
        return r;
    }
    STDMETHODIMP DoEditSession(TfEditCookie ec) override { return fn_(ec); }
private:
    LONG ref_ = 1;
    std::function<HRESULT(TfEditCookie)> fn_;
};

// ---------- engine init ----------
static std::wstring DllDir() {
    WCHAR path[MAX_PATH] = {};
    GetModuleFileNameW(g_hInst, path, MAX_PATH);
    std::wstring s = path;
    size_t pos = s.find_last_of(L"\\/");
    return pos == std::wstring::npos ? L"." : s.substr(0, pos);
}

void CTextService::ApplyEngineSettings(XxEngine* target) const {
    if (!target) return;
    xx_engine_set_shuangpin(target, shuangpinScheme_);
    if (hasFuzzyFlags_) {
        xx_engine_set_fuzzy_flags(target, fuzzyFlags_);
    }
    if (hasPageSize_) {
        xx_engine_set_page_size(target, pageSize_);
    }
}

void CTextService::InitEngine() {
    if (engine_) return;
    engine_ = xx_engine_new_empty();
    if (!engine_) return;

    std::string userPathUtf8;
    WCHAR appData[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, appData))) {
        std::wstring dir = std::wstring(appData) + L"\\XiaoXiongPinyin";
        CreateDirectoryW(dir.c_str(), nullptr);
        std::wstring userPath = dir + L"\\user.tsv";
        userPathUtf8 = WideToUtf8(userPath);
        xx_engine_set_user_dict(engine_, userPathUtf8.c_str());
    }

    LoadUserSettings();
    ApplyEngineSettings(engine_);

    std::wstring dictPath = DllDir() + L"\\full.tsv";
    if (GetFileAttributesW(dictPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
        auto load = std::make_shared<AsyncEngineLoad>();
        asyncLoad_ = load;
        std::string dictPathUtf8 = WideToUtf8(dictPath);
        uint32_t scheme = shuangpinScheme_;
        bool hasFuzzy = hasFuzzyFlags_;
        uint32_t fuzzy = fuzzyFlags_;
        bool hasPage = hasPageSize_;
        uint32_t pageSz = pageSize_;
        InterlockedIncrement(&g_cRefDll);
        std::thread([load, dictPathUtf8, userPathUtf8, scheme, hasFuzzy, fuzzy, hasPage, pageSz]() {
            XxEngine* full = xx_engine_new_empty();
            if (full) {
                xx_engine_load_dict(full, dictPathUtf8.c_str());
                if (!userPathUtf8.empty()) {
                    xx_engine_set_user_dict(full, userPathUtf8.c_str());
                }
                xx_engine_set_shuangpin(full, scheme);
                if (hasFuzzy) xx_engine_set_fuzzy_flags(full, fuzzy);
                if (hasPage) xx_engine_set_page_size(full, pageSz);
            }
            {
                std::lock_guard<std::mutex> lock(load->mu);
                if (load->cancelled || !full) {
                    if (full) xx_engine_free(full);
                } else {
                    load->fullEngine = full;
                    load->ready = true;
                }
            }
            InterlockedDecrement(&g_cRefDll);
        }).detach();
    }
}

void CTextService::MaybeSwapFullEngine() {
    if (!asyncLoad_ || Composing() || AssocShowing()) return;
    XxEngine* readyEngine = nullptr;
    {
        std::lock_guard<std::mutex> lock(asyncLoad_->mu);
        if (!asyncLoad_->ready || !asyncLoad_->fullEngine) return;
        readyEngine = asyncLoad_->fullEngine;
        asyncLoad_->fullEngine = nullptr;
    }
    asyncLoad_.reset();

    XxEngine* old = engine_;
    engine_ = readyEngine;
    ApplyEngineSettings(engine_);
    if (!state_.chineseMode) {
        if (char* json = xx_engine_process_key(engine_, XX_KEY_TOGGLE_ENGLISH, 0)) {
            xx_string_free(json);
        }
    }
    if (old) xx_engine_free(old);
}

// ---------- lifecycle ----------
CTextService::CTextService() { InterlockedIncrement(&g_cRefDll); }
CTextService::~CTextService() {
    if (auto load = std::move(asyncLoad_)) {
        std::lock_guard<std::mutex> lock(load->mu);
        load->cancelled = true;
        if (load->fullEngine) {
            xx_engine_free(load->fullEngine);
            load->fullEngine = nullptr;
        }
    }
    UninitCompartments();
    UninitLangBar();
    UnadviseTextLayoutSink();
    if (composition_) composition_->Release();
    if (activeContext_) activeContext_->Release();
    if (engine_) xx_engine_free(engine_);
    if (threadMgr_) threadMgr_->Release();
    InterlockedDecrement(&g_cRefDll);
}

STDMETHODIMP CTextService::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_INVALIDARG;
    *ppv = nullptr;
    if (IsEqualIID(riid, IID_IUnknown) ||
        IsEqualIID(riid, IID_ITfTextInputProcessor))
        *ppv = (ITfTextInputProcessor*)this;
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
    ITfCompartmentMgr* compMgr = nullptr;
    if (FAILED(threadMgr_->QueryInterface(IID_ITfCompartmentMgr, (void**)&compMgr)) || !compMgr)
        return;

    auto advise = [&](REFGUID guid, DWORD& cookie) {
        ITfCompartment* comp = nullptr;
        if (SUCCEEDED(compMgr->GetCompartment(guid, &comp)) && comp) {
            ITfSource* src = nullptr;
            if (SUCCEEDED(comp->QueryInterface(IID_ITfSource, (void**)&src)) && src) {
                if (FAILED(src->AdviseSink(IID_ITfCompartmentEventSink,
                                           (ITfCompartmentEventSink*)this, &cookie))) {
                    cookie = TF_INVALID_COOKIE;
                }
                src->Release();
            }
            comp->Release();
        }
    };

    advise(GUID_COMPARTMENT_KEYBOARD_OPENCLOSE, openCloseSinkCookie_);
    advise(GUID_COMPARTMENT_KEYBOARD_INPUTMODE_CONVERSION, convModeSinkCookie_);
    compMgr->Release();

    SyncCompartmentsFromMode(state_.chineseMode);
}

void CTextService::UninitCompartments() {
    if (!threadMgr_) {
        openCloseSinkCookie_ = TF_INVALID_COOKIE;
        convModeSinkCookie_ = TF_INVALID_COOKIE;
        return;
    }
    ITfCompartmentMgr* compMgr = nullptr;
    if (SUCCEEDED(threadMgr_->QueryInterface(IID_ITfCompartmentMgr, (void**)&compMgr)) && compMgr) {
        auto unadvise = [&](REFGUID guid, DWORD& cookie) {
            if (cookie == TF_INVALID_COOKIE) return;
            ITfCompartment* comp = nullptr;
            if (SUCCEEDED(compMgr->GetCompartment(guid, &comp)) && comp) {
                ITfSource* src = nullptr;
                if (SUCCEEDED(comp->QueryInterface(IID_ITfSource, (void**)&src)) && src) {
                    src->UnadviseSink(cookie);
                    src->Release();
                }
                comp->Release();
            }
            cookie = TF_INVALID_COOKIE;
        };
        unadvise(GUID_COMPARTMENT_KEYBOARD_OPENCLOSE, openCloseSinkCookie_);
        unadvise(GUID_COMPARTMENT_KEYBOARD_INPUTMODE_CONVERSION, convModeSinkCookie_);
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
    } else if (IsEqualGUID(rguid, GUID_COMPARTMENT_KEYBOARD_INPUTMODE_CONVERSION)) {
        LONG convVal = TF_CONVERSIONMODE_NATIVE;
        if (ReadCompartmentInt(GUID_COMPARTMENT_KEYBOARD_INPUTMODE_CONVERSION, convVal)) {
            SetChineseModeExternal((convVal & TF_CONVERSIONMODE_NATIVE) != 0);
        }
    }
    return S_OK;
}

STDMETHODIMP CTextService::Activate(ITfThreadMgr* ptm, TfClientId tid) {
    threadMgr_ = ptm;
    threadMgr_->AddRef();
    clientId_ = tid;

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
    InitEngine();
    candWnd_.Create(g_hInst);
    candWnd_.SetClickHandler([this](int idx) { OnCandidateClicked(idx); });
    candWnd_.SetRightClickHandler([this]() { CycleShuangpinScheme(activeContext_); });
    candWnd_.SetWheelHandler([this](bool nextPage) { OnCandidateWheel(nextPage); });
    InitLangBar();
    InitCompartments();
    return S_OK;
}

STDMETHODIMP CTextService::Deactivate() {
    UninitCompartments();
    UninitLangBar();
    candWnd_.Destroy();
    UnadviseTextLayoutSink();
    if (composition_) {
        composition_->Release();
        composition_ = nullptr;
    }
    if (activeContext_) {
        activeContext_->Release();
        activeContext_ = nullptr;
    }
    if (engine_) xx_engine_reset(engine_);
    state_ = EngineState{};
    shiftDown_ = false;
    shiftTapClean_ = false;
    afterDigit_ = false;
    hasLastTestKey_ = false;
    displayAttrAtom_ = TF_INVALID_GUIDATOM;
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
    if (engine_) {
        xx_engine_reset(engine_);
        if (char* json = xx_engine_state_json(engine_)) {
            EngineState synced;
            if (ParseEngineState(json, synced)) state_ = synced;
            xx_string_free(json);
        }
    }
}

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

static bool StartsWithAsciiCaseInsensitive(const std::wstring& s, const wchar_t* prefix) {
    size_t i = 0;
    while (prefix[i] != L'\0') {
        if (i >= s.size() || std::towlower(s[i]) != prefix[i]) return false;
        ++i;
    }
    return true;
}

static bool IsVSpecialInput(const std::wstring& raw) {
    if (raw.empty()) return false;
    if (raw.size() == 1) return raw[0] == L'v' || raw[0] == L'V';
    return (raw[0] == L'v' || raw[0] == L'V') && !std::iswalpha(raw[1]);
}

static bool IsUrlOrEmailRaw(const std::wstring& raw) {
    return raw.find(L'@') != std::wstring::npos ||
           raw.find(L"://") != std::wstring::npos ||
           StartsWithAsciiCaseInsensitive(raw, L"www.") ||
           StartsWithAsciiCaseInsensitive(raw, L"http:") ||
           StartsWithAsciiCaseInsensitive(raw, L"https:") ||
           StartsWithAsciiCaseInsensitive(raw, L"ftp:") ||
           StartsWithAsciiCaseInsensitive(raw, L"localhost:");
}

static const wchar_t* ShuangpinName(uint32_t scheme) {
    return scheme == XX_SHUANGPIN_SOGOU ? L"小熊双拼" : L"全拼";
}

static const wchar_t* ShuangpinShortTag(uint32_t scheme) {
    return scheme == XX_SHUANGPIN_SOGOU ? L"小熊双拼" : L"";
}

static std::wstring CandidateHeader(const EngineState& st, uint32_t shuangpinScheme) {
    if (shuangpinScheme == XX_SHUANGPIN_FULL) {
        static const struct {
            const wchar_t* raw;
            const wchar_t* title;
        } kVHeaders[] = {
            { L"v",  L"v · 特殊菜单 (1-9选符号, 0/(/'算式数字)" },
            { L"v1", L"v1 · 标点符号 (-=翻页)" },
            { L"v2", L"v2 · 数字序号 (-=翻页)" },
            { L"v3", L"v3 · 数学单位 (-=翻页)" },
            { L"v4", L"v4 · 日文平假名 (-=翻页)" },
            { L"v5", L"v5 · 日文片假名 (-=翻页)" },
            { L"v6", L"v6 · 希腊/拉丁 (-=翻页)" },
            { L"v7", L"v7 · 俄文字母 (-=翻页)" },
            { L"v8", L"v8 · 拼音/注音 (-=翻页)" },
            { L"v9", L"v9 · 制表符 (-=翻页)" },
        };
        for (const auto& entry : kVHeaders) {
            if (st.rawInput == entry.raw) return entry.title;
        }
        if (IsVSpecialInput(st.rawInput)) {
            return st.rawInput + L" · 算式/大写/日期 (空格上屏)";
        }
    }
    if (IsUrlOrEmailRaw(st.rawInput)) {
        return st.rawInput + L" · 网址/邮箱";
    }
    const wchar_t* tag = ShuangpinShortTag(shuangpinScheme);
    if (tag[0] != L'\0') {
        return st.rawInput + L" · " + tag + L" (Ctrl+Shift+D切换)";
    }
    return st.rawInput;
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
        candWnd_.Show(CandidateHeader(st, shuangpinScheme_), st.candidates, st.highlightedIndex,
                      st.page, st.totalPages, anchor);
    } else if (AssocShowing()) {
        candWnd_.Show(L"联想 · 按1-5选词", st.associations, -1, 0, 1, anchor);
    } else {
        candWnd_.Hide();
    }
}

// ---------- key handling ----------
static bool KeyDown(int vk) { return (GetKeyState(vk) & 0x8000) != 0; }

static bool VkToChar(WPARAM wParam, WCHAR& ch) {
    BYTE keyState[256] = {};
    if (!GetKeyboardState(keyState)) return false;
    WCHAR buf[4] = {};
    UINT scan = MapVirtualKeyW((UINT)wParam, MAPVK_VK_TO_VSC);
    int n = ToUnicodeEx((UINT)wParam, scan, keyState, buf, 4, 0x4,
                        GetKeyboardLayout(0));
    if (n != 1) return false;
    ch = buf[0];
    return true;
}

static bool IsShiftVk(WPARAM wParam) {
    return wParam == VK_SHIFT || wParam == VK_LSHIFT || wParam == VK_RSHIFT;
}

static bool IsModifierVk(WPARAM wParam) {
    switch (wParam) {
    case VK_SHIFT: case VK_LSHIFT: case VK_RSHIFT:
    case VK_CONTROL: case VK_LCONTROL: case VK_RCONTROL:
    case VK_MENU: case VK_LMENU: case VK_RMENU:
    case VK_LWIN: case VK_RWIN:
    case VK_CAPITAL:
        return true;
    default:
        return false;
    }
}

bool CTextService::MapKey(WPARAM wParam, uint32_t& keyKind, uint32_t& codepoint) const {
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

static bool IsShuangpinCycleHotkey(WPARAM wParam) {
    return wParam == 'D' &&
           KeyDown(VK_CONTROL) && KeyDown(VK_SHIFT) &&
           !KeyDown(VK_MENU) && !KeyDown(VK_LWIN) && !KeyDown(VK_RWIN);
}

bool CTextService::PredictEaten(WPARAM wParam) const {
    if (IsShuangpinCycleHotkey(wParam)) return true;
    if (KeyDown(VK_CONTROL) || KeyDown(VK_MENU) ||
        KeyDown(VK_LWIN) || KeyDown(VK_RWIN))
        return false;
    if (!state_.chineseMode) return false;
    if (GetKeyState(VK_CAPITAL) & 0x0001) return false;
    if (!engine_) return false;

    if (AssocShowing()) {
        if (wParam == VK_ESCAPE) return true;
        WCHAR ch = 0;
        if (VkToChar(wParam, ch) && ch >= L'1' && ch <= L'5') {
            return xx_engine_will_consume_key(engine_, XX_KEY_SELECT_ASSOC, (uint32_t)(ch - L'1')) != 0;
        }
    }

    uint32_t keyKind = 0, codepoint = 0;
    if (!MapKey(wParam, keyKind, codepoint)) return false;
    if (!Composing() && !AssocShowing() && afterDigit_ &&
        keyKind == XX_KEY_CHAR && (codepoint == L'.' || codepoint == L':')) {
        return false;
    }
    return xx_engine_will_consume_key(engine_, keyKind, codepoint) != 0;
}

void CTextService::DismissAssociations() {
    if (!state_.associations.empty()) {
        state_.associations.clear();
        if (engine_ && !Composing()) {
            char* json = xx_engine_process_key(engine_, XX_KEY_ESCAPE, 0);
            if (json) xx_string_free(json);
        }
        candWnd_.Hide();
    }
}

void CTextService::LoadUserSettings() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\XiaoXiongPinyin", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        auto queryDword = [&](const WCHAR* name, DWORD& outVal) -> bool {
            DWORD val = 0;
            DWORD sz = sizeof(val);
            DWORD type = REG_DWORD;
            if (RegQueryValueExW(hKey, name, nullptr, &type, (LPBYTE)&val, &sz) == ERROR_SUCCESS &&
                type == REG_DWORD) {
                outVal = val;
                return true;
            }
            return false;
        };

        DWORD val = 0;
        if (queryDword(L"ShuangpinScheme", val) && val <= XX_SHUANGPIN_SOGOU) {
            shuangpinScheme_ = val;
        }
        if (queryDword(L"FuzzyFlags", val)) {
            hasFuzzyFlags_ = true;
            fuzzyFlags_ = val & 0x7FFu; // bit0..bit10
        }
        if (queryDword(L"PageSize", val) && val >= 1) {
            hasPageSize_ = true;
            pageSize_ = std::clamp<uint32_t>(val, 1u, 9u);
        }
        RegCloseKey(hKey);
    }
}

void CTextService::SaveShuangpinSetting() const {
    HKEY hKey = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\XiaoXiongPinyin", 0, nullptr,
                        REG_OPTION_NON_VOLATILE, KEY_WRITE, nullptr, &hKey, nullptr) == ERROR_SUCCESS) {
        DWORD val = shuangpinScheme_;
        RegSetValueExW(hKey, L"ShuangpinScheme", 0, REG_DWORD, (const BYTE*)&val, sizeof(val));
        RegCloseKey(hKey);
    }
}

void CTextService::ToggleChineseMode(ITfContext* pic) {
    MaybeSwapFullEngine();
    if (!engine_) return;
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
    MaybeSwapFullEngine();
    if (!engine_) return;
    shuangpinScheme_ = (shuangpinScheme_ == XX_SHUANGPIN_FULL) ? XX_SHUANGPIN_SOGOU : XX_SHUANGPIN_FULL;
    SaveShuangpinSetting();
    xx_engine_set_shuangpin(engine_, shuangpinScheme_);

    if (Composing() && pic) {
        ApplyEngineJson(pic, xx_engine_state_json(engine_));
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
    candWnd_.ShowToast(title, msg, anchor);
}

void CTextService::OnCandidateClicked(int index) {
    if (index < 0 || !activeContext_ || !engine_) return;
    if (Composing()) {
        ApplyEngineJson(activeContext_, xx_engine_select_candidate(engine_, (uint32_t)index));
    } else if (AssocShowing()) {
        DispatchKey(activeContext_, XX_KEY_SELECT_ASSOC, (uint32_t)index);
    }
}

void CTextService::OnCandidateWheel(bool nextPage) {
    if (!Composing() || !activeContext_ || !engine_) return;
    DispatchKey(activeContext_, nextPage ? XX_KEY_PAGE_DOWN : XX_KEY_PAGE_UP, 0);
}

bool CTextService::ApplyEngineJson(ITfContext* pic, char* json) {
    if (!json) return false;
    EngineState st;
    bool ok = ParseEngineState(json, st);
    xx_string_free(json);
    if (!ok) return false;
    if (!st.handled) {
        bool modeChanged = (state_.chineseMode != st.chineseMode);
        state_ = st;
        if (modeChanged) SyncCompartmentsFromMode(state_.chineseMode);
        if (!Composing() && !AssocShowing()) candWnd_.Hide();
        return false;
    }
    ApplyState(pic, st);
    return true;
}

bool CTextService::DispatchKey(ITfContext* pic, uint32_t keyKind, uint32_t codepoint) {
    MaybeSwapFullEngine();
    if (!engine_) return false;
    if (pic && pic != activeContext_) {
        SetActiveContext(pic);
    }
    return ApplyEngineJson(pic, xx_engine_process_key(engine_, keyKind, codepoint));
}

STDMETHODIMP CTextService::OnTestKeyDown(ITfContext* pic, WPARAM wParam, LPARAM, BOOL* pfEaten) {
    MaybeSwapFullEngine();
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
    MaybeSwapFullEngine();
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
            // 返回 TRUE 确保严格 TSF 宿主一定会回调 OnKeyUp 执行中英切换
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
        if (tap && engine_) {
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
        candWnd_.Hide();
    } else {
        SyncCompartmentsFromMode(state_.chineseMode);
    }
    return S_OK;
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
        if (engine_) {
            xx_engine_reset(engine_);
            if (char* json = xx_engine_state_json(engine_)) {
                EngineState synced;
                if (ParseEngineState(json, synced)) state_ = synced;
                xx_string_free(json);
            }
        }
        candWnd_.Hide();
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
        candWnd_.Hide();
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

// ITfDisplayAttributeProvider
STDMETHODIMP CTextService::EnumDisplayAttributeInfo(IEnumTfDisplayAttributeInfo** ppEnum) {
    if (!ppEnum) return E_INVALIDARG;
    *ppEnum = new CEnumDisplayAttributeInfo();
    return *ppEnum ? S_OK : E_OUTOFMEMORY;
}

STDMETHODIMP CTextService::GetDisplayAttributeInfo(REFGUID guid, ITfDisplayAttributeInfo** ppInfo,
                                                   CLSID* pclsid) {
    if (pclsid) *pclsid = CLSID_XiaoXiongIME;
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
                candWnd_.UpdateAnchor(pt);
            }
        }
        return S_OK;
    });
    HRESULT hrSession = S_OK;
    pic->RequestEditSession(clientId_, session, TF_ES_ASYNC | TF_ES_READ, &hrSession);
    session->Release();
    return S_OK;
}
