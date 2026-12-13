#include "PipeClient.h"
#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace {

void LogClientError(const char* fmt, ...) {
    WCHAR tempDir[MAX_PATH] = {};
    if (GetTempPathW(MAX_PATH, tempDir) == 0) return;
    std::wstring path = std::wstring(tempDir) + L"xxpy_client.log";

    SYSTEMTIME st = {};
    GetLocalTime(&st);
    char msg[512];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);

    char line[600];
    int n = std::snprintf(line, sizeof(line), "[%02u:%02u:%02u.%03u][pid=%lu] %s\r\n",
                          st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
                          GetCurrentProcessId(), msg);
    if (n <= 0) return;

    HANDLE h = CreateFileW(path.c_str(), FILE_APPEND_DATA,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                           OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(h, line, (DWORD)n, &written, nullptr);
        CloseHandle(h);
    }
}

} // namespace

PipeClient::~PipeClient() {
    Disconnect();
}

void PipeClient::SetNotifyHwnd(HWND hwnd) {
    std::lock_guard<std::mutex> lock(mu_);
    notifyHwnd_ = hwnd;
}

void PipeClient::Disconnect() {
    std::lock_guard<std::mutex> lock(mu_);
    if (pipe_ != INVALID_HANDLE_VALUE) {
        CloseHandle(pipe_);
        pipe_ = INVALID_HANDLE_VALUE;
    }
    sessionId_ = 0;
}

bool PipeClient::WriteAll(HANDLE h, const void* buf, DWORD len) {
    const uint8_t* p = (const uint8_t*)buf;
    DWORD remaining = len;
    while (remaining > 0) {
        DWORD written = 0;
        if (!WriteFile(h, p, remaining, &written, nullptr) || written == 0) {
            return false;
        }
        p += written;
        remaining -= written;
    }
    return true;
}

bool PipeClient::ReadAll(HANDLE h, void* buf, DWORD len) {
    uint8_t* p = (uint8_t*)buf;
    DWORD remaining = len;
    while (remaining > 0) {
        DWORD readBytes = 0;
        if (!ReadFile(h, p, remaining, &readBytes, nullptr) || readBytes == 0) {
            return false;
        }
        p += readBytes;
        remaining -= readBytes;
    }
    return true;
}

