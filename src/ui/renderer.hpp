#pragma once

#include "core/config.hpp"
#include "ui/icon_cache.hpp"
#include "model/layout.hpp"
#include "input/render_view.hpp"

#include <cairo/cairo.h>
#include <unordered_map>

namespace tabmgr {

class Renderer {
public:
    explicit Renderer(IconCache& icons);
    ~Renderer();

    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    void render(
        cairo_t* cr,
        const MapLayout& layout,
        const std::vector<WindowCard>& windows,
        const RenderView& view,
        const Config& cfg);
    // Прогревает fontconfig/Pango и маски SVG-иконок кругового меню при старте демона.
    void warmup(const Config& cfg);

private:
    cairo_surface_t* getActionIconMask(MenuAction act, bool alt_variant, int px);
    void drawActionIcon(cairo_t* cr, MenuAction act, double cx, double cy, double r, const Color& col, bool alt_variant);
    void drawScrim(cairo_t* cr, const MapLayout& layout, const ThemeConfig& theme);
    void drawViewportSegments(cairo_t* cr, const MapLayout& layout, const Config& cfg);
    void drawNewWsSlot(cairo_t* cr, const WorkspaceRow& row, const MapLayout& layout, const Config& cfg, double hover_t);
    void drawRadialMenu(cairo_t* cr, const RadialMenu& menu, const Config& cfg);
    void drawListMenu(cairo_t* cr, const ListMenu& menu, const Config& cfg);
    void drawRadialCenterText(cairo_t* cr, double cx, double cy, const std::string& text, const Config& cfg);
    void drawColorWheel(cairo_t* cr, const RadialMenu& menu, const Config& cfg);
    void drawSizeDial(cairo_t* cr, const RadialMenu& menu, const Config& cfg);
    void drawFloatSizeDial(cairo_t* cr, const RadialMenu& menu, const Config& cfg);
    void drawRadialRoot(cairo_t* cr, const RadialMenu& menu, const Config& cfg);
    void drawCard(
        cairo_t* cr,
        const WindowCard& card,
        int x,
        int y,
        int w,
        int h,
        double row_opacity,
        bool is_ghost,
        bool is_placeholder,
        const Config& cfg);

    IconCache& icons_;
    std::unordered_map<int, cairo_surface_t*> radial_icon_cache_;
};

} // namespace tabmgr
