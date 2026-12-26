#include "ui/renderer.hpp"
#include "menu/menu_icons.hpp"
#include "ui/renderer_draw.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <librsvg/rsvg.h>
#include <pango/pangocairo.h>
#include <unordered_map>

namespace tabmgr {

namespace {

constexpr int kActionIconPx = 22;
using rdraw::drawEllipsizedLine;
using rdraw::lerpColor;
using rdraw::roundedRectPath;
using rdraw::setColor;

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
    const std::vector<WindowCard>& windows,
    const RenderView& view,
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

    static const DragState kEmptyDrag;
    static const DropTarget kEmptyDrop;
    static const DropAnim kEmptyDropAnim;
    static const std::unordered_map<uint64_t, ClosingCardAnim> kEmptyClosing;
    const auto& drag = view.drag ? *view.drag : kEmptyDrag;
    const auto& drop_target = view.drop_target ? *view.drop_target : kEmptyDrop;
    const auto& closing = view.closing_cards ? *view.closing_cards : kEmptyClosing;
    for (const auto& row : layout.rows) {
        if (row.opacity <= 0.01) continue;
        if (row.is_new_ws_row) {
            bool drop_hover = drag.is_dragging && drop_target.is_new_ws_row && drop_target.valid;
            double ht = drop_hover ? 1.0 : view.new_ws_hover_t;
            drawNewWsSlot(cr, row, layout, cfg, ht);
            continue;
        }
        auto drawRowCards = [&](const std::vector<RowCard>& list) {
            for (const auto& rc : list) {
                if (rc.card_id == 0) continue;
                // Закрывающиеся карточки рисуем ниже отдельно — с наклоном и исчезновением.
                if (closing.count(rc.card_id) > 0) continue;
                const WindowCard* card = nullptr;
                for (const auto& w : windows) {
                    if (w.id == rc.card_id) { card = &w; break; }
                }
                if (!card) continue;
                bool is_placeholder = drag.is_dragging &&
                    std::find(drag.moving_ids.begin(), drag.moving_ids.end(), card->id) != drag.moving_ids.end();
                drawCard(
                    cr, *card,
                    card->rect.x, card->rect.y, card->rect.w, card->rect.h,
                    row.opacity, false, is_placeholder, cfg);
            }
        };

        // Тайловые карточки клипуем слева от разделителя плавающей зоны, чтобы не перекрывать карусель справа.
        if (layout.has_floating) {
            cairo_save(cr);
            cairo_rectangle(cr, 0, layout.scroll_area_y, layout.float_divider_x, layout.scroll_area_h);
            cairo_clip(cr);
        }
        drawRowCards(row.cards);
        if (layout.has_floating) cairo_restore(cr);

        // Плавающие карточки в отдельной правой карусели строки (квадратные), клипуем в пределах | float, float, ... |.
        if (layout.has_floating && !row.float_cards.empty()) {
            cairo_save(cr);
            cairo_rectangle(cr, layout.float_zone_x, layout.scroll_area_y, layout.float_zone_w, layout.scroll_area_h);
            cairo_clip(cr);
            drawRowCards(row.float_cards);
            cairo_restore(cr);
        }

        // Подсветка целевой зоны при перетаскивании окна в правую зону плавающих окон.
        if (drag.is_dragging && drag.float_target_ws_idx == row.ws_idx) {
            cairo_save(cr);
            const double dashes[] = {5.0, 4.0};
            cairo_set_dash(cr, dashes, 2, 0.0);
            cairo_set_line_width(cr, cfg.layout.scaled().border_width + 0.5);
            setColor(cr, cfg.theme.active_border, 0.9 * row.opacity);
            roundedRectPath(cr, row.float_x, row.y, layout.float_zone_w, row.height, cfg.layout.scaled().card_radius);
            cairo_stroke(cr);
            cairo_restore(cr);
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

    // Вертикальные пунктирные границы зоны плавающих окон: | float, float, ... |
    // Показываются только когда реально есть хотя бы одно плавающее окно.
    if (layout.has_floating) {
        cairo_save(cr);
        const double dashes[] = {6.0, 5.0};
        cairo_set_dash(cr, dashes, 2, 0.0);
        cairo_set_line_width(cr, std::max(1.0, static_cast<double>(cfg.layout.scaled().border_width)));
        setColor(cr, cfg.theme.viewport_border, 0.55);
        cairo_move_to(cr, layout.float_divider_x + 0.5, layout.scroll_area_y);
        cairo_line_to(cr, layout.float_divider_x + 0.5, layout.scroll_area_y + layout.scroll_area_h);
        const double right_x = layout.float_zone_x + layout.float_zone_w + 0.5;
        cairo_move_to(cr, right_x, layout.scroll_area_y);
        cairo_line_to(cr, right_x, layout.scroll_area_y + layout.scroll_area_h);
        cairo_stroke(cr);
        cairo_restore(cr);
    }

    cairo_restore(cr);

    // Индикатор места вставки и призрак под курсором рисуем поверх всего
    if (drag.is_dragging) {
        if (drop_target.valid) {
            if (drop_target.is_between_rows) {
                // Горизонтальная пунктирная линия вставки нового стола с плюсиком по центру: ------[+]------
                const double mid_y = drop_target.indicator_y + 0.5;
                const double center_x = layout.viewport_x + layout.viewport_w / 2.0;
                const double span_left = std::max(8.0, static_cast<double>(layout.viewport_x) - 140.0);
                const double max_right = (layout.float_divider_x > 0)
                    ? static_cast<double>(layout.float_divider_x - 10)
                    : static_cast<double>(layout.monitor_w - 8);
                const double span_right = std::min(max_right, static_cast<double>(layout.viewport_x + layout.viewport_w) + 140.0);
                const double box = 16.0;

                cairo_save(cr);
                const double dashes[] = {6.0, 4.0};
                cairo_set_dash(cr, dashes, 2, 0.0);
                cairo_set_line_width(cr, 2.0);
                setColor(cr, cfg.theme.active_border);
                cairo_move_to(cr, span_left, mid_y);
                cairo_line_to(cr, center_x - box / 2.0 - 4.0, mid_y);
                cairo_move_to(cr, center_x + box / 2.0 + 4.0, mid_y);
                cairo_line_to(cr, span_right, mid_y);
                cairo_stroke(cr);

                cairo_set_dash(cr, nullptr, 0, 0.0);
                roundedRectPath(cr, center_x - box / 2.0, mid_y - box / 2.0, box, box, 4.0);
                setColor(cr, Color::rgba(22, 26, 36, 0.96));
                cairo_fill_preserve(cr);
                cairo_set_line_width(cr, 1.5);
                setColor(cr, cfg.theme.active_border);
                cairo_stroke(cr);

                cairo_set_line_width(cr, 1.8);
                cairo_move_to(cr, center_x - 4.0, mid_y);
                cairo_line_to(cr, center_x + 4.0, mid_y);
                cairo_move_to(cr, center_x, mid_y - 4.0);
                cairo_line_to(cr, center_x, mid_y + 4.0);
                cairo_stroke(cr);
                cairo_restore(cr);
            } else {
                setColor(cr, cfg.theme.drop_indicator);
                roundedRectPath(cr, drop_target.indicator_x, drop_target.indicator_y, cfg.layout.scaled().drop_indicator_width, drop_target.indicator_h, 2);
                cairo_fill(cr);
            }
        }
        if (drag.ghost_card) {
            int gx = static_cast<int>(std::lround(view.cursor_x - drag.grab_offset_x));
            int gy = static_cast<int>(std::lround(view.cursor_y - drag.grab_offset_y));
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

    const auto& drop_anim = view.drop_anim ? *view.drop_anim : kEmptyDropAnim;
    if (drop_anim.active && drop_anim.card) {
        double raw_t = std::max(0.0, std::min(1.0, drop_anim.elapsed / std::max(0.001, drop_anim.duration)));
        double ease = 1.0 - std::pow(1.0 - raw_t, 3.0); // ease-out cubic
        int gx = static_cast<int>(std::lround(drop_anim.start_x + (drop_anim.target_x - drop_anim.start_x) * ease));
        int gy = static_cast<int>(std::lround(drop_anim.start_y + (drop_anim.target_y - drop_anim.start_y) * ease));
        drawCard(cr, *drop_anim.card, gx, gy, drop_anim.w, drop_anim.h, 1.0, true, false, cfg);
    }

    if (view.radial_menu && view.radial_menu->isOpen()) {
        drawRadialMenu(cr, *view.radial_menu, cfg);
    }
    if (view.list_menu && view.list_menu->isOpen()) {
        drawListMenu(cr, *view.list_menu, cfg);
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

// Рендерит встроенный SVG-значок один раз в белую маску и кэширует её в памяти Renderer.
cairo_surface_t* Renderer::getActionIconMask(MenuAction act, bool alt_variant, int px) {
    int key = (static_cast<int>(act) * 2 + (alt_variant ? 1 : 0)) | (px << 8);
    auto it = radial_icon_cache_.find(key);
    if (it != radial_icon_cache_.end()) return it->second;

    const char* svg = menu_icons::svgFor(act, alt_variant);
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

} // namespace tabmgr
