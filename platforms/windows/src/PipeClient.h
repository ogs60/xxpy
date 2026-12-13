#pragma once
#include "IpcProtocol.h"
#include <mutex>
#include <string>
#include <vector>

// 极简 TSF DLL 使用的同步 Named Pipe 客户端：
// - 自动连接并按需拉起同目录 XiaoXiongServer.exe
// - 断线自动重连并重建会话
class PipeClient {
public:
    PipeClient() = default;
    ~PipeClient();

    void SetNotifyHwnd(HWND hwnd);
    void Disconnect();

    bool EnsureSession(uint32_t& outScheme, bool& outChineseMode);
    void DestroySession();
    bool ResetSession(std::string& outJson);

    bool WillConsumeKey(uint32_t keyKind, uint32_t codepoint);
    bool ProcessKey(uint32_t keyKind, uint32_t codepoint, std::string& outJson);
    bool SelectCandidate(uint32_t index, std::string& outJson);
    bool GetStateJson(std::string& outJson);
    bool CycleShuangpin(uint32_t& outScheme);

    bool ShowCandidate(const std::wstring& header,
                       const std::string& itemsJsonUtf8,
                       int highlightedIndex, int page, int totalPages,
                       POINT anchor);
    bool ShowToast(const std::wstring& title, const std::wstring& message, POINT anchor);
    bool UpdateAnchor(POINT anchor);
    bool HideCandidate();

    uint32_t SessionId() const { return sessionId_; }

private:
    bool ConnectLocked();
    bool TryLaunchServerLocked();
    bool CreateSessionLocked(uint32_t& outScheme, bool& outChineseMode);
    bool TransactLocked(IpcMsgType type,
                        const void* reqData, uint32_t reqLen,
                        std::vector<uint8_t>& respBuf,
                        bool allowRetry = true);
    static bool WriteAll(HANDLE h, const void* buf, DWORD len);
    static bool ReadAll(HANDLE h, void* buf, DWORD len);

    mutable std::mutex mu_;
    HANDLE pipe_ = INVALID_HANDLE_VALUE;
    HWND notifyHwnd_ = nullptr;
    uint32_t sessionId_ = 0;
    ULONGLONG lastLaunchAttemptTick_ = 0;
};
