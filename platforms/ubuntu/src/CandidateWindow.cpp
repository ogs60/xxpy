#include "CandidateWindow.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <memory>
#include <utility>

#include <cairo.h>
#include <pango/pangocairo.h>
#include <wayland-client.h>
#include <xcb/randr.h>
#include <xcb/xcb.h>

#include <fcitx-utils/event.h>
#include <fcitx-utils/eventloopinterface.h>

namespace xiaoxiong_ubuntu {
namespace {

struct OutputCollector {
    std::deque<CandidateWindow::WlOutputInfo> outputs;
};

using WlInfo = CandidateWindow::WlOutputInfo;

void outputGeometry(void* data, wl_output*, int32_t x, int32_t y, int32_t,
                    int32_t, int32_t, const char*, const char*, int32_t) {
    static_cast<WlInfo*>(data)->x = x;
    static_cast<WlInfo*>(data)->y = y;
}

void outputMode(void* data, wl_output*, uint32_t flags, int32_t width,
                int32_t height, int32_t) {
    auto* info = static_cast<WlInfo*>(data);
    if (flags & WL_OUTPUT_MODE_CURRENT) {
        info->modeW = width;
        info->modeH = height;
        info->hasMode = true;
    }
}

void outputDone(void*, wl_output*) {}

void outputScale(void* data, wl_output*, int32_t factor) {
    if (factor > 0) static_cast<WlInfo*>(data)->scaleInt = factor;
}

const wl_output_listener kOutputListener = {
    .geometry = outputGeometry,
    .mode = outputMode,
    .done = outputDone,
    .scale = outputScale,
    .name = nullptr,
    .description = nullptr,
};

void registryGlobal(void* data, wl_registry* registry, uint32_t name,
                    const char* iface, uint32_t version) {
    auto* c = static_cast<OutputCollector*>(data);
    if (std::strcmp(iface, wl_output_interface.name) == 0) {
        uint32_t bound = std::min<uint32_t>(version, 2);
        auto* out = static_cast<wl_output*>(wl_registry_bind(
            registry, name, &wl_output_interface, bound));
        if (!out) return;
        c->outputs.push_back(WlInfo{});
        wl_output_add_listener(out, &kOutputListener, &c->outputs.back());
        // 绑定对象随连接销毁一并回收；输出条目以 deque 保持指针稳定。
    }
}

void registryGlobalRemove(void*, wl_registry*, uint32_t) {}

const wl_registry_listener kRegistryListener = {
    .global = registryGlobal,
    .global_remove = registryGlobalRemove,
};

// 逻辑像素度量工具：统计一行文本的像素宽高（逻辑坐标）。
struct TextMeasure {
    cairo_t* cr = nullptr;
    PangoContext* ctx = nullptr;
    PangoFontDescription* font = nullptr;

    bool init() {
        cairo_surface_t* surface =
            cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
        if (!surface) return false;
        cr = cairo_create(surface);
        cairo_surface_destroy(surface);
        if (!cr) return false;
        ctx = pango_cairo_create_context(cr);
        font = pango_font_description_from_string("Sans 14");
        if (!ctx || !font) {
            cleanup();
            return false;
        }
        return true;
    }
    void cleanup() {
        if (font) pango_font_description_free(font);
        if (ctx) g_object_unref(ctx);
        if (cr) cairo_destroy(cr);
        font = nullptr;
        ctx = nullptr;
        cr = nullptr;
    }
    ~TextMeasure() { cleanup(); }

    // 返回 {宽, 高}（逻辑像素）；空文本为 {0,0}。
    std::pair<int, int> measure(const std::string& text) {
        if (text.empty() || !ctx) return {0, 0};
        PangoLayout* layout = pango_layout_new(ctx);
        pango_layout_set_font_description(layout, font);
        pango_layout_set_text(layout, text.c_str(), -1);
        PangoRectangle ink;
        PangoRectangle logical;
        pango_layout_get_pixel_extents(layout, &ink, &logical);
        int w = logical.width;
        int h = logical.height;
        g_object_unref(layout);
        return {w, h};
    }

