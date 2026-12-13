#include "TextService.h"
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

void CTextService::InitEngine() {
    if (engine_) return;
    // 先用内置基础词库毫秒级初始化，避免切换窗口时阻塞宿主 UI 线程
    engine_ = xx_engine_new_empty();
    if (!engine_) return;

    // 用户词库：%APPDATA%\XiaoXiongPinyin\user.tsv
    std::string userPathUtf8;
    WCHAR appData[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, appData))) {
        std::wstring dir = std::wstring(appData) + L"\\XiaoXiongPinyin";
        CreateDirectoryW(dir.c_str(), nullptr); // 已存在则忽略错误
        std::wstring userPath = dir + L"\\user.tsv";
        userPathUtf8 = WideToUtf8(userPath);
        xx_engine_set_user_dict(engine_, userPathUtf8.c_str());
    }

    LoadShuangpinSetting();
    xx_engine_set_shuangpin(engine_, shuangpinScheme_);

    // 完整词库：DLL 同目录 full.tsv（存在则在后台线程异步加载，加载完成后在空闲时切换）
    std::wstring dictPath = DllDir() + L"\\full.tsv";
    if (GetFileAttributesW(dictPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
        auto load = std::make_shared<AsyncEngineLoad>();
        asyncLoad_ = load;
        std::string dictPathUtf8 = WideToUtf8(dictPath);
        uint32_t scheme = shuangpinScheme_;
        InterlockedIncrement(&g_cRefDll);
        std::thread([load, dictPathUtf8, userPathUtf8, scheme]() {
            XxEngine* full = xx_engine_new_empty();
            if (full) {
                xx_engine_load_dict(full, dictPathUtf8.c_str());
                if (!userPathUtf8.empty()) {
                    xx_engine_set_user_dict(full, userPathUtf8.c_str());
                }
                xx_engine_set_shuangpin(full, scheme);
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
    xx_engine_set_shuangpin(engine_, shuangpinScheme_);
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
    if (asyncLoad_) {
        std::lock_guard<std::mutex> lock(asyncLoad_->mu);
        asyncLoad_->cancelled = true;
        if (asyncLoad_->fullEngine) {
            xx_engine_free(asyncLoad_->fullEngine);
            asyncLoad_->fullEngine = nullptr;
        }
        asyncLoad_.reset();
    }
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
    if (*ppv) { AddRef(); return S_OK; }
    return E_NOINTERFACE;
}
STDMETHODIMP_(ULONG) CTextService::AddRef() { return InterlockedIncrement(&refCount_); }
STDMETHODIMP_(ULONG) CTextService::Release() {
    LONG r = InterlockedDecrement(&refCount_);
    if (r == 0) delete this;
    return r;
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
    return S_OK;
}

STDMETHODIMP CTextService::Deactivate() {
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
    clientId_ = 0; // TF_CLIENTID_NULL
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
                                         const std::wstring& text) {
    if (!composition_) return E_FAIL;
    ITfRange* range = nullptr;
    HRESULT hr = composition_->GetRange(&range);
    if (FAILED(hr)) return hr;
    hr = range->SetText(ec, 0, text.c_str(), (LONG)text.size());
    if (SUCCEEDED(hr)) {
        if (displayAttrAtom_ != TF_INVALID_GUIDATOM && !text.empty()) {
            ITfProperty* attrProp = nullptr;
            if (SUCCEEDED(pic->GetProperty(GUID_PROP_ATTRIBUTE, &attrProp)) && attrProp) {
                VARIANT var;
                VariantInit(&var);
                var.vt = VT_I4;
                var.lVal = (LONG)displayAttrAtom_;
                attrProp->SetValue(ec, range, &var);
                VariantClear(&var);
                attrProp->Release();
            }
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
    SetCompositionText(pic, ec, finalText);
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

    // 优先尝试 TSF GetTextExt；若未提供或返回全零则退回线程插入点坐标，最后再退回鼠标坐标。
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

// 把核心状态应用到文档与候选窗。
void CTextService::ApplyState(ITfContext* pic, const EngineState& st) {
    state_ = st;
    afterDigit_ = false;
    POINT anchor = { 100, 100 };
    bool needAnchor = !st.preedit.empty() || AssocShowing();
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
            SetCompositionText(pic, ec, st.preedit);
        } else if (composition_) {
            EndComposition(pic, ec, L"");
        }
        if (needAnchor) anchor = AnchorPoint(pic, ec);
        return S_OK;
    });

    if (!st.preedit.empty()) {
        candWnd_.Show(CandidateHeader(st, shuangpinScheme_), st.candidates, st.highlightedIndex,
                      st.page, st.totalPages, anchor);
    } else if (AssocShowing()) {
        // 联想态下不蓝底高亮第 1 项（空格保留给普通空格键），按 1-5 或鼠标点击均可连续选词
        candWnd_.Show(L"联想 · 按1-5选词", st.associations, -1, 0, 1, anchor);
    } else {
        candWnd_.Hide();
    }
}

// ---------- key handling ----------
static bool KeyDown(int vk) { return (GetKeyState(vk) & 0x8000) != 0; }

// 用当前键盘布局把 VK 转成字符（0x4 = 不修改死键/键盘内部状态，需 Win10 1607+）。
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

// OnTestKeyDown 不能修改引擎状态，统一委托 Rust Core 只读接口 xx_engine_will_consume_key 预判是否吃键。
bool CTextService::PredictEaten(WPARAM wParam) const {
    if (IsShuangpinCycleHotkey(wParam)) return true;
    if (KeyDown(VK_CONTROL) || KeyDown(VK_MENU) ||
        KeyDown(VK_LWIN) || KeyDown(VK_RWIN))
        return false;
    if (!state_.chineseMode) return false;
    if (GetKeyState(VK_CAPITAL) & 0x0001) return false; // CapsLock 透传大写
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
        return false; // 数字后紧跟 '.' / ':' 透传为半角小数点/冒号
    }
    return xx_engine_will_consume_key(engine_, keyKind, codepoint) != 0;
}

void CTextService::DismissAssociations() {
    if (!state_.associations.empty()) {
        state_.associations.clear();
        if (engine_ && !Composing()) {
            // 通知核心清理上下文与联想缓存（raw_input 为空时 Escape 不吃键、只清上下文）
            char* json = xx_engine_process_key(engine_, XX_KEY_ESCAPE, 0);
            if (json) xx_string_free(json);
        }
        candWnd_.Hide();
    }
}

void CTextService::LoadShuangpinSetting() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\XiaoXiongPinyin", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        DWORD val = 0;
        DWORD sz = sizeof(val);
        DWORD type = REG_DWORD;
        if (RegQueryValueExW(hKey, L"ShuangpinScheme", nullptr, &type, (LPBYTE)&val, &sz) == ERROR_SUCCESS &&
            type == REG_DWORD && val <= XX_SHUANGPIN_SOGOU) {
            shuangpinScheme_ = val;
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

bool CTextService::ApplyEngineJson(ITfContext* pic, char* json) {
    if (!json) return false;
    EngineState st;
    bool ok = ParseEngineState(json, st);
    xx_string_free(json);
    if (!ok) return false;
    if (!st.handled) {
        // 引擎没吃这个键：同步状态（联想可能被清掉），透传给应用。
        state_ = st;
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
        // TSF 中 OnTestKeyDown 返回 FALSE 时系统不会再调用 OnKeyDown，需在此收起联想浮窗
        DismissAssociations();
    }
    *pfEaten = eat ? TRUE : FALSE;
    return S_OK;
}

STDMETHODIMP CTextService::OnKeyDown(ITfContext* pic, WPARAM wParam, LPARAM, BOOL* pfEaten) {
    *pfEaten = FALSE;
    if (wParam == VK_SHIFT || wParam == VK_LSHIFT || wParam == VK_RSHIFT) {
        if (!shiftDown_) { shiftDown_ = true; shiftTapClean_ = true; }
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

STDMETHODIMP CTextService::OnTestKeyUp(ITfContext*, WPARAM, LPARAM, BOOL* pfEaten) {
    *pfEaten = FALSE;
    return S_OK;
}

STDMETHODIMP CTextService::OnKeyUp(ITfContext* pic, WPARAM wParam, LPARAM, BOOL* pfEaten) {
    *pfEaten = FALSE;
    if (wParam == VK_SHIFT || wParam == VK_LSHIFT || wParam == VK_RSHIFT) {
        bool tap = shiftDown_ && shiftTapClean_ &&
                   !KeyDown(VK_CONTROL) && !KeyDown(VK_MENU);
        shiftDown_ = false;
        shiftTapClean_ = false;
        if (tap && engine_) {
            // Shift 单击切换中英（与 macOS 外壳一致）。
            DispatchKey(pic, XX_KEY_TOGGLE_ENGLISH, 0);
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
        afterDigit_ = false;
        hasLastTestKey_ = false;
        DismissAssociations();
        CleanupStaleComposition();
        candWnd_.Hide();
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
