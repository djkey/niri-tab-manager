#include "renderer.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <librsvg/rsvg.h>
#include <numbers>
#include <pango/pangocairo.h>
#include <unordered_map>

namespace tabmgr {

namespace {

constexpr int kActionIconPx = 22;
constexpr double pi = std::numbers::pi;

// Линейно интерполирует два цвета RGBA по коэффициенту t в [0, 1].
Color lerpColor(const Color& a, const Color& b, double t) {
    t = std::max(0.0, std::min(1.0, t));
    return Color{
        a.r + (b.r - a.r) * t,
        a.g + (b.g - a.g) * t,
        a.b + (b.b - a.b) * t,
        a.a + (b.a - a.a) * t,
    };
}

// Устанавливает цвет Cairo с дополнительным множителем прозрачности.
void setColor(cairo_t* cr, const Color& c, double opacity_mul = 1.0) {
    cairo_set_source_rgba(cr, c.r, c.g, c.b, c.a * opacity_mul);
}

// Строит контур прямоугольника со скруглёнными углами в Cairo.
void roundedRectPath(cairo_t* cr, double x, double y, double w, double h, double r) {
    r = std::max(0.0, std::min(r, std::min(w, h) / 2.0));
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

} // namespace

Renderer::Renderer(IconCache& icons) : icons_(icons) {}

Renderer::~Renderer() {
    for (auto& [key, surf] : radial_icon_cache_) {
        if (surf) cairo_surface_destroy(surf);
    }
    radial_icon_cache_.clear();
}

// Прогревает fontconfig/Pango и маски встроенных SVG-иконок кругового меню при старте,
// чтобы самый первый показ карты (Mod+Tab) не тратил сотни миллисекунд на ленивую инициализацию.
void Renderer::warmup(const Config& cfg) {
    cairo_surface_t* tmp = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 32, 32);
    if (tmp && cairo_surface_status(tmp) == CAIRO_STATUS_SUCCESS) {
        cairo_t* cr = cairo_create(tmp);
        (void)drawEllipsizedLine(
            cr, "Ag", cfg.theme.font_family, cfg.theme.title_main_font_size,
            true, 0, 0, 32, Color::hex("#ffffff"), 1.0);
        cairo_destroy(cr);
    }
    if (tmp) cairo_surface_destroy(tmp);