    PangoLayout* makeLayout(const std::string& text) {
        PangoLayout* layout = pango_layout_new(ctx);
        pango_layout_set_font_description(layout, font);
        pango_layout_set_text(layout, text.c_str(), -1);
        return layout;
    }
};

constexpr int kPadX = 7;
constexpr int kPadY = 6;
constexpr int kBorder = 1;
constexpr int kLabelGap = 3;
constexpr int kPageZoneW = 18;
constexpr int kMinWidth = 100;

} // namespace

CandidateWindow::CandidateWindow() = default;

CandidateWindow::~CandidateWindow() {
    ioSource_.reset();
    if (conn_) {
        auto* conn = static_cast<xcb_connection_t*>(conn_);
        if (gc_) xcb_free_gc(conn, gc_);
        if (window_) xcb_destroy_window(conn, window_);
        xcb_disconnect(conn);
        conn_ = nullptr;
    }
}

void CandidateWindow::setCallbacks(SelectCallback onSelect,
                                   PageCallback onPage) {
    onSelect_ = std::move(onSelect);
    onPage_ = std::move(onPage);
}

bool CandidateWindow::init(fcitx::EventLoop* loop) {
    if (triedInit_) return available();
    triedInit_ = true;
    loop_ = loop;
    if (!loop) return false;

    int screenNum = 0;
    auto* conn = xcb_connect(nullptr, &screenNum);
    if (!conn || xcb_connection_has_error(conn)) {
        if (conn) xcb_disconnect(conn);
        return false;
    }
    conn_ = conn;
    // 按连接参数取目标屏幕（xcb_aux 的 xcb_screen_of_display 需额外库，这里直接迭代 setup）。
    xcb_screen_t* screen = nullptr;
    {
        auto* setup = xcb_get_setup(conn);
        if (screenNum >= 0 &&
            screenNum < xcb_setup_roots_length(setup)) {
            auto it = xcb_setup_roots_iterator(setup);
            for (int i = 0; i < screenNum; ++i)
                xcb_screen_next(&it);
            screen = it.data;
        }
    }
    if (!screen) {
        xcb_disconnect(conn);
        conn_ = nullptr;
        return false;
    }
    depth_ = screen->root_depth;

    auto geometryCookie = xcb_get_geometry(conn, screen->root);
    auto* geometry =
        xcb_get_geometry_reply(conn, geometryCookie, nullptr);
    if (geometry) {
        rootW_ = geometry->width;
        rootH_ = geometry->height;
        free(geometry);
    }

    window_ = xcb_generate_id(conn);
    const uint32_t mask = XCB_CW_OVERRIDE_REDIRECT | XCB_CW_EVENT_MASK |
                          XCB_CW_BACK_PIXEL;
    // 值数组必须按位序排列：back_pixel(bit1) → override_redirect(bit9) →
    // event_mask(bit11)。
    const uint32_t values[] = {
        screen->white_pixel,                       // back-pixel
        1,                                         // override-redirect
        XCB_EVENT_MASK_BUTTON_PRESS | XCB_EVENT_MASK_BUTTON_RELEASE |
            XCB_EVENT_MASK_POINTER_MOTION | XCB_EVENT_MASK_EXPOSURE |
            XCB_EVENT_MASK_LEAVE_WINDOW,           // event-mask
    };
    xcb_create_window(conn, depth_, window_, screen->root, 0, 0, 10, 10, 0,
                      XCB_WINDOW_CLASS_INPUT_OUTPUT, screen->root_visual,
                      mask, values);
    gc_ = xcb_generate_id(conn);
    xcb_create_gc(conn, gc_, window_, 0, nullptr);
    // 设置窗口名便于调试与测试识别（classicui 窗口名为 "Fcitx5 Input Window"）。
    const char* kWindowName = "XiaoXiong Candidate";
    xcb_change_property(conn, XCB_PROP_MODE_REPLACE, window_, XCB_ATOM_WM_NAME,
                        XCB_ATOM_STRING, 8, std::strlen(kWindowName),
                        kWindowName);

    ioSource_ = loop->addIOEvent(
        xcb_get_file_descriptor(conn), fcitx::IOEventFlag::In,
        [this](fcitx::EventSourceIO*, int, fcitx::IOEventFlags) {
            drainEvents();
            return true;
        });
    xcb_flush(conn);
    return true;
}

ScreenRect CandidateWindow::rootRect() const {
    return ScreenRect{0, 0, rootW_, rootH_};
}

bool CandidateWindow::queryWlOutputs(std::vector<WlOutputInfo>& out) {
    out.clear();
    const char* displayName = std::getenv("WAYLAND_DISPLAY");
    if (!displayName || !displayName[0]) return false;
    wl_display* display = wl_display_connect(nullptr);
    if (!display) return false;

    OutputCollector collector;
    wl_registry* registry = wl_display_get_registry(display);
    wl_registry_add_listener(registry, &kRegistryListener, &collector);
    wl_display_roundtrip(display);
    wl_display_roundtrip(display);
    wl_registry_destroy(registry);
    wl_display_disconnect(display);

    for (auto& info : collector.outputs) {
        if (info.hasMode && info.modeW > 0 && info.modeH > 0)
            out.push_back(info);
    }
    // 输出对象随连接断开销毁，collector 中的条目已拷贝完毕。
    return !out.empty();
}

void CandidateWindow::refreshWlOutputsIfNeeded(int logicalX, int logicalY) {
    if (!wlOutputsTried_) {
        wlOutputsTried_ = true;
        queryWlOutputs(wlOutputs_);
        return;
    }
    // 焦点跑到所有已知输出之外（热插拔/布局变化）时重新查询一次。
    for (const auto& o : wlOutputs_) {
        double lw = o.scaleInt > 0 ? static_cast<double>(o.modeW) / o.scaleInt
                                   : o.modeW;
        double lh = o.scaleInt > 0 ? static_cast<double>(o.modeH) / o.scaleInt
                                   : o.modeH;
        if (logicalX >= o.x && logicalX < o.x + lw && logicalY >= o.y &&
            logicalY < o.y + lh)
            return;
    }
    std::vector<WlOutputInfo> fresh;
    if (queryWlOutputs(fresh)) wlOutputs_ = std::move(fresh);
}

bool CandidateWindow::waylandRootFactor(double icScale,
                                        double& outFactor) const {
    if (wlOutputs_.empty() || rootW_ <= 0 || rootH_ <= 0) return false;

    // 各输出逻辑尺寸 = 物理模式尺寸 ÷ 缩放倍数：优先该上下文
    // 的 scaleFactor（分数缩放精确值），没有则用 wl_output.scale。
    double minX = 0, minY = 0, maxX = 0, maxY = 0;
    bool first = true;
    for (const auto& o : wlOutputs_) {
        const double s = (icScale > 1.01 && icScale <= 8.0)
                             ? icScale
                             : static_cast<double>(std::max(1, o.scaleInt));
        double lw = static_cast<double>(o.modeW) / s;
        double lh = static_cast<double>(o.modeH) / s;
        if (first) {
            minX = o.x;
            minY = o.y;
            maxX = o.x + lw;
            maxY = o.y + lh;
            first = false;
        } else {
            minX = std::min(minX, static_cast<double>(o.x));
            minY = std::min(minY, static_cast<double>(o.y));
            maxX = std::max(maxX, o.x + lw);
            maxY = std::max(maxY, o.y + lh);
        }
    }
    int totalW = static_cast<int>(std::lround(maxX - minX));
    int totalH = static_cast<int>(std::lround(maxY - minY));
    if (totalW <= 0 || totalH <= 0) return false;
    outFactor = RootScaleFactor(rootW_, rootH_, totalW, totalH);
    return true;
}

double CandidateWindow::rootFactorFor(const std::string& frontend,
                                      double icScale, int logicalX,
                                      int logicalY) {
    // XIM/IBus 等前端上报的光标矩形已是 X11 根坐标，无需换算。
    if (frontend != "waylandim") return 1.0;
    refreshWlOutputsIfNeeded(logicalX, logicalY);
    const double fallback = icScale > 0 ? icScale : 1.0;
    double factor = 1.0;
    if (!waylandRootFactor(icScale, factor)) return fallback;
    return factor;
}

double CandidateWindow::renderScaleFor(const std::string& frontend,
                                       double icScale, int logicalX,
                                       int logicalY) {
    // Wayland 会话（查得到输出）：渲染缩放与根系数同源。XIM 前端在
    // XWayland 原生模式下位置系数是 1，但字号仍须乘输出缩放，否则
    // 窗口按逻辑像素画在物理根上显得太小（截图反馈）。
    refreshWlOutputsIfNeeded(logicalX, logicalY);
    double factor = 1.0;
    if (waylandRootFactor(icScale, factor)) return factor;
    if (frontend == "waylandim") return icScale > 0 ? icScale : 1.0;
    if (icScale > 1.05) return icScale;
    // X11 会话：按 RandR DPI 推算（Xvfb 等无 mm 信息时回退 1）。
    return dpiScaleAt(logicalX, logicalY);
}

double CandidateWindow::dpiScaleAt(int physX, int physY) {
    if (dpiScaleTried_) return dpiScaleCache_;
    dpiScaleTried_ = true;
    if (!conn_) return 1.0;
    auto* conn = static_cast<xcb_connection_t*>(conn_);
    auto* setup = xcb_get_setup(conn);
    auto it = xcb_setup_roots_iterator(setup);
    if (it.index < 0) return 1.0;
    xcb_window_t root = it.data->root;

    auto resCookie = xcb_randr_get_screen_resources_current(conn, root);
    auto* res = xcb_randr_get_screen_resources_current_reply(
        conn, resCookie, nullptr);
    if (!res) return 1.0;
    xcb_randr_crtc_t* crtcs = xcb_randr_get_screen_resources_current_crtcs(res);
    int numCrtcs = xcb_randr_get_screen_resources_current_crtcs_length(res);

    xcb_randr_output_t* outputs =
        xcb_randr_get_screen_resources_current_outputs(res);
    int numOutputs =
        xcb_randr_get_screen_resources_current_outputs_length(res);

    double chosen = 0.0;
    for (int i = 0; i < numCrtcs; ++i) {
        auto infoCookie = xcb_randr_get_crtc_info(conn, crtcs[i], 0);
        auto* info =
            xcb_randr_get_crtc_info_reply(conn, infoCookie, nullptr);
        if (!info) continue;
        // 毫米尺寸在 output 信息里，按 crtc 句柄匹配。
        int mmW = 0, mmH = 0;
        for (int j = 0; j < numOutputs; ++j) {
            auto outCookie =
                xcb_randr_get_output_info(conn, outputs[j], 0);
            auto* outInfo = xcb_randr_get_output_info_reply(
                conn, outCookie, nullptr);
            if (outInfo && outInfo->crtc == crtcs[i] &&
                outInfo->mm_width > 0 && outInfo->mm_height > 0) {
                mmW = outInfo->mm_width;
                mmH = outInfo->mm_height;
            }
            free(outInfo);
        }
        if (mmW > 0 && mmH > 0 && info->width > 0 && info->height > 0) {
            double dpiW = 25.4 * static_cast<double>(info->width) / mmW;
            double dpiH = 25.4 * static_cast<double>(info->height) / mmH;
            double s = (dpiW + dpiH) * 0.5 / 96.0;
            bool contains = physX >= info->x &&
                            physX < info->x + static_cast<int>(info->width) &&
                            physY >= info->y &&
                            physY < info->y + static_cast<int>(info->height);
            if (contains)
                chosen = s;
            else if (chosen == 0.0)
                chosen = s;
        }
        free(info);
    }
    free(res);
    if (chosen < 1.05) return 1.0;
    if (chosen > 4.0) chosen = 4.0;
    dpiScaleCache_ = chosen;
    return dpiScaleCache_;
}


void CandidateWindow::computeLayout() {
    hits_.clear();
    itemLabelW_.clear();
    itemTextW_.clear();
    cellX_.clear();
    preeditW_ = 0;
    preeditH_ = 0;
    preeditRowH_ = 0;
    candRowH_ = 0;
    candRowY_ = 0;
    logicalW_ = 0;
    logicalH_ = 0;

    TextMeasure measure;
    if (!measure.init()) return;

    auto preeditSize = measure.measure(state_.preedit);
    preeditW_ = preeditSize.first;
    preeditH_ = preeditSize.second;
    if (!state_.preedit.empty())
        preeditRowH_ = preeditH_ + kPadY * 2;

    int textMaxH = 0;
    int cellsW = 0;
    for (const auto& item : state_.items) {
        auto labelSize = measure.measure(item.label);
        auto textSize = measure.measure(item.text);
        itemLabelW_.push_back(labelSize.first);
        itemTextW_.push_back(textSize.first);
        textMaxH = std::max({textMaxH, labelSize.second, textSize.second});
        cellsW += kPadX * 2 + labelSize.first + kLabelGap + textSize.first;
    }
    candRowH_ = textMaxH + kPadY * 2;
    candRowY_ = kBorder + preeditRowH_;

    const int pageZonesW = (state_.hasPrev ? kPageZoneW : 0) +
                           (state_.hasNext ? kPageZoneW : 0);
    const int preeditRowW =
        state_.preedit.empty() ? 0 : kPadX * 2 + preeditW_;
    int contentW = std::max(preeditRowW, cellsW + pageZonesW);
    logicalW_ = std::max(kMinWidth, contentW + kBorder * 2);
    logicalH_ = kBorder * 2 + preeditRowH_ + candRowH_;

    int x = kBorder + (state_.hasPrev ? kPageZoneW : 0);
    if (state_.hasPrev) {
        hits_.push_back(HitRect{kBorder, candRowY_, kPageZoneW, candRowH_, -2});
    }
    for (size_t i = 0; i < state_.items.size(); ++i) {
        int cellW = kPadX * 2 + itemLabelW_[i] + kLabelGap + itemTextW_[i];
        cellX_.push_back(x);
        hits_.push_back(HitRect{x, candRowY_, cellW, candRowH_,
                                static_cast<int>(i)});
        x += cellW;
    }
    if (state_.hasNext) {
        hits_.push_back(
            HitRect{x, candRowY_, kPageZoneW, candRowH_, -3});
    }
}

int CandidateWindow::hitTest(int logicalX, int logicalY) const {
    for (const auto& hit : hits_) {
        if (logicalX >= hit.x && logicalX < hit.x + hit.w &&
            logicalY >= hit.y && logicalY < hit.y + hit.h)
            return hit.index;
    }
    return -1;
}

void CandidateWindow::repaint() {
    if (!conn_ || !window_ || physW_ <= 0 || physH_ <= 0) return;
    auto* conn = static_cast<xcb_connection_t*>(conn_);

    // 按物理尺寸建画布，度量得到的逻辑尺寸通过缩放绘制。
    cairo_surface_t* surface =
        cairo_image_surface_create(CAIRO_FORMAT_ARGB32, physW_, physH_);
    if (!surface) return;
    cairo_t* cr = cairo_create(surface);
    PangoContext* pangoCtx = pango_cairo_create_context(cr);
    PangoFontDescription* font = pango_font_description_from_string("Sans 14");
    if (!cr || !pangoCtx || !font) {
        if (font) pango_font_description_free(font);
        if (pangoCtx) g_object_unref(pangoCtx);
        if (cr) cairo_destroy(cr);
        cairo_surface_destroy(surface);
        return;
    }
    cairo_scale(cr, renderScale_, renderScale_);

    // 背景与边框（小熊搜狗风主题色）。
    cairo_set_source_rgb(cr, 1.0, 1.0, 1.0);
    cairo_paint(cr);
    cairo_set_source_rgb(cr, 0xd9 / 255.0, 0xd9 / 255.0, 0xd9 / 255.0);
    cairo_set_line_width(cr, 1.0);
    cairo_rectangle(cr, 0.5, 0.5, logicalW_ - 1.0, logicalH_ - 1.0);
    cairo_stroke(cr);

    auto drawText = [&](cairo_t* c, const std::string& text, double x,
                        double y, double r, double g, double b) {
        if (text.empty()) return;
        PangoLayout* layout = pango_layout_new(pangoCtx);
        pango_layout_set_font_description(layout, font);
        pango_layout_set_text(layout, text.c_str(), -1);
        cairo_set_source_rgb(c, r, g, b);
        cairo_move_to(c, x, y);
        pango_cairo_show_layout(c, layout);
        g_object_unref(layout);
    };

    // 预编辑行。
    if (!state_.preedit.empty()) {
        drawText(cr, state_.preedit, kBorder + kPadX, kBorder + kPadY,
                 0x33 / 255.0, 0x33 / 255.0, 0x33 / 255.0);
    }

    // 候选行。
    const int active = hoverIndex_ >= 0 ? hoverIndex_ : state_.highlighted;
    for (size_t i = 0; i < state_.items.size() && i < cellX_.size(); ++i) {
        const bool isActive = static_cast<int>(i) == active;
        const int cellW =
            kPadX * 2 + itemLabelW_[i] + kLabelGap + itemTextW_[i];
        if (isActive) {
            cairo_set_source_rgb(cr, 1.0, 0xf0 / 255.0, 0xee / 255.0);
            cairo_rectangle(cr, cellX_[i] + 1, candRowY_ + 1, cellW - 2,
                            candRowH_ - 2);
            cairo_fill(cr);
        }
        const double tx = cellX_[i] + kPadX;
        const double ty = candRowY_ + kPadY;
        const double nr = 0x33 / 255.0, ng = 0x33 / 255.0, nb = 0x33 / 255.0;
        const double lr = isActive ? 0xe6 / 255.0 : 0x99 / 255.0;
        const double lg = isActive ? 0.0 : 0x99 / 255.0;
        const double lb = isActive ? 0x12 / 255.0 : 0x99 / 255.0;
        drawText(cr, state_.items[i].label, tx, ty, lr, lg, lb);
        drawText(cr, state_.items[i].text,
                 tx + itemLabelW_[i] + kLabelGap, ty,
                 isActive ? lr : nr, isActive ? lg : ng,
                 isActive ? lb : nb);
    }

    // 翻页箭头。
    auto drawPageArrow = [&](const HitRect& hit, const char* glyph) {
        const double cx = hit.x + hit.w / 2.0;
        const double cy = candRowY_ + kPadY;
        drawText(cr, glyph, cx - 4, cy, 0x88 / 255.0, 0x88 / 255.0,
                 0x88 / 255.0);
    };
    for (const auto& hit : hits_) {
        if (hit.index == -2) drawPageArrow(hit, "‹");
        if (hit.index == -3) drawPageArrow(hit, "›");
    }

    cairo_surface_flush(surface);
    const int stride = cairo_image_surface_get_stride(surface);
    unsigned char* data = cairo_image_surface_get_data(surface);

    // xcb_put_image 要求行紧密排列；ARGB32 步幅通常恰为 4*width。
    std::vector<unsigned char> packed;
    const unsigned char* payload = data;
    uint32_t payloadLen = static_cast<uint32_t>(stride) *
                          static_cast<uint32_t>(std::max(0, physH_));
    if (stride != physW_ * 4) {
        packed.resize(static_cast<size_t>(physW_ * 4) *
                      static_cast<size_t>(physH_));
        for (int row = 0; row < physH_; ++row) {
            std::memcpy(packed.data() + static_cast<size_t>(row) * physW_ * 4,
                        data + static_cast<size_t>(row) * stride,
                        static_cast<size_t>(physW_ * 4));
        }
        payload = packed.data();
        payloadLen = static_cast<uint32_t>(packed.size());
    }
    xcb_put_image(conn, XCB_IMAGE_FORMAT_Z_PIXMAP, window_, gc_, physW_, physH_,
                  0, 0, 0, static_cast<uint8_t>(depth_), payloadLen, payload);
    xcb_flush(conn);

    pango_font_description_free(font);
    g_object_unref(pangoCtx);
    cairo_destroy(cr);
    cairo_surface_destroy(surface);
}

void CandidateWindow::show(const State& state, const CursorGeom& physAnchor,
                           double renderScale) {
    if (!conn_ || !window_ || state.items.empty()) {
        hide();
        return;
    }
    auto* conn = static_cast<xcb_connection_t*>(conn_);
    state_ = state;
    renderScale_ = renderScale > 0 ? renderScale : 1.0;
    hoverIndex_ = -1;
    computeLayout();
    if (logicalW_ <= 0 || logicalH_ <= 0) {
        hide();
        return;
    }
    physW_ = std::max(1, static_cast<int>(std::lround(logicalW_ * renderScale_)));
    physH_ = std::max(1, static_cast<int>(std::lround(logicalH_ * renderScale_)));

    int x = physAnchor.x;
    int y = physAnchor.y;
    ClampWindowPos(x, y, physW_, physH_, rootRect(), physAnchor.x,
                   physAnchor.y, physAnchor.h);

    const uint32_t mask = XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y |
                          XCB_CONFIG_WINDOW_WIDTH | XCB_CONFIG_WINDOW_HEIGHT;
    const uint32_t values[] = {static_cast<uint32_t>(x),
                               static_cast<uint32_t>(y),
                               static_cast<uint32_t>(physW_),
                               static_cast<uint32_t>(physH_)};
    xcb_configure_window(conn, window_, mask, values);
    if (!visible_) {
        xcb_map_window(conn, window_);
        visible_ = true;
    }
    repaint();
}

void CandidateWindow::hide() {
    if (!conn_ || !window_) return;
    if (visible_) {
        auto* conn = static_cast<xcb_connection_t*>(conn_);
        xcb_unmap_window(conn, window_);
        xcb_flush(conn);
        visible_ = false;
    }
    hoverIndex_ = -1;
}

void CandidateWindow::handleButtonPress(int detail, int physX, int physY) {
    const int logicalX =
        static_cast<int>(physX / (renderScale_ > 0 ? renderScale_ : 1.0));
    const int logicalY =
        static_cast<int>(physY / (renderScale_ > 0 ? renderScale_ : 1.0));
    if (detail == 4) { // 滚轮上：上一页
        if (onPage_) onPage_(false);
        return;
    }
    if (detail == 5) { // 滚轮下：下一页
        if (onPage_) onPage_(true);
        return;
    }
    if (detail != 1) return;
    const int hit = hitTest(logicalX, logicalY);
    if (hit == -2) {
        if (onPage_) onPage_(false);
    } else if (hit == -3) {
        if (onPage_) onPage_(true);
    } else if (hit >= 0) {
        if (onSelect_) onSelect_(hit);
    }
}

void CandidateWindow::handleMotion(int physX, int physY) {
    const int logicalX =
        static_cast<int>(physX / (renderScale_ > 0 ? renderScale_ : 1.0));
    const int logicalY =
        static_cast<int>(physY / (renderScale_ > 0 ? renderScale_ : 1.0));
    const int hit = hitTest(logicalX, logicalY);
    const int hover = hit >= 0 ? hit : -1;
    if (hover != hoverIndex_) {
        hoverIndex_ = hover;
        if (visible_) repaint();
    }
}

bool CandidateWindow::drainEvents() {
    if (!conn_) return true;
    auto* conn = static_cast<xcb_connection_t*>(conn_);
    while (xcb_generic_event_t* event = xcb_poll_for_event(conn)) {
        const uint8_t type = event->response_type & ~0x80;
        switch (type) {
        case XCB_BUTTON_PRESS: {
            auto* press =
                reinterpret_cast<xcb_button_press_event_t*>(event);
            if (press->event == window_)
                handleButtonPress(press->detail, press->event_x,
                                  press->event_y);
            break;
        }
        case XCB_MOTION_NOTIFY: {
            auto* motion = reinterpret_cast<xcb_motion_notify_event_t*>(event);
            if (motion->event == window_)
                handleMotion(motion->event_x, motion->event_y);
            break;
        }
        case XCB_LEAVE_NOTIFY: {
            hoverIndex_ = -1;
            if (visible_) repaint();
            break;
        }
        case XCB_EXPOSE: {
            if (visible_) repaint();
            break;
        }
        default:
            break;
        }
        free(event);
    }
    xcb_flush(conn);
    return true;
}

} // namespace xiaoxiong_ubuntu
