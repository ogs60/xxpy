#include "CandidateWindow.h"
#include <algorithm>

static const WCHAR kClassName[] = L"XiaoXiongPinyin_CandidateWindow";
static const int kMdtEffectiveDpi = 0;

bool CandidateWindow::Create(HINSTANCE hInst) {
    WNDCLASSW wc = {};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.lpszClassName = kClassName;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    RegisterClassW(&wc); // 已注册则忽略

    hwnd_ = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        kClassName, L"", WS_POPUP,
        0, 0, 10, 10, nullptr, nullptr, hInst, this);
    if (!hwnd_) return false;

    shcoreMod_ = LoadLibraryW(L"shcore.dll");
    if (shcoreMod_) {
        getDpiForMonitor_ = (GetDpiForMonitorFn)GetProcAddress(shcoreMod_, "GetDpiForMonitor");
    }

    POINT pt = { 0, 0 };
    GetCursorPos(&pt);
    EnsureDpiResources(QueryMonitorDpi(pt));
    RefreshTheme();
    return true;
}

void CandidateWindow::Destroy() {
    if (hwnd_) { KillTimer(hwnd_, 1); }
    if (font_) { DeleteObject(font_); font_ = nullptr; }
    if (hwnd_) { DestroyWindow(hwnd_); hwnd_ = nullptr; }
    if (shcoreMod_) { FreeLibrary(shcoreMod_); shcoreMod_ = nullptr; }
    getDpiForMonitor_ = nullptr;
    onClick_ = nullptr;
    onRightClick_ = nullptr;
    onWheel_ = nullptr;
    hovered_ = -1;
    trackingMouse_ = false;
    dpi_ = 0;
}

void CandidateWindow::SetClickHandler(std::function<void(int)> handler) {
    onClick_ = std::move(handler);
}

void CandidateWindow::SetRightClickHandler(std::function<void()> handler) {
    onRightClick_ = std::move(handler);
}

void CandidateWindow::SetWheelHandler(std::function<void(bool nextPage)> handler) {
    onWheel_ = std::move(handler);
}

int CandidateWindow::QueryMonitorDpi(POINT anchor) const {
    if (getDpiForMonitor_) {
        HMONITOR hMon = MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST);
        UINT dpiX = 96, dpiY = 96;
        if (hMon && SUCCEEDED(getDpiForMonitor_(hMon, kMdtEffectiveDpi, &dpiX, &dpiY)) && dpiY >= 72) {
            return (int)dpiY;
        }
    }
    HDC hdc = hwnd_ ? GetDC(hwnd_) : GetDC(nullptr);
    int dpi = hdc ? GetDeviceCaps(hdc, LOGPIXELSY) : 96;
    if (hdc) ReleaseDC(hwnd_, hdc);
    return dpi >= 72 ? dpi : 96;
}

