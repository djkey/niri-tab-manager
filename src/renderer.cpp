#include "renderer.hpp"

#include <algorithm>
#include <cmath>
#include <pango/pangocairo.h>

namespace tabmgr {

namespace {

// Устанавливает цвет Cairo с дополнительным множителем прозрачности.
void setColor(cairo_t* cr, const Color& c, double opacity_mul = 1.0) {
    cairo_set_source_rgba(cr, c.r, c.g, c.b, c.a * opacity_mul);
}

// Строит контур прямоугольника со скруглёнными углами в Cairo.
void roundedRectPath(cairo_t* cr, double x, double y, double w, double h, double r) {
    r = std::max(0.0, std::min(r, std::min(w, h) / 2.0));
    constexpr double pi = 3.14159265358979323846;
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -pi / 2.0, 0.0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0.0, pi / 2.0);
    cairo_arc(cr, x + r, y + h - r, r, pi / 2.0, pi);
    cairo_arc(cr, x + r, y + r, r, pi, 3.0 * pi / 2.0);
    cairo_close_path(cr);
}

// Рисует одну строку текста через PangoCairo с многоточием при переполнении ширины.
// Возвращает высоту отрендеренной строки в пикселях.
int drawEllipsizedLine(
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
    pango_font_description_set_absolute_size(desc, font_size * PANGO_SCALE);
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

} // namespace

Renderer::Renderer(IconCache& icons) : icons_(icons) {}

// Полностью перерисовывает кадр: scrim, вьюпорт, строки, карточки, индикатор вставки и призрака.
void Renderer::render(
    cairo_t* cr,
    const MapLayout& layout,
    const InputController& input,
    const Config& cfg) {
    // Полная очистка прозрачного слоя
    cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
    cairo_paint(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

    drawScrim(cr, layout, cfg.theme);

    cairo_save(cr);
    cairo_rectangle(cr, 0, layout.scroll_area_y, layout.monitor_w, layout.scroll_area_h);
    cairo_clip(cr);

    drawViewportSegments(cr, layout, cfg);

    const auto& drag = input.dragState();
    for (const auto& row : layout.rows) {
        if (row.opacity <= 0.01) continue;
        if (row.is_new_ws_row) {
            bool hovered = input.isNewWsHovered() || (drag.is_dragging && input.dropTarget().is_new_ws_row && input.dropTarget().valid);
            drawNewWsSlot(cr, row, layout, cfg, hovered);
            continue;
        }
        for (const auto& rc : row.cards) {
            if (!rc.card) continue;
            bool is_placeholder = drag.is_dragging && drag.source_card_id == rc.card->id;
            drawCard(
                cr, *rc.card,
                rc.card->rect.x, rc.card->rect.y, rc.card->rect.w, rc.card->rect.h,
                row.opacity, false, is_placeholder, cfg);
        }
    }

    cairo_restore(cr);

    // Индикатор места вставки и призрак под курсором рисуем поверх всего
    if (drag.is_dragging) {
        const auto& dt = input.dropTarget();
        if (dt.valid) {
            setColor(cr, cfg.theme.drop_indicator);
            roundedRectPath(cr, dt.indicator_x, dt.indicator_y, cfg.layout.drop_indicator_width, dt.indicator_h, 2);
            cairo_fill(cr);
        }
        if (drag.ghost_card) {
            int gx = static_cast<int>(std::lround(input.cursorX() - drag.grab_offset_x));
            int gy = static_cast<int>(std::lround(input.cursorY() - drag.grab_offset_y));
            drawCard(cr, *drag.ghost_card, gx, gy, drag.ghost_w, drag.ghost_h, 1.0, true, false, cfg);
        }
    }
}

// Рисует вертикальный градиент затемнения (scrim) в нижней области экрана.
void Renderer::drawScrim(cairo_t* cr, const MapLayout& layout, const ThemeConfig& theme) {
    cairo_pattern_t* pat = cairo_pattern_create_linear(0, layout.scrim_y, 0, layout.monitor_h);
    cairo_pattern_add_color_stop_rgba(pat, 0.0, theme.scrim_top.r, theme.scrim_top.g, theme.scrim_top.b, theme.scrim_top.a);
    cairo_pattern_add_color_stop_rgba(pat, 0.25, theme.scrim_mid.r, theme.scrim_mid.g, theme.scrim_mid.b, theme.scrim_mid.a);
    cairo_pattern_add_color_stop_rgba(pat, 1.0, theme.scrim_bottom.r, theme.scrim_bottom.g, theme.scrim_bottom.b, theme.scrim_bottom.a);

    cairo_set_source(cr, pat);
    cairo_rectangle(cr, 0, layout.scrim_y, layout.monitor_w, layout.scrim_h);
    cairo_fill(cr);
    cairo_pattern_destroy(pat);
}

// Рисует пунктирные сегменты рамки вьюпорта камеры (непрерывная колонка или сдвинутый блок).
void Renderer::drawViewportSegments(cairo_t* cr, const MapLayout& layout, const Config& cfg) {
    const auto& l = cfg.layout;
    const auto& t = cfg.theme;
    const double dashes[] = {6.0, 4.0};

    for (size_t i = 0; i < layout.rows.size(); ++i) {
        const auto& row = layout.rows[i];
        if (!row.active_screen_x.has_value()) continue;
        if (row.opacity <= 0.01) continue;

        double x = *row.active_screen_x - l.viewport_padding;
        double w = layout.viewport_w + l.viewport_padding * 2;
        bool is_first = (i == 0);
        bool is_last = (i + 1 == layout.rows.size()) || row.is_new_ws_row;
        double y = row.y - l.viewport_padding;
        double h = (row.is_shifted || is_last)
            ? (row.height + l.viewport_padding * 2)
            : (row.height + l.row_gap);

        const Color& fill = row.is_shifted ? t.viewport_shifted_fill : t.viewport_fill;
        const Color& border = row.is_shifted ? t.viewport_shifted_border : t.viewport_border;

        setColor(cr, fill, row.opacity);
        if (row.is_shifted || is_first || is_last) {
            roundedRectPath(cr, x, y, w, h, l.card_radius + 2);
            cairo_fill(cr);
        } else {
            cairo_rectangle(cr, x, y, w, h);
            cairo_fill(cr);
        }

        cairo_save(cr);
        cairo_set_dash(cr, dashes, 2, 0.0);
        cairo_set_line_width(cr, l.border_width);
        setColor(cr, border, row.opacity);

        if (row.is_shifted) {
            roundedRectPath(cr, x, y, w, h, l.card_radius + 2);
            cairo_stroke(cr);
        } else {
            // Левая и правая вертикальные пунктирные линии
            cairo_move_to(cr, x, y);
            cairo_line_to(cr, x, y + h);
            cairo_move_to(cr, x + w, y);
            cairo_line_to(cr, x + w, y + h);
            if (is_first) {
                cairo_move_to(cr, x, y);
                cairo_line_to(cr, x + w, y);
            }
            if (is_last) {
                cairo_move_to(cr, x, y + h);
                cairo_line_to(cr, x + w, y + h);
            }
            cairo_stroke(cr);
        }
        cairo_restore(cr);
    }
}

// Рисует нижнюю пустую карточку "+ New" для создания нового рабочего стола.
void Renderer::drawNewWsSlot(
    cairo_t* cr,
    const WorkspaceRow& row,
    const MapLayout& layout,
    const Config& cfg,
    bool hovered) {
    const auto& l = cfg.layout;
    const auto& t = cfg.theme;
    const double dashes[] = {6.0, 4.0};

    double x = row.spacer_x;
    double y = row.y;
    double w = layout.viewport_w;
    double h = row.height;

    roundedRectPath(cr, x, y, w, h, l.card_radius);
    setColor(cr, hovered ? t.new_ws_hover_bg : t.new_ws_bg, row.opacity);
    cairo_fill(cr);

    cairo_save(cr);
    cairo_set_dash(cr, dashes, 2, 0.0);
    cairo_set_line_width(cr, l.border_width);
    roundedRectPath(cr, x, y, w, h, l.card_radius);
    setColor(cr, hovered ? t.new_ws_hover_border : t.new_ws_border, row.opacity);
    cairo_stroke(cr);
    cairo_restore(cr);

    PangoLayout* pl = pango_cairo_create_layout(cr);
    PangoFontDescription* desc = pango_font_description_new();
    pango_font_description_set_family(desc, t.font_family.c_str());
    pango_font_description_set_absolute_size(desc, t.title_main_font_size * PANGO_SCALE);
    pango_layout_set_font_description(pl, desc);
    pango_layout_set_text(pl, "+ New", -1);

    int tw = 0, th = 0;
    pango_layout_get_pixel_size(pl, &tw, &th);
    setColor(cr, hovered ? t.new_ws_hover_text : t.new_ws_text, row.opacity);
    cairo_move_to(cr, x + (w - tw) / 2.0, y + (h - th) / 2.0);
    pango_cairo_show_layout(cr, pl);

    pango_font_description_free(desc);
    g_object_unref(pl);
}

// Рисует одну карточку окна (обычную, активную, якорную, призрак при drag или пунктирный placeholder).
void Renderer::drawCard(
    cairo_t* cr,
    const WindowCard& card,
    int x,
    int y,
    int w,
    int h,
    double row_opacity,
    bool is_ghost,
    bool is_placeholder,
    const Config& cfg) {
    const auto& l = cfg.layout;
    const auto& t = cfg.theme;

    double card_alpha = row_opacity;
    if (card.is_peek && !is_ghost) {
        card_alpha *= card.is_hovered ? t.peek_card_hover_opacity : t.peek_card_opacity;
    }

    if (is_placeholder) {
        cairo_save(cr);
        const double dashes[] = {5.0, 4.0};
        cairo_set_dash(cr, dashes, 2, 0.0);
        cairo_set_line_width(cr, l.border_width);
        roundedRectPath(cr, x, y, w, h, l.card_radius);
        setColor(cr, t.placeholder_border, card_alpha);
        cairo_stroke(cr);
        cairo_restore(cr);
        return;
    }

    const Color* bg = &t.card_bg;
    const Color* border = &t.card_border;
    const Color* text_app = &t.card_text_app;
    const Color* text_main = &t.card_text_main;
    const Color* text_sub = &t.card_text_sub;
    double icon_op = t.icon_opacity_normal;

    if (is_ghost) {
        bg = &t.ghost_bg;
        border = &t.ghost_border;
        text_app = &t.active_text_app;
        text_main = &t.active_text_main;
        text_sub = &t.active_text_sub;
        icon_op = t.icon_opacity_max;
    } else if (card.state == CardState::FocusedActive) {
        bg = &t.active_bg;
        border = &t.active_border;
        text_app = &t.active_text_app;
        text_main = &t.active_text_main;
        text_sub = &t.active_text_sub;
        icon_op = t.icon_opacity_active;
    } else if (card.state == CardState::TargetAnchor) {
        bg = &t.anchor_bg;
        border = &t.anchor_border;
        text_app = &t.anchor_text_app;
        text_main = &t.anchor_text_main;
        text_sub = &t.anchor_text_sub;
        icon_op = t.icon_opacity_anchor;
    } else if (card.is_hovered) {
        bg = &t.card_hover_bg;
        border = &t.card_hover_border;
    }

    if (card.is_peek && !is_ghost) icon_op = t.icon_opacity_peek;
    if (card.is_hovered && !is_ghost) {
        icon_op = std::min(icon_op + t.icon_hover_boost, t.icon_opacity_max);
    }

    // Фон карточки
    roundedRectPath(cr, x, y, w, h, l.card_radius);
    setColor(cr, *bg, card_alpha);
    cairo_fill(cr);

    // Клип по карточке для иконки и текста
    cairo_save(cr);
    roundedRectPath(cr, x, y, w, h, l.card_radius);
    cairo_clip(cr);

    // Фоновая иконка по центру
    if (cairo_surface_t* icon = icons_.get(card, 64)) {
        int icon_sz = std::max(24, std::min(w, h) - 10);
        double ix = x + (w - icon_sz) / 2.0;
        double iy = y + (h - icon_sz) / 2.0;
        cairo_save(cr);
        cairo_translate(cr, ix, iy);
        cairo_scale(cr, icon_sz / 64.0, icon_sz / 64.0);
        cairo_set_source_surface(cr, icon, 0, 0);
        cairo_paint_with_alpha(cr, icon_op * card_alpha);
        cairo_restore(cr);
    }

    // Текст: имя приложения + до 3 строк заголовка
    int tx = x + l.card_padding_x;
    int ty = y + l.card_padding_y;
    int max_tw = w - l.card_padding_x * 2;

    ty += drawEllipsizedLine(
        cr, card.displayAppName(), t.font_family, t.app_font_size,
        card.state != CardState::Normal, tx, ty, max_tw, *text_app, card_alpha) + 2;

    auto lines = card.splitTitleLines(3);
    for (size_t i = 0; i < lines.size() && ty < y + h - 4; ++i) {
        bool is_first = (i == 0);
        ty += drawEllipsizedLine(
            cr, lines[i], t.font_family,
            is_first ? t.title_main_font_size : t.title_sub_font_size,
            is_first && card.state == CardState::FocusedActive,
            tx, ty, max_tw, is_first ? *text_main : *text_sub, card_alpha) + 1;
    }

    cairo_restore(cr);

    // Рамка (пунктирная для плавающих окон)
    cairo_save(cr);
    if (card.is_floating && !is_ghost) {
        const double dashes[] = {5.0, 3.0};
        cairo_set_dash(cr, dashes, 2, 0.0);
    }
    cairo_set_line_width(cr, l.border_width);
    roundedRectPath(cr, x + 0.5, y + 0.5, w - 1.0, h - 1.0, l.card_radius);
    setColor(cr, *border, card_alpha);
    cairo_stroke(cr);
    cairo_restore(cr);
}

} // namespace tabmgr
