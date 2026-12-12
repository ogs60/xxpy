#pragma once
#include "Globals.h"
#include "JsonState.h"
#include "CandidateWindow.h"
#include <functional>

typedef struct PinyinEngine XxEngine; // 与 core/include/xiaoxiong.h 一致

class CTextService : public ITfTextInputProcessor,
                     public ITfKeyEventSink,
                     public ITfCompositionSink,
                     public ITfThreadMgrEventSink {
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
    void CycleShuangpinScheme(ITfContext* pic);
    void LoadShuangpinSetting();
    void SaveShuangpinSetting() const;
    void DismissAssociations();
    void ApplyState(ITfContext* pic, const EngineState& st);
    void InitEngine();

    HRESULT RequestEdit(ITfContext* pic, bool write,
                        std::function<HRESULT(TfEditCookie)> fn);
    HRESULT StartComposition(ITfContext* pic, TfEditCookie ec);
    HRESULT SetCompositionText(ITfContext* pic, TfEditCookie ec, const std::wstring& text);
    HRESULT EndComposition(ITfContext* pic, TfEditCookie ec, const std::wstring& finalText);
    HRESULT InsertText(ITfContext* pic, TfEditCookie ec, const std::wstring& text);
    POINT AnchorPoint(ITfContext* pic, TfEditCookie ec);

    LONG refCount_ = 1;
    ITfThreadMgr* threadMgr_ = nullptr;
    TfClientId clientId_ = 0; // TF_CLIENTID_NULL
    DWORD threadMgrSinkCookie_ = TF_INVALID_COOKIE;

    ITfComposition* composition_ = nullptr;
    ITfContext* activeContext_ = nullptr; // 供候选窗鼠标点击时获取当前编辑上下文
    XxEngine* engine_ = nullptr;
    EngineState state_;
    CandidateWindow candWnd_;

    // Shift 单击切换中英：记录按下时是否“干净”（无其他键参与）。
    bool shiftDown_ = false;
    bool shiftTapClean_ = false;
    // 空缓冲下紧邻上一按键是否为透传阿拉伯数字（用于数字后智能半角 '.' / ':'）。
    bool afterDigit_ = false;
    // 当前双拼方案（0=全拼, 1=小鹤, 2=自然码, 3=微软, 4=搜狗）。
    uint32_t shuangpinScheme_ = 0;
};
