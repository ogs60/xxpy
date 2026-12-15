#pragma once

#include <cstdint>
#include <fcitx-utils/key.h> // fcitx::KeySym 别名 + FcitxKey_* 常量 + KeyState

extern "C" {
#include "xiaoxiong.h"
}

// Fcitx5 按键 → 核心按键的纯映射逻辑（无状态、无外部调用，可单测）。
//
// 与 macOS / Windows 外壳保持一致的约定：
// - BackSpace/Space/Enter/Escape/PageUp/PageDown/方向键映射到核心常量；
// - 带 Ctrl/Alt/Super 的组合键不映射（透传给应用快捷键），Shift 单独存在；
// - 其余可打印字符以 Unicode 码点作为 XX_KEY_CHAR 交给核心切分；
// - Tab 不映射（透传焦点切换），数字/字母之外的功能键不映射。
//
// 注意：FcitxKey_* 常量在全局命名空间（keysymgen.h 的 C 枚举），
// fcitx::KeySym 只是其别名；fcitx::KeyState 枚举则在 fcitx 命名空间下。
namespace xiaoxiong_ubuntu {

struct MappedKey {
    uint32_t kind = 0;      // XX_KEY_*，0 表示不映射（透传）
    uint32_t codepoint = 0;
};

inline bool HasCtrlAltSuper(uint32_t stateBits) {
    constexpr uint32_t kMask = (uint32_t)fcitx::KeyState::Ctrl |
                                 (uint32_t)fcitx::KeyState::Alt |
                                 (uint32_t)fcitx::KeyState::Super;
    return (stateBits & kMask) != 0;
}

inline bool HasCapsLock(uint32_t stateBits) {
    return (stateBits & (uint32_t)fcitx::KeyState::CapsLock) != 0;
}

inline bool IsShiftSym(fcitx::KeySym sym) {
    return sym == FcitxKey_Shift_L || sym == FcitxKey_Shift_R;
}

inline MappedKey MapKey(fcitx::KeySym sym, uint32_t unicode, uint32_t stateBits) {
    switch (sym) {
    case FcitxKey_BackSpace: return {XX_KEY_BACKSPACE, 0};
    case FcitxKey_space:     return {XX_KEY_SPACE, 0};
    case FcitxKey_Return:
    case FcitxKey_KP_Enter:  return {XX_KEY_ENTER, 0};
    case FcitxKey_Escape:    return {XX_KEY_ESCAPE, 0};
    case FcitxKey_Page_Up:   return {XX_KEY_PAGE_UP, 0};
    case FcitxKey_Page_Down: return {XX_KEY_PAGE_DOWN, 0};
    case FcitxKey_Left:
    case FcitxKey_Up:        return {XX_KEY_SELECT_PREV, 0};
    case FcitxKey_Right:
    case FcitxKey_Down:      return {XX_KEY_SELECT_NEXT, 0};
    case FcitxKey_Tab:
    case FcitxKey_ISO_Left_Tab:
        return {0, 0};
    default:
        break;
    }

    if (HasCtrlAltSuper(stateBits)) return {0, 0};
    if (unicode == 0) return {0, 0};
    // 只把可打印字符交给核心：过滤控制字符（退格/回车等已在上面单独处理）。
    if (unicode < 0x20 || unicode == 0x7F) return {0, 0};
    return {XX_KEY_CHAR, unicode};
}

// Ctrl+Shift+D（双拼方案切换，与 macOS/Windows 约定一致）。
// Fcitx5 的 Key.normalize 会把字母的 Shift 位归一化掉，
// 故用「Ctrl 位存在 + 符号为大写 D 或 Shift 位存在」判定。
inline bool IsToggleShuangpinKey(fcitx::KeySym sym, uint32_t stateBits) {
    if ((stateBits & (uint32_t)fcitx::KeyState::Ctrl) == 0) return false;
    if ((stateBits & (uint32_t)fcitx::KeyState::Alt) != 0) return false;
    const bool isD = sym == FcitxKey_d || sym == FcitxKey_D;
    if (!isD) return false;
    const bool hasShift = (stateBits & (uint32_t)fcitx::KeyState::Shift) != 0;
    return hasShift || sym == FcitxKey_D;
}

} // namespace xiaoxiong_ubuntu