bool PipeClient::TryLaunchServerLocked() {
    ULONGLONG now = GetTickCount64();
    if (now - lastLaunchAttemptTick_ < 1500) {
        return false;
    }
    lastLaunchAttemptTick_ = now;

    WCHAR dllPath[MAX_PATH] = {};
    if (GetModuleFileNameW(g_hInst, dllPath, MAX_PATH) == 0) return false;
    std::wstring dir = dllPath;
    size_t pos = dir.find_last_of(L"\\/");
    if (pos == std::wstring::npos) return false;
    std::wstring exePath = dir.substr(0, pos + 1) + L"XiaoXiongServer.exe";
    if (GetFileAttributesW(exePath.c_str()) == INVALID_FILE_ATTRIBUTES) {
        LogClientError("XiaoXiongServer.exe not found next to DLL");
        return false;
    }

    STARTUPINFOW si = {};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi = {};
    std::wstring cmd = L"\"" + exePath + L"\"";
    BOOL ok = CreateProcessW(exePath.c_str(), &cmd[0], nullptr, nullptr, FALSE,
                             CREATE_NO_WINDOW | DETACHED_PROCESS,
                             nullptr, dir.substr(0, pos).c_str(), &si, &pi);
    if (!ok) {
        LogClientError("CreateProcessW(XiaoXiongServer.exe) failed err=%lu", GetLastError());
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

bool PipeClient::ConnectLocked() {
    if (pipe_ != INVALID_HANDLE_VALUE) return true;

    std::wstring pipeName = BuildIpcPipeName();
    auto tryOpen = [&]() -> HANDLE {
        return CreateFileW(pipeName.c_str(), GENERIC_READ | GENERIC_WRITE,
                           0, nullptr, OPEN_EXISTING, 0, nullptr);
    };

    HANDLE h = tryOpen();
    if (h == INVALID_HANDLE_VALUE) {
        DWORD err = GetLastError();
        if (err == ERROR_PIPE_BUSY) {
            if (WaitNamedPipeW(pipeName.c_str(), 150)) {
                h = tryOpen();
            }
        } else if (err == ERROR_FILE_NOT_FOUND) {
            if (TryLaunchServerLocked()) {
                for (int i = 0; i < 8; ++i) {
                    Sleep(50);
                    h = tryOpen();
                    if (h != INVALID_HANDLE_VALUE) break;
                    if (GetLastError() == ERROR_PIPE_BUSY) {
                        WaitNamedPipeW(pipeName.c_str(), 100);
                    }
                }
            }
        }
        if (h == INVALID_HANDLE_VALUE) {
            LogClientError("ConnectLocked failed pipe=%s err=%lu",
                           WideToUtf8(pipeName).c_str(), GetLastError());
            return false;
        }
    }

    pipe_ = h;
    return true;
}

bool PipeClient::CreateSessionLocked(uint32_t& outScheme, bool& outChineseMode) {
    IpcCreateSessionReq req = {};
    req.notifyHwnd = (uint64_t)(uintptr_t)notifyHwnd_;
    req.clientPid = GetCurrentProcessId();

    std::vector<uint8_t> resp;
    if (!TransactLocked(IpcMsgType::CreateSession, &req, sizeof(req), resp, false)) {
        LogClientError("CreateSessionLocked transact failed");
        return false;
    }
    if (resp.size() < sizeof(IpcCreateSessionResp)) {
        LogClientError("CreateSessionLocked short resp=%zu", resp.size());
        return false;
    }
    IpcCreateSessionResp r = {};
    std::memcpy(&r, resp.data(), sizeof(r));
    sessionId_ = r.sessionId;
    outScheme = r.shuangpinScheme;
    outChineseMode = (r.chineseMode != 0);
    return sessionId_ != 0;
}

bool PipeClient::TransactLocked(IpcMsgType type,
                                const void* reqData, uint32_t reqLen,
                                std::vector<uint8_t>& respBuf,
                                bool allowRetry) {
    if (!ConnectLocked()) return false;

    if (type != IpcMsgType::CreateSession && sessionId_ == 0) {
        uint32_t dummyScheme = 0;
        bool dummyMode = true;
        if (!CreateSessionLocked(dummyScheme, dummyMode)) return false;
    }

    IpcHeader hdr = {};
    hdr.magic = kIpcMagic;
    hdr.msgType = (uint32_t)type;
    hdr.sessionId = sessionId_;
    hdr.payloadLen = reqLen;

    bool ioOk = WriteAll(pipe_, &hdr, sizeof(hdr)) &&
                (reqLen == 0 || WriteAll(pipe_, reqData, reqLen));

    IpcHeader respHdr = {};
    if (ioOk) {
        ioOk = ReadAll(pipe_, &respHdr, sizeof(respHdr)) &&
               respHdr.magic == kIpcMagic &&
               respHdr.payloadLen <= kIpcMaxPayload;
    }
    if (ioOk) {
        respBuf.resize(respHdr.payloadLen);
        if (respHdr.payloadLen > 0) {
            ioOk = ReadAll(pipe_, respBuf.data(), respHdr.payloadLen);
        }
    }

    if (!ioOk) {
        LogClientError("TransactLocked failed type=%u sid=%u err=%lu",
                       (unsigned)type, sessionId_, GetLastError());
        CloseHandle(pipe_);
        pipe_ = INVALID_HANDLE_VALUE;
        sessionId_ = 0;
        if (allowRetry) {
            return TransactLocked(type, reqData, reqLen, respBuf, false);
        }
        return false;
    }
    return true;
}

bool PipeClient::EnsureSession(uint32_t& outScheme, bool& outChineseMode) {
    std::lock_guard<std::mutex> lock(mu_);
    if (!ConnectLocked()) return false;
    return CreateSessionLocked(outScheme, outChineseMode);
}

void PipeClient::DestroySession() {
    std::lock_guard<std::mutex> lock(mu_);
    if (pipe_ != INVALID_HANDLE_VALUE && sessionId_ != 0) {
        std::vector<uint8_t> resp;
        TransactLocked(IpcMsgType::DestroySession, nullptr, 0, resp, false);
    }
    if (pipe_ != INVALID_HANDLE_VALUE) {
        CloseHandle(pipe_);
        pipe_ = INVALID_HANDLE_VALUE;
    }
    sessionId_ = 0;
}

bool PipeClient::ResetSession(std::string& outJson) {
    std::lock_guard<std::mutex> lock(mu_);
    std::vector<uint8_t> resp;
    if (!TransactLocked(IpcMsgType::ResetSession, nullptr, 0, resp)) return false;
    outJson.assign((const char*)resp.data(), resp.size());
    return true;
}

bool PipeClient::WillConsumeKey(uint32_t keyKind, uint32_t codepoint) {
    std::lock_guard<std::mutex> lock(mu_);
    IpcKeyReq req = { keyKind, codepoint };
    std::vector<uint8_t> resp;
    if (!TransactLocked(IpcMsgType::WillConsumeKey, &req, sizeof(req), resp)) return false;
    if (resp.size() < sizeof(IpcBoolResp)) return false;
    return resp[0] != 0;
}

bool PipeClient::ProcessKey(uint32_t keyKind, uint32_t codepoint, std::string& outJson) {
    std::lock_guard<std::mutex> lock(mu_);
    IpcKeyReq req = { keyKind, codepoint };
    std::vector<uint8_t> resp;
    if (!TransactLocked(IpcMsgType::ProcessKey, &req, sizeof(req), resp)) return false;
    outJson.assign((const char*)resp.data(), resp.size());
    return true;
}

bool PipeClient::SelectCandidate(uint32_t index, std::string& outJson) {
    std::lock_guard<std::mutex> lock(mu_);
    IpcSelectReq req = { index };
    std::vector<uint8_t> resp;
    if (!TransactLocked(IpcMsgType::SelectCandidate, &req, sizeof(req), resp)) return false;
    outJson.assign((const char*)resp.data(), resp.size());
    return true;
}

bool PipeClient::GetStateJson(std::string& outJson) {
    std::lock_guard<std::mutex> lock(mu_);
    std::vector<uint8_t> resp;
    if (!TransactLocked(IpcMsgType::GetStateJson, nullptr, 0, resp)) return false;
    outJson.assign((const char*)resp.data(), resp.size());
    return true;
}

bool PipeClient::CycleShuangpin(uint32_t& outScheme) {
    std::lock_guard<std::mutex> lock(mu_);
    std::vector<uint8_t> resp;
    if (!TransactLocked(IpcMsgType::CycleShuangpin, nullptr, 0, resp)) return false;
    if (resp.size() < sizeof(IpcSchemeResp)) return false;
    IpcSchemeResp r = {};
    std::memcpy(&r, resp.data(), sizeof(r));
    outScheme = r.shuangpinScheme;
    return true;
}

bool PipeClient::ShowCandidate(const std::wstring& header,
                               const std::string& itemsJsonUtf8,
                               int highlightedIndex, int page, int totalPages,
                               POINT anchor) {
    std::lock_guard<std::mutex> lock(mu_);
    std::string headerUtf8 = WideToUtf8(header);
    IpcShowCandReq hdr = {};
    hdr.anchorX = anchor.x;
    hdr.anchorY = anchor.y;
    hdr.highlightedIndex = highlightedIndex;
    hdr.page = page;
    hdr.totalPages = totalPages;
    hdr.headerBytes = (uint32_t)headerUtf8.size();
    hdr.itemsJsonBytes = (uint32_t)itemsJsonUtf8.size();

    std::vector<uint8_t> buf(sizeof(hdr) + headerUtf8.size() + itemsJsonUtf8.size());
    std::memcpy(buf.data(), &hdr, sizeof(hdr));
    if (!headerUtf8.empty()) {
        std::memcpy(buf.data() + sizeof(hdr), headerUtf8.data(), headerUtf8.size());
    }
    if (!itemsJsonUtf8.empty()) {
        std::memcpy(buf.data() + sizeof(hdr) + headerUtf8.size(),
                    itemsJsonUtf8.data(), itemsJsonUtf8.size());
    }

    std::vector<uint8_t> resp;
    return TransactLocked(IpcMsgType::ShowCandidate, buf.data(), (uint32_t)buf.size(), resp);
}

bool PipeClient::ShowToast(const std::wstring& title, const std::wstring& message, POINT anchor) {
    std::lock_guard<std::mutex> lock(mu_);
    std::string titleUtf8 = WideToUtf8(title);
    std::string msgUtf8 = WideToUtf8(message);
    IpcToastReq hdr = {};
    hdr.anchorX = anchor.x;
    hdr.anchorY = anchor.y;
    hdr.titleBytes = (uint32_t)titleUtf8.size();
    hdr.msgBytes = (uint32_t)msgUtf8.size();

    std::vector<uint8_t> buf(sizeof(hdr) + titleUtf8.size() + msgUtf8.size());
    std::memcpy(buf.data(), &hdr, sizeof(hdr));
    if (!titleUtf8.empty()) {
        std::memcpy(buf.data() + sizeof(hdr), titleUtf8.data(), titleUtf8.size());
    }
    if (!msgUtf8.empty()) {
        std::memcpy(buf.data() + sizeof(hdr) + titleUtf8.size(), msgUtf8.data(), msgUtf8.size());
    }

    std::vector<uint8_t> resp;
    return TransactLocked(IpcMsgType::ShowToast, buf.data(), (uint32_t)buf.size(), resp);
}

bool PipeClient::UpdateAnchor(POINT anchor) {
    std::lock_guard<std::mutex> lock(mu_);
    IpcAnchorReq req = { anchor.x, anchor.y };
    std::vector<uint8_t> resp;
    return TransactLocked(IpcMsgType::UpdateAnchor, &req, sizeof(req), resp);
}

bool PipeClient::HideCandidate() {
    std::lock_guard<std::mutex> lock(mu_);
    std::vector<uint8_t> resp;
    return TransactLocked(IpcMsgType::HideCandidate, nullptr, 0, resp);
}
