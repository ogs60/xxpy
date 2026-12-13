#include "LangBarButton.h"
#include <oleauto.h>
#include <olectl.h>
#include <strsafe.h>
#include <cstring>

static const DWORD kLangBarSinkCookie = 0x58584C42; // 'XXLB'

CLangBarItemButton::CLangBarItemButton(std::function<void()> onLeftClick,
                                       std::function<void()> onRightClick)
    : onLeftClick_(std::move(onLeftClick)),
      onRightClick_(std::move(onRightClick)) {
    InterlockedIncrement(&g_cRefDll);
}

CLangBarItemButton::~CLangBarItemButton() {
    if (sink_) {
        sink_->Release();
        sink_ = nullptr;
    }
    InterlockedDecrement(&g_cRefDll);
}

void CLangBarItemButton::SetChineseMode(bool chineseMode) {
    if (chineseMode_ == chineseMode) return;
    chineseMode_ = chineseMode;
    if (sink_) {
        sink_->OnUpdate(TF_LBI_ICON | TF_LBI_TEXT | TF_LBI_TOOLTIP);
    }
}

void CLangBarItemButton::DetachCallbacks() {
    onLeftClick_ = nullptr;
    onRightClick_ = nullptr;
}

STDMETHODIMP CLangBarItemButton::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_INVALIDARG;
    *ppv = nullptr;
    if (IsEqualIID(riid, IID_IUnknown) ||
        IsEqualIID(riid, IID_ITfLangBarItem) ||
        IsEqualIID(riid, IID_ITfLangBarItemButton)) {
        *ppv = (ITfLangBarItemButton*)this;
    } else if (IsEqualIID(riid, IID_ITfSource)) {
        *ppv = (ITfSource*)this;
    }
    if (*ppv) {
        AddRef();
        return S_OK;
    }
    return E_NOINTERFACE;
}

STDMETHODIMP_(ULONG) CLangBarItemButton::AddRef() {
    return InterlockedIncrement(&refCount_);
}

STDMETHODIMP_(ULONG) CLangBarItemButton::Release() {
    LONG r = InterlockedDecrement(&refCount_);
    if (r == 0) delete this;
    return r;
}

STDMETHODIMP CLangBarItemButton::GetInfo(TF_LANGBARITEMINFO* pInfo) {
    if (!pInfo) return E_INVALIDARG;
    pInfo->clsidService = CLSID_XiaoXiongIME;
    pInfo->guidItem = GUID_XiaoXiongInputModeItem;
    pInfo->dwStyle = TF_LBI_STYLE_BTN_BUTTON | TF_LBI_STYLE_SHOWNINTRAY;
    pInfo->ulSort = 0;
    StringCchCopyW(pInfo->szDescription, ARRAYSIZE(pInfo->szDescription), L"小熊拼音中英切换");
    return S_OK;
}

STDMETHODIMP CLangBarItemButton::GetStatus(DWORD* pdwStatus) {
    if (!pdwStatus) return E_INVALIDARG;
    *pdwStatus = 0;
    return S_OK;
}

STDMETHODIMP CLangBarItemButton::Show(BOOL) {
    return E_NOTIMPL;
}

STDMETHODIMP CLangBarItemButton::GetTooltipString(BSTR* pbstrToolTip) {
    if (!pbstrToolTip) return E_INVALIDARG;
    const WCHAR* tip = chineseMode_
        ? L"小熊拼音：中文模式（单击或按 Shift 切换中/英，右键切换全拼/双拼）"
        : L"小熊拼音：英文模式（单击或按 Shift 切换中/英，右键切换全拼/双拼）";
    *pbstrToolTip = SysAllocString(tip);
    return *pbstrToolTip ? S_OK : E_OUTOFMEMORY;
}

STDMETHODIMP CLangBarItemButton::OnClick(TfLBIClick click, POINT, const RECT*) {
    if (click == TF_LBI_CLK_LEFT && onLeftClick_) {
        onLeftClick_();
    } else if (click == TF_LBI_CLK_RIGHT && onRightClick_) {
        onRightClick_();
    }
    return S_OK;
}

STDMETHODIMP CLangBarItemButton::InitMenu(ITfMenu*) {
    return E_NOTIMPL;
}

STDMETHODIMP CLangBarItemButton::OnMenuSelect(UINT) {
    return E_NOTIMPL;
}

