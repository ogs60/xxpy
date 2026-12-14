#include "TextService.h"
#include <oleauto.h>
#include <cstdint>
#include <cstdio>
#include <cwctype>

extern "C" {
#include "xiaoxiong.h"
}

#include "TextServiceInternal.h"

const WCHAR kNotifyWndClass[] = L"XiaoXiongPinyin_IpcNotifyWindow";

// ---------- JSON serialization helper (for ShowCandidate IPC) ----------
void AppendJsonEscaped(std::string& out, const std::string& s) {
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
        case '"':  out.append("\\\""); break;
        case '\\': out.append("\\\\"); break;
        case '\b': out.append("\\b"); break;
        case '\f': out.append("\\f"); break;
        case '\n': out.append("\\n"); break;
        case '\r': out.append("\\r"); break;
        case '\t': out.append("\\t"); break;
        default:
            if (c < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof(buf), "\\u%04x", (unsigned)c);
                out.append(buf);
            } else {
                out.push_back((char)c);
            }
            break;
        }
    }
    out.push_back('"');
}

std::string SerializeCandidatesJson(const std::vector<CandidateItem>& items) {
    std::string out;
    out.reserve(items.size() * 48 + 4);
    out.push_back('[');
    for (size_t i = 0; i < items.size(); ++i) {
        if (i > 0) out.push_back(',');
        out.append("{\"text\":");
        AppendJsonEscaped(out, WideToUtf8(items[i].text));
        out.append(",\"pinyin\":");
        AppendJsonEscaped(out, WideToUtf8(items[i].pinyin));
        out.append(",\"annotation\":");
        AppendJsonEscaped(out, WideToUtf8(items[i].annotation));
        out.push_back('}');
    }
    out.push_back(']');
    return out;
}


// ---------- 输入串形态判断 / 候选头 ----------
bool StartsWithAsciiCaseInsensitive(const std::wstring& s, const wchar_t* prefix) {
    size_t i = 0;
    while (prefix[i] != L'\0') {
        if (i >= s.size() || std::towlower(s[i]) != prefix[i]) return false;
        ++i;
    }
    return true;
}

bool IsVSpecialInput(const std::wstring& raw) {
    if (raw.empty()) return false;
    if (raw.size() == 1) return raw[0] == L'v' || raw[0] == L'V';
    return (raw[0] == L'v' || raw[0] == L'V') && !std::iswalpha(raw[1]);
}

bool IsUrlOrEmailRaw(const std::wstring& raw) {
    return raw.find(L'@') != std::wstring::npos ||
           raw.find(L"://") != std::wstring::npos ||
           StartsWithAsciiCaseInsensitive(raw, L"www.") ||
           StartsWithAsciiCaseInsensitive(raw, L"http:") ||
           StartsWithAsciiCaseInsensitive(raw, L"https:") ||
           StartsWithAsciiCaseInsensitive(raw, L"ftp:") ||
           StartsWithAsciiCaseInsensitive(raw, L"localhost:");
}

const wchar_t* ShuangpinName(uint32_t scheme) {
    return scheme == XX_SHUANGPIN_SOGOU ? L"小熊双拼" : L"全拼";
}

const wchar_t* ShuangpinShortTag(uint32_t scheme) {
    return scheme == XX_SHUANGPIN_SOGOU ? L"小熊双拼" : L"";
}

std::wstring CandidateHeader(const EngineState& st, uint32_t shuangpinScheme) {
    if (shuangpinScheme == XX_SHUANGPIN_FULL) {
        static const struct {
            const wchar_t* raw;
            const wchar_t* title;
        } kVHeaders[] = {
            { L"v",  L"v · 特殊菜单 (1-9选符号, 0/(/'算式数字)" },
            { L"v1", L"v1 · 标点符号 (-=翻页)" },
            { L"v2", L"v2 · 数字序号 (-=翻页)" },
            { L"v3", L"v3 · 数学单位 (-=翻页)" },
            { L"v4", L"v4 · 日文平假名 (-=翻页)" },
            { L"v5", L"v5 · 日文片假名 (-=翻页)" },
            { L"v6", L"v6 · 希腊/拉丁 (-=翻页)" },
            { L"v7", L"v7 · 俄文字母 (-=翻页)" },
            { L"v8", L"v8 · 拼音/注音 (-=翻页)" },
            { L"v9", L"v9 · 制表符 (-=翻页)" },
        };
        for (const auto& entry : kVHeaders) {
            if (st.rawInput == entry.raw) return entry.title;
        }
        if (IsVSpecialInput(st.rawInput)) {
            return st.rawInput + L" · 算式/大写/日期 (空格上屏)";
        }
    }
    if (IsUrlOrEmailRaw(st.rawInput)) {
        return st.rawInput + L" · 网址/邮箱";
    }
    const wchar_t* tag = ShuangpinShortTag(shuangpinScheme);
    if (tag[0] != L'\0') {
        return st.rawInput + L" · " + tag + L" (Ctrl+Shift+D切换)";
    }
    return st.rawInput;
}

// ---------- 键盘状态辅助 ----------
bool KeyDown(int vk) { return (GetKeyState(vk) & 0x8000) != 0; }

bool VkToChar(WPARAM wParam, WCHAR& ch) {
    BYTE keyState[256] = {};
    if (!GetKeyboardState(keyState)) return false;
    WCHAR buf[4] = {};
    UINT scan = MapVirtualKeyW((UINT)wParam, MAPVK_VK_TO_VSC);
    int n = ToUnicodeEx((UINT)wParam, scan, keyState, buf, 4, 0x4,
                        GetKeyboardLayout(0));
    if (n != 1) return false;
    ch = buf[0];
    return true;
}

bool IsShiftVk(WPARAM wParam) {
    return wParam == VK_SHIFT || wParam == VK_LSHIFT || wParam == VK_RSHIFT;
}

bool IsModifierVk(WPARAM wParam) {
    switch (wParam) {
    case VK_SHIFT: case VK_LSHIFT: case VK_RSHIFT:
    case VK_CONTROL: case VK_LCONTROL: case VK_RCONTROL:
    case VK_MENU: case VK_LMENU: case VK_RMENU:
    case VK_LWIN: case VK_RWIN:
    case VK_CAPITAL:
        return true;
    default:
        return false;
    }
}

bool IsShuangpinCycleHotkey(WPARAM wParam) {
    return wParam == 'D' &&
           KeyDown(VK_CONTROL) && KeyDown(VK_SHIFT) &&
           !KeyDown(VK_MENU) && !KeyDown(VK_LWIN) && !KeyDown(VK_RWIN);
}
