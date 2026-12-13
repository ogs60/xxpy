#include "Globals.h"
#include "IpcProtocol.h"
#include "JsonState.h"
#include "CandidateWindow.h"
#include <sddl.h>
#include <shlobj.h>
#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

extern "C" {
#include "xiaoxiong.h"
}

HINSTANCE g_hInst = nullptr;
LONG g_cRefDll = 0;

namespace {

static constexpr UINT WM_SRV_SHOW_CAND     = WM_APP + 1;
static constexpr UINT WM_SRV_SHOW_TOAST    = WM_APP + 2;
static constexpr UINT WM_SRV_UPDATE_ANCHOR = WM_APP + 3;
static constexpr UINT WM_SRV_HIDE_CAND     = WM_APP + 4;

class FileLogger {
public:
    void Init() {
        std::lock_guard<std::mutex> lock(mu_);
        WCHAR localAppData[MAX_PATH] = {};
        if (FAILED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, localAppData))) {
            return;
        }
        std::wstring dir = std::wstring(localAppData) + L"\\XiaoXiongPinyin";
        CreateDirectoryW(dir.c_str(), nullptr);
        path_ = dir + L"\\server.log";

        // 若历史日志超过 512KB 则截断重建，避免无限增长
        WIN32_FILE_ATTRIBUTE_DATA fad = {};
        bool truncate = false;
        if (GetFileAttributesExW(path_.c_str(), GetFileExInfoStandard, &fad)) {
            if (fad.nFileSizeHigh > 0 || fad.nFileSizeLow > 512u * 1024u) {
                truncate = true;
            }
        }
        HANDLE h = CreateFileW(path_.c_str(), FILE_APPEND_DATA | GENERIC_WRITE,
                               FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                               truncate ? CREATE_ALWAYS : OPEN_ALWAYS,
                               FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            CloseHandle(h);
        }
    }

    void Log(const char* fmt, ...) {
        std::lock_guard<std::mutex> lock(mu_);
        if (path_.empty()) return;

        SYSTEMTIME st = {};
        GetLocalTime(&st);
        char msg[512];
        va_list ap;
        va_start(ap, fmt);
        std::vsnprintf(msg, sizeof(msg), fmt, ap);
        va_end(ap);

        char line[600];
        int n = std::snprintf(line, sizeof(line), "[%02u:%02u:%02u.%03u] %s\r\n",
                              st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, msg);
        if (n <= 0) return;

        HANDLE h = CreateFileW(path_.c_str(), FILE_APPEND_DATA,
                               FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                               OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            DWORD written = 0;
            WriteFile(h, line, (DWORD)n, &written, nullptr);
            CloseHandle(h);
        }
    }

private:
    std::mutex mu_;
    std::wstring path_;
};

static FileLogger g_log;

struct SessionContext {
    uint32_t sessionId = 0;
    HWND notifyHwnd = nullptr;
    uint32_t clientPid = 0;
    bool chineseMode = true;
    uint32_t shuangpinScheme = XX_SHUANGPIN_FULL;
};

struct UiShowCandPayload {
    uint32_t sessionId = 0;
    HWND notifyHwnd = nullptr;
    std::wstring header;
    std::vector<CandidateItem> items;
    int highlightedIndex = 0;
    int page = 0;
    int totalPages = 0;
    POINT anchor = { 0, 0 };
};

struct UiToastPayload {
    std::wstring title;
    std::wstring message;
    POINT anchor = { 0, 0 };
};

struct UiAnchorPayload {
    POINT anchor = { 0, 0 };
};

