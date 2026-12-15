// Ubuntu 外壳纯逻辑测试：KeyMap 按键映射 + JsonState 状态解析。
// 不依赖 Fcitx5 运行时与 Rust 库本体，在任意 Linux 上可独立编译运行
// （见 ../build.sh）；smoke_test.sh 的静态检查也会覆盖本文件。
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <string>

#include <fcitx-utils/keysym.h>

#include "JsonState.h"
#include "KeyMap.h"

using namespace xiaoxiong_ubuntu;

namespace {

int g_failures = 0;
void check(bool cond, const char* what) {
    if (!cond) {
        std::printf("FAIL  %s\n", what);
        ++g_failures;
    } else {
        std::printf("PASS  %s\n", what);
    }
}

uint32_t bits(fcitx::KeyState s) { return (uint32_t)s; }

void testKeyMap() {
    check(MapKey(FcitxKey_BackSpace, 0, 0).kind == XX_KEY_BACKSPACE,
          "keymap: BackSpace");
    check(MapKey(FcitxKey_space, ' ', 0).kind == XX_KEY_SPACE,
          "keymap: Space");
    check(MapKey(FcitxKey_Return, 0, 0).kind == XX_KEY_ENTER,
          "keymap: Return");
    check(MapKey(FcitxKey_KP_Enter, 0, 0).kind == XX_KEY_ENTER,
          "keymap: KP_Enter");
    check(MapKey(FcitxKey_Escape, 0, 0).kind == XX_KEY_ESCAPE,
          "keymap: Escape");
    check(MapKey(FcitxKey_Page_Up, 0, 0).kind == XX_KEY_PAGE_UP,
          "keymap: Page_Up");
    check(MapKey(FcitxKey_Page_Down, 0, 0).kind == XX_KEY_PAGE_DOWN,
          "keymap: Page_Down");
    check(MapKey(FcitxKey_Up, 0, 0).kind == XX_KEY_SELECT_PREV,
          "keymap: Up -> select prev");
    check(MapKey(FcitxKey_Down, 0, 0).kind == XX_KEY_SELECT_NEXT,
          "keymap: Down -> select next");
    check(MapKey(FcitxKey_Left, 0, 0).kind == XX_KEY_SELECT_PREV,
          "keymap: Left -> select prev");
    check(MapKey(FcitxKey_Tab, '\t', 0).kind == 0,
          "keymap: Tab 透传");
    const auto a = MapKey(FcitxKey_a, 'a', 0);
    check(a.kind == XX_KEY_CHAR && a.codepoint == (uint32_t)'a',
          "keymap: a -> CHAR");
    check(MapKey(FcitxKey_a, 'a', bits(fcitx::KeyState::Ctrl)).kind == 0,
          "keymap: Ctrl+A 透传");
    check(MapKey(FcitxKey_a, 'a', bits(fcitx::KeyState::Alt)).kind == 0,
          "keymap: Alt+A 透传");
    check(MapKey(FcitxKey_1, '1', bits(fcitx::KeyState::Shift)).kind ==
              XX_KEY_CHAR,
          "keymap: Shift+1 仍为字符（由核心/shift 状态处理）");
    check(IsShiftSym(FcitxKey_Shift_L) && IsShiftSym(FcitxKey_Shift_R) &&
              !IsShiftSym(FcitxKey_a),
          "keymap: Shift 符号判定");
    const uint32_t ctrl = bits(fcitx::KeyState::Ctrl);
    const uint32_t ctrlShift = ctrl | bits(fcitx::KeyState::Shift);
    check(IsToggleShuangpinKey(FcitxKey_D, ctrlShift) &&
              IsToggleShuangpinKey(FcitxKey_d, ctrlShift) &&
              IsToggleShuangpinKey(FcitxKey_D, ctrl) &&
              !IsToggleShuangpinKey(FcitxKey_a, ctrlShift) &&
              !IsToggleShuangpinKey(FcitxKey_D, bits(fcitx::KeyState::Shift)),
          "keymap: Ctrl+Shift+D 判定");
}

void testJsonState() {
    // 核心 InputState 的真实序列化样例（字段顺序与 ffi.rs serialize_state_json 一致）。
    const char* json =
        "{\"chinese_mode\":true,\"handled\":true,\"raw_input\":\"nihao\","
        "\"preedit\":\"nihao\",\"highlighted_index\":0,\"page\":0,"
        "\"total_pages\":3,\"total_candidates\":25,\"committed_text\":null,"
        "\"candidates\":[{\"text\":\"你好\",\"pinyin\":\"ni hao\","
        "\"annotation\":\"你好\"},{\"text\":\"你号\",\"pinyin\":\"ni hao\","
        "\"annotation\":\"\"}],\"associations\":[]}";
    EngineState st;
    check(ParseEngineState(json, st), "json: nihao 状态可解析");
    check(st.chineseMode && st.handled && st.rawInput == "nihao" &&
              st.preedit == "nihao" && st.page == 0 && st.totalPages == 3 &&
              st.totalCandidates == 25 && !st.hasCommitted &&
              st.candidates.size() == 2 &&
              st.candidates[0].text == "你好" &&
              st.candidates[0].pinyin == "ni hao" &&
              st.candidates[1].text == "你号",
          "json: nihao 字段值正确");

    const char* commitJson =
        "{\"chinese_mode\":true,\"handled\":true,\"raw_input\":\"\","
        "\"preedit\":\"\",\"highlighted_index\":0,\"page\":0,\"total_pages\":0,"
        "\"total_candidates\":0,\"committed_text\":\"你好\","
        "\"candidates\":[],\"associations\":[{\"text\":\"好吗\","
        "\"pinyin\":\"hao ma\",\"annotation\":\"\"}]}";
    EngineState cs;
    check(ParseEngineState(commitJson, cs) && cs.hasCommitted &&
              cs.committedText == "你好" && cs.associations.size() == 1 &&
              cs.associations[0].text == "好吗",
          "json: 上屏文本 + 联想词解析");

    // \uXXXX 转义（核心一般直接输出 UTF-8，但解析器需与 Windows 端等价）。
    const char* escJson =
        "{\"chinese_mode\":false,\"handled\":false,\"raw_input\":\"\","
        "\"preedit\":\"\",\"highlighted_index\":0,\"page\":0,\"total_pages\":0,"
        "\"total_candidates\":0,\"committed_text\":null,"
        "\"candidates\":[{\"text\":\"\\u4f60\",\"pinyin\":\"\",\"annotation\":\"\"}],"
        "\"associations\":[]}";
    EngineState es;
    check(ParseEngineState(escJson, es) && !es.chineseMode &&
              es.candidates.size() == 1 && es.candidates[0].text == "你",
          "json: \\uXXXX 转 UTF-8");

    check(!ParseEngineState("not json", st), "json: 损坏输入返回失败");
    check(!ParseEngineState(nullptr, st), "json: null 输入返回失败");
}

} // namespace

int main() {
    testKeyMap();
    testJsonState();
    std::printf("== logic_test: %s (failures=%d) ==\n",
                g_failures == 0 ? "PASS" : "FAIL", g_failures);
    return g_failures == 0 ? 0 : 1;
}
