// Ubuntu 外壳纯逻辑测试：KeyMap 按键映射 + JsonState 状态解析 +
// CandidateWindow 纯几何（缩放换算与窗口钳制）。
// 不依赖 Fcitx5 运行时与 Rust 库本体，在任意 Linux 上可独立编译运行
//（见 ../build.sh）；smoke_test.sh 的静态检查也会覆盖本文件。
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>

#include <fcitx-utils/keysym.h>

#include "CandidateWindow.h"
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

void testCandidateGeometry() {
    using namespace xiaoxiong_ubuntu;
    auto near = [](double a, double b) { return std::fabs(a - b) < 1e-9; };

    // 100% 缩放：根尺寸等于逻辑尺寸，系数 1。
    check(near(RootScaleFactor(1920, 1080, 1920, 1080), 1.0),
          "geom: 100% 系数为 1");
    // 200% 原生缩放：物理 3840x2160，逻辑 1920x1080，系数 2。
    check(near(RootScaleFactor(3840, 2160, 1920, 1080), 2.0),
          "geom: 200% 系数为 2");
    // 175% 分数缩放：逻辑宽 3840/1.75≈2194。
    check(std::fabs(RootScaleFactor(3840, 2160, 2194, 1234) - 1.75) < 0.01,
          "geom: 175% 系数约为 1.75");
    // XWayland 拉伸模式：根尺寸即逻辑尺寸（1920），系数回 1。
    check(near(RootScaleFactor(1920, 1080, 1920, 1080), 1.0),
          "geom: 拉伸模式系数为 1");
    // 尺寸缺失回退 1；异常大值钳制。
    check(near(RootScaleFactor(0, 0, 1920, 1080), 1.0),
          "geom: 根尺寸缺失回退 1");
    check(near(RootScaleFactor(1920, 1080, 0, 0), 1.0),
          "geom: 逻辑尺寸缺失回退 1");
    check(near(RootScaleFactor(76800, 43200, 1920, 1080), 8.0),
          "geom: 系数钳制上限 8");

    // 截图场景：逻辑光标 (660, 990) 在 200% 下应落到物理 (1320, 1980)，
    // 而不是 classicui 停在的逻辑原值 (660, 990)。
    auto phys = PhysicalFromLogical(CursorGeom{660, 990, 8, 20}, 2.0);
    check(phys.x == 1320 && phys.y == 1980 && phys.w == 16 && phys.h == 40,
          "geom: 200% 光标换算到物理坐标");
    auto ident = PhysicalFromLogical(CursorGeom{660, 990, 8, 20}, 1.0);
    check(ident.x == 660 && ident.y == 990, "geom: 系数 1 时原样");
    auto zeroH = PhysicalFromLogical(CursorGeom{10, 10, 0, 0}, 2.0);
    check(zeroH.w == 0 && zeroH.h == 0, "geom: 空矩形宽高保持 0");

    // 窗口位置：默认光标下方，横向钳制，底部空间不足翻到上方。
    const ScreenRect screen{0, 0, 1920, 1080};
    int x = 0, y = 0;
    ClampWindowPos(x, y, 300, 60, screen, 100, 200, 20);
    check(x == 100 && y == 220, "geom: 窗口放光标下方");
    ClampWindowPos(x, y, 300, 60, screen, 1800, 200, 20);
    check(x == 1620 && y == 220, "geom: 右沿溢出时左移");
    ClampWindowPos(x, y, 300, 60, screen, 100, 1050, 20);
    check(x == 100 && y == 990, "geom: 底部放不下翻到上方");
    ClampWindowPos(x, y, 4000, 60, screen, 100, 200, 20);
    check(x == 0, "geom: 窗口超宽时钳到左沿");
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
    testCandidateGeometry();
    testJsonState();
    std::printf("== logic_test: %s (failures=%d) ==\n",
                g_failures == 0 ? "PASS" : "FAIL", g_failures);
    return g_failures == 0 ? 0 : 1;
}
