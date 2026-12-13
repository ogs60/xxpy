#pragma once
#include "Globals.h"
#include "JsonState.h"
#include "CandidateWindow.h"
#include "LangBarButton.h"
#include <functional>
#include <memory>
#include <mutex>

typedef struct PinyinEngine XxEngine; // 与 core/include/xiaoxiong.h 一致

struct AsyncEngineLoad {
    std::mutex mu;
    XxEngine* fullEngine = nullptr;
    bool ready = false;
    bool cancelled = false;
};

class CTextService : public ITfTextInputProcessor,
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

    // 把 VK 映射成核心按键；返回 false 表示不处理（透传）。
    bool MapKey(WPARAM wParam, uint32_t& keyKind, uint32_t& codepoint) const;
    bool PredictEaten(WPARAM wParam) const;
    bool DispatchKey(ITfContext* pic, uint32_t keyKind, uint32_t codepoint);
    bool ApplyEngineJson(ITfContext* pic, char* json);
    void OnCandidateClicked(int index);
    void OnCandidateWheel(bool nextPage);
    void ToggleChineseMode(ITfContext* pic);
    void SetChineseModeExternal(bool chineseMode);
    void CycleShuangpinScheme(ITfContext* pic);
    void LoadUserSettings();
    void ApplyEngineSettings(XxEngine* target) const;
    void SaveShuangpinSetting() const;
    void DismissAssociations();
    void ApplyState(ITfContext* pic, const EngineState& st);
    void InitEngine();
    void MaybeSwapFullEngine();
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
    DWORD threadMgrSinkCookie_ = TF_INVALID_COOKIE;
    ITfContext* textLayoutSinkContext_ = nullptr;
    DWORD textLayoutSinkCookie_ = TF_INVALID_COOKIE;
    DWORD openCloseSinkCookie_ = TF_INVALID_COOKIE;
    DWORD convModeSinkCookie_ = TF_INVALID_COOKIE;
    TfGuidAtom displayAttrAtom_ = TF_INVALID_GUIDATOM;
    CLangBarItemButton* langBarBtn_ = nullptr;
    bool syncingCompartment_ = false;

    ITfComposition* composition_ = nullptr;
    ITfContext* activeContext_ = nullptr;
    XxEngine* engine_ = nullptr;
    std::shared_ptr<AsyncEngineLoad> asyncLoad_;
    EngineState state_;
    CandidateWindow candWnd_;

    // Shift 单击切换中英：在 OnTestKeyDown/OnTestKeyUp 中统一跟踪，兼容所有 TSF 宿主
    bool shiftDown_ = false;
    bool shiftTapClean_ = false;
    // 空缓冲下紧邻上一按键是否为透传阿拉伯数字（用于数字后智能半角 '.' / ':'）。
    bool afterDigit_ = false;
    WPARAM lastTestVk_ = 0;
    LONG lastTestMsgTime_ = 0;
    bool hasLastTestKey_ = false;

    // 注册表配置（HKCU\Software\XiaoXiongPinyin）
    uint32_t shuangpinScheme_ = 0;
    bool hasFuzzyFlags_ = false;
    uint32_t fuzzyFlags_ = 0;
    bool hasPageSize_ = false;
    uint32_t pageSize_ = 5;
};
