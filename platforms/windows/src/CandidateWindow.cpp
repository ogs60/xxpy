#include "CandidateWindow.h"
#include <algorithm>

static const WCHAR kClassName[] = L"XiaoXiongPinyin_CandidateWindow";
static const int kPad = 8;
static const int kLineH = 26;

bool CandidateWindow::Create(HINSTANCE hInst) {
    WNDCLASSW wc = {};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.lpszClassName = kClassName;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    RegisterClassW(&wc); // fine if already registered

    hwnd_ = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        kClassName, L"", WS_POPUP,
        0, 0, 10, 10, nullptr, nullptr, hInst, this);
    if (!hwnd_) return false;

    font_ = CreateFontW(-18, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                        CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
    return true;
}

void CandidateWindow::Destroy() {
    if (font_) { DeleteObject(font_); font_ = nullptr; }
    if (hwnd_) { DestroyWindow(hwnd_); hwnd_ = nullptr; }
}

std::wstring CandidateWindow::BuildLine() const {
    std::wstring line;
    for (size_t i = 0; i < items_.size(); ++i) {
        line += std::to_wstring(i + 1) + L"." + items_[i].text;
        if (!items_[i].annotation.empty())
            line += L"(" + items_[i].annotation + L")";
        line += L"  ";
    }
    if (totalPages_ > 1)
        line += L"(" + std::to_wstring(page_ + 1) + L"/" +
                std::to_wstring(totalPages_) + L")";
    return line;
}

void CandidateWindow::Show(const std::wstring& header,
                           const std::vector<CandidateItem>& items,
                           int highlightedIndex, int page, int totalPages,
                           POINT anchor) {
    header_ = header;
    items_ = items;
    highlighted_ = highlightedIndex;
    page_ = page;
    totalPages_ = totalPages;

    HDC hdc = GetDC(hwnd_);
    HFONT old = (HFONT)SelectObject(hdc, font_);
    auto textW = [&](const std::wstring& s) {
        SIZE sz = {};
        GetTextExtentPoint32W(hdc, s.c_str(), (int)s.size(), &sz);
        return (int)sz.cx;
    };
    int w = std::max(textW(header_), textW(BuildLine())) + kPad * 2;
    SelectObject(hdc, old);
    ReleaseDC(hwnd_, hdc);

    width_ = w;
    height_ = kLineH * 2 + kPad;

    RECT work = {};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    int x = anchor.x, y = anchor.y;
    if (x + width_ > work.right) x = work.right - width_;
    if (x < work.left) x = work.left;
    if (y + height_ > work.bottom) y = anchor.y - height_ - 24;

    SetWindowPos(hwnd_, HWND_TOPMOST, x, y, width_, height_,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(hwnd_, nullptr, TRUE);
}

void CandidateWindow::Hide() {
    if (hwnd_) ShowWindow(hwnd_, SW_HIDE);
}

void CandidateWindow::Paint(HDC hdc) {
    RECT rc = { 0, 0, width_, height_ };
    HBRUSH bg = CreateSolidBrush(RGB(255, 255, 255));
    FillRect(hdc, &rc, bg);
    DeleteObject(bg);
    HPEN pen = CreatePen(PS_SOLID, 1, RGB(180, 180, 180));
    HPEN oldPen = (HPEN)SelectObject(hdc, pen);
    HBRUSH oldBrush = (HBRUSH)SelectObject(hdc, GetStockObject(NULL_BRUSH));
    Rectangle(hdc, 0, 0, width_, height_);
    SelectObject(hdc, oldPen);
    SelectObject(hdc, oldBrush);
    DeleteObject(pen);

    HFONT old = (HFONT)SelectObject(hdc, font_);
    SetBkMode(hdc, TRANSPARENT);

    SetTextColor(hdc, RGB(90, 90, 90));
    TextOutW(hdc, kPad, 2, header_.c_str(), (int)header_.size());

    // 逐项绘制，高亮项蓝底白字。
    int x = kPad;
    int y = 2 + kLineH;
    for (size_t i = 0; i < items_.size(); ++i) {
        std::wstring seg = std::to_wstring(i + 1) + L"." + items_[i].text;
        if (!items_[i].annotation.empty())
            seg += L"(" + items_[i].annotation + L")";
        seg += L"  ";
        SIZE sz = {};
        GetTextExtentPoint32W(hdc, seg.c_str(), (int)seg.size(), &sz);
        if ((int)i == highlighted_) {
            RECT hl = { x, y, x + (int)sz.cx, y + kLineH - 2 };
            HBRUSH hb = CreateSolidBrush(RGB(0, 120, 215));
            FillRect(hdc, &hl, hb);
            DeleteObject(hb);
            SetTextColor(hdc, RGB(255, 255, 255));
        } else {
            SetTextColor(hdc, RGB(20, 20, 20));
        }
        TextOutW(hdc, x, y, seg.c_str(), (int)seg.size());
        x += (int)sz.cx;
    }
    if (totalPages_ > 1) {
        std::wstring pg = L"(" + std::to_wstring(page_ + 1) + L"/" +
                          std::to_wstring(totalPages_) + L")";
        SetTextColor(hdc, RGB(90, 90, 90));
        TextOutW(hdc, x, y, pg.c_str(), (int)pg.size());
    }
    SelectObject(hdc, old);
}

LRESULT CALLBACK CandidateWindow::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* self = (CandidateWindow*)((CREATESTRUCTW*)lp)->lpCreateParams;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)self);
        return TRUE;
    }
    auto* self = (CandidateWindow*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (msg == WM_PAINT && self) {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        self->Paint(hdc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    return DefWindowProcW(hwnd, msg, wp, lp);
}
