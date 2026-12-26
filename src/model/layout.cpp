#include "model/layout.hpp"

#include <algorithm>
#include <cmath>

namespace tabmgr {

// Полностью пересчитывает геометрию карты: положение scrim, строк, карточек, вьюпорта и прозрачностей.
void MapLayout::rebuild(
    const std::vector<WorkspaceInfo>& wss,
    std::vector<WindowCard>& wins,
    const Config& cfg,
    int mon_w,
    int mon_h,
    double vertical_scroll_row,
    std::unordered_map<uint64_t, int>& view_left_cache,
    const std::unordered_map<uint64_t, int>& col_scroll_map,
    const std::unordered_map<uint64_t, double>* row_slide_px) {
    const LayoutConfig l = cfg.layout.scaled();
    monitor_w = mon_w;
    monitor_h = mon_h;
    viewport_w = static_cast<int>(std::lround(mon_w * l.scale_k));

    // Проверяем, есть ли реально хотя бы одно плавающее окно (для показа разделителей).
    has_floating = false;
    for (const auto& w : wins) {
        if (w.is_floating || w.col <= 0) {
            has_floating = true;
            break;
        }
    }

    // Постоянно резервируем правую зону для плавающих окон (начиная с ~74% ширины экрана)
    // и оставляем небольшой отступ у самого правого края под перекидывание на соседний экран.
    float_card_size = l.row_height;
    float_divider_x = static_cast<int>(std::lround(mon_w * 0.74));
    float_zone_x = float_divider_x + l.card_gap * 2;
    const int right_edge_reserve = std::max(l.viewport_padding * 2, static_cast<int>(std::lround(mon_w * 0.03)));
    float_zone_w = std::max(float_card_size, mon_w - float_zone_x - right_edge_reserve);
    // Центрируем вьюпорт основных окон внутри левой области [0, float_divider_x).
    viewport_x = std::max(l.viewport_padding, (float_divider_x - viewport_w) / 2);

    int row_step = l.row_height + l.row_gap;
    scroll_area_h = l.visible_rows * row_step - l.row_gap + l.viewport_padding * 2 + l.peek_height * 2;
    int third_h = mon_h / 3;
    scrim_h = std::max(third_h, scroll_area_h + l.scrim_extra_padding);
    scrim_y = mon_h - scrim_h;
    scroll_area_y = scrim_y + (scrim_h - scroll_area_h) / 2;

    rows.clear();

    int max_ws_idx = 1;
    for (const auto& ws : wss) {
        max_ws_idx = std::max(max_ws_idx, ws.idx);
        std::vector<WindowCard*> ws_wins;
        for (auto& w : wins) {
            if (w.workspace_id == ws.id) ws_wins.push_back(&w);
        }
        if (ws_wins.empty() && !ws.is_focused) continue;

        WorkspaceRow row = buildWorkspaceRow(
            ws, ws_wins, mon_w, l, view_left_cache, col_scroll_map);
        if (row.cards.empty() && row.float_cards.empty()) continue;

        // Без clamp в 0: если слева много широких окон (left_width > viewport_x),
        // крайние просто уходят за левый край экрана, а center_idx остаётся строго в центре (viewport_x).
        int slide_px = 0;
        if (row_slide_px) {
            if (auto sit = row_slide_px->find(ws.id); sit != row_slide_px->end()) {
                slide_px = static_cast<int>(std::lround(sit->second));
            }
        }
        row.spacer_x = viewport_x - row.left_width + slide_px;

        auto it = col_scroll_map.find(ws.id);
        int scroll_step = (it != col_scroll_map.end()) ? it->second : 0;
        row.is_shifted = (scroll_step != 0);
        if (!row.is_shifted) {
            row.active_screen_x = viewport_x + slide_px;
        } else {
            row.active_screen_x.reset();
            int offset = 0;
            for (const auto& rc : row.cards) {
                bool is_vp_start = (rc.orig_col_idx - 1 == row.first_vp_idx);
                if (is_vp_start) {
                    row.active_screen_x = row.spacer_x + offset;
                    break;
                }
                offset += rc.width + l.card_gap;
            }
        }
        rows.push_back(std::move(row));
    }

    // Пустая строка "+ New" для создания нового рабочего стола в конце списка
    WorkspaceRow new_row;
    new_row.ws_id = 0;
    new_row.ws_idx = max_ws_idx + 1;
    new_row.is_new_ws_row = true;
    new_row.spacer_x = viewport_x;
    new_row.active_screen_x = viewport_x;
    rows.push_back(std::move(new_row));

    // Сбрасываем старые координаты карточек перед новым расчётом
    for (auto& w : wins) {
        w.rect = {};
        w.state = CardState::Normal;
        w.is_peek = false;
    }

    double max_row = maxScrollRow(cfg);
    double clamped_vscroll = std::max(0.0, std::min(max_row, vertical_scroll_row));
    int scroll_px = static_cast<int>(std::lround(clamped_vscroll * row_step));
    int center_top = scroll_px + l.peek_height + l.viewport_padding;
    int center_bottom = center_top + l.visible_rows * row_step - l.row_gap;

    for (size_t i = 0; i < rows.size(); ++i) {
        auto& row = rows[i];
        int row_local_top = l.peek_height + l.viewport_padding + static_cast<int>(i) * row_step;
        int row_local_bottom = row_local_top + l.row_height;

        if (row_local_top >= center_top - 2 && row_local_bottom <= center_bottom + 2) {
            row.opacity = 1.0;
        } else if ((row_local_bottom > scroll_px && row_local_top < center_top) ||
                   (row_local_top < scroll_px + scroll_area_h && row_local_bottom > center_bottom)) {
            row.opacity = cfg.theme.peek_row_opacity;
        } else {
            row.opacity = 0.0;
        }

        row.y = scroll_area_y + row_local_top - scroll_px;
        row.height = l.row_height;
        row.track_x = row.spacer_x;
        row.float_x = float_zone_x;

        if (row.is_new_ws_row) continue;

        auto applyCardGeometry = [&](RowCard& rc, int cx, int slot_idx) {
            rc.rect = {cx, row.y, rc.width, row.height};
            for (auto& w : wins) {
                if (w.id != rc.card_id) continue;
                w.ws_idx = row.ws_idx;
                w.slot_idx = slot_idx;
                w.is_peek = rc.is_peek;
                w.rect = rc.rect;

                bool is_anchor = (w.id == row.active_window_id) ||
                                 (row.active_window_id == 0 && w.is_focused);
                if (is_anchor && row.is_active) {
                    w.state = CardState::FocusedActive;
                } else if (is_anchor) {
                    w.state = CardState::TargetAnchor;
                } else {
                    w.state = CardState::Normal;
                }
                break;
            }
        };

        int cur_x = row.track_x;
        for (size_t c = 0; c < row.cards.size(); ++c) {
            applyCardGeometry(row.cards[c], cur_x, static_cast<int>(c));
            cur_x += row.cards[c].width + l.card_gap;
        }

        int fx = row.float_x;
        for (size_t c = 0; c < row.float_cards.size(); ++c) {
            applyCardGeometry(row.float_cards[c], fx, static_cast<int>(c));
            fx += row.float_cards[c].width + l.card_gap;
        }
    }
}

// Возвращает максимальный вертикальный скролл в строках.
double MapLayout::maxScrollRow(const Config& cfg) const {
    return std::max(0.0, static_cast<double>(static_cast<int>(rows.size()) - cfg.layout.visible_rows));
}

// Находит индекс строки активного рабочего стола (для центрирования при открытии).
int MapLayout::rowIndexForActive() const {
    for (size_t i = 0; i < rows.size(); ++i) {
        if (rows[i].is_active) return static_cast<int>(i);
    }
    return 0;
}

// Возвращает id карточки окна под координатами (px, py) среди видимых строк или 0, если мимо.
uint64_t MapLayout::hitTestCard(int px, int py) const {
    if (py < scroll_area_y || py > scroll_area_y + scroll_area_h) return 0;
    for (const auto& row : rows) {
        if (row.is_new_ws_row || row.opacity <= 0.01) continue;
        if (py < row.y || py > row.y + row.height) continue;
        for (const auto& rc : row.float_cards) {
            if (rc.card_id != 0 && rc.rect.contains(px, py)) {
                return rc.card_id;
            }
        }
        // Не попадаем в тайловые карточки, если курсор находится правее разделителя плавающей зоны.
        if (has_floating && px >= float_divider_x) continue;
        for (const auto& rc : row.cards) {
            if (rc.card_id != 0 && rc.rect.contains(px, py)) {
                return rc.card_id;
            }
        }
    }
    return 0;
}

// Проверяет, попал ли клик в слот создания нового стола "+ New".
const WorkspaceRow* MapLayout::hitTestNewWsRow(int px, int py) const {
    if (py < scroll_area_y || py > scroll_area_y + scroll_area_h) return nullptr;
    for (const auto& row : rows) {
        if (!row.is_new_ws_row || row.opacity <= 0.01) continue;
        if (px >= row.spacer_x && px <= row.spacer_x + viewport_w &&
            py >= row.y && py <= row.y + row.height) {
            return &row;
        }
    }
    return nullptr;
}

// Возвращает строку рабочего стола, в чью правую зону плавающих окон попали координаты (px, py).
const WorkspaceRow* MapLayout::hitTestFloatZone(int px, int py) const {
    if (px < float_divider_x || py < scroll_area_y || py > scroll_area_y + scroll_area_h) return nullptr;
    for (const auto& row : rows) {
        if (row.is_new_ws_row || row.opacity <= 0.01) continue;
        if (py >= row.y && py <= row.y + row.height) {
            return &row;
        }
    }
    return nullptr;
}

// Определяет целевую строку, слот вставки и координаты вертикальной полоски при drag-and-drop.
DropTarget MapLayout::computeDropTarget(
    int px,
    int py,
    int source_ws_idx,
    int orig_slot_idx,
    const LayoutConfig& cfg) const {
    const LayoutConfig l = cfg.scaled();
    DropTarget res;

    // 1. Проверяем попадание в горизонтальный зазор между строками (или над самой первой строкой)
    //    для создания нового рабочего стола прямо в этом месте: ------[+]------
    const int gap_half = std::max(10, l.row_gap / 2 + 4);
    const WorkspaceRow* prev_row = nullptr;
    for (const auto& row : rows) {
        if (row.opacity <= 0.01) continue;
        if (!row.is_new_ws_row) {
            if (!prev_row) {
                int top_mid = row.y - l.row_gap / 2;
                if (py >= top_mid - gap_half && py <= top_mid + gap_half) {
                    res.valid = true;
                    res.is_between_rows = true;
                    res.target_ws_idx = row.ws_idx;
                    res.indicator_x = viewport_x;
                    res.indicator_y = top_mid;
                    return res;
                }
            } else {
                int mid_y = (prev_row->y + prev_row->height + row.y) / 2;
                if (py >= mid_y - gap_half && py <= mid_y + gap_half) {
                    res.valid = true;
                    res.is_between_rows = true;
                    res.target_ws_idx = row.ws_idx;
                    res.indicator_x = viewport_x;
                    res.indicator_y = mid_y;
                    return res;
                }
            }
        }
        prev_row = &row;
    }

    const WorkspaceRow* target = nullptr;
    for (const auto& row : rows) {
        if (row.opacity <= 0.01) continue;
        if (py >= row.y - l.row_gap / 2 && py <= row.y + row.height + l.row_gap / 2) {
            target = &row;
            break;
        }
    }
    if (!target) return res;

    res.valid = true;
    res.target_ws_idx = target->ws_idx;
    res.is_new_ws_row = target->is_new_ws_row;
    res.indicator_y = target->y;
    res.indicator_h = target->height;

    if (target->is_new_ws_row) {
        res.slot = 0;
        res.indicator_x = target->spacer_x - l.drop_indicator_width / 2;
        return res;
    }

    const auto& cards = target->cards;
    int slot = static_cast<int>(cards.size());
    int line_x = target->track_x;

    if (!cards.empty()) {
        int cur_x = target->track_x;
        std::vector<std::tuple<int, int, int>> bounds;
        bounds.reserve(cards.size());
        for (const auto& rc : cards) {
            bounds.emplace_back(cur_x, cur_x + rc.width, cur_x + rc.width / 2);
            cur_x += rc.width + l.card_gap;
        }

        if (px < std::get<2>(bounds.front())) {
            slot = 0;
            line_x = std::get<0>(bounds.front());
        } else if (px >= std::get<2>(bounds.back())) {
            slot = static_cast<int>(bounds.size());
            line_x = std::get<1>(bounds.back()) + l.card_gap / 2;
        } else {
            for (size_t i = 1; i < bounds.size(); ++i) {
                if (px >= std::get<2>(bounds[i - 1]) && px < std::get<2>(bounds[i])) {
                    slot = static_cast<int>(i);
                    line_x = (std::get<1>(bounds[i - 1]) + std::get<0>(bounds[i])) / 2;
                    break;
                }
            }
        }
    }

    res.slot = slot;
    res.indicator_x = line_x - l.drop_indicator_width / 2;

    // Проверяем, не совпадает ли слот с исходной позицией перетаскиваемого тайлового окна.
    if (orig_slot_idx >= 0 && target->ws_idx == source_ws_idx && (slot == orig_slot_idx || slot == orig_slot_idx + 1)) {
        res.valid = false; // Исходное место — индикатор не показываем
    }
    return res;
}

} // namespace tabmgr
