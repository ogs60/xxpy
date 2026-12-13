#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <msctf.h>
#include <ctfutb.h>
#include <string>
#include <vector>

#ifndef TF_CONVERSIONMODE_ALPHANUMERIC
#define TF_CONVERSIONMODE_ALPHANUMERIC 0x0000
#endif
#ifndef TF_CONVERSIONMODE_NATIVE
#define TF_CONVERSIONMODE_NATIVE 0x0001
#endif

// 小熊拼音 Windows TSF 外壳
// CLSID: {60784724-18E6-42B0-BEAF-58268A3EA1DC}
static const CLSID CLSID_XiaoXiongIME =
{ 0x60784724, 0x18e6, 0x42b0, { 0xbe, 0xaf, 0x58, 0x26, 0x8a, 0x3e, 0xa1, 0xdc } };

// Language profile GUID: {291E3A15-336F-47B2-A408-DF6ACDD71CD4}
static const GUID GUID_XiaoXiongProfile =
{ 0x291e3a15, 0x336f, 0x47b2, { 0xa4, 0x08, 0xdf, 0x6a, 0xcd, 0xd7, 0x1c, 0xd4 } };

// Composition preedit display attribute GUID: {7E8C3B9D-4F12-4A9E-9B61-2C4D5E8F1A3B}
static const GUID GUID_XiaoXiongInputAttribute =
{ 0x7e8c3b9d, 0x4f12, 0x4a9e, { 0x9b, 0x61, 0x2c, 0x4d, 0x5e, 0x8f, 0x1a, 0x3b } };

// Win10/Win11 任务栏原生「中 / 英」模式按钮标准 GUID (同 GUID_LBI_INPUTMODE)
static const GUID GUID_XiaoXiongInputModeItem =
{ 0x2c77a81e, 0x41cc, 0x4178, { 0xa3, 0xa7, 0x5f, 0x8a, 0x98, 0x75, 0x68, 0xe6 } };

static const WCHAR kServiceName[] = L"小熊拼音";
static const LANGID kLangId = MAKELANGID(LANG_CHINESE, SUBLANG_CHINESE_SIMPLIFIED); // 0x0804

extern HINSTANCE g_hInst;
extern LONG g_cRefDll;

inline std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    if (n <= 0) return L"";
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n);
    return w;
}

inline std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return "";
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}
