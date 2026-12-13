#pragma once
#include "Globals.h"
#include "JsonState.h"
#include <functional>

// 自绘候选窗：
// - Per-Monitor DPI 动态适配（兼容无 shcore.dll 的旧系统）
// - 内存 DC 双缓冲防闪烁 + WM_ERASEBKGND 拦截
// - 自适应系统深色/浅色主题（AppsUseLightTheme）
// - 鼠标悬停高亮 + 点击选词 + 右键切换方案 + 滚轮翻页
// - 最大宽度限制与页码防裁剪
class CandidateWindow {
public:
    bool Create(HINSTANCE hInst);
    void Destroy();
    void SetClickHandler(std::function<void(int)> handler);
    void SetRightClickHandler(std::function<void()> handler);
    void SetWheelHandler(std::function<void(bool nextPage)> handler);
    void Show(const std::wstring& header,
              const std::vector<CandidateItem>& items,
              int highlightedIndex, int page, int totalPages, POINT anchor);
    void ShowToast(const std::wstring& title, const std::wstring& message, POINT anchor);
    void UpdateAnchor(POINT anchor);
    void Hide();

private:
    using GetDpiForMonitorFn = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    void ShowInternal(const std::wstring& header,
                      const std::vector<CandidateItem>& items,
                      int highlightedIndex, int page, int totalPages,
                      POINT anchor, bool isToast);
    int QueryMonitorDpi(POINT anchor) const;
    void EnsureDpiResources(int dpi);
    void RefreshTheme();
    void RecalculateSize(POINT anchor);
    void ComputePosition(POINT anchor, int& outX, int& outY) const;
    void Paint(HDC hdc);
    std::wstring BuildLine() const;

    HWND hwnd_ = nullptr;
    HFONT font_ = nullptr;
    HMODULE shcoreMod_ = nullptr;
    GetDpiForMonitorFn getDpiForMonitor_ = nullptr;

    std::wstring header_;
    std::vector<CandidateItem> items_;
    std::vector<RECT> itemRects_;
    std::function<void(int)> onClick_;
    std::function<void()> onRightClick_;
    std::function<void(bool)> onWheel_;

    int highlighted_ = 0;
    int hovered_ = -1;
    bool trackingMouse_ = false;
    bool darkMode_ = false;
    int page_ = 0;
    int totalPages_ = 0;
    bool isToast_ = false;
    int dpi_ = 0;
    int width_ = 0;
    int height_ = 0;
    int lineH_ = 26;
    int pad_ = 8;
    int maxWidth_ = 680;
};
