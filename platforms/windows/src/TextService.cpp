#include "TextService.h"
#include <shlobj.h>
#include <cstdint>
#include <cwctype>

extern "C" {
#include "xiaoxiong.h"
}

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
    engine_ = xx_engine_new();
    if (!engine_) return;

    // 完整词库：DLL 同目录 full.tsv（存在才加载）。
    std::wstring dictPath = DllDir() + L"\\full.tsv";
    if (GetFileAttributesW(dictPath.c_str()) != INVALID_FILE_ATTRIBUTES)
        xx_engine_load_dict(engine_, WideToUtf8(dictPath).c_str());

    // 用户词库：%APPDATA%\XiaoXiongPinyin\user.tsv
    WCHAR appData[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, appData))) {
        std::wstring dir = std::wstring(appData) + L"\\XiaoXiongPinyin";
        CreateDirectoryW(dir.c_str(), nullptr); // 已存在则忽略错误
        std::wstring userPath = dir + L"\\user.tsv";
        xx_engine_set_user_dict(engine_, WideToUtf8(userPath).c_str());
    }

    LoadShuangpinSetting();
    xx_engine_set_shuangpin(engine_, shuangpinScheme_);
}

// ---------- lifecycle ----------
CTextService::CTextService() { InterlockedIncrement(&g_cRefDll); }
CTextService::~CTextService() {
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
    InitEngine();
    candWnd_.Create(g_hInst);
    candWnd_.SetClickHandler([this](int idx) { OnCandidateClicked(idx); });
    candWnd_.SetRightClickHandler([this]() { CycleShuangpinScheme(activeContext_); });
    return S_OK;
}

