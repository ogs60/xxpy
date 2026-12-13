#include "CandidateWindow.h"
#include <algorithm>

static const WCHAR kClassName[] = L"XiaoXiongPinyin_CandidateWindow";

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

    HDC hdc = GetDC(hwnd_);
    int dpiY = hdc ? GetDeviceCaps(hdc, LOGPIXELSY) : 96;
    if (hdc) ReleaseDC(hwnd_, hdc);
    int fontHeight = -MulDiv(13, dpiY, 72);
    lineH_ = MulDiv(24, dpiY, 96);
    pad_ = MulDiv(8, dpiY, 96);

    font_ = CreateFontW(fontHeight, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                        CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
    return true;
}

void CandidateWindow::Destroy() {
    if (hwnd_) { KillTimer(hwnd_, 1); }
    if (font_) { DeleteObject(font_); font_ = nullptr; }
    if (hwnd_) { DestroyWindow(hwnd_); hwnd_ = nullptr; }
    onClick_ = nullptr;
    onRightClick_ = nullptr;
}

void CandidateWindow::SetClickHandler(std::function<void(int)> handler) {
    onClick_ = std::move(handler);
}

void CandidateWindow::SetRightClickHandler(std::function<void()> handler) {
    onRightClick_ = std::move(handler);
}

std::wstring CandidateWindow::BuildLine() const {
    if (isToast_) {
        return items_.empty() ? L"" : items_[0].text;
    }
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

void CandidateWindow::ComputePosition(POINT anchor, int& outX, int& outY) const {
    // 使用光标所在的显示器工作区，适配多显示器场景
    RECT work = {};
    HMONITOR hMon = MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = {};
    mi.cbSize = sizeof(mi);
    if (hMon && GetMonitorInfoW(hMon, &mi)) {
        work = mi.rcWork;
    } else {
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    }

    int x = anchor.x, y = anchor.y;
    if (x + width_ > work.right) x = work.right - width_;
    if (x < work.left) x = work.left;
    if (y + height_ > work.bottom) y = anchor.y - height_ - lineH_;
    if (y < work.top) y = work.top;
    outX = x;
    outY = y;
}

void CandidateWindow::Show(const std::wstring& header,
                           const std::vector<CandidateItem>& items,
                           int highlightedIndex, int page, int totalPages,
                           POINT anchor) {
    ShowInternal(header, items, highlightedIndex, page, totalPages, anchor, false);
}

void CandidateWindow::ShowInternal(const std::wstring& header,
                                   const std::vector<CandidateItem>& items,
                                   int highlightedIndex, int page, int totalPages,
                                   POINT anchor, bool isToast) {
    if (!hwnd_) return;
    KillTimer(hwnd_, 1);
    header_ = header;
    items_ = items;
    highlighted_ = highlightedIndex;
    page_ = page;
    totalPages_ = totalPages;
    isToast_ = isToast;

    HDC hdc = GetDC(hwnd_);
    HFONT old = (HFONT)SelectObject(hdc, font_);
    auto textW = [&](const std::wstring& s) {
        SIZE sz = {};
        GetTextExtentPoint32W(hdc, s.c_str(), (int)s.size(), &sz);
        return (int)sz.cx;
    };
    int w = std::max(textW(header_), textW(BuildLine())) + pad_ * 2;
    SelectObject(hdc, old);
    ReleaseDC(hwnd_, hdc);

    width_ = w;
    height_ = lineH_ * 2 + pad_;

    int x = 0, y = 0;
    ComputePosition(anchor, x, y);

    SetWindowPos(hwnd_, HWND_TOPMOST, x, y, width_, height_,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(hwnd_, nullptr, TRUE);
}

void CandidateWindow::ShowToast(const std::wstring& title, const std::wstring& message, POINT anchor) {
    if (!hwnd_) return;
    CandidateItem item;
    item.text = message;
    ShowInternal(title, { item }, -1, 0, 1, anchor, true);
    SetTimer(hwnd_, 1, 1400, nullptr);
}

void CandidateWindow::UpdateAnchor(POINT anchor) {
    if (!hwnd_ || !IsWindowVisible(hwnd_)) return;
    int x = 0, y = 0;
    ComputePosition(anchor, x, y);
    SetWindowPos(hwnd_, HWND_TOPMOST, x, y, width_, height_,
                 SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOSIZE);
}

void CandidateWindow::Hide() {
    if (hwnd_) {
        KillTimer(hwnd_, 1);
        isToast_ = false;
        ShowWindow(hwnd_, SW_HIDE);
    }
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
    TextOutW(hdc, pad_, 2, header_.c_str(), (int)header_.size());

    // 逐项绘制并记录点击热区，高亮项蓝底白字；Toast 模式不加序号也不注册点击热区。
    itemRects_.clear();
    int x = pad_;
    int y = 2 + lineH_;
    if (isToast_) {
        if (!items_.empty()) {
            SetTextColor(hdc, RGB(20, 20, 20));
            TextOutW(hdc, x, y, items_[0].text.c_str(), (int)items_[0].text.size());
        }
    } else {
        for (size_t i = 0; i < items_.size(); ++i) {
            std::wstring seg = std::to_wstring(i + 1) + L"." + items_[i].text;
            if (!items_[i].annotation.empty())
                seg += L"(" + items_[i].annotation + L")";
            seg += L"  ";
            SIZE sz = {};
            GetTextExtentPoint32W(hdc, seg.c_str(), (int)seg.size(), &sz);
            RECT hit = { x, y, x + (int)sz.cx, y + lineH_ - 2 };
            itemRects_.push_back(hit);
            if ((int)i == highlighted_) {
                HBRUSH hb = CreateSolidBrush(RGB(0, 120, 215));
                FillRect(hdc, &hit, hb);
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
    if (msg == WM_LBUTTONDOWN && self && !self->isToast_ && self->onClick_) {
        POINT pt = { (short)LOWORD(lp), (short)HIWORD(lp) };
        for (size_t i = 0; i < self->itemRects_.size(); ++i) {
            if (PtInRect(&self->itemRects_[i], pt)) {
                self->onClick_((int)i);
                break;
            }
        }
        return 0;
    }
    if (msg == WM_RBUTTONDOWN && self && self->onRightClick_) {
        self->onRightClick_();
        return 0;
    }
    if (msg == WM_TIMER && wp == 1 && self) {
        self->Hide();
        return 0;
    }
    if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    return DefWindowProcW(hwnd, msg, wp, lp);
}