bool CLangBarItemButton::IsSystemTaskbarLight() {
    HKEY hKey = nullptr;
    bool light = false;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
                      L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                      0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        DWORD val = 0;
        DWORD sz = sizeof(val);
        DWORD type = REG_DWORD;
        if (RegQueryValueExW(hKey, L"SystemUsesLightTheme", nullptr, &type, (LPBYTE)&val, &sz) == ERROR_SUCCESS &&
            type == REG_DWORD) {
            light = (val != 0);
        }
        RegCloseKey(hKey);
    }
    return light;
}

HICON CLangBarItemButton::CreateModeIcon(bool chineseMode) const {
    int size = GetSystemMetrics(SM_CXSMICON);
    if (size < 16) size = 16;
    if (size > 48) size = 48;

    BITMAPINFO bmi = {};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = size;
    bmi.bmiHeader.biHeight = -size; // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HDC screenDC = GetDC(nullptr);
    HDC memDC = CreateCompatibleDC(screenDC);
    HBITMAP hColor = CreateDIBSection(memDC, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!hColor || !bits) {
        if (hColor) DeleteObject(hColor);
        if (memDC) DeleteDC(memDC);
        if (screenDC) ReleaseDC(nullptr, screenDC);
        return nullptr;
    }

    std::memset(bits, 0, (size_t)size * (size_t)size * 4);
    HBITMAP oldBmp = (HBITMAP)SelectObject(memDC, hColor);

    // 使用灰度抗锯齿在黑底上绘制纯白文字，亮度直接作为真实 Alpha 通道
    int fontH = -(int)(size * 82 / 100);
    HFONT hFont = CreateFontW(fontH, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                              DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                              ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
    HFONT oldFont = (HFONT)SelectObject(memDC, hFont);
    SetBkMode(memDC, TRANSPARENT);
    SetTextColor(memDC, RGB(255, 255, 255));

    RECT rc = { 0, 0, size, size };
    const WCHAR* glyph = chineseMode ? L"中" : L"英";
    DrawTextW(memDC, glyph, 1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    GdiFlush();

    BYTE fg = IsSystemTaskbarLight() ? 0x1A : 0xF5;
    DWORD* px = (DWORD*)bits;
    int count = size * size;
    for (int i = 0; i < count; ++i) {
        BYTE a = (BYTE)(px[i] & 0xFF);
        if (a == 0) {
            px[i] = 0;
        } else {
            BYTE c = (BYTE)(((unsigned)fg * (unsigned)a) / 255u);
            px[i] = ((DWORD)a << 24) | ((DWORD)c << 16) | ((DWORD)c << 8) | (DWORD)c;
        }
    }

    SelectObject(memDC, oldFont);
    SelectObject(memDC, oldBmp);
    DeleteObject(hFont);
    DeleteDC(memDC);
    if (screenDC) ReleaseDC(nullptr, screenDC);

    HBITMAP hMask = CreateBitmap(size, size, 1, 1, nullptr);
    ICONINFO ii = {};
    ii.fIcon = TRUE;
    ii.hbmMask = hMask;
    ii.hbmColor = hColor;
    HICON hIcon = CreateIconIndirect(&ii);

    DeleteObject(hMask);
    DeleteObject(hColor);
    return hIcon;
}

STDMETHODIMP CLangBarItemButton::GetIcon(HICON* phIcon) {
    if (!phIcon) return E_INVALIDARG;
    *phIcon = CreateModeIcon(chineseMode_);
    return *phIcon ? S_OK : E_FAIL;
}

STDMETHODIMP CLangBarItemButton::GetText(BSTR* pbstrText) {
    if (!pbstrText) return E_INVALIDARG;
    *pbstrText = SysAllocString(chineseMode_ ? L"中" : L"英");
    return *pbstrText ? S_OK : E_OUTOFMEMORY;
}

STDMETHODIMP CLangBarItemButton::AdviseSink(REFIID riid, IUnknown* punk, DWORD* pdwCookie) {
    if (!punk || !pdwCookie) return E_INVALIDARG;
    if (!IsEqualIID(riid, IID_ITfLangBarItemSink)) return CONNECT_E_CANNOTCONNECT;
    if (sink_) return CONNECT_E_ADVISELIMIT;
    HRESULT hr = punk->QueryInterface(IID_ITfLangBarItemSink, (void**)&sink_);
    if (SUCCEEDED(hr)) {
        *pdwCookie = kLangBarSinkCookie;
    }
    return hr;
}

STDMETHODIMP CLangBarItemButton::UnadviseSink(DWORD dwCookie) {
    if (dwCookie != kLangBarSinkCookie || !sink_) return CONNECT_E_NOCONNECTION;
    sink_->Release();
    sink_ = nullptr;
    return S_OK;
}
