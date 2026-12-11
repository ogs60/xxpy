#include "Globals.h"
#include "TextService.h"
#include "resource.h"
#include <strsafe.h>

HINSTANCE g_hInst = nullptr;
LONG g_cRefDll = 0;

BOOL WINAPI DllMain(HINSTANCE hInst, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_hInst = hInst;
        DisableThreadLibraryCalls(hInst);
    }
    return TRUE;
}

// ---------- class factory ----------
class CClassFactory : public IClassFactory {
public:
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IClassFactory)) {
            *ppv = this; AddRef(); return S_OK;
        }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&ref_); }
    STDMETHODIMP_(ULONG) Release() override {
        LONG r = InterlockedDecrement(&ref_);
        if (r == 0) delete this;
        return r;
    }
    STDMETHODIMP CreateInstance(IUnknown* pOuter, REFIID riid, void** ppv) override {
        if (pOuter) return CLASS_E_NOAGGREGATION;
        auto* svc = new CTextService();
        HRESULT hr = svc->QueryInterface(riid, ppv);
        svc->Release();
        return hr;
    }
    STDMETHODIMP LockServer(BOOL fLock) override {
        if (fLock) InterlockedIncrement(&g_cRefDll);
        else InterlockedDecrement(&g_cRefDll);
        return S_OK;
    }
private:
    LONG ref_ = 1;
};

STDAPI DllGetClassObject(REFCLSID rclsid, REFIID riid, void** ppv) {
    if (!IsEqualCLSID(rclsid, CLSID_XiaoXiongIME)) return CLASS_E_CLASSNOTAVAILABLE;
    auto* factory = new CClassFactory();
    HRESULT hr = factory->QueryInterface(riid, ppv);
    factory->Release();
    return hr;
}

STDAPI DllCanUnloadNow() {
    return g_cRefDll == 0 ? S_OK : S_FALSE;
}

// ---------- registration ----------
static bool GuidToString(REFGUID guid, WCHAR* buf, size_t cch) {
    return StringFromGUID2(guid, buf, (int)cch) != 0;
}

static HRESULT RegisterComServer() {
    WCHAR clsidStr[64], dllPath[MAX_PATH];
    if (!GuidToString(CLSID_XiaoXiongIME, clsidStr, 64)) return E_FAIL;
    GetModuleFileNameW(g_hInst, dllPath, MAX_PATH);

    WCHAR keyPath[256];
    StringCchPrintfW(keyPath, 256, L"CLSID\\%s", clsidStr);
    HKEY hKey = nullptr;
    LONG r = RegCreateKeyExW(HKEY_CLASSES_ROOT, keyPath, 0, nullptr, 0,
                             KEY_WRITE, nullptr, &hKey, nullptr);
    if (r != ERROR_SUCCESS) return HRESULT_FROM_WIN32(r);
    RegSetValueExW(hKey, nullptr, 0, REG_SZ, (const BYTE*)kServiceName,
                   (DWORD)((wcslen(kServiceName) + 1) * sizeof(WCHAR)));
    HKEY hSub = nullptr;
    r = RegCreateKeyExW(hKey, L"InprocServer32", 0, nullptr, 0,
                        KEY_WRITE, nullptr, &hSub, nullptr);
    if (r == ERROR_SUCCESS) {
        RegSetValueExW(hSub, nullptr, 0, REG_SZ, (const BYTE*)dllPath,
                       (DWORD)((wcslen(dllPath) + 1) * sizeof(WCHAR)));
        const WCHAR* model = L"Apartment";
        RegSetValueExW(hSub, L"ThreadingModel", 0, REG_SZ, (const BYTE*)model,
                       (DWORD)((wcslen(model) + 1) * sizeof(WCHAR)));
        RegCloseKey(hSub);
    }
    RegCloseKey(hKey);
    return r == ERROR_SUCCESS ? S_OK : HRESULT_FROM_WIN32(r);
}

static HRESULT RegisterProfile() {
    ITfInputProcessorProfileMgr* mgr = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_TF_InputProcessorProfiles, nullptr,
                                  CLSCTX_INPROC_SERVER,
                                  IID_ITfInputProcessorProfileMgr, (void**)&mgr);
    if (FAILED(hr)) return hr;
    WCHAR dllPath[MAX_PATH];
    GetModuleFileNameW(g_hInst, dllPath, MAX_PATH);
    hr = mgr->RegisterProfile(
        CLSID_XiaoXiongIME, kLangId, GUID_XiaoXiongProfile,
        kServiceName, (ULONG)wcslen(kServiceName),
        dllPath, (ULONG)wcslen(dllPath),
        (ULONG)(-IDI_XIAOXIONG_IME), nullptr, 0, TRUE, 0);
    mgr->Release();
    if (FAILED(hr)) return hr;

    // Declare as a keyboard TIP with Win10 Immersive/UWP and systray support.
    static const GUID kCategories[] = {
        GUID_TFCAT_TIP_KEYBOARD,
        GUID_TFCAT_TIPCAP_IMMERSIVESUPPORT,
        GUID_TFCAT_TIPCAP_SYSTRAYSUPPORT,
    };
    ITfCategoryMgr* catMgr = nullptr;
    hr = CoCreateInstance(CLSID_TF_CategoryMgr, nullptr, CLSCTX_INPROC_SERVER,
                          IID_ITfCategoryMgr, (void**)&catMgr);
    if (SUCCEEDED(hr)) {
        for (const GUID& cat : kCategories) {
            catMgr->RegisterCategory(CLSID_XiaoXiongIME, cat, CLSID_XiaoXiongIME);
        }
        catMgr->Release();
    }
    return S_OK;
}

STDAPI DllRegisterServer() {
    HRESULT hr = RegisterComServer();
    if (FAILED(hr)) return hr;
    return RegisterProfile();
}

STDAPI DllUnregisterServer() {
    ITfInputProcessorProfileMgr* mgr = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_TF_InputProcessorProfiles, nullptr,
                                   CLSCTX_INPROC_SERVER,
                                   IID_ITfInputProcessorProfileMgr, (void**)&mgr))) {
        mgr->UnregisterProfile(CLSID_XiaoXiongIME, kLangId, GUID_XiaoXiongProfile, 0);
        mgr->Release();
    }
    static const GUID kCategories[] = {
        GUID_TFCAT_TIP_KEYBOARD,
        GUID_TFCAT_TIPCAP_IMMERSIVESUPPORT,
        GUID_TFCAT_TIPCAP_SYSTRAYSUPPORT,
    };
    ITfCategoryMgr* catMgr = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_TF_CategoryMgr, nullptr,
                                   CLSCTX_INPROC_SERVER,
                                   IID_ITfCategoryMgr, (void**)&catMgr))) {
        for (const GUID& cat : kCategories) {
            catMgr->UnregisterCategory(CLSID_XiaoXiongIME, cat, CLSID_XiaoXiongIME);
        }
        catMgr->Release();
    }
    WCHAR clsidStr[64], keyPath[256];
    if (GuidToString(CLSID_XiaoXiongIME, clsidStr, 64)) {
        StringCchPrintfW(keyPath, 256, L"CLSID\\%s", clsidStr);
        RegDeleteTreeW(HKEY_CLASSES_ROOT, keyPath);
    }
    return S_OK;
}
