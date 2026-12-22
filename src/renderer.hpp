#pragma once

#include "config.hpp"
#include "icon_cache.hpp"
#include "input.hpp"
#include "layout.hpp"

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
        const InputController& input,
        const Config& cfg);

private:
    cairo_surface_t* getRadialIconMask(RadialAction act, bool alt_variant, int px);
    void drawRadialIcon(cairo_t* cr, RadialAction act, double cx, double cy, double r, const Color& col, bool alt_variant);
    void drawScrim(cairo_t* cr, const MapLayout& layout, const ThemeConfig& theme);
    void drawViewportSegments(cairo_t* cr, const MapLayout& layout, const Config& cfg);
    void drawNewWsSlot(cairo_t* cr, const WorkspaceRow& row, const MapLayout& layout, const Config& cfg, bool hovered);
    void drawRadialMenu(cairo_t* cr, const RadialMenu& menu, const Config& cfg);
    void drawRadialCenterText(cairo_t* cr, double cx, double cy, const std::string& text, const Config& cfg);
    void drawColorWheel(cairo_t* cr, const RadialMenu& menu, const Config& cfg);
    void drawSizeDial(cairo_t* cr, const RadialMenu& menu, const Config& cfg);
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
