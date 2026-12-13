#pragma once
#include "Globals.h"
#include "JsonState.h"
#include <functional>

// 自绘候选窗：第一行拼音串，第二行候选（高亮当前项，附页码）。
// 联想模式下第一行显示「联想」，候选为 associations，支持鼠标点击选词。
class CandidateWindow {
public:
    bool Create(HINSTANCE hInst);
    void Destroy();
    void SetClickHandler(std::function<void(int)> handler);
    void SetRightClickHandler(std::function<void()> handler);
    void Show(const std::wstring& header,
              const std::vector<CandidateItem>& items,
              int highlightedIndex, int page, int totalPages, POINT anchor);
    void ShowToast(const std::wstring& title, const std::wstring& message, POINT anchor);
    void UpdateAnchor(POINT anchor);
    void Hide();

private:
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    void ShowInternal(const std::wstring& header,
                      const std::vector<CandidateItem>& items,
                      int highlightedIndex, int page, int totalPages,
                      POINT anchor, bool isToast);
    void ComputePosition(POINT anchor, int& outX, int& outY) const;
    void Paint(HDC hdc);
    std::wstring BuildLine() const;

    HWND hwnd_ = nullptr;
    HFONT font_ = nullptr;
    std::wstring header_;
    std::vector<CandidateItem> items_;
    std::vector<RECT> itemRects_;
    std::function<void(int)> onClick_;
    std::function<void()> onRightClick_;
    int highlighted_ = 0;
    int page_ = 0;
    int totalPages_ = 0;
    bool isToast_ = false;
    int width_ = 0;
    int height_ = 0;
    int lineH_ = 26;
    int pad_ = 8;
};
