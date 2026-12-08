#pragma once
#include "Globals.h"
#include "JsonState.h"

// 自绘候选窗：第一行拼音串，第二行候选（高亮当前项，附页码）。
// 联想模式下第一行显示「联想」，候选为 associations。
class CandidateWindow {
public:
    bool Create(HINSTANCE hInst);
    void Destroy();
    void Show(const std::wstring& header,
              const std::vector<CandidateItem>& items,
              int highlightedIndex, int page, int totalPages, POINT anchor);
    void Hide();

private:
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    void Paint(HDC hdc);
    std::wstring BuildLine() const;

    HWND hwnd_ = nullptr;
    HFONT font_ = nullptr;
    std::wstring header_;
    std::vector<CandidateItem> items_;
    int highlighted_ = 0;
    int page_ = 0;
    int totalPages_ = 0;
    int width_ = 0;
    int height_ = 0;
};
