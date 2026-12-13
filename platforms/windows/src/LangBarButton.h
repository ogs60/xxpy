#pragma once
#include "Globals.h"
#include <functional>

// 任务栏「中 / 英」模式按钮（ITfLangBarItemButton + ITfSource）
class CLangBarItemButton : public ITfLangBarItemButton, public ITfSource {
public:
    CLangBarItemButton(std::function<void()> onLeftClick,
                       std::function<void()> onRightClick);
    ~CLangBarItemButton();

    void SetChineseMode(bool chineseMode);
    void DetachCallbacks();

    // IUnknown
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;

    // ITfLangBarItem
    STDMETHODIMP GetInfo(TF_LANGBARITEMINFO* pInfo) override;
    STDMETHODIMP GetStatus(DWORD* pdwStatus) override;
    STDMETHODIMP Show(BOOL fShow) override;
    STDMETHODIMP GetTooltipString(BSTR* pbstrToolTip) override;

    // ITfLangBarItemButton
    STDMETHODIMP OnClick(TfLBIClick click, POINT pt, const RECT* prcArea) override;
    STDMETHODIMP InitMenu(ITfMenu* pMenu) override;
    STDMETHODIMP OnMenuSelect(UINT wID) override;
    STDMETHODIMP GetIcon(HICON* phIcon) override;
    STDMETHODIMP GetText(BSTR* pbstrText) override;

    // ITfSource
    STDMETHODIMP AdviseSink(REFIID riid, IUnknown* punk, DWORD* pdwCookie) override;
    STDMETHODIMP UnadviseSink(DWORD dwCookie) override;

private:
    HICON CreateModeIcon(bool chineseMode) const;
    static bool IsSystemTaskbarLight();

    LONG refCount_ = 1;
    bool chineseMode_ = true;
    ITfLangBarItemSink* sink_ = nullptr;
    std::function<void()> onLeftClick_;
    std::function<void()> onRightClick_;
};