STDMETHODIMP CTextService::Deactivate() {
    candWnd_.Destroy();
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

POINT CTextService::AnchorPoint(ITfContext* pic, TfEditCookie ec) {
    POINT pt = { 100, 100 };
    GetCursorPos(&pt);

    // 优先尝试 TSF GetTextExt；若未提供或返回全零则退回线程插入点坐标，最后再退回鼠标坐标。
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
    if (!gotExt) {
        GUITHREADINFO gti = {};
        gti.cbSize = sizeof(gti);
        if (GetGUIThreadInfo(0, &gti) && gti.hwndCaret) {
            POINT caretPt = { gti.rcCaret.left, gti.rcCaret.bottom + 2 };
            if (ClientToScreen(gti.hwndCaret, &caretPt)) {
                pt = caretPt;
            }
        }
    }
    return pt;
}

static bool EqualsAsciiCaseInsensitive(const std::wstring& s, const wchar_t* lit) {
    size_t i = 0;
    while (lit[i] != L'\0') {
        if (i >= s.size() || std::towlower(s[i]) != lit[i]) return false;
        ++i;
    }
    return i == s.size();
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

static bool ShouldEnterUrlOrEmail(const std::wstring& raw, WCHAR ch) {
    if (raw.empty() || IsVSpecialInput(raw)) return false;
    if (ch == L'@') return true;
    if (ch == L'.' &&
        (EqualsAsciiCaseInsensitive(raw, L"www") ||
         EqualsAsciiCaseInsensitive(raw, L"http") ||
         EqualsAsciiCaseInsensitive(raw, L"https") ||
         EqualsAsciiCaseInsensitive(raw, L"ftp"))) {
        return true;
    }
    if (ch == L':' &&
        (EqualsAsciiCaseInsensitive(raw, L"http") ||
         EqualsAsciiCaseInsensitive(raw, L"https") ||
         EqualsAsciiCaseInsensitive(raw, L"ftp") ||
         EqualsAsciiCaseInsensitive(raw, L"localhost"))) {
        return true;
    }
    return false;
}

static bool IsUrlOrEmailBodyChar(WCHAR ch) {
    return (ch >= L'0' && ch <= L'9') || (ch >= L'a' && ch <= L'z') ||
           (ch >= L'A' && ch <= L'Z') || ch == L'.' || ch == L':' ||
           ch == L'/' || ch == L'@' || ch == L'-' || ch == L'_' ||
           ch == L'?' || ch == L'=' || ch == L'&' || ch == L'#' ||
           ch == L'%' || ch == L'~' || ch == L'+';
}

static bool IsVExprChar(WCHAR ch) {
    return (ch >= L'0' && ch <= L'9') || ch == L'+' || ch == L'-' ||
           ch == L'*' || ch == L'/' || ch == L'(' || ch == L')' ||
           ch == L'.' || ch == L'^' || ch == L'%';
}

static const wchar_t* ShuangpinName(uint32_t scheme) {
    switch (scheme) {
    case XX_SHUANGPIN_XIAOHE:    return L"小鹤双拼";
    case XX_SHUANGPIN_ZIRANMA:   return L"自然码双拼";
    case XX_SHUANGPIN_MICROSOFT: return L"微软双拼";
    case XX_SHUANGPIN_SOGOU:     return L"搜狗双拼";
    default:                     return L"全拼";
    }
}

static const wchar_t* ShuangpinShortTag(uint32_t scheme) {
    switch (scheme) {
    case XX_SHUANGPIN_XIAOHE:    return L"小鹤";
    case XX_SHUANGPIN_ZIRANMA:   return L"自然码";
    case XX_SHUANGPIN_MICROSOFT: return L"微软";
    case XX_SHUANGPIN_SOGOU:     return L"搜狗";
    default:                     return L"";
    }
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

// 用当前键盘布局把 VK 转成字符（不改变死键状态）。
static bool VkToChar(WPARAM wParam, WCHAR& ch) {
    BYTE keyState[256] = {};
    if (!GetKeyboardState(keyState)) return false;
    WCHAR buf[4] = {};
    UINT scan = MapVirtualKeyW((UINT)wParam, MAPVK_VK_TO_VSC);
    int n = ToUnicodeEx((UINT)wParam, scan, keyState, buf, 4, 0,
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

// 与 core/src/engine.rs try_map_cn_punctuation 严格对齐，避免 OnTestKeyDown 误吃 '/' '-' '@' 等符号
static bool IsCnMappedPunct(WCHAR ch) {
    switch (ch) {
    case L',': case L'.': case L'!': case L'?': case L';': case L':':
    case L'(': case L')': case L'<': case L'>': case L'[': case L']':
    case L'\\': case L'^': case L'_': case L'~': case L'$': case L'`':
    case L'"': case L'\'':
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

// OnTestKeyDown 不能调用引擎（会改状态），按当前状态精准预测是否吃键（必须与核心一致）。
bool CTextService::PredictEaten(WPARAM wParam) const {
    if (IsShuangpinCycleHotkey(wParam)) return true;
    if (KeyDown(VK_CONTROL) || KeyDown(VK_MENU) ||
        KeyDown(VK_LWIN) || KeyDown(VK_RWIN))
        return false;
    if (!state_.chineseMode) return false;
    if (GetKeyState(VK_CAPITAL) & 0x0001) return false; // CapsLock 透传大写

    switch (wParam) {
    case VK_BACK: case VK_SPACE: case VK_RETURN:
    case VK_PRIOR: case VK_NEXT:
    case VK_LEFT: case VK_RIGHT: case VK_UP: case VK_DOWN:
        return Composing();
    case VK_ESCAPE:
        return Composing() || AssocShowing();
    default: break;
    }
    WCHAR ch = 0;
    if (!VkToChar(wParam, ch)) return false;
    if (ch >= L'a' && ch <= L'z') return true;
    if (ch >= L'A' && ch <= L'Z') return true;
    if (Composing()) {
        bool allowVSpecial = (shuangpinScheme_ == XX_SHUANGPIN_FULL);
        if (IsUrlOrEmailRaw(state_.rawInput) || ShouldEnterUrlOrEmail(state_.rawInput, ch)) {
            if (IsUrlOrEmailBodyChar(ch)) return true;
        }
        if (allowVSpecial && IsVSpecialInput(state_.rawInput)) {
            if (IsVExprChar(ch) || ch == L'=' || ch == L'\'') return true;
        }
        // 数字选词 (1..5)、- = 翻页、' 分词及中文标点（含 [ / ] 以词定字）
        if ((ch >= L'1' && ch <= L'5') || ch == L'-' || ch == L'=' || ch == L'\'')
            return true;
        return IsCnMappedPunct(ch);
    }
    if (AssocShowing()) {
        // 联想态下支持 1..5 直接连续选词上屏，其余中文标点正常映射
        if (ch >= L'1' && ch <= L'5' &&
            (size_t)(ch - L'1') < state_.associations.size()) {
            return true;
        }
        return IsCnMappedPunct(ch);
    }
    if (afterDigit_ && (ch == L'.' || ch == L':')) {
        return false; // 数字后紧跟 '.' / ':' 透传为半角小数点/冒号
    }
    return IsCnMappedPunct(ch);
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
    if (!engine_) return;
    shuangpinScheme_ = (shuangpinScheme_ + 1) % 5;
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
    if (!engine_) return false;
    if (pic && pic != activeContext_) {
        if (activeContext_) activeContext_->Release();
        activeContext_ = pic;
        activeContext_->AddRef();
    }
    return ApplyEngineJson(pic, xx_engine_process_key(engine_, keyKind, codepoint));
}

STDMETHODIMP CTextService::OnTestKeyDown(ITfContext*, WPARAM wParam, LPARAM, BOOL* pfEaten) {
    bool eat = PredictEaten(wParam);
    if (!IsModifierVk(wParam)) {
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
    if (pic && pic != activeContext_) {
        if (activeContext_) activeContext_->Release();
        activeContext_ = pic;
        activeContext_->AddRef();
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
        DismissAssociations();
        candWnd_.Hide();
    }
    return S_OK;
}

STDMETHODIMP CTextService::OnCompositionTerminated(TfEditCookie, ITfComposition* pComposition) {
    if (composition_ == pComposition) {
        composition_->Release();
        composition_ = nullptr;
        afterDigit_ = false;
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
STDMETHODIMP CTextService::OnSetFocus(ITfDocumentMgr* pdimFocus, ITfDocumentMgr*) {
    if (!pdimFocus) {
        afterDigit_ = false;
        DismissAssociations();
        if (activeContext_) {
            activeContext_->Release();
            activeContext_ = nullptr;
        }
        candWnd_.Hide();
    }
    return S_OK;
}
STDMETHODIMP CTextService::OnPushContext(ITfContext*) { return S_OK; }
STDMETHODIMP CTextService::OnPopContext(ITfContext*) { return S_OK; }
