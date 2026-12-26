#pragma once

#include "core/config.hpp"

#include <algorithm>
#include <cairo/cairo.h>
#include <cmath>
#include <numbers>
#include <pango/pangocairo.h>
#include <string>

namespace tabmgr::rdraw {

inline constexpr double kPi = std::numbers::pi;

// Линейно интерполирует два цвета RGBA по коэффициенту t в [0, 1].
inline Color lerpColor(const Color& a, const Color& b, double t) {
    t = std::max(0.0, std::min(1.0, t));
    return Color{
        a.r + (b.r - a.r) * t,
        a.g + (b.g - a.g) * t,
        a.b + (b.b - a.b) * t,
        a.a + (b.a - a.a) * t,
    };
}

// Устанавливает цвет Cairo с дополнительным множителем прозрачности.
inline void setColor(cairo_t* cr, const Color& c, double opacity_mul = 1.0) {
    cairo_set_source_rgba(cr, c.r, c.g, c.b, c.a * opacity_mul);
}

// Строит контур прямоугольника со скруглёнными углами в Cairo.
inline void roundedRectPath(cairo_t* cr, double x, double y, double w, double h, double r) {
    r = std::max(0.0, std::min(r, std::min(w, h) / 2.0));
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -kPi / 2.0, 0.0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0.0, kPi / 2.0);
    cairo_arc(cr, x + r, y + h - r, r, kPi / 2.0, kPi);
    cairo_arc(cr, x + r, y + r, r, kPi, 3.0 * kPi / 2.0);
    cairo_close_path(cr);
}

// Рисует одну строку текста через PangoCairo с многоточием при переполнении ширины.
// Возвращает высоту отрендеренной строки в пикселях.
inline int drawEllipsizedLine(
    cairo_t* cr,
    const std::string& text,
    const std::string& font_family,
    double font_size,
    bool bold,
    int x,
    int y,
    int max_w,
    const Color& color,
    double opacity_mul) {
    if (text.empty() || max_w <= 4) return 0;

    PangoLayout* layout = pango_cairo_create_layout(cr);
    PangoFontDescription* desc = pango_font_description_new();
    pango_font_description_set_family(desc, font_family.c_str());
    double safe_fs = std::isfinite(font_size) ? std::max(4.0, std::min(128.0, font_size)) : 12.0;
    pango_font_description_set_absolute_size(desc, safe_fs * PANGO_SCALE);
    if (bold) pango_font_description_set_weight(desc, PANGO_WEIGHT_BOLD);

    pango_layout_set_font_description(layout, desc);
    pango_layout_set_text(layout, text.c_str(), -1);
    pango_layout_set_width(layout, max_w * PANGO_SCALE);
    pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
    pango_layout_set_single_paragraph_mode(layout, TRUE);

    int tw = 0, th = 0;
    pango_layout_get_pixel_size(layout, &tw, &th);

    setColor(cr, color, opacity_mul);
    cairo_move_to(cr, x, y);
    pango_cairo_show_layout(cr, layout);

    pango_font_description_free(desc);
    g_object_unref(layout);
    return th;
}

} // namespace tabmgr::rdraw