    (void)getActionIconMask(MenuAction::Freeze, false, kActionIconPx);
    (void)getActionIconMask(MenuAction::Freeze, true, kActionIconPx);
    (void)getActionIconMask(MenuAction::Color, false, kActionIconPx);
    (void)getActionIconMask(MenuAction::ResetColor, false, kActionIconPx);
    (void)getActionIconMask(MenuAction::Size, false, kActionIconPx);
    (void)getActionIconMask(MenuAction::Fullscreen, false, kActionIconPx);
    (void)getActionIconMask(MenuAction::Fullscreen, true, kActionIconPx);
    (void)getActionIconMask(MenuAction::ToggleFloat, false, kActionIconPx);
    (void)getActionIconMask(MenuAction::ToggleFloat, true, kActionIconPx);
    (void)getActionIconMask(MenuAction::HardKill, false, kActionIconPx);
}

// Полностью перерисовывает кадр: двухфазный fade карты (scrim -> контент), вьюпорт, строки, карточки,
// наклоняющиеся/исчезающие закрываемые карточки, индикатор вставки, призрак (xN), drop-анимацию и меню (radial/list).
void Renderer::render(
    cairo_t* cr,
    const MapLayout& layout,
    const InputController& input,
    const Config& cfg) {
    // Полная очистка прозрачного слоя
    cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
    cairo_paint(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

    // Двухфазное появление карты: сначала затемнение (scrim), затем всё остальное с 100% прозрачности.
    const double t_open = std::max(0.0, std::min(1.0, layout.open_progress));
    const double scrim_raw = std::max(0.0, std::min(1.0, t_open / 0.45));
    const double scrim_alpha = 1.0 - std::pow(1.0 - scrim_raw, 2.0);
    const double content_raw = std::max(0.0, std::min(1.0, (t_open - 0.25) / 0.75));
    const double content_alpha = 1.0 - std::pow(1.0 - content_raw, 3.0);

    if (scrim_alpha > 0.001) {
        cairo_push_group(cr);
        drawScrim(cr, layout, cfg.theme);
        cairo_pop_group_to_source(cr);
        cairo_paint_with_alpha(cr, scrim_alpha);
    }

    if (content_alpha <= 0.001) return;

    const bool fade_content = (content_alpha < 0.999);
    if (fade_content) cairo_push_group(cr);

    cairo_save(cr);
    cairo_rectangle(cr, 0, layout.scroll_area_y, layout.monitor_w, layout.scroll_area_h);
    cairo_clip(cr);

    drawViewportSegments(cr, layout, cfg);

    const auto& drag = input.dragState();
    const auto& closing = input.closingCards();
    for (const auto& row : layout.rows) {
        if (row.opacity <= 0.01) continue;
        if (row.is_new_ws_row) {
            bool drop_hover = drag.is_dragging && input.dropTarget().is_new_ws_row && input.dropTarget().valid;
            double ht = drop_hover ? 1.0 : input.newWsHoverT();
            drawNewWsSlot(cr, row, layout, cfg, ht);
            continue;
        }
        for (const auto& rc : row.cards) {
            if (!rc.card) continue;
            // Закрывающиеся карточки рисуем ниже отдельно — с наклоном и исчезновением.
            if (closing.count(rc.card->id) > 0) continue;
            bool is_placeholder = drag.is_dragging &&
                std::find(drag.moving_ids.begin(), drag.moving_ids.end(), rc.card->id) != drag.moving_ids.end();
            drawCard(
                cr, *rc.card,
                rc.card->rect.x, rc.card->rect.y, rc.card->rect.w, rc.card->rect.h,
                row.opacity, false, is_placeholder, cfg);
        }
    }

    // Наклоняющиеся/исчезающие карточки (СКМ / HardKill)
    for (const auto& [id, anim] : closing) {
        double tilt_ease = 1.0 - std::pow(1.0 - anim.tilt_t, 2.0);
        double angle = 0.24 * tilt_ease; // ~14° вниз-вправо вокруг верхнего левого угла
        double drop_y = 14.0 * anim.fade_t;
        double alpha = std::max(0.0, 1.0 - anim.fade_t);
        if (alpha <= 0.005) continue;

        cairo_save(cr);
        cairo_translate(cr, anim.card.rect.x, anim.card.rect.y + drop_y);
        cairo_rotate(cr, angle);
        drawCard(cr, anim.card, 0, 0, anim.card.rect.w, anim.card.rect.h, alpha, false, false, cfg);
        cairo_restore(cr);
    }

    cairo_restore(cr);

    // Индикатор места вставки и призрак под курсором рисуем поверх всего
    if (drag.is_dragging) {
        const auto& dt = input.dropTarget();
        if (dt.valid) {
            setColor(cr, cfg.theme.drop_indicator);
            roundedRectPath(cr, dt.indicator_x, dt.indicator_y, cfg.layout.scaled().drop_indicator_width, dt.indicator_h, 2);
            cairo_fill(cr);
        }
        if (drag.ghost_card) {
            int gx = static_cast<int>(std::lround(input.cursorX() - drag.grab_offset_x));
            int gy = static_cast<int>(std::lround(input.cursorY() - drag.grab_offset_y));
            drawCard(cr, *drag.ghost_card, gx, gy, drag.ghost_w, drag.ghost_h, 1.0, true, false, cfg);
            if (drag.moving_ids.size() > 1) {
                std::string badge = "x" + std::to_string(drag.moving_ids.size());
                setColor(cr, cfg.theme.active_border);
                roundedRectPath(cr, gx + drag.ghost_w - 28, gy - 8, 28, 18, 4);
                cairo_fill(cr);
                drawEllipsizedLine(
                    cr, badge, cfg.theme.font_family, 10.0, true,
                    gx + drag.ghost_w - 23, gy - 6, 22, Color::hex("#08131d"), 1.0);
            }
        }
    }

    const auto& drop_anim = input.dropAnim();
    if (drop_anim.active && drop_anim.card) {
        double raw_t = std::max(0.0, std::min(1.0, drop_anim.elapsed / std::max(0.001, drop_anim.duration)));
        double ease = 1.0 - std::pow(1.0 - raw_t, 3.0); // ease-out cubic
        int gx = static_cast<int>(std::lround(drop_anim.start_x + (drop_anim.target_x - drop_anim.start_x) * ease));
        int gy = static_cast<int>(std::lround(drop_anim.start_y + (drop_anim.target_y - drop_anim.start_y) * ease));
        drawCard(cr, *drop_anim.card, gx, gy, drop_anim.w, drop_anim.h, 1.0, true, false, cfg);
    }

    if (input.radialMenu().isOpen()) {
        drawRadialMenu(cr, input.radialMenu(), cfg);
    }
    if (input.listMenu().isOpen()) {
        drawListMenu(cr, input.listMenu(), cfg);
    }

    if (fade_content) {
        cairo_pop_group_to_source(cr);
        cairo_paint_with_alpha(cr, content_alpha);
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
    const LayoutConfig l = cfg.layout.scaled();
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
    double hover_t) {
    const LayoutConfig l = cfg.layout.scaled();
    const auto& t = cfg.theme;
    const double font_scale = cfg.layout.scaleRatio();
    const double dashes[] = {6.0, 4.0};

    double x = row.spacer_x;
    double y = row.y;
    double w = layout.viewport_w;
    double h = row.height;

    roundedRectPath(cr, x, y, w, h, l.card_radius);
    setColor(cr, lerpColor(t.new_ws_bg, t.new_ws_hover_bg, hover_t), row.opacity);
    cairo_fill(cr);

    cairo_save(cr);
    cairo_set_dash(cr, dashes, 2, 0.0);
    cairo_set_line_width(cr, l.border_width);
    roundedRectPath(cr, x, y, w, h, l.card_radius);
    setColor(cr, lerpColor(t.new_ws_border, t.new_ws_hover_border, hover_t), row.opacity);
    cairo_stroke(cr);
    cairo_restore(cr);

    PangoLayout* pl = pango_cairo_create_layout(cr);
    PangoFontDescription* desc = pango_font_description_new();
    pango_font_description_set_family(desc, t.font_family.c_str());
    double safe_fs = std::max(4.0, std::min(128.0, t.title_main_font_size * font_scale));
    pango_font_description_set_absolute_size(desc, safe_fs * PANGO_SCALE);
    pango_layout_set_font_description(pl, desc);
    pango_layout_set_text(pl, "+ New", -1);

    int tw = 0, th = 0;
    pango_layout_get_pixel_size(pl, &tw, &th);
    setColor(cr, lerpColor(t.new_ws_text, t.new_ws_hover_text, hover_t), row.opacity);
    cairo_move_to(cr, x + (w - tw) / 2.0, y + (h - th) / 2.0);
    pango_cairo_show_layout(cr, pl);

    pango_font_description_free(desc);
    g_object_unref(pl);
}

// Рисует одну карточку окна (фон с учётом custom_color, рамку активного/якорного/выделенного состояния,
// полоску статусных иконок (заморозка, fullscreen), призрак при drag или пунктирный placeholder).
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
    const LayoutConfig l = cfg.layout.scaled();
    const auto& t = cfg.theme;

    double card_alpha = row_opacity;
    if (card.is_peek && !is_ghost) {
        double peek_op = t.peek_card_opacity + (t.peek_card_hover_opacity - t.peek_card_opacity) * card.hover_t;
        card_alpha *= peek_op;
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

    Color normal_bg = lerpColor(t.card_bg, t.card_hover_bg, card.hover_t);
    Color normal_border = lerpColor(t.card_border, t.card_hover_border, card.hover_t);
    const Color* bg = &normal_bg;
    const Color* border = &normal_border;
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
    }

    if (card.is_peek && !is_ghost) icon_op = t.icon_opacity_peek;
    if (card.hover_t > 0.001 && !is_ghost) {
        icon_op = std::min(icon_op + t.icon_hover_boost * card.hover_t, t.icon_opacity_max);
    }

    // Если задан custom_color — всегда тонируем фон от базового card_bg (не от active_bg/anchor_bg),
    // чтобы цвет программы не искажался; активное/якорное состояние показывает обводка.
    Color effective_bg = *bg;
    std::optional<Color> cc = card.effectiveCustomColor();
    if (cc.has_value() && !is_ghost) {
        const Color& base = t.card_bg;
        constexpr double mix = 0.30;
        effective_bg.r = base.r * (1.0 - mix) + cc->r * mix;
        effective_bg.g = base.g * (1.0 - mix) + cc->g * mix;
        effective_bg.b = base.b * (1.0 - mix) + cc->b * mix;
        effective_bg.a = 1.0;
    }

    // Фон карточки
    roundedRectPath(cr, x, y, w, h, l.card_radius);
    setColor(cr, effective_bg, card_alpha);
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
    const double font_scale = cfg.layout.scaleRatio();
    int tx = x + l.card_padding_x;
    int ty = y + l.card_padding_y;
    int max_tw = w - l.card_padding_x * 2;

    ty += drawEllipsizedLine(
        cr, card.displayAppName(), t.font_family, std::max(4.0, t.app_font_size * font_scale),
        card.state != CardState::Normal, tx, ty, max_tw, *text_app, card_alpha) + 2;

    auto lines = card.splitTitleLines(3);
    for (size_t i = 0; i < lines.size() && ty < y + h - 4; ++i) {
        bool is_first = (i == 0);
        double fs = is_first ? t.title_main_font_size : t.title_sub_font_size;
        ty += drawEllipsizedLine(
            cr, lines[i], t.font_family,
            std::max(4.0, fs * font_scale),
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
    double bw = card.is_selected ? (l.border_width + 1.0) : l.border_width;
    cairo_set_line_width(cr, bw);
    roundedRectPath(cr, x + 0.5, y + 0.5, w - 1.0, h - 1.0, l.card_radius);
    if (card.is_selected && !is_ghost) {
        setColor(cr, Color::hex("#e040fb"), card_alpha);
    } else {
        setColor(cr, *border, card_alpha);
    }
    cairo_stroke(cr);
    cairo_restore(cr);

    // Компактная полоска иконок-статусов в правом верхнем углу (справа налево без наложений).
    if (!is_ghost) {
        struct StatusBadge { MenuAction action; Color color; };
        std::vector<StatusBadge> badges;
        if (card.effectiveFrozen()) {
            badges.push_back({MenuAction::Freeze, Color::rgba(110, 215, 255, 0.92 * card_alpha)});
        }
        if (card.is_fullscreen) {
            badges.push_back({MenuAction::Fullscreen, Color::rgba(200, 232, 255, 0.90 * card_alpha)});
        }

        if (!badges.empty()) {
            const double icon_size = std::max(8.0, h * 0.24);
            const double r = icon_size / 2.1;
            const double gap = std::max(2.0, icon_size * 0.22);
            const double pad = std::max(3.0, icon_size * 0.25);
            double ix = x + w - pad - icon_size / 2.0;
            const double iy = y + pad + icon_size / 2.0;
            for (const auto& b : badges) {
                if (ix - icon_size / 2.0 < x + 4.0) break;
                drawActionIcon(cr, b.action, ix, iy, r, b.color, false);
                ix -= icon_size + gap;
            }
        }
    }
}

namespace {

// Возвращает встроенную контурную SVG-иконку (24x24, стиль Lucide) для меню и бейджей.
// Кэширование в маску и отрисовка выполняются в getActionIconMask() / drawActionIcon().
const char* actionIconSvg(MenuAction act, bool alt_variant) {
    switch (act) {
    case MenuAction::Freeze:
        if (alt_variant) {
            // snowflake-off
            return R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" fill="none" stroke="#ffffff" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="M1 23 23 1"/><path d="m10 20-1.25-2.5L6 18"/><path d="M10 4 8.75 6.5 6 6"/><path d="m14 20 1.25-2.5L18 18"/><path d="m14 4 1.25 2.5L18 6"/><path d="m17 21-3-6h-4"/><path d="m17 3-3 6 1.5 3"/><path d="M2 12h6.5L10 9"/><path d="m20 10-1.5 2 1.5 2"/><path d="M22 12h-6.5L14 15"/><path d="m4 10 1.5 2L4 14"/><path d="m7 21 3-6-1.5-3"/><path d="m7 3 3 6h4"/></svg>)";
        }
        return R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" fill="none" stroke="#ffffff" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="m10 20-1.25-2.5L6 18"/><path d="M10 4 8.75 6.5 6 6"/><path d="m14 20 1.25-2.5L18 18"/><path d="m14 4 1.25 2.5L18 6"/><path d="m17 21-3-6h-4"/><path d="m17 3-3 6 1.5 3"/><path d="M2 12h6.5L10 9"/><path d="m20 10-1.5 2 1.5 2"/><path d="M22 12h-6.5L14 15"/><path d="m4 10 1.5 2L4 14"/><path d="m7 21 3-6-1.5-3"/><path d="m7 3 3 6h4"/></svg>)";
    case MenuAction::Color:
        // palette
        return R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" fill="none" stroke="#ffffff" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><circle cx="13.5" cy="6.5" r=".5" fill="#ffffff"/><circle cx="17.5" cy="10.5" r=".5" fill="#ffffff"/><circle cx="8.5" cy="7.5" r=".5" fill="#ffffff"/><circle cx="6.5" cy="12.5" r=".5" fill="#ffffff"/><path d="M12 2C6.5 2 2 6.5 2 12s4.5 10 10 10c.926 0 1.648-.746 1.648-1.688 0-.437-.18-.835-.437-1.125-.29-.289-.438-.652-.438-1.125a1.64 1.64 0 0 1 1.668-1.668h1.996c3.051 0 5.555-2.503 5.555-5.554C21.965 6.012 17.461 2 12 2z"/></svg>)";
    case MenuAction::ResetColor:
        // eraser
        return R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" fill="none" stroke="#ffffff" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="m7 21-4.3-4.3c-1-1-1-2.5 0-3.4l9.6-9.6c1-1 2.5-1 3.4 0l5.6 5.6c1 1 1 2.5 0 3.4L13 21"/><path d="M22 21H7"/><path d="m5 11 9 9"/></svg>)";
    case MenuAction::Size:
        // proportions
        return R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" fill="none" stroke="#ffffff" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><rect width="20" height="16" x="2" y="4" rx="2"/><path d="M12 9v11"/><path d="M2 9h13a2 2 0 0 1 2 2v9"/></svg>)";
    case MenuAction::Fullscreen:
        if (alt_variant) {
            // move-horizontal (перечёркнутая версия — выйти из fullscreen)
            return R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" fill="none" stroke="#ffffff" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="M2 22 22 2"/><path d="m18 8 4 4-4 4"/><path d="M2 12h20"/><path d="m6 8-4 4 4 4"/></svg>)";
        }
        // move-horizontal
        return R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" fill="none" stroke="#ffffff" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="m18 8 4 4-4 4"/><path d="M2 12h20"/><path d="m6 8-4 4 4 4"/></svg>)";
    case MenuAction::ToggleFloat:
        if (alt_variant) {
            // picture-in-picture-2 (перечёркнутая версия — убрать из float)
            return R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" fill="none" stroke="#ffffff" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="M2 22 22 2"/><path d="M21 9V6a2 2 0 0 0-2-2H4a2 2 0 0 0-2 2v10c0 1.1.9 2 2 2h4"/><rect width="10" height="7" x="12" y="13" rx="2"/></svg>)";
        }
        // picture-in-picture-2
        return R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" fill="none" stroke="#ffffff" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="M21 9V6a2 2 0 0 0-2-2H4a2 2 0 0 0-2 2v10c0 1.1.9 2 2 2h4"/><rect width="10" height="7" x="12" y="13" rx="2"/></svg>)";
    case MenuAction::HardKill:
        // app-window-x
        return R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" fill="none" stroke="#ffffff" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="M20 4H4a2 2 0 0 0-2 2v12a2 2 0 0 0 2 2h16a2 2 0 0 0 2-2V6a2 2 0 0 0-2-2Z"/><path d="M10 4v4"/><path d="M2 8h20"/><path d="M6 4v4"/><path d="m14.5 11.5-5 5"/><path d="m9.5 11.5 5 5"/></svg>)";
    default:
        return nullptr;
    }
}

} // namespace

// Рендерит встроенный SVG-значок один раз в белую маску и кэширует её в памяти Renderer.
cairo_surface_t* Renderer::getActionIconMask(MenuAction act, bool alt_variant, int px) {
    int key = static_cast<int>(act) * 2 + (alt_variant ? 1 : 0);
    auto it = radial_icon_cache_.find(key);
    if (it != radial_icon_cache_.end()) return it->second;

    const char* svg = actionIconSvg(act, alt_variant);
    if (!svg) return nullptr;

    cairo_surface_t* surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, px, px);
    if (!surf || cairo_surface_status(surf) != CAIRO_STATUS_SUCCESS) {
        if (surf) cairo_surface_destroy(surf);
        return nullptr;
    }
    cairo_t* cr = cairo_create(surf);
    cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
    cairo_paint(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

    GError* err = nullptr;
    RsvgHandle* handle = rsvg_handle_new_from_data(
        reinterpret_cast<const guint8*>(svg), std::strlen(svg), &err);
    if (handle) {
        RsvgRectangle vp{0.0, 0.0, static_cast<double>(px), static_cast<double>(px)};
        rsvg_handle_render_document(handle, cr, &vp, &err);
        g_object_unref(handle);
    }
    if (err) g_error_free(err);
    cairo_destroy(cr);

    radial_icon_cache_[key] = surf;
    return surf;
}

// Рисует встроенную SVG-иконку (24x24, стиль Lucide) нужного цвета и размера.
void Renderer::drawActionIcon(cairo_t* cr, MenuAction act, double cx, double cy, double r, const Color& col, bool alt_variant) {
    cairo_surface_t* mask = getActionIconMask(act, alt_variant, kActionIconPx);
    if (!mask) return;

    double size = r * 2.1;
    double scale = size / static_cast<double>(kActionIconPx);

    cairo_save(cr);
    cairo_translate(cr, cx - size / 2.0, cy - size / 2.0);
    cairo_scale(cr, scale, scale);
    setColor(cr, col);
    cairo_mask_surface(cr, mask, 0.0, 0.0);
    cairo_restore(cr);
}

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
    const double gap_a0 = menu_const::kColorGapStartDeg * pi / 180.0;
    const double gap_a1 = menu_const::kColorGapEndDeg * pi / 180.0;

    // Рисуем градиент строго от gap_a1 (295°) по часовой стрелке до gap_a0 + 2π (245°),
    // чтобы оба края кольца заканчивались абсолютно симметрично относительно кнопки Reset.
    const double arc_start = gap_a1;
    const double arc_end = gap_a0 + 2.0 * pi;
    for (int i = 0; i < steps; ++i) {
        double a0 = arc_start + static_cast<double>(i) * (arc_end - arc_start) / steps;
        double a1 = arc_start + static_cast<double>(i + 1) * (arc_end - arc_start) / steps;
        double draw_a1 = std::min(arc_end, a1 + 0.008);
        double deg = (a0 * 180.0 / pi);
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
    cairo_arc(cr, cx, cy, r_out, gap_a1, gap_a0 + 2.0 * pi);
    cairo_stroke(cr);
    cairo_new_path(cr);
    cairo_arc(cr, cx, cy, r_in, gap_a1, gap_a0 + 2.0 * pi);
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
        double ang = menu.colorHueDeg() * pi / 180.0;
        Color cur = menu.colorFromHue();
        cairo_new_path(cr);
        cairo_arc(cr, cx + std::cos(ang) * r_mid, cy + std::sin(ang) * r_mid, 10.0, 0.0, 2.0 * pi);
        setColor(cr, cur);
        cairo_fill_preserve(cr);
        cairo_set_line_width(cr, 2.5);
        setColor(cr, Color::hex("#ffffff"));
        cairo_stroke(cr);

        // Превью выбранного цвета прямо в прозрачном центре
        cairo_new_path(cr);
        cairo_arc(cr, cx, cy, 18.0, 0.0, 2.0 * pi);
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
    cairo_arc(cr, cx + std::cos(a_knob) * r_track, cy + std::sin(a_knob) * r_track, 9.0, 0.0, 2.0 * pi);
    setColor(cr, menu.dialActiveOnArc() ? Color::hex("#ffffff") : cfg.theme.active_border);
    cairo_fill(cr);
    cairo_restore(cr);

    // Верхняя кнопка Fullscreen в разрыве дуги (240°..300°)
    const double f0 = (menu_const::kSizeGapStartDeg + 2.0) * pi / 180.0;
    const double f1 = (menu_const::kSizeGapEndDeg - 2.0) * pi / 180.0;
    cairo_new_path(cr);
    cairo_arc(cr, cx, cy, r_out - 2.0, f0, f1);
    cairo_arc_negative(cr, cx, cy, r_in + 4.0, f1, f0);
    cairo_close_path(cr);
    setColor(cr, menu.dialOnFullButton() ? Color::rgba(0, 229, 255, 0.35) : Color::rgba(22, 25, 34, 0.90));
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
        double a1 = (item.a1 < a0) ? (item.a1 + 2.0 * pi) : item.a1;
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
    cairo_arc(cr, cx, cy, r_in, 0.0, 2.0 * pi);
    cairo_stroke(cr);
    cairo_new_path(cr);
    cairo_arc(cr, cx, cy, r_out, 0.0, 2.0 * pi);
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
        // - Root: с HardKill снизу (a0..a1)
        // - ColorPicker: с Reset сверху (245°..295°)
        // - SizeDial: с Full сверху (240°..300°)
        double start_ang = 0.0;
        double min_sweep = 0.0;
        if (menu.level() == RadialLevel::Root) {
            double slice = !menu.items().empty()
                ? (2.0 * pi / static_cast<double>(menu.items().size()))
                : (2.0 * pi / 5.0);
            start_ang = (pi / 2.0) - slice / 2.0;
            min_sweep = slice;
        } else if (menu.level() == RadialLevel::ColorPicker) {
            start_ang = menu_const::kColorGapStartDeg * pi / 180.0;
            min_sweep = (menu_const::kColorGapEndDeg - menu_const::kColorGapStartDeg) * pi / 180.0;
        } else {
            start_ang = menu_const::kSizeGapStartDeg * pi / 180.0;
            min_sweep = (menu_const::kSizeGapEndDeg - menu_const::kSizeGapStartDeg) * pi / 180.0;
        }
        double sweep = min_sweep + (2.0 * pi - min_sweep) * ease;
        double r_clip = RadialMenu::kOuterRadius + 18.0;

        cairo_save(cr);
        cairo_new_path(cr);
        cairo_move_to(cr, menu.centerX(), menu.centerY());
        cairo_arc(cr, menu.centerX(), menu.centerY(), r_clip, start_ang, start_ang + sweep);
        cairo_close_path(cr);
        cairo_clip(cr);
    }

    switch (menu.level()) {
    case RadialLevel::ColorPicker: drawColorWheel(cr, menu, cfg); break;
    case RadialLevel::SizeDial:    drawSizeDial(cr, menu, cfg);   break;
    case RadialLevel::Root:        drawRadialRoot(cr, menu, cfg); break;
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
                cairo_arc(cr, px + 18.0, iy + item_h / 2.0, 6.0, 0.0, 2.0 * pi);
                setColor(cr, *item.color);
                cairo_fill_preserve(cr);
                cairo_set_line_width(cr, 1.0);
                setColor(cr, Color::rgba(255, 255, 255, 0.55));
                cairo_stroke(cr);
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
