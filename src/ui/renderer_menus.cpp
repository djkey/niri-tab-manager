#include "ui/renderer.hpp"
#include "ui/renderer_draw.hpp"

#include <algorithm>
#include <cmath>
#include <pango/pangocairo.h>

namespace tabmgr {

using rdraw::drawEllipsizedLine;
using rdraw::kPi;
using rdraw::roundedRectPath;
using rdraw::setColor;

// Рисует крупную подпись по центру кругового меню (название пункта, процент или "Reset"/"Full").
void Renderer::drawRadialCenterText(cairo_t* cr, double cx, double cy, const std::string& text, const Config& cfg) {
    if (text.empty()) return;
    PangoLayout* pl = pango_cairo_create_layout(cr);
    PangoFontDescription* desc = pango_font_description_new();
    pango_font_description_set_family(desc, cfg.theme.font_family.c_str());
    pango_font_description_set_absolute_size(desc, 13.0 * PANGO_SCALE);
    pango_font_description_set_weight(desc, PANGO_WEIGHT_BOLD);
    pango_layout_set_font_description(pl, desc);
    pango_layout_set_text(pl, text.c_str(), -1);
    int tw = 0, th = 0;
    pango_layout_get_pixel_size(pl, &tw, &th);
    setColor(cr, Color::hex("#f0f4ff"));
    cairo_move_to(cr, cx - tw / 2.0, cy - th / 2.0);
    pango_cairo_show_layout(cr, pl);
    pango_font_description_free(desc);
    g_object_unref(pl);
}

// Рисует 2-й уровень: непрерывное градиентное цветовое кольцо с кнопкой Reset сверху.
void Renderer::drawColorWheel(cairo_t* cr, const RadialMenu& menu, const Config& cfg) {
    const double cx = menu.centerX();
    const double cy = menu.centerY();
    const double r_in = RadialMenu::kInnerRadius;
    const double r_out = RadialMenu::kOuterRadius;
    const double r_mid = (r_in + r_out) / 2.0;

    const int steps = 180;
    const double gap_a0 = menu_const::kColorGapStartDeg * kPi / 180.0;
    const double gap_a1 = menu_const::kColorGapEndDeg * kPi / 180.0;

    // Рисуем градиент строго от gap_a1 (295°) по часовой стрелке до gap_a0 + 2π (245°),
    // чтобы оба края кольца заканчивались абсолютно симметрично относительно кнопки Reset.
    const double arc_start = gap_a1;
    const double arc_end = gap_a0 + 2.0 * kPi;
    for (int i = 0; i < steps; ++i) {
        double a0 = arc_start + static_cast<double>(i) * (arc_end - arc_start) / steps;
        double a1 = arc_start + static_cast<double>(i + 1) * (arc_end - arc_start) / steps;
        double draw_a1 = std::min(arc_end, a1 + 0.008);
        double deg = (a0 * 180.0 / kPi);
        while (deg >= 360.0) deg -= 360.0;

        Color c = RadialMenu::hsvToRgb(deg, menu_const::kColorSat, menu_const::kColorVal);
        c.a = 0.92;
        cairo_new_path(cr);
        cairo_arc(cr, cx, cy, r_out, a0, draw_a1);
        cairo_arc_negative(cr, cx, cy, r_in, draw_a1, a0);
        cairo_close_path(cr);
        setColor(cr, c);
        cairo_fill(cr);
    }

    cairo_save(cr);
    cairo_set_line_width(cr, 1.0);
    setColor(cr, Color::rgba(255, 255, 255, 0.20));
    cairo_new_path(cr);
    cairo_arc(cr, cx, cy, r_out, gap_a1, gap_a0 + 2.0 * kPi);
    cairo_stroke(cr);
    cairo_new_path(cr);
    cairo_arc(cr, cx, cy, r_in, gap_a1, gap_a0 + 2.0 * kPi);
    cairo_stroke(cr);
    cairo_restore(cr);

    // Кнопка Reset в верхнем разрыве (245°..295°)
    cairo_new_path(cr);
    cairo_arc(cr, cx, cy, r_out, gap_a0 + 0.04, gap_a1 - 0.04);
    cairo_arc_negative(cr, cx, cy, r_in, gap_a1 - 0.04, gap_a0 + 0.04);
    cairo_close_path(cr);
    setColor(cr, menu.colorOnReset() ? Color::rgba(60, 68, 86, 0.95) : Color::rgba(22, 25, 34, 0.90));
    cairo_fill_preserve(cr);
    cairo_set_line_width(cr, menu.colorOnReset() ? 2.0 : 1.0);
    setColor(cr, menu.colorOnReset() ? Color::hex("#ffffff") : Color::rgba(90, 100, 122, 0.55));
    cairo_stroke(cr);
    drawActionIcon(
        cr, MenuAction::ResetColor, cx, cy - r_mid, 10.0,
        menu.colorOnReset() ? Color::hex("#ffffff") : Color::rgba(170, 180, 200, 0.85), false);

    if (menu.colorOnRing()) {
        double ang = menu.colorHueDeg() * kPi / 180.0;
        Color cur = menu.colorFromHue();
        cairo_new_path(cr);
        cairo_arc(cr, cx + std::cos(ang) * r_mid, cy + std::sin(ang) * r_mid, 10.0, 0.0, 2.0 * kPi);
        setColor(cr, cur);
        cairo_fill_preserve(cr);
        cairo_set_line_width(cr, 2.5);
        setColor(cr, Color::hex("#ffffff"));
        cairo_stroke(cr);

        // Превью выбранного цвета прямо в прозрачном центре
        cairo_new_path(cr);
        cairo_arc(cr, cx, cy, 18.0, 0.0, 2.0 * kPi);
        setColor(cr, cur);
        cairo_fill_preserve(cr);
        cairo_set_line_width(cr, 2.0);
        setColor(cr, Color::rgba(255, 255, 255, 0.7));
        cairo_stroke(cr);
    } else if (menu.colorOnReset()) {
        drawRadialCenterText(cr, cx, cy, "Reset", cfg);
    } else {
        drawActionIcon(cr, MenuAction::Color, cx, cy, 12.0, Color::rgba(190, 200, 220, 0.8), false);
    }
}

// Рисует 2-й уровень: круговой регулятор ширины (0%..100%) с магнитными насечками и кнопкой Full сверху.
void Renderer::drawSizeDial(cairo_t* cr, const RadialMenu& menu, const Config& cfg) {
    const double cx = menu.centerX();
    const double cy = menu.centerY();
    const double r_in = RadialMenu::kInnerRadius;
    const double r_out = RadialMenu::kOuterRadius;
    const double r_track = (r_in + r_out) / 2.0;
    const double a_start = RadialMenu::dialStartAngle();
    const double a_end = RadialMenu::dialEndAngle();
    const double a_knob = menu.dialKnobAngle();

    cairo_save(cr);
    cairo_set_line_width(cr, 18.0);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    setColor(cr, Color::rgba(22, 25, 34, 0.90));
    cairo_new_path(cr);
    cairo_arc_negative(cr, cx, cy, r_track, a_start, a_end);
    cairo_stroke(cr);

    cairo_set_line_width(cr, 6.0);
    setColor(cr, menu.dialActiveOnArc() ? cfg.theme.active_border : Color::rgba(90, 110, 140, 0.7));
    cairo_new_path(cr);
    cairo_arc_negative(cr, cx, cy, r_track, a_start, a_knob);
    cairo_stroke(cr);

    cairo_set_line_width(cr, 2.0);
    setColor(cr, Color::rgba(200, 212, 236, 0.75));
    for (double p : menu_const::kWidthSnaps) {
        double ang = RadialMenu::proportionToAngle(p);
        cairo_move_to(cr, cx + std::cos(ang) * (r_track - 11.0), cy + std::sin(ang) * (r_track - 11.0));
        cairo_line_to(cr, cx + std::cos(ang) * (r_track + 11.0), cy + std::sin(ang) * (r_track + 11.0));
        cairo_stroke(cr);
    }

    cairo_new_path(cr);
    cairo_arc(cr, cx + std::cos(a_knob) * r_track, cy + std::sin(a_knob) * r_track, 9.0, 0.0, 2.0 * kPi);
    setColor(cr, menu.dialActiveOnArc() ? Color::hex("#ffffff") : cfg.theme.active_border);
    cairo_fill(cr);
    cairo_restore(cr);

    // Верхняя кнопка Fullscreen в разрыве дуги (240°..300°)
    const double f0 = (menu_const::kSizeGapStartDeg + 2.0) * kPi / 180.0;
    const double f1 = (menu_const::kSizeGapEndDeg - 2.0) * kPi / 180.0;
    cairo_new_path(cr);
    cairo_arc(cr, cx, cy, r_out - 2.0, f0, f1);
    cairo_arc_negative(cr, cx, cy, r_in + 4.0, f1, f0);
    cairo_close_path(cr);
    Color full_hover_fill = cfg.theme.active_border;
    full_hover_fill.a = 0.35;
    setColor(cr, menu.dialOnFullButton() ? full_hover_fill : Color::rgba(22, 25, 34, 0.90));
    cairo_fill_preserve(cr);
    cairo_set_line_width(cr, menu.dialOnFullButton() ? 2.0 : 1.0);
    setColor(cr, menu.dialOnFullButton() ? cfg.theme.active_border : Color::rgba(90, 100, 122, 0.55));
    cairo_stroke(cr);
    drawActionIcon(
        cr, MenuAction::Fullscreen, cx, cy - r_track, 10.0,
        menu.dialOnFullButton() ? Color::hex("#ffffff") : Color::rgba(175, 185, 205, 0.85), menu.isFullscreen());

    if (menu.dialOnFullButton()) {
        drawRadialCenterText(cr, cx, cy, "Full", cfg);
    } else if (menu.dialActiveOnArc()) {
        int pct = static_cast<int>(std::lround(menu.dialProportion() * 100.0));
        drawRadialCenterText(cr, cx, cy, std::to_string(pct) + "%", cfg);
    } else {
        drawActionIcon(cr, MenuAction::Size, cx, cy, 12.0, Color::rgba(190, 200, 220, 0.8), false);
    }
}

// Рисует 2-й уровень размеров и позиций для плавающего окна:
// 8 направлений по кругу (стороны: 1/3×1, верх/низ: 1×1/3, углы: 1/3×1/2) + центральная точка (почти весь экран).
void Renderer::drawFloatSizeDial(cairo_t* cr, const RadialMenu& menu, const Config& cfg) {
    const double cx = menu.centerX();
    const double cy = menu.centerY();
    const double r_in = RadialMenu::kInnerRadius;
    const double r_out = RadialMenu::kOuterRadius;
    const double r_mid = (r_in + r_out) / 2.0;
    const double r_center = RadialMenu::kFloatCenterRadius;

    auto drawPreview = [&](double px, double py, double pw, double ph, FloatSnap snap, bool hovered) {
        roundedRectPath(cr, px - pw / 2.0, py - ph / 2.0, pw, ph, 2.0);
        cairo_set_line_width(cr, 1.0);
        setColor(cr, hovered ? Color::rgba(255, 255, 255, 0.85) : Color::rgba(175, 185, 205, 0.55));
        cairo_stroke(cr);

        const FloatSnapRect r = computeFloatSnapRect(snap, px - pw / 2.0, py - ph / 2.0, pw, ph, 1.5);
        roundedRectPath(cr, r.x, r.y, r.w, r.h, 1.0);
        setColor(cr, hovered ? cfg.theme.active_border : Color::rgba(195, 210, 232, 0.78));
        cairo_fill(cr);
    };

    const double slice = kPi / 4.0; // 45°
    for (int s = 0; s < 8; ++s) {
        const auto snap = static_cast<FloatSnap>(s);
        const bool hovered = menu.floatSnapActive() && (menu.floatSnap() == snap);
        const double mid = static_cast<double>(s) * slice;
        const double a0 = mid - slice / 2.0;
        const double a1 = mid + slice / 2.0;

        cairo_new_path(cr);
        cairo_arc(cr, cx, cy, r_out, a0, a1);
        cairo_arc_negative(cr, cx, cy, r_in, a1, a0);
        cairo_close_path(cr);
        setColor(cr, hovered ? Color::rgba(52, 58, 72, 0.94) : Color::rgba(22, 25, 34, 0.88));
        cairo_fill(cr);

        cairo_save(cr);
        cairo_set_line_width(cr, 1.0);
        setColor(cr, Color::rgba(80, 90, 112, 0.55));
        cairo_move_to(cr, cx + std::cos(a0) * r_in, cy + std::sin(a0) * r_in);
        cairo_line_to(cr, cx + std::cos(a0) * r_out, cy + std::sin(a0) * r_out);
        cairo_stroke(cr);
        cairo_restore(cr);

        if (hovered) {
            cairo_save(cr);
            cairo_set_line_width(cr, 3.5);
            setColor(cr, cfg.theme.active_border);
            cairo_new_path(cr);
            cairo_arc(cr, cx, cy, r_out + 1.5, a0, a1);
            cairo_stroke(cr);
            cairo_restore(cr);
        }

        drawPreview(cx + std::cos(mid) * r_mid, cy + std::sin(mid) * r_mid, 20.0, 13.0, snap, hovered);
    }

    cairo_save(cr);
    cairo_set_line_width(cr, 1.0);
    setColor(cr, Color::rgba(90, 100, 122, 0.55));
    cairo_new_path(cr);
    cairo_arc(cr, cx, cy, r_in, 0.0, 2.0 * kPi);
    cairo_stroke(cr);
    cairo_new_path(cr);
    cairo_arc(cr, cx, cy, r_out, 0.0, 2.0 * kPi);
    cairo_stroke(cr);
    cairo_restore(cr);

    // Маленькая центральная точка (~1/3 от радиуса пустого круга) — почти полный экран с отступами.
    const bool center_hovered = menu.floatSnapActive() && (menu.floatSnap() == FloatSnap::CenterFull);
    cairo_new_path(cr);
    cairo_arc(cr, cx, cy, r_center, 0.0, 2.0 * kPi);
    setColor(cr, center_hovered ? Color::rgba(52, 58, 72, 0.96) : Color::rgba(22, 25, 34, 0.88));
    cairo_fill_preserve(cr);
    cairo_set_line_width(cr, center_hovered ? 2.0 : 1.0);
    setColor(cr, center_hovered ? cfg.theme.active_border : Color::rgba(90, 100, 122, 0.65));
    cairo_stroke(cr);
    drawPreview(cx, cy, 13.0, 9.0, FloatSnap::CenterFull, center_hovered);
}

// Рисует 1-й уровень кругового меню (равные секторы, прозрачный центр, иконки и внешняя дуга подсветки).
void Renderer::drawRadialRoot(cairo_t* cr, const RadialMenu& menu, const Config& cfg) {
    const auto& items = menu.items();
    if (items.empty()) return;

    const double cx = menu.centerX();
    const double cy = menu.centerY();
    const double r_in = RadialMenu::kInnerRadius;
    const double r_out = RadialMenu::kOuterRadius;
    const double r_icon = (r_in + r_out) / 2.0;

    for (size_t i = 0; i < items.size(); ++i) {
        const auto& item = items[i];
        bool hovered = (static_cast<int>(i) == menu.hoveredIndex());
        double a0 = item.a0;
        double a1 = (item.a1 < a0) ? (item.a1 + 2.0 * kPi) : item.a1;
        double mid = (a0 + a1) / 2.0;

        cairo_new_path(cr);
        cairo_arc(cr, cx, cy, r_out, a0, a1);
        cairo_arc_negative(cr, cx, cy, r_in, a1, a0);
        cairo_close_path(cr);
        setColor(cr, hovered ? Color::rgba(52, 58, 72, 0.94) : Color::rgba(22, 25, 34, 0.88));
        cairo_fill(cr);

        cairo_save(cr);
        cairo_set_line_width(cr, 1.0);
        setColor(cr, Color::rgba(80, 90, 112, 0.55));
        cairo_move_to(cr, cx + std::cos(a0) * r_in, cy + std::sin(a0) * r_in);
        cairo_line_to(cr, cx + std::cos(a0) * r_out, cy + std::sin(a0) * r_out);
        cairo_stroke(cr);
        cairo_restore(cr);

        if (hovered) {
            cairo_save(cr);
            cairo_set_line_width(cr, 3.5);
            Color accent = (item.action == MenuAction::HardKill) ? Color::hex("#ff5252") : cfg.theme.active_border;
            setColor(cr, accent);
            cairo_new_path(cr);
            cairo_arc(cr, cx, cy, r_out + 1.5, a0, a1);
            cairo_stroke(cr);
            cairo_restore(cr);
        }

        Color icon_col = !item.enabled
            ? Color::rgba(110, 118, 136, 0.40)
            : (hovered ? Color::hex("#ffffff") : Color::rgba(165, 175, 198, 0.78));
        drawActionIcon(cr, item.action, cx + std::cos(mid) * r_icon, cy + std::sin(mid) * r_icon, 10.5, icon_col, item.alt_icon);
    }

    cairo_save(cr);
    cairo_set_line_width(cr, 1.0);
    setColor(cr, Color::rgba(90, 100, 122, 0.55));
    cairo_new_path(cr);
    cairo_arc(cr, cx, cy, r_in, 0.0, 2.0 * kPi);
    cairo_stroke(cr);
    cairo_new_path(cr);
    cairo_arc(cr, cx, cy, r_out, 0.0, 2.0 * kPi);
    cairo_stroke(cr);
    cairo_restore(cr);

    if (menu.hoveredIndex() >= 0 && menu.hoveredIndex() < static_cast<int>(items.size())) {
        drawRadialCenterText(cr, cx, cy, items[menu.hoveredIndex()].label, cfg);
    }
}

// Диспетчер отрисовки кругового меню по текущему уровню с круговой анимацией появления.
void Renderer::drawRadialMenu(cairo_t* cr, const RadialMenu& menu, const Config& cfg) {
    double p = menu.openProgress();
    bool clipped = (p < 1.0);
    if (clipped) {
        double ease = 1.0 - std::pow(1.0 - std::max(0.0, p), 3.0);
        // Начинаем с целой опорной кнопки (без разреза пополам) и раскрываем остальное по часовой стрелке:
        // - Root: с опорного нижнего сектора (a0..a1)
        // - ColorPicker: с Reset сверху (245°..295°)
        // - SizeDial: с Full сверху (240°..300°)
        // - FloatSizeDial: равномерное раскрытие на 360° от -90° (сверху)
        double start_ang = 0.0;
        double min_sweep = 0.0;
        if (menu.level() == RadialLevel::Root) {
            double slice = !menu.items().empty()
                ? (2.0 * kPi / static_cast<double>(menu.items().size()))
                : (2.0 * kPi / 5.0);
            start_ang = (kPi / 2.0) - slice / 2.0;
            min_sweep = slice;
        } else if (menu.level() == RadialLevel::ColorPicker) {
            start_ang = menu_const::kColorGapStartDeg * kPi / 180.0;
            min_sweep = (menu_const::kColorGapEndDeg - menu_const::kColorGapStartDeg) * kPi / 180.0;
        } else if (menu.level() == RadialLevel::FloatSizeDial) {
            start_ang = -kPi / 2.0;
            min_sweep = 0.0;
        } else {
            start_ang = menu_const::kSizeGapStartDeg * kPi / 180.0;
            min_sweep = (menu_const::kSizeGapEndDeg - menu_const::kSizeGapStartDeg) * kPi / 180.0;
        }
        double sweep = min_sweep + (2.0 * kPi - min_sweep) * ease;
        double r_clip = RadialMenu::kOuterRadius + 18.0;

        cairo_save(cr);
        cairo_new_path(cr);
        cairo_move_to(cr, menu.centerX(), menu.centerY());
        cairo_arc(cr, menu.centerX(), menu.centerY(), r_clip, start_ang, start_ang + sweep);
        cairo_close_path(cr);
        cairo_clip(cr);
    }

    switch (menu.level()) {
    case RadialLevel::ColorPicker:   drawColorWheel(cr, menu, cfg);    break;
    case RadialLevel::SizeDial:      drawSizeDial(cr, menu, cfg);      break;
    case RadialLevel::FloatSizeDial: drawFloatSizeDial(cr, menu, cfg); break;
    case RadialLevel::Root:          drawRadialRoot(cr, menu, cfg);    break;
    }

    if (clipped) {
        cairo_restore(cr);
    }
}

// Рисует основную панель выпадающего списка и (если открыто) подменю Color/Size с анимацией от 1-го пункта вниз.
void Renderer::drawListMenu(cairo_t* cr, const ListMenu& menu, const Config& cfg) {
    constexpr double pad_y = ListMenu::kPadY;
    auto drawPanel = [&](double px, double py, double pw, int item_h,
                         const std::vector<ListMenuItem>& items, int hovered_idx,
                         int active_sub_idx, double progress) {
        if (items.empty()) return;
        double full_h = static_cast<double>(items.size()) * item_h + pad_y * 2.0;
        double min_h = std::min(full_h, static_cast<double>(item_h) + pad_y * 2.0);
        double ease = 1.0 - std::pow(1.0 - std::max(0.0, std::min(1.0, progress)), 3.0);
        double cur_h = min_h + (full_h - min_h) * ease;

        cairo_save(cr);
        roundedRectPath(cr, px, py, pw, cur_h, 6.0);
        cairo_clip(cr);

        roundedRectPath(cr, px, py, pw, cur_h, 6.0);
        setColor(cr, Color::rgba(20, 24, 34, 0.96));
        cairo_fill_preserve(cr);
        cairo_set_line_width(cr, 1.0);
        setColor(cr, Color::rgba(90, 102, 128, 0.65));
        cairo_stroke(cr);

        for (size_t i = 0; i < items.size(); ++i) {
            const auto& item = items[i];
            double iy = py + pad_y + static_cast<double>(i) * item_h;
            bool hovered = ((static_cast<int>(i) == hovered_idx) || (static_cast<int>(i) == active_sub_idx)) && item.enabled;

            if (hovered) {
                roundedRectPath(cr, px + 4.0, iy + 1.0, pw - 8.0, item_h - 2.0, 4.0);
                Color hbg = (item.action == MenuAction::HardKill)
                    ? Color::rgba(255, 82, 82, 0.25)
                    : Color::rgba(60, 72, 96, 0.85);
                setColor(cr, hbg);
                cairo_fill(cr);
            }

            Color fg = !item.enabled
                ? Color::rgba(110, 118, 136, 0.45)
                : (item.action == MenuAction::HardKill
                    ? Color::hex("#ff6b6b")
                    : (hovered ? Color::hex("#ffffff") : Color::hex("#d8e2ff")));

            if (item.color.has_value()) {
                cairo_new_path(cr);
                cairo_arc(cr, px + 18.0, iy + item_h / 2.0, 6.0, 0.0, 2.0 * kPi);
                setColor(cr, *item.color);
                cairo_fill_preserve(cr);
                cairo_set_line_width(cr, 1.0);
                setColor(cr, Color::rgba(255, 255, 255, 0.55));
                cairo_stroke(cr);
            } else if (item.action == MenuAction::ApplyFloatLayout) {
                const double mpw = 16.0;
                const double mph = 11.0;
                const double mpx = px + 18.0 - mpw / 2.0;
                const double mpy = iy + item_h / 2.0 - mph / 2.0;
                roundedRectPath(cr, mpx, mpy, mpw, mph, 1.5);
                cairo_set_line_width(cr, 1.0);
                setColor(cr, hovered ? Color::rgba(255, 255, 255, 0.85) : Color::rgba(175, 185, 205, 0.55));
                cairo_stroke(cr);
                const FloatSnapRect r = computeFloatSnapRect(item.float_snap, mpx, mpy, mpw, mph, 1.2);
                roundedRectPath(cr, r.x, r.y, r.w, r.h, 0.8);
                setColor(cr, hovered ? cfg.theme.active_border : fg);
                cairo_fill(cr);
            } else if (item.action != MenuAction::ApplyWidth) {
                drawActionIcon(cr, item.action, px + 18.0, iy + item_h / 2.0, 7.5, fg, item.alt_icon);
            }

            int text_x = static_cast<int>(px + ((item.action == MenuAction::ApplyWidth) ? 14.0 : 34.0));
            drawEllipsizedLine(
                cr, item.label, cfg.theme.font_family, 12.0, hovered,
                text_x, static_cast<int>(iy + 6.0),
                static_cast<int>(pw) - (text_x - static_cast<int>(px)) - 18, fg, 1.0);

            if (item.has_submenu) {
                drawEllipsizedLine(
                    cr, "›", cfg.theme.font_family, 14.0, hovered,
                    static_cast<int>(px + pw - 16.0), static_cast<int>(iy + 4.0), 14, fg, 1.0);
            }
        }
        cairo_restore(cr);
    };

    drawPanel(menu.x(), menu.y(), ListMenu::kWidth, ListMenu::kItemHeight,
              menu.items(), menu.hoveredIndex(),
              menu.isSubOpen() ? menu.subParentIndex() : -1, menu.openProgress());
    if (menu.isSubOpen()) {
        drawPanel(menu.subX(), menu.subY(), ListMenu::kSubWidth, ListMenu::kItemHeight,
                  menu.subItems(), menu.subHoveredIndex(), -1, menu.subOpenProgress());
    }
}

} // namespace tabmgr