class XiaoXiongServer {
public:
    bool Init(HINSTANCE hInst) {
        hInst_ = hInst;
        WNDCLASSW wc = {};
        wc.lpfnWndProc = UiWndProc;
        wc.hInstance = hInst;
        wc.lpszClassName = L"XiaoXiongServer_UiBridge";
        RegisterClassW(&wc);

        uiHwnd_ = CreateWindowExW(0, wc.lpszClassName, L"", 0,
                                  0, 0, 0, 0, HWND_MESSAGE, nullptr, hInst, this);
        if (!uiHwnd_) return false;

        candWnd_.Create(hInst);
        candWnd_.SetClickHandler([this](int idx) {
            if (uiTargetHwnd_ && uiTargetSession_ != 0) {
                PostMessageW(uiTargetHwnd_, WM_XX_CAND_CLICK,
                             (WPARAM)uiTargetSession_, (LPARAM)idx);
            }
        });
        candWnd_.SetRightClickHandler([this]() {
            if (uiTargetHwnd_ && uiTargetSession_ != 0) {
                PostMessageW(uiTargetHwnd_, WM_XX_CAND_RCLICK,
                             (WPARAM)uiTargetSession_, 0);
            }
        });
        candWnd_.SetWheelHandler([this](bool nextPage) {
            if (uiTargetHwnd_ && uiTargetSession_ != 0) {
                PostMessageW(uiTargetHwnd_, WM_XX_CAND_WHEEL,
                             (WPARAM)uiTargetSession_, (LPARAM)(nextPage ? 1 : 0));
            }
        });

        InitEngine();
        pipeThread_ = std::thread([this]() { PipeAcceptLoop(); });
        return true;
    }

    void Shutdown() {
        g_log.Log("Server shutting down");
        running_.store(false);
        std::wstring pipeName = BuildIpcPipeName();
        HANDLE h = CreateFileW(pipeName.c_str(), GENERIC_READ | GENERIC_WRITE,
                               0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);

        if (pipeThread_.joinable()) pipeThread_.join();
        candWnd_.Destroy();
        if (uiHwnd_) {
            DestroyWindow(uiHwnd_);
            uiHwnd_ = nullptr;
        }
        std::lock_guard<std::mutex> lock(engineMu_);
        if (pendingFullEngine_) {
            xx_engine_free(pendingFullEngine_);
            pendingFullEngine_ = nullptr;
        }
        if (engine_) {
            xx_engine_free(engine_);
            engine_ = nullptr;
        }
    }

private:
    static std::wstring ExeDir() {
        WCHAR path[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, path, MAX_PATH);
        std::wstring s = path;
        size_t pos = s.find_last_of(L"\\/");
        return pos == std::wstring::npos ? L"." : s.substr(0, pos);
    }

