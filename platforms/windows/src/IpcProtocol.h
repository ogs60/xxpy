#pragma once
#include "Globals.h"
#include <cstdint>
#include <string>

static constexpr uint32_t kIpcMagic = 0x58584950u; // 'XXIP'
static constexpr uint32_t kIpcMaxPayload = 2u * 1024u * 1024u;

// Server -> TSF DLL 隐藏消息窗口的异步 UI 回执消息
static constexpr UINT WM_XX_CAND_CLICK  = WM_APP + 0x101; // wParam=sessionId, lParam=index
static constexpr UINT WM_XX_CAND_RCLICK = WM_APP + 0x102; // wParam=sessionId, lParam=0
static constexpr UINT WM_XX_CAND_WHEEL  = WM_APP + 0x103; // wParam=sessionId, lParam=(nextPage?1:0)

enum class IpcMsgType : uint32_t {
    // 生命周期与会话管理
    CreateSession   = 1,  // req: IpcCreateSessionReq  -> resp: IpcCreateSessionResp
    DestroySession  = 2,  // req: empty                -> resp: IpcBoolResp
    ResetSession    = 3,  // req: empty                -> resp: utf8 json

    // 引擎核心调用
    WillConsumeKey  = 10, // req: IpcKeyReq            -> resp: IpcBoolResp
    ProcessKey      = 11, // req: IpcKeyReq            -> resp: utf8 json
    SelectCandidate = 12, // req: IpcSelectReq         -> resp: utf8 json
    GetStateJson    = 13, // req: empty                -> resp: utf8 json
    CycleShuangpin  = 14, // req: empty                -> resp: IpcSchemeResp
    ReloadSettings  = 15, // req: empty                -> resp: IpcBoolResp

    // 候选窗 UI 托管（由 XiaoXiongServer.exe 统一渲染）
    ShowCandidate   = 20, // req: IpcShowCandReq + utf8 header + utf8 itemsJson -> resp: IpcBoolResp
    ShowToast       = 21, // req: IpcToastReq + utf8 title + utf8 msg           -> resp: IpcBoolResp
    UpdateAnchor    = 22, // req: IpcAnchorReq                                  -> resp: IpcBoolResp
    HideCandidate   = 23, // req: empty                                         -> resp: IpcBoolResp
};

#pragma pack(push, 1)
struct IpcHeader {
    uint32_t magic;
    uint32_t msgType;
    uint32_t sessionId;
    uint32_t payloadLen;
};

struct IpcCreateSessionReq {
    uint64_t notifyHwnd;
    uint32_t clientPid;
};

struct IpcCreateSessionResp {
    uint32_t sessionId;
    uint32_t shuangpinScheme;
    uint8_t chineseMode;
    uint8_t reserved[3];
};

struct IpcKeyReq {
    uint32_t keyKind;
    uint32_t codepoint;
};

struct IpcSelectReq {
    uint32_t index;
};

struct IpcBoolResp {
    uint8_t ok;
    uint8_t reserved[3];
};

struct IpcSchemeResp {
    uint32_t shuangpinScheme;
};

struct IpcAnchorReq {
    int32_t x;
    int32_t y;
};

struct IpcShowCandReq {
    int32_t anchorX;
    int32_t anchorY;
    int32_t highlightedIndex;
    int32_t page;
    int32_t totalPages;
    uint32_t headerBytes;
    uint32_t itemsJsonBytes;
};

struct IpcToastReq {
    int32_t anchorX;
    int32_t anchorY;
    uint32_t titleBytes;
    uint32_t msgBytes;
};
#pragma pack(pop)

inline std::wstring BuildIpcPipeName() {
    DWORD sid = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &sid);
    return L"\\\\.\\pipe\\XiaoXiongPinyin_IPC_" + std::to_wstring(sid);
}

inline std::wstring BuildServerMutexName() {
    DWORD sid = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &sid);
    return L"Local\\XiaoXiongPinyin_Server_Mutex_" + std::to_wstring(sid);
}