void CandidateWindow::EnsureDpiResources(int dpi) {
    if (dpi < 72) dpi = 96;
    if (dpi == dpi_ && font_) return;
    dpi_ = dpi;
    if (font_) {
        DeleteObject(font_);
        font_ = nullptr;
    }
    int fontHeight = -MulDiv(13, dpi_, 72);
    lineH_ = MulDiv(26, dpi_, 96);
    pad_ = MulDiv(9, dpi_, 96);
    maxWidth_ = MulDiv(680, dpi_, 96);

    font_ = CreateFontW(fontHeight, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                        CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
}

void CandidateWindow::RefreshTheme() {
    bool isDark = false;
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
                      L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                      0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        DWORD val = 1;
        DWORD sz = sizeof(val);
        DWORD type = REG_DWORD;
        if (RegQueryValueExW(hKey, L"AppsUseLightTheme", nullptr, &type, (LPBYTE)&val, &sz) == ERROR_SUCCESS &&
            type == REG_DWORD) {
            isDark = (val == 0);
        }
        RegCloseKey(hKey);
    }
    darkMode_ = isDark;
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

void CandidateWindow::RecalculateSize(POINT anchor) {
    RECT work = {};
    HMONITOR hMon = MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = {};
    mi.cbSize = sizeof(mi);
    if (hMon && GetMonitorInfoW(hMon, &mi)) {
        work = mi.rcWork;
    } else {
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    }
    int workW = (int)(work.right - work.left);
    int limitW = maxWidth_;
    if (workW > 0) {
        int margin = MulDiv(24, dpi_ > 0 ? dpi_ : 96, 96);
        limitW = std::min(limitW, std::max(MulDiv(200, dpi_ > 0 ? dpi_ : 96, 96), workW - margin));
    }

    int desiredW = MulDiv(160, dpi_ > 0 ? dpi_ : 96, 96);
    HDC hdc = GetDC(hwnd_);
    if (hdc) {
        HFONT old = (HFONT)SelectObject(hdc, font_);
        auto textW = [&](const std::wstring& s) {
            SIZE sz = {};
            if (!s.empty()) {
                GetTextExtentPoint32W(hdc, s.c_str(), (int)s.size(), &sz);
            }
            return (int)sz.cx;
        };
        desiredW = std::max(textW(header_), textW(BuildLine())) + pad_ * 2;
        SelectObject(hdc, old);
        ReleaseDC(hwnd_, hdc);
    }

    int minW = MulDiv(100, dpi_ > 0 ? dpi_ : 96, 96);
    width_ = std::clamp(desiredW, minW, limitW);
    height_ = lineH_ * 2 + pad_;
}

void CandidateWindow::ComputePosition(POINT anchor, int& outX, int& outY) const {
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
    hovered_ = -1;
    page_ = page;
    totalPages_ = totalPages;
    isToast_ = isToast;

    EnsureDpiResources(QueryMonitorDpi(anchor));
    RefreshTheme();
    RecalculateSize(anchor);

    int x = 0, y = 0;
    ComputePosition(anchor, x, y);

    SetWindowPos(hwnd_, HWND_TOPMOST, x, y, width_, height_,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(hwnd_, nullptr, FALSE);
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
    int newDpi = QueryMonitorDpi(anchor);
    bool resized = false;
    if (newDpi != dpi_) {
        EnsureDpiResources(newDpi);
        RecalculateSize(anchor);
        resized = true;
    }
    int x = 0, y = 0;
    ComputePosition(anchor, x, y);
    UINT flags = SWP_NOACTIVATE | SWP_NOZORDER | (resized ? 0 : SWP_NOSIZE);
    SetWindowPos(hwnd_, HWND_TOPMOST, x, y, width_, height_, flags);
    if (resized) {
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void CandidateWindow::Hide() {
    if (hwnd_) {
        KillTimer(hwnd_, 1);
        isToast_ = false;
        hovered_ = -1;
        trackingMouse_ = false;
        ShowWindow(hwnd_, SW_HIDE);
    }
}

void CandidateWindow::Paint(HDC hdc) {
    const COLORREF bgColor      = darkMode_ ? RGB(32, 32, 32)    : RGB(255, 255, 255);
    const COLORREF borderColor  = darkMode_ ? RGB(74, 74, 74)    : RGB(185, 185, 185);
    const COLORREF headerColor  = darkMode_ ? RGB(170, 170, 170) : RGB(90, 90, 90);
    const COLORREF textColor    = darkMode_ ? RGB(240, 240, 240) : RGB(24, 24, 24);
    const COLORREF hiBgColor    = RGB(0, 120, 215);
    const COLORREF hiTextColor  = RGB(255, 255, 255);
    const COLORREF hoverBgColor = darkMode_ ? RGB(58, 58, 58)    : RGB(230, 238, 248);

    RECT rc = { 0, 0, width_, height_ };
    HBRUSH bg = CreateSolidBrush(bgColor);
    FillRect(hdc, &rc, bg);
    DeleteObject(bg);

    HPEN pen = CreatePen(PS_SOLID, 1, borderColor);
    HPEN oldPen = (HPEN)SelectObject(hdc, pen);
    HBRUSH oldBrush = (HBRUSH)SelectObject(hdc, GetStockObject(NULL_BRUSH));
    Rectangle(hdc, 0, 0, width_, height_);
    SelectObject(hdc, oldPen);
    SelectObject(hdc, oldBrush);
    DeleteObject(pen);

    HFONT old = (HFONT)SelectObject(hdc, font_);
    SetBkMode(hdc, TRANSPARENT);

    int topY = pad_ / 2;
    RECT headerRc = { pad_, topY, width_ - pad_, topY + lineH_ };
    SetTextColor(hdc, headerColor);
    DrawTextW(hdc, header_.c_str(), (int)header_.size(), &headerRc,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

    itemRects_.clear();
    int x = pad_;
    int y = topY + lineH_;
    int rightBound = width_ - pad_;

    if (isToast_) {
        if (!items_.empty()) {
            RECT msgRc = { x, y, rightBound, y + lineH_ };
            SetTextColor(hdc, textColor);
            DrawTextW(hdc, items_[0].text.c_str(), (int)items_[0].text.size(), &msgRc,
                      DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        }
    } else {
        std::wstring pageStr;
        int pageW = 0;
        if (totalPages_ > 1) {
            pageStr = L"(" + std::to_wstring(page_ + 1) + L"/" +
                      std::to_wstring(totalPages_) + L")";
            SIZE pgSz = {};
            GetTextExtentPoint32W(hdc, pageStr.c_str(), (int)pageStr.size(), &pgSz);
            pageW = (int)pgSz.cx + MulDiv(4, dpi_ > 0 ? dpi_ : 96, 96);
        }
        int itemRightLimit = std::max(x, rightBound - pageW);

        for (size_t i = 0; i < items_.size(); ++i) {
            std::wstring seg = std::to_wstring(i + 1) + L"." + items_[i].text;
            if (!items_[i].annotation.empty())
                seg += L"(" + items_[i].annotation + L")";
            seg += L"  ";

            SIZE sz = {};
            GetTextExtentPoint32W(hdc, seg.c_str(), (int)seg.size(), &sz);
            int itemRight = std::min(x + (int)sz.cx, itemRightLimit);
            if (x >= itemRightLimit) {
                itemRects_.push_back(RECT{ 0, 0, 0, 0 });
                continue;
            }
            RECT hit = { x, y, itemRight, y + lineH_ - 2 };
            itemRects_.push_back(hit);

            if ((int)i == highlighted_) {
                HBRUSH hb = CreateSolidBrush(hiBgColor);
                FillRect(hdc, &hit, hb);
                DeleteObject(hb);
                SetTextColor(hdc, hiTextColor);
            } else if ((int)i == hovered_) {
                HBRUSH hb = CreateSolidBrush(hoverBgColor);
                FillRect(hdc, &hit, hb);
                DeleteObject(hb);
                SetTextColor(hdc, textColor);
            } else {
                SetTextColor(hdc, textColor);
            }

            DrawTextW(hdc, seg.c_str(), (int)seg.size(), &hit,
                      DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            x += (int)sz.cx;
        }

        if (!pageStr.empty()) {
            RECT pgRc = { std::min(x, itemRightLimit), y, rightBound, y + lineH_ - 2 };
            SetTextColor(hdc, headerColor);
            DrawTextW(hdc, pageStr.c_str(), (int)pageStr.size(), &pgRc,
                      DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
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
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);

    switch (msg) {
    case WM_ERASEBKGND:
        return 1; // 双缓冲绘制，阻止背景擦除闪烁

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        if (hdc && self->width_ > 0 && self->height_ > 0) {
            HDC memDC = CreateCompatibleDC(hdc);
            HBITMAP memBmp = CreateCompatibleBitmap(hdc, self->width_, self->height_);
            if (memDC && memBmp) {
                HBITMAP oldBmp = (HBITMAP)SelectObject(memDC, memBmp);
                self->Paint(memDC);
                BitBlt(hdc, 0, 0, self->width_, self->height_, memDC, 0, 0, SRCCOPY);
                SelectObject(memDC, oldBmp);
            } else {
                self->Paint(hdc);
            }
            if (memBmp) DeleteObject(memBmp);
            if (memDC) DeleteDC(memDC);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_MOUSEMOVE:
        if (!self->isToast_) {
            if (!self->trackingMouse_) {
                TRACKMOUSEEVENT tme = {};
                tme.cbSize = sizeof(tme);
                tme.dwFlags = TME_LEAVE;
                tme.hwndTrack = hwnd;
                if (TrackMouseEvent(&tme)) {
                    self->trackingMouse_ = true;
                }
            }
            POINT pt = { (short)LOWORD(lp), (short)HIWORD(lp) };
            int newHover = -1;
            for (size_t i = 0; i < self->itemRects_.size(); ++i) {
                if (!IsRectEmpty(&self->itemRects_[i]) && PtInRect(&self->itemRects_[i], pt)) {
                    newHover = (int)i;
                    break;
                }
            }
            if (newHover != self->hovered_) {
                self->hovered_ = newHover;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        }
        return 0;

    case WM_MOUSELEAVE:
        self->trackingMouse_ = false;
        if (self->hovered_ != -1) {
            self->hovered_ = -1;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;

    case WM_LBUTTONDOWN:
        if (!self->isToast_ && self->onClick_) {
            POINT pt = { (short)LOWORD(lp), (short)HIWORD(lp) };
            for (size_t i = 0; i < self->itemRects_.size(); ++i) {
                if (!IsRectEmpty(&self->itemRects_[i]) && PtInRect(&self->itemRects_[i], pt)) {
                    self->onClick_((int)i);
                    break;
                }
            }
        }
        return 0;

    case WM_RBUTTONDOWN:
        if (self->onRightClick_) {
            self->onRightClick_();
        }
        return 0;

    case WM_MOUSEWHEEL:
        if (!self->isToast_ && self->onWheel_) {
            short delta = GET_WHEEL_DELTA_WPARAM(wp);
            if (delta != 0) {
                self->onWheel_(delta < 0); // 向下滚=下一页，向上滚=上一页
            }
        }
        return 0;

    case WM_SETTINGCHANGE:
        self->RefreshTheme();
        if (IsWindowVisible(hwnd)) {
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;

    case WM_TIMER:
        if (wp == 1) {
            self->Hide();
            return 0;
        }
        break;

    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}
