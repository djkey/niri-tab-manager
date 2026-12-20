#pragma once

#include "config.hpp"
#include "icon_cache.hpp"
#include "input.hpp"
#include "layout.hpp"

#include <cairo/cairo.h>

namespace tabmgr {

class Renderer {
public:
    explicit Renderer(IconCache& icons);

    void render(
        cairo_t* cr,
        const MapLayout& layout,
        const InputController& input,
        const Config& cfg);

private:
    void drawScrim(cairo_t* cr, const MapLayout& layout, const ThemeConfig& theme);
    void drawViewportSegments(cairo_t* cr, const MapLayout& layout, const Config& cfg);
    void drawNewWsSlot(cairo_t* cr, const WorkspaceRow& row, const MapLayout& layout, const Config& cfg, bool hovered);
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
};

} // namespace tabmgr
