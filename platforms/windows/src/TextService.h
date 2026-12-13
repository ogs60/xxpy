#pragma once
#include "Globals.h"
#include "JsonState.h"
#include "LangBarButton.h"
#include "PipeClient.h"
#include <functional>

class CTextService : public ITfTextInputProcessorEx,
                     public ITfKeyEventSink,
                     public ITfCompositionSink,
                     public ITfThreadMgrEventSink,
                     public ITfDisplayAttributeProvider,
                     public ITfTextLayoutSink,
                     public ITfCompartmentEventSink {
public:
    CTextService();
    ~CTextService();

    // IUnknown
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;

    // ITfTextInputProcessor
    STDMETHODIMP Activate(ITfThreadMgr* ptm, TfClientId tid) override;
    STDMETHODIMP Deactivate() override;

    // ITfTextInputProcessorEx
    STDMETHODIMP ActivateEx(ITfThreadMgr* ptm, TfClientId tid, DWORD dwFlags) override;

    // ITfKeyEventSink
    STDMETHODIMP OnSetFocus(BOOL fForeground) override;
    STDMETHODIMP OnTestKeyDown(ITfContext* pic, WPARAM wParam, LPARAM lParam, BOOL* pfEaten) override;
    STDMETHODIMP OnKeyDown(ITfContext* pic, WPARAM wParam, LPARAM lParam, BOOL* pfEaten) override;
    STDMETHODIMP OnTestKeyUp(ITfContext* pic, WPARAM wParam, LPARAM lParam, BOOL* pfEaten) override;
    STDMETHODIMP OnKeyUp(ITfContext* pic, WPARAM wParam, LPARAM lParam, BOOL* pfEaten) override;
    STDMETHODIMP OnPreservedKey(ITfContext* pic, REFGUID rguid, BOOL* pfEaten) override;

    // ITfCompositionSink
    STDMETHODIMP OnCompositionTerminated(TfEditCookie ecWrite, ITfComposition* pComposition) override;

    // ITfThreadMgrEventSink
    STDMETHODIMP OnInitDocumentMgr(ITfDocumentMgr* pdim) override;
    STDMETHODIMP OnUninitDocumentMgr(ITfDocumentMgr* pdim) override;
    STDMETHODIMP OnSetFocus(ITfDocumentMgr* pdimFocus, ITfDocumentMgr* pdimPrevFocus) override;
    STDMETHODIMP OnPushContext(ITfContext* pic) override;
    STDMETHODIMP OnPopContext(ITfContext* pic) override;

    // ITfDisplayAttributeProvider
    STDMETHODIMP EnumDisplayAttributeInfo(IEnumTfDisplayAttributeInfo** ppEnum) override;
    STDMETHODIMP GetDisplayAttributeInfo(REFGUID guid, ITfDisplayAttributeInfo** ppInfo,
                                         CLSID* pclsid) override;

    // ITfTextLayoutSink
    STDMETHODIMP OnLayoutChange(ITfContext* pic, TfLayoutCode lcode,
                                ITfContextView* pView) override;

    // ITfCompartmentEventSink
    STDMETHODIMP OnChange(REFGUID rguid) override;

private:
    bool Composing() const { return !state_.preedit.empty(); }
    bool AssocShowing() const {
        return state_.preedit.empty() && !state_.associations.empty();
    }

    // 隐藏消息窗口（接收 XiaoXiongServer.exe 的 WM_XX_CAND_* 鼠标回调）
    void CreateNotifyWindow();
    void DestroyNotifyWindow();
    static LRESULT CALLBACK NotifyWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    bool MapKey(WPARAM wParam, uint32_t& keyKind, uint32_t& codepoint);
    bool PredictEaten(WPARAM wParam);
    bool DispatchKey(ITfContext* pic, uint32_t keyKind, uint32_t codepoint);
    bool ApplyEngineJson(ITfContext* pic, const std::string& json);
    void OnCandidateClicked(int index);
    void OnCandidateWheel(bool nextPage);
    void ToggleChineseMode(ITfContext* pic);
    void SetChineseModeExternal(bool chineseMode);
    void CycleShuangpinScheme(ITfContext* pic);
    void DismissAssociations();
    void ApplyState(ITfContext* pic, const EngineState& st);
    void EnsureServerConnected();
    void SetActiveContext(ITfContext* pic);
    void UnadviseTextLayoutSink();
    void CleanupStaleComposition();

    // Language Bar & TSF Compartment 同步
    void InitLangBar();
    void UninitLangBar();
    void InitCompartments();
    void UninitCompartments();
    void SyncCompartmentsFromMode(bool chineseMode);
    bool ReadCompartmentInt(REFGUID rguid, LONG& outVal) const;
    void WriteCompartmentInt(REFGUID rguid, LONG val);

    HRESULT RequestEdit(ITfContext* pic, bool write,
                        std::function<HRESULT(TfEditCookie)> fn);
    HRESULT StartComposition(ITfContext* pic, TfEditCookie ec);
    HRESULT SetCompositionText(ITfContext* pic, TfEditCookie ec,
                               const std::wstring& text, bool applyDisplayAttr = true);
    HRESULT EndComposition(ITfContext* pic, TfEditCookie ec, const std::wstring& finalText);
    HRESULT InsertText(ITfContext* pic, TfEditCookie ec, const std::wstring& text);
    bool TryGetTextAnchor(ITfContext* pic, TfEditCookie ec, POINT& pt) const;
    POINT AnchorPoint(ITfContext* pic, TfEditCookie ec);

    LONG refCount_ = 1;
    ITfThreadMgr* threadMgr_ = nullptr;
    TfClientId clientId_ = 0; // TF_CLIENTID_NULL
    DWORD activateFlags_ = 0;
    DWORD threadMgrSinkCookie_ = TF_INVALID_COOKIE;
    ITfContext* textLayoutSinkContext_ = nullptr;
    DWORD textLayoutSinkCookie_ = TF_INVALID_COOKIE;
    DWORD openCloseSinkCookie_ = TF_INVALID_COOKIE;
    DWORD convModeSinkCookie_ = TF_INVALID_COOKIE;
    TfGuidAtom displayAttrAtom_ = TF_INVALID_GUIDATOM;
    CLangBarItemButton* langBarBtn_ = nullptr;
    bool syncingCompartment_ = false;

    HWND notifyHwnd_ = nullptr;
    ITfComposition* composition_ = nullptr;
    ITfContext* activeContext_ = nullptr;
    PipeClient pipe_;
    EngineState state_;

    // Shift 单击切换中英：在 OnTestKeyDown/OnTestKeyUp 中统一跟踪
    bool shiftDown_ = false;
    bool shiftTapClean_ = false;
    // 空缓冲下紧邻上一按键是否为透传阿拉伯数字（用于数字后智能半角 '.' / ':'）
    bool afterDigit_ = false;
    WPARAM lastTestVk_ = 0;
    LONG lastTestMsgTime_ = 0;
    bool hasLastTestKey_ = false;
    uint32_t shuangpinScheme_ = 0;
};