    void LoadUserSettingsLocked() {
        HKEY hKey = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\XiaoXiongPinyin", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
            auto queryDword = [&](const WCHAR* name, DWORD& outVal) -> bool {
                DWORD val = 0, sz = sizeof(val), type = REG_DWORD;
                if (RegQueryValueExW(hKey, name, nullptr, &type, (LPBYTE)&val, &sz) == ERROR_SUCCESS &&
                    type == REG_DWORD) {
                    outVal = val;
                    return true;
                }
                return false;
            };
            DWORD val = 0;
            if (queryDword(L"ShuangpinScheme", val) && val <= XX_SHUANGPIN_SOGOU) {
                defaultShuangpin_ = val;
            }
            if (queryDword(L"FuzzyFlags", val)) {
                hasFuzzyFlags_ = true;
                fuzzyFlags_ = val & 0x7FFu;
            }
            if (queryDword(L"PageSize", val) && val >= 1) {
                hasPageSize_ = true;
                pageSize_ = std::clamp<uint32_t>(val, 1u, 9u);
            }
            RegCloseKey(hKey);
        }
    }

    void SaveShuangpinSettingLocked(uint32_t scheme) const {
        HKEY hKey = nullptr;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\XiaoXiongPinyin", 0, nullptr,
                            REG_OPTION_NON_VOLATILE, KEY_WRITE, nullptr, &hKey, nullptr) == ERROR_SUCCESS) {
            DWORD val = scheme;
            RegSetValueExW(hKey, L"ShuangpinScheme", 0, REG_DWORD, (const BYTE*)&val, sizeof(val));
            RegCloseKey(hKey);
        }
    }

    void ApplySettingsToEngineLocked(XxEngine* target, uint32_t scheme) const {
        if (!target) return;
        xx_engine_set_shuangpin(target, scheme);
        if (hasFuzzyFlags_) xx_engine_set_fuzzy_flags(target, fuzzyFlags_);
        if (hasPageSize_) xx_engine_set_page_size(target, pageSize_);
    }

    void InitEngine() {
        std::string userPathUtf8;
        WCHAR appData[MAX_PATH] = {};
        if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, appData))) {
            std::wstring dir = std::wstring(appData) + L"\\XiaoXiongPinyin";
            CreateDirectoryW(dir.c_str(), nullptr);
            userPathUtf8 = WideToUtf8(dir + L"\\user.tsv");
        }

        {
            std::lock_guard<std::mutex> lock(engineMu_);
            LoadUserSettingsLocked();
            engine_ = xx_engine_new_empty();
            if (engine_) {
                if (!userPathUtf8.empty()) {
                    xx_engine_set_user_dict(engine_, userPathUtf8.c_str());
                }
                ApplySettingsToEngineLocked(engine_, defaultShuangpin_);
            }
        }

        std::wstring dictPath = ExeDir() + L"\\full.tsv";
        if (GetFileAttributesW(dictPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
            std::string dictPathUtf8 = WideToUtf8(dictPath);
            std::thread([this, dictPathUtf8, userPathUtf8]() {
                XxEngine* full = xx_engine_new_empty();
                if (!full) return;
                int32_t count = xx_engine_load_dict(full, dictPathUtf8.c_str());
                if (!userPathUtf8.empty()) {
                    xx_engine_set_user_dict(full, userPathUtf8.c_str());
                }
                g_log.Log("Async full.tsv loaded (entries=%d)", (int)count);
                std::lock_guard<std::mutex> lock(engineMu_);
                if (!running_.load()) {
                    xx_engine_free(full);
                    return;
                }
                pendingFullEngine_ = full;
            }).detach();
        } else {
            g_log.Log("full.tsv not found in exe dir, using builtin dict");
        }
    }

    void MaybeSwapFullEngineLocked(const SessionContext* activeCtx) {
        if (!pendingFullEngine_ || !engine_) return;
        if (char* stJson = xx_engine_state_json(engine_)) {
            EngineState st;
            bool parsed = ParseEngineState(stJson, st);
            xx_string_free(stJson);
            if (parsed && (!st.preedit.empty() || !st.associations.empty())) {
                return;
            }
        }
        XxEngine* old = engine_;
        engine_ = pendingFullEngine_;
        pendingFullEngine_ = nullptr;
        uint32_t scheme = activeCtx ? activeCtx->shuangpinScheme : defaultShuangpin_;
        bool chinese = activeCtx ? activeCtx->chineseMode : true;
        ApplySettingsToEngineLocked(engine_, scheme);
        if (!chinese) {
            if (char* j = xx_engine_process_key(engine_, XX_KEY_TOGGLE_ENGLISH, 0)) {
                xx_string_free(j);
            }
        }
        xx_engine_free(old);
        g_log.Log("Swapped to full engine (scheme=%u, chineseMode=%d)", scheme, chinese ? 1 : 0);
    }

    SessionContext* ActivateSessionLocked(uint32_t sessionId) {
        auto it = sessions_.find(sessionId);
        if (it == sessions_.end()) return nullptr;
        SessionContext* ctx = &it->second;
        MaybeSwapFullEngineLocked(ctx);

        if (activeSessionId_ != sessionId && engine_) {
            xx_engine_reset(engine_);
            ApplySettingsToEngineLocked(engine_, ctx->shuangpinScheme);
            if (char* stJson = xx_engine_state_json(engine_)) {
                EngineState st;
                if (ParseEngineState(stJson, st) && st.chineseMode != ctx->chineseMode) {
                    if (char* j = xx_engine_process_key(engine_, XX_KEY_TOGGLE_ENGLISH, 0)) {
                        xx_string_free(j);
                    }
                }
                xx_string_free(stJson);
            }
            activeSessionId_ = sessionId;
        }
        return ctx;
    }

    static bool WriteAll(HANDLE h, const void* buf, DWORD len) {
        const uint8_t* p = (const uint8_t*)buf;
        DWORD remaining = len;
        while (remaining > 0) {
            DWORD written = 0;
            if (!WriteFile(h, p, remaining, &written, nullptr) || written == 0) return false;
            p += written;
            remaining -= written;
        }
        return true;
    }

    static bool ReadAll(HANDLE h, void* buf, DWORD len) {
        uint8_t* p = (uint8_t*)buf;
        DWORD remaining = len;
        while (remaining > 0) {
            DWORD readBytes = 0;
            if (!ReadFile(h, p, remaining, &readBytes, nullptr) || readBytes == 0) return false;
            p += readBytes;
            remaining -= readBytes;
        }
        return true;
    }

    static bool SendResp(HANDLE hPipe, uint32_t msgType, uint32_t sessionId,
                         const void* data, uint32_t len) {
        IpcHeader hdr = { kIpcMagic, msgType, sessionId, len };
        return WriteAll(hPipe, &hdr, sizeof(hdr)) &&
               (len == 0 || WriteAll(hPipe, data, len));
    }

    void HandleClient(HANDLE hPipe) {
        g_log.Log("Pipe client connected");
        uint32_t boundSessionId = 0;
        std::vector<uint8_t> reqBuf;

        while (running_.load()) {
            IpcHeader hdr = {};
            if (!ReadAll(hPipe, &hdr, sizeof(hdr))) break;
            if (hdr.magic != kIpcMagic || hdr.payloadLen > kIpcMaxPayload) {
                g_log.Log("Invalid IPC header (magic=0x%08x, len=%u)", hdr.magic, hdr.payloadLen);
                break;
            }

            reqBuf.resize(hdr.payloadLen);
            if (hdr.payloadLen > 0 && !ReadAll(hPipe, reqBuf.data(), hdr.payloadLen)) break;

            IpcMsgType type = (IpcMsgType)hdr.msgType;
            bool ok = true;

            switch (type) {
            case IpcMsgType::CreateSession: {
                IpcCreateSessionReq req = {};
                if (reqBuf.size() >= sizeof(req)) {
                    std::memcpy(&req, reqBuf.data(), sizeof(req));
                }
                IpcCreateSessionResp resp = {};
                {
                    std::lock_guard<std::mutex> lock(engineMu_);
                    uint32_t sid = nextSessionId_++;
                    SessionContext ctx;
                    ctx.sessionId = sid;
                    ctx.notifyHwnd = (HWND)(uintptr_t)req.notifyHwnd;
                    ctx.clientPid = req.clientPid;
                    ctx.chineseMode = true;
                    ctx.shuangpinScheme = defaultShuangpin_;
                    sessions_[sid] = ctx;
                    boundSessionId = sid;
                    resp.sessionId = sid;
                    resp.shuangpinScheme = ctx.shuangpinScheme;
                    resp.chineseMode = ctx.chineseMode ? 1 : 0;
                }
                g_log.Log("CreateSession sid=%u pid=%u notifyHwnd=0x%llx chinese=%u scheme=%u",
                          resp.sessionId, req.clientPid, (unsigned long long)req.notifyHwnd,
                          (unsigned)resp.chineseMode, resp.shuangpinScheme);
                ok = SendResp(hPipe, hdr.msgType, resp.sessionId, &resp, sizeof(resp));
                break;
            }

            case IpcMsgType::DestroySession: {
                {
                    std::lock_guard<std::mutex> lock(engineMu_);
                    sessions_.erase(hdr.sessionId);
                    if (activeSessionId_ == hdr.sessionId) {
                        activeSessionId_ = 0;
                        if (engine_) xx_engine_reset(engine_);
                        PostMessageW(uiHwnd_, WM_SRV_HIDE_CAND, 0, 0);
                    }
                    if (boundSessionId == hdr.sessionId) boundSessionId = 0;
                }
                g_log.Log("DestroySession sid=%u", hdr.sessionId);
                IpcBoolResp resp = { 1, {0, 0, 0} };
                ok = SendResp(hPipe, hdr.msgType, hdr.sessionId, &resp, sizeof(resp));
                break;
            }

            case IpcMsgType::ResetSession: {
                std::string json;
                {
                    std::lock_guard<std::mutex> lock(engineMu_);
                    if (auto* ctx = ActivateSessionLocked(hdr.sessionId); ctx && engine_) {
                        xx_engine_reset(engine_);
                        if (char* s = xx_engine_state_json(engine_)) {
                            json = s;
                            xx_string_free(s);
                        }
                    }
                }
                ok = SendResp(hPipe, hdr.msgType, hdr.sessionId, json.data(), (uint32_t)json.size());
                break;
            }

            case IpcMsgType::WillConsumeKey: {
                IpcBoolResp resp = { 0, {0, 0, 0} };
                if (reqBuf.size() >= sizeof(IpcKeyReq)) {
                    IpcKeyReq req = {};
                    std::memcpy(&req, reqBuf.data(), sizeof(req));
                    std::lock_guard<std::mutex> lock(engineMu_);
                    if (auto* ctx = ActivateSessionLocked(hdr.sessionId); ctx && engine_) {
                        resp.ok = xx_engine_will_consume_key(engine_, req.keyKind, req.codepoint);
                    }
                }
                ok = SendResp(hPipe, hdr.msgType, hdr.sessionId, &resp, sizeof(resp));
                break;
            }

            case IpcMsgType::ProcessKey: {
                std::string json;
                if (reqBuf.size() >= sizeof(IpcKeyReq)) {
                    IpcKeyReq req = {};
                    std::memcpy(&req, reqBuf.data(), sizeof(req));
                    bool parsedOk = false;
                    bool handled = false;
                    bool chinese = true;
                    {
                        std::lock_guard<std::mutex> lock(engineMu_);
                        if (auto* ctx = ActivateSessionLocked(hdr.sessionId); ctx && engine_) {
                            if (char* s = xx_engine_process_key(engine_, req.keyKind, req.codepoint)) {
                                json = s;
                                EngineState st;
                                if (ParseEngineState(s, st)) {
                                    parsedOk = true;
                                    handled = st.handled;
                                    chinese = st.chineseMode;
                                    ctx->chineseMode = st.chineseMode;
                                }
                                xx_string_free(s);
                            }
                        }
                    }
                    g_log.Log("ProcessKey sid=%u kind=%u cp=0x%x -> parsed=%d handled=%d chinese=%d",
                              hdr.sessionId, req.keyKind, req.codepoint,
                              parsedOk ? 1 : 0, handled ? 1 : 0, chinese ? 1 : 0);
                }
                ok = SendResp(hPipe, hdr.msgType, hdr.sessionId, json.data(), (uint32_t)json.size());
                break;
            }

            case IpcMsgType::SelectCandidate: {
                std::string json;
                if (reqBuf.size() >= sizeof(IpcSelectReq)) {
                    IpcSelectReq req = {};
                    std::memcpy(&req, reqBuf.data(), sizeof(req));
                    std::lock_guard<std::mutex> lock(engineMu_);
                    if (auto* ctx = ActivateSessionLocked(hdr.sessionId); ctx && engine_) {
                        if (char* s = xx_engine_select_candidate(engine_, req.index)) {
                            json = s;
                            EngineState st;
                            if (ParseEngineState(s, st)) {
                                ctx->chineseMode = st.chineseMode;
                            }
                            xx_string_free(s);
                        }
                    }
                }
                ok = SendResp(hPipe, hdr.msgType, hdr.sessionId, json.data(), (uint32_t)json.size());
                break;
            }

            case IpcMsgType::GetStateJson: {
                std::string json;
                {
                    std::lock_guard<std::mutex> lock(engineMu_);
                    if (auto* ctx = ActivateSessionLocked(hdr.sessionId); ctx && engine_) {
                        if (char* s = xx_engine_state_json(engine_)) {
                            json = s;
                            xx_string_free(s);
                        }
                    }
                }
                ok = SendResp(hPipe, hdr.msgType, hdr.sessionId, json.data(), (uint32_t)json.size());
                break;
            }

            case IpcMsgType::CycleShuangpin: {
                IpcSchemeResp resp = { defaultShuangpin_ };
                {
                    std::lock_guard<std::mutex> lock(engineMu_);
                    if (auto* ctx = ActivateSessionLocked(hdr.sessionId); ctx && engine_) {
                        uint32_t next = (ctx->shuangpinScheme == XX_SHUANGPIN_FULL)
                                            ? XX_SHUANGPIN_SOGOU
                                            : XX_SHUANGPIN_FULL;
                        ctx->shuangpinScheme = next;
                        defaultShuangpin_ = next;
                        SaveShuangpinSettingLocked(next);
                        xx_engine_set_shuangpin(engine_, next);
                        resp.shuangpinScheme = next;
                    }
                }
                g_log.Log("CycleShuangpin sid=%u -> scheme=%u", hdr.sessionId, resp.shuangpinScheme);
                ok = SendResp(hPipe, hdr.msgType, hdr.sessionId, &resp, sizeof(resp));
                break;
            }

            case IpcMsgType::ReloadSettings: {
                {
                    std::lock_guard<std::mutex> lock(engineMu_);
                    LoadUserSettingsLocked();
                    if (engine_) {
                        ApplySettingsToEngineLocked(engine_, defaultShuangpin_);
                    }
                }
                IpcBoolResp resp = { 1, {0, 0, 0} };
                ok = SendResp(hPipe, hdr.msgType, hdr.sessionId, &resp, sizeof(resp));
                break;
            }

            case IpcMsgType::ShowCandidate: {
                if (reqBuf.size() >= sizeof(IpcShowCandReq)) {
                    IpcShowCandReq req = {};
                    std::memcpy(&req, reqBuf.data(), sizeof(req));
                    if (sizeof(req) + req.headerBytes + req.itemsJsonBytes <= reqBuf.size()) {
                        std::string headerUtf8((const char*)reqBuf.data() + sizeof(req), req.headerBytes);
                        std::string itemsJson((const char*)reqBuf.data() + sizeof(req) + req.headerBytes,
                                              req.itemsJsonBytes);
                        EngineState parsed;
                        std::string wrapped = "{\"candidates\":" + itemsJson + "}";
                        ParseEngineState(wrapped.c_str(), parsed);

                        HWND notifyHwnd = nullptr;
                        {
                            std::lock_guard<std::mutex> lock(engineMu_);
                            auto it = sessions_.find(hdr.sessionId);
                            if (it != sessions_.end()) notifyHwnd = it->second.notifyHwnd;
                        }

                        auto* payload = new UiShowCandPayload();
                        payload->sessionId = hdr.sessionId;
                        payload->notifyHwnd = notifyHwnd;
                        payload->header = Utf8ToWide(headerUtf8);
                        payload->items = std::move(parsed.candidates);
                        payload->highlightedIndex = req.highlightedIndex;
                        payload->page = req.page;
                        payload->totalPages = req.totalPages;
                        payload->anchor = { req.anchorX, req.anchorY };
                        PostMessageW(uiHwnd_, WM_SRV_SHOW_CAND, 0, (LPARAM)payload);
                    }
                }
                IpcBoolResp resp = { 1, {0, 0, 0} };
                ok = SendResp(hPipe, hdr.msgType, hdr.sessionId, &resp, sizeof(resp));
                break;
            }

            case IpcMsgType::ShowToast: {
                if (reqBuf.size() >= sizeof(IpcToastReq)) {
                    IpcToastReq req = {};
                    std::memcpy(&req, reqBuf.data(), sizeof(req));
                    if (sizeof(req) + req.titleBytes + req.msgBytes <= reqBuf.size()) {
                        std::string titleUtf8((const char*)reqBuf.data() + sizeof(req), req.titleBytes);
                        std::string msgUtf8((const char*)reqBuf.data() + sizeof(req) + req.titleBytes,
                                            req.msgBytes);
                        auto* payload = new UiToastPayload();
                        payload->title = Utf8ToWide(titleUtf8);
                        payload->message = Utf8ToWide(msgUtf8);
                        payload->anchor = { req.anchorX, req.anchorY };
                        PostMessageW(uiHwnd_, WM_SRV_SHOW_TOAST, 0, (LPARAM)payload);
                    }
                }
                IpcBoolResp resp = { 1, {0, 0, 0} };
                ok = SendResp(hPipe, hdr.msgType, hdr.sessionId, &resp, sizeof(resp));
                break;
            }

            case IpcMsgType::UpdateAnchor: {
                if (reqBuf.size() >= sizeof(IpcAnchorReq)) {
                    IpcAnchorReq req = {};
                    std::memcpy(&req, reqBuf.data(), sizeof(req));
                    auto* payload = new UiAnchorPayload{ { req.x, req.y } };
                    PostMessageW(uiHwnd_, WM_SRV_UPDATE_ANCHOR, 0, (LPARAM)payload);
                }
                IpcBoolResp resp = { 1, {0, 0, 0} };
                ok = SendResp(hPipe, hdr.msgType, hdr.sessionId, &resp, sizeof(resp));
                break;
            }

            case IpcMsgType::HideCandidate: {
                PostMessageW(uiHwnd_, WM_SRV_HIDE_CAND, 0, 0);
                IpcBoolResp resp = { 1, {0, 0, 0} };
                ok = SendResp(hPipe, hdr.msgType, hdr.sessionId, &resp, sizeof(resp));
                break;
            }

            default:
                ok = false;
                break;
            }

            if (!ok) break;
        }

        g_log.Log("Pipe client disconnected (boundSession=%u)", boundSessionId);
        if (boundSessionId != 0) {
            std::lock_guard<std::mutex> lock(engineMu_);
            sessions_.erase(boundSessionId);
            if (activeSessionId_ == boundSessionId) {
                activeSessionId_ = 0;
                if (engine_) xx_engine_reset(engine_);
                PostMessageW(uiHwnd_, WM_SRV_HIDE_CAND, 0, 0);
            }
        }
        DisconnectNamedPipe(hPipe);
        CloseHandle(hPipe);
    }

    void PipeAcceptLoop() {
        std::wstring pipeName = BuildIpcPipeName();
        // 允许 SYSTEM / Admins / Owner / 普通桌面用户 (IU, AU) / UWP AppContainer (AC, S-1-15-2-2) + Low Integrity
        static const WCHAR kSddl[] =
            L"D:(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;OW)(A;;GRGW;;;IU)(A;;GRGW;;;AU)(A;;GRGW;;;AC)(A;;GRGW;;;S-1-15-2-2)S:(ML;;NW;;;LW)";

        PSECURITY_DESCRIPTOR sd = nullptr;
        SECURITY_ATTRIBUTES sa = {};
        sa.nLength = sizeof(sa);
        sa.bInheritHandle = FALSE;
        bool sddlOk = ConvertStringSecurityDescriptorToSecurityDescriptorW(
                          kSddl, SDDL_REVISION_1, &sd, nullptr) != FALSE;
        if (sddlOk) {
            sa.lpSecurityDescriptor = sd;
        }
        g_log.Log("PipeAcceptLoop listening on %s (sddlOk=%d)",
                  WideToUtf8(pipeName).c_str(), sddlOk ? 1 : 0);

        while (running_.load()) {
            HANDLE hPipe = CreateNamedPipeW(
                pipeName.c_str(),
                PIPE_ACCESS_DUPLEX,
                PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT,
                PIPE_UNLIMITED_INSTANCES,
                65536, 65536, 0,
                sd ? &sa : nullptr);

            if (hPipe == INVALID_HANDLE_VALUE) {
                g_log.Log("CreateNamedPipeW failed (err=%lu)", GetLastError());
                Sleep(100);
                continue;
            }

            BOOL connected = ConnectNamedPipe(hPipe, nullptr)
                                 ? TRUE
                                 : (GetLastError() == ERROR_PIPE_CONNECTED);
            if (!running_.load()) {
                CloseHandle(hPipe);
                break;
            }
            if (connected) {
                std::thread([this, hPipe]() { HandleClient(hPipe); }).detach();
            } else {
                CloseHandle(hPipe);
            }
        }

        if (sd) LocalFree(sd);
    }

    static LRESULT CALLBACK UiWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        if (msg == WM_NCCREATE) {
            auto* self = (XiaoXiongServer*)((CREATESTRUCTW*)lp)->lpCreateParams;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)self);
            return TRUE;
        }
        auto* self = (XiaoXiongServer*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
        if (!self) return DefWindowProcW(hwnd, msg, wp, lp);

        switch (msg) {
        case WM_SRV_SHOW_CAND: {
            std::unique_ptr<UiShowCandPayload> p((UiShowCandPayload*)lp);
            self->uiTargetSession_ = p->sessionId;
            self->uiTargetHwnd_ = p->notifyHwnd;
            self->candWnd_.Show(p->header, p->items, p->highlightedIndex,
                                p->page, p->totalPages, p->anchor);
            return 0;
        }
        case WM_SRV_SHOW_TOAST: {
            std::unique_ptr<UiToastPayload> p((UiToastPayload*)lp);
            self->candWnd_.ShowToast(p->title, p->message, p->anchor);
            return 0;
        }
        case WM_SRV_UPDATE_ANCHOR: {
            std::unique_ptr<UiAnchorPayload> p((UiAnchorPayload*)lp);
            self->candWnd_.UpdateAnchor(p->anchor);
            return 0;
        }
        case WM_SRV_HIDE_CAND:
            self->candWnd_.Hide();
            return 0;
        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    HINSTANCE hInst_ = nullptr;
    HWND uiHwnd_ = nullptr;
    CandidateWindow candWnd_;
    uint32_t uiTargetSession_ = 0;
    HWND uiTargetHwnd_ = nullptr;

    std::atomic<bool> running_{ true };
    std::thread pipeThread_;

    std::mutex engineMu_;
    XxEngine* engine_ = nullptr;
    XxEngine* pendingFullEngine_ = nullptr;
    uint32_t nextSessionId_ = 1;
    uint32_t activeSessionId_ = 0;
    std::unordered_map<uint32_t, SessionContext> sessions_;

    uint32_t defaultShuangpin_ = XX_SHUANGPIN_FULL;
    bool hasFuzzyFlags_ = false;
    uint32_t fuzzyFlags_ = 0;
    bool hasPageSize_ = false;
    uint32_t pageSize_ = 5;
};

} // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR, int) {
    g_hInst = hInst;
    if (HMODULE user32 = GetModuleHandleW(L"user32.dll")) {
        using SetDpiCtxFn = BOOL(WINAPI*)(DPI_AWARENESS_CONTEXT);
        if (auto fn = (SetDpiCtxFn)GetProcAddress(user32, "SetProcessDpiAwarenessContext")) {
            fn(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        }
    }

    std::wstring mutexName = BuildServerMutexName();
    HANDLE hMutex = CreateMutexW(nullptr, TRUE, mutexName.c_str());
    if (!hMutex || GetLastError() == ERROR_ALREADY_EXISTS) {
        if (hMutex) CloseHandle(hMutex);
        return 0;
    }

    g_log.Init();
    DWORD sid = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &sid);
    g_log.Log("XiaoXiongServer started (pid=%lu, winSession=%lu)", GetCurrentProcessId(), sid);

    XiaoXiongServer server;
    if (!server.Init(hInst)) {
        g_log.Log("XiaoXiongServer Init failed");
        CloseHandle(hMutex);
        return 1;
    }

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    server.Shutdown();
    CloseHandle(hMutex);
    return 0;
}
