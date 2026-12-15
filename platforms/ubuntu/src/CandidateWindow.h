#pragma once

#include <cmath>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace fcitx {
class EventLoop;
class EventSourceIO;
} // namespace fcitx

namespace xiaoxiong_ubuntu {

// 一块屏幕（逻辑或物理坐标）的矩形。纯几何结构，不依赖 GUI 库，
// 供位置计算与 LogicTest 复用。
struct ScreenRect {
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;
};

// 输入上下文上报的光标矩形（前端坐标系，Wayland 下为逻辑坐标）。
struct CursorGeom {
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;
};

// X11 根窗口尺寸 / 逻辑屏幕总尺寸 = 把逻辑光标坐标换算到 X11 根坐标的
// 系数：XWayland 原生缩放模式下等于输出缩放倍数，XWayland 拉伸模式
// 下等于 1。尺寸缺失时回退 1；结果钳制在 [0.25, 8] 防御异常值。
inline double RootScaleFactor(int rootW, int rootH, int logicalW,
                              int logicalH) {
    if (rootW <= 0 || rootH <= 0 || logicalW <= 0 || logicalH <= 0)
        return 1.0;
    double f = (static_cast<double>(rootW) / logicalW +
                static_cast<double>(rootH) / logicalH) *
               0.5;
    if (f < 0.25) f = 0.25;
    if (f > 8.0) f = 8.0;
    if (std::fabs(f - 1.0) < 0.01) return 1.0;
    return f;
}

// 逻辑光标矩形换算到 X11 根坐标（物理像素，四舍五入）。
inline CursorGeom PhysicalFromLogical(const CursorGeom& logical,
                                      double factor) {
    auto scaleCoord = [factor](int v) {
        return static_cast<int>(std::lround(v * factor));
    };
    CursorGeom out;
    out.x = scaleCoord(logical.x);
    out.y = scaleCoord(logical.y);
    out.w = logical.w > 0 ? scaleCoord(logical.w) : 0;
    out.h = logical.h > 0 ? scaleCoord(logical.h) : 0;
    return out;
}

// 候选窗窗口位置：优先放在光标矩形正下方，放不下则翻到正上方；
// 横向钳制在屏幕内。anchorTop/anchorH 为物理坐标的光标矩形。
inline void ClampWindowPos(int& x, int& y, int winW, int winH,
                           const ScreenRect& screen, int anchorX,
                           int anchorTop, int anchorH) {
    x = anchorX;
    const int belowY = anchorTop + anchorH;
    y = belowY;
    if (screen.w <= 0 || screen.h <= 0) return;
    if (x < screen.x) x = screen.x;
    if (x + winW > screen.x + screen.w) x = screen.x + screen.w - winW;
    if (x < screen.x) x = screen.x;
    if (y + winH > screen.y + screen.h) y = anchorTop - winH;
    if (y < screen.y) y = screen.y;
    if (y + winH > screen.y + screen.h) y = screen.y + screen.h - winH;
    if (y < screen.y) y = screen.y;
}

// 自绘候选窗：XCB override-redirect 窗口 + cairo/pango 渲染，取代
// classicui 的 XCB 窗口。它自己按上层给的物理坐标摆放，因此不受
// classicui 忽略前端 scaleFactor 的问题影响（"候选窗停在老地方"）。
// 无 X11 连接（纯 Wayland 无 XWayland）时 init() 返回 false，
// 调用方应回退到 classicui 的默认面板渲染。
class CandidateWindow {
public:
    struct Item {
        std::string label; // 数字选词标签，如 "1"
        std::string text;  // 候选词本身
    };
    struct State {
        std::string preedit; // 顶部预编辑行，可空
        std::vector<Item> items;
        int highlighted = -1; // 高亮候选下标，-1 表示无
        bool hasPrev = false;
        bool hasNext = false;
    };
    using SelectCallback = std::function<void(int index)>;
    using PageCallback = std::function<void(bool next)>;

    CandidateWindow();
    ~CandidateWindow();
    CandidateWindow(const CandidateWindow&) = delete;
    CandidateWindow& operator=(const CandidateWindow&) = delete;

    void setCallbacks(SelectCallback onSelect, PageCallback onPage);

    // 懒初始化 XCB 连接与事件监听（须在 Fcitx 事件循环线程调用）。
    // 失败只尝试一次，之后 available() 恒 false，调用方走 classicui。
    bool init(fcitx::EventLoop* loop);
    bool available() const { return conn_ != nullptr; }
    bool visible() const { return visible_; }

    // X11 根窗口矩形（物理坐标），连接失败时全零。
    ScreenRect rootRect() const;

    // 为某输入上下文算“逻辑坐标 → X11 根坐标”系数：
    // - 非 Wayland 前端：光标矩形本就是根坐标，系数 1；
    // - Wayland 前端：用自有 wl_display 连接查各输出逻辑总尺寸，
    //   系数 = 根尺寸 / 逻辑总尺寸（原生缩放下即输出缩放倍数）；
    // - 查询失败：回退到该上下文的 scaleFactor。
    double rootFactorFor(const std::string& frontend, double icScale,
                         int logicalX, int logicalY);

    // 渲染缩放（窗口物理像素 ÷ 逻辑像素），与位置系数独立：
    // - Wayland 会话（能查到输出）：与位置系数同源（原生模式为输出
    //   缩放倍数，拉伸模式为 1 由合成器放大）；
    // - X11 会话：RandR DPI 缩放，查不到回退 1。
    // 注：XIM 前端在 XWayland 原生模式下位置系数是 1（矩形已是根坐标），
    // 若渲染也用 1，窗口会按逻辑像素画在物理根上而显得太小。
    double renderScaleFor(const std::string& frontend, double icScale,
                          int logicalX, int logicalY);

    // 显示/刷新：state 为最新面板快照，physAnchor 为已换算的物理
    // 光标矩形，renderScale 为渲染缩放（与 rootFactor 一致）。
    void show(const State& state, const CursorGeom& physAnchor,
              double renderScale);
    void hide();

    // 测试钩子：逻辑尺寸测量结果（逻辑像素），未显示时为 0。
    int logicalWidth() const { return logicalW_; }
    int logicalHeight() const { return logicalH_; }

    // Wayland 输出信息（内部缓存用，公开仅为实现文件访问方便）。
    struct WlOutputInfo {
        int x = 0, y = 0;         // 逻辑全局位置
        int modeW = 0, modeH = 0; // 物理模式尺寸
        int scaleInt = 1;         // wl_output.scale
        unsigned int prefScale256 = 0; // 预留（分数缩放，当前未用）
        bool hasMode = false;
    };

private:
    void* conn_ = nullptr; // xcb_connection_t*
    void* loop_ = nullptr; // fcitx::EventLoop*（init 后借用，不拥有）
    unsigned int window_ = 0; // xcb_window_t
    unsigned int gc_ = 0;     // xcb_gcontext_t（put_image 需要）
    int depth_ = 0;
    int rootW_ = 0;
    int rootH_ = 0;
    bool triedInit_ = false;
    bool visible_ = false;

    State state_;
    double renderScale_ = 1.0;
    int logicalW_ = 0;
    int logicalH_ = 0;
    int physW_ = 0;
    int physH_ = 0;
    int hoverIndex_ = -1;

    // 命中区域（逻辑坐标）：候选格、上一页/下一页按钮。
    struct HitRect {
        int x = 0, y = 0, w = 0, h = 0;
        int index = -1; // >=0 候选下标；-2 上一页；-3 下一页
    };
    std::vector<HitRect> hits_;

    SelectCallback onSelect_;
    PageCallback onPage_;
    std::unique_ptr<fcitx::EventSourceIO> ioSource_;

    bool drainEvents();
    void handleButtonPress(int detail, int physX, int physY);
    void handleMotion(int physX, int physY);
    void repaint();
    void computeLayout();
    int hitTest(int logicalX, int logicalY) const;

    // computeLayout 产出的度量缓存（逻辑像素），repaint 直接使用。
    std::vector<int> itemLabelW_;
    std::vector<int> itemTextW_;
    std::vector<int> cellX_;
    int preeditW_ = 0;
    int preeditH_ = 0;
    int preeditRowH_ = 0;
    int candRowH_ = 0;
    int candRowY_ = 0;

    // Wayland 输出缓存（避免每次按键都连接查询）。
    std::vector<WlOutputInfo> wlOutputs_;
    bool wlOutputsTried_ = false;
    bool queryWlOutputs(std::vector<WlOutputInfo>& out);
    void refreshWlOutputsIfNeeded(int logicalX, int logicalY);
    // 输出逻辑总尺寸 -> 根尺寸系数；查不到输出时返回 false。
    bool waylandRootFactor(double icScale, double& outFactor) const;
    // X11 RandR DPI 缩放（缓存一次），失败回退 1。
    double dpiScaleAt(int physX, int physY);
    bool dpiScaleTried_ = false;
    double dpiScaleCache_ = 1.0;
};

} // namespace xiaoxiong_ubuntu
