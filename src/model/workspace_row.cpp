#include "model/workspace_row.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace tabmgr {

namespace {

struct CardBound {
    const WindowCard* win = nullptr;
    int x_start = 0;
    int x_end = 0;
    int width = 0;
};

// Фильтрует только тайловые окна (!is_floating && col > 0) и сортирует их по колонке и строке в ленте Niri.
std::vector<WindowCard*> sortTiled(const std::vector<WindowCard*>& wins) {
    std::vector<WindowCard*> tiled;
    for (WindowCard* w : wins) {
        if (!w->is_floating && w->col > 0) tiled.push_back(w);
    }
    std::sort(tiled.begin(), tiled.end(), [](const WindowCard* a, const WindowCard* b) {
        if (a->col != b->col) return a->col < b->col;
        return a->row < b->row;
    });
    return tiled;
}

// Вычисляет координаты начала/конца (x_start..x_end) и ширину каждой карточки в полной ленте стола.
template <typename CardPtr>
std::vector<CardBound> computeBounds(
    const std::vector<CardPtr>& tiled,
    int monitor_width,
    const LayoutConfig& cfg,
    int& total_width) {
    std::vector<CardBound> bounds;
    bounds.reserve(tiled.size());
    int cur_x = 0;
    for (size_t i = 0; i < tiled.size(); ++i) {
        int w_px = tiled[i]->computeCardWidth(monitor_width, cfg.scale_k, cfg.min_card_width);
        bounds.push_back({tiled[i], cur_x, cur_x + w_px, w_px});
        cur_x += w_px + (i + 1 < tiled.size() ? cfg.card_gap : 0);
    }
    total_width = cur_x;
    return bounds;
}

// Сдвигает левый край камеры view_left так, чтобы карточка b целиком попадала в видимый вьюпорт.
void clampViewToCard(int& view_left, const CardBound& b, int viewport_w, int total_w) {
    if (b.width >= viewport_w - 5) {
        view_left = b.x_start;
    } else if (b.x_end > view_left + viewport_w) {
        view_left = b.x_end - viewport_w;
    } else if (b.x_start < view_left) {
        view_left = b.x_start;
    }
    view_left = std::max(0, std::min(view_left, std::max(0, total_w - viewport_w)));
}

// Восстанавливает текущую позицию камеры Niri (view_left) для стола:
// использует кэш, а при первом расчёте проигрывает историю фокуса по focus_timestamp.
int reconstructViewLeft(
    uint64_t ws_id,
    const std::vector<CardBound>& bounds,
    int total_w,
    int viewport_w,
    int anchor_idx,
    std::unordered_map<uint64_t, int>& view_left_cache) {
    if (total_w <= viewport_w || bounds.empty() || anchor_idx < 0) return 0;

    int view_left = 0;
    auto it = view_left_cache.find(ws_id);
    if (it != view_left_cache.end()) {
        view_left = it->second;
    } else {
        std::vector<CardBound> chrono = bounds;
        std::sort(chrono.begin(), chrono.end(), [](const CardBound& a, const CardBound& b) {
            return a.win->focus_timestamp_ns < b.win->focus_timestamp_ns;
        });
        for (const auto& cb : chrono) {
            clampViewToCard(view_left, cb, viewport_w, total_w);
        }
    }

    clampViewToCard(view_left, bounds[anchor_idx], viewport_w, total_w);
    view_left_cache[ws_id] = view_left;
    return view_left;
}

} // namespace

// Собирает строку рабочего стола: сортирует тайловые и плавающие окна, находит вьюпорт
// и обрезает ленту до visible_side_cards с обеих сторон (+ peek-карточки по краям).
WorkspaceRow buildWorkspaceRow(
    const WorkspaceInfo& ws,
    const std::vector<WindowCard*>& ws_windows,
    int monitor_width,
    const LayoutConfig& cfg,
    std::unordered_map<uint64_t, int>& view_left_cache,
    const std::unordered_map<uint64_t, int>& col_scroll_map) {
    WorkspaceRow row;
    row.ws_id = ws.id;
    row.ws_idx = ws.idx;
    row.is_active = ws.is_active || ws.is_focused;
    row.active_window_id = ws.active_window_id;

    int viewport_w = static_cast<int>(std::lround(monitor_width * cfg.scale_k));
    std::vector<WindowCard*> tiled = sortTiled(ws_windows);

    std::vector<RowCard> all_tiled_cards;
    all_tiled_cards.reserve(tiled.size());
    for (size_t i = 0; i < tiled.size(); ++i) {
        all_tiled_cards.push_back({
            tiled[i]->id,
            tiled[i]->computeCardWidth(monitor_width, cfg.scale_k, cfg.min_card_width),
            static_cast<int>(i + 1),
            false,
            tiled[i]->col,
            {},
        });
    }

    std::vector<WindowCard*> float_wins;
    for (WindowCard* w : ws_windows) {
        if (w->is_floating || w->col <= 0) float_wins.push_back(w);
    }
    std::sort(float_wins.begin(), float_wins.end(), [](const WindowCard* a, const WindowCard* b) {
        return a->id < b->id;
    });

    std::vector<RowCard> floating_cards;
    floating_cards.reserve(float_wins.size());
    for (size_t i = 0; i < float_wins.size(); ++i) {
        floating_cards.push_back({
            float_wins[i]->id,
            cfg.row_height, // Стандартный квадратный размер (row_height x row_height)
            static_cast<int>(i + 1),
            false,
            0,
            {},
        });
    }

    int total_tiled_w = 0;
    std::vector<CardBound> bounds = computeBounds(tiled, monitor_width, cfg, total_tiled_w);

    int anchor_idx = -1;
    for (size_t i = 0; i < bounds.size(); ++i) {
        if (bounds[i].win->id == ws.active_window_id ||
            (ws.active_window_id == 0 && bounds[i].win->is_focused)) {
            anchor_idx = static_cast<int>(i);
            break;
        }
    }
    if (anchor_idx == -1 && !bounds.empty()) {
        uint64_t best_ts = 0;
        anchor_idx = 0;
        for (size_t i = 0; i < bounds.size(); ++i) {
            if (bounds[i].win->focus_timestamp_ns > best_ts) {
                best_ts = bounds[i].win->focus_timestamp_ns;
                anchor_idx = static_cast<int>(i);
            }
        }
    }

    int view_left = reconstructViewLeft(ws.id, bounds, total_tiled_w, viewport_w, anchor_idx, view_left_cache);

    std::vector<int> vp_indices;
    for (size_t i = 0; i < bounds.size(); ++i) {
        if (bounds[i].x_end > view_left + 2 && bounds[i].x_start < view_left + viewport_w - 2) {
            vp_indices.push_back(static_cast<int>(i));
        }
    }
    if (vp_indices.empty() && !bounds.empty()) {
        vp_indices.push_back(anchor_idx >= 0 ? anchor_idx : 0);
    }

    int first_vp = vp_indices.empty() ? 0 : vp_indices.front();
    int side_k = std::max(0, cfg.visible_side_cards);
    int total_tiled = static_cast<int>(all_tiled_cards.size());

    // Поджимаем карточки на величину внутренних зазоров ТОЛЬКО если без зазоров они реально
    // помещаются во вьюпорт (например, 50%+50% или 33%+33%+33%).
    // Случай 50%+100% (sum_w=288 > viewport_w=192) НЕ сжимаем — правое окно честно торчит за рамкой.
    if (vp_indices.size() >= 2 && !all_tiled_cards.empty()) {
        int sum_w = 0;
        for (int idx : vp_indices) sum_w += all_tiled_cards[idx].width;
        int gaps_w = static_cast<int>(vp_indices.size() - 1) * cfg.card_gap;
        int target_sum = viewport_w - gaps_w;
        if (sum_w <= viewport_w + 4 && sum_w > target_sum && target_sum > static_cast<int>(vp_indices.size()) * 16) {
            int assigned = 0;
            for (size_t i = 0; i < vp_indices.size(); ++i) {
                int idx = vp_indices[i];
                int new_w = (i + 1 == vp_indices.size())
                    ? (target_sum - assigned)
                    : static_cast<int>(std::lround(all_tiled_cards[idx].width * static_cast<double>(target_sum) / sum_w));
                new_w = std::max(16, new_w);
                all_tiled_cards[idx].width = new_w;
                assigned += new_w;
            }
        }
    }

    row.first_vp_idx = first_vp;
    row.total_tiled = total_tiled;

    // Горизонтальный скролл активен, если окон >= 3, и позволяет докрутить
    // любое окно — от самого первого (0) до самого последнего (total_tiled - 1) — прямо в центр.
    bool can_scroll = (total_tiled >= 3);
    row.min_scroll_step = can_scroll ? -first_vp : 0;
    row.max_scroll_step = can_scroll ? (total_tiled - 1 - first_vp) : 0;

    int scroll_step = 0;
    if (can_scroll) {
        if (auto it = col_scroll_map.find(ws.id); it != col_scroll_map.end()) scroll_step = it->second;
        scroll_step = std::max(row.min_scroll_step, std::min(row.max_scroll_step, scroll_step));
    }

    int center_idx = std::max(0, std::min(total_tiled - 1, first_vp + scroll_step));
    int left_end = std::max(0, center_idx - side_k);
    int right_end = std::min(total_tiled, center_idx + side_k + 1);
    bool has_left_peek = left_end > 0;
    bool has_right_peek = right_end < total_tiled;
    int slice_start = has_left_peek ? left_end - 1 : left_end;
    int slice_end = has_right_peek ? right_end + 1 : right_end;

    std::vector<RowCard> sliced_tiled;
    for (int i = slice_start; i < slice_end; ++i) {
        RowCard rc = all_tiled_cards[i];
        rc.is_peek = (has_left_peek && i == slice_start) || (has_right_peek && i == slice_end - 1);
        sliced_tiled.push_back(rc);
    }

    // Выравнивание относительно center_idx.
    // При scroll_step == 0 учитываем реальное смещение камеры внутри first_vp (view_left - x_start):
    // например, когда слева видна правая половина 100%-го VS Code, а справа весь 50%-й Foot.
    for (const auto& rc : sliced_tiled) {
        if (rc.orig_col_idx - 1 < center_idx) {
            row.left_width += rc.width + cfg.card_gap;
        }
    }
    if (scroll_step == 0 && !bounds.empty() && first_vp >= 0 && first_vp < static_cast<int>(bounds.size())) {
        int intra_offset = std::max(0, view_left - bounds[first_vp].x_start);
        row.left_width += intra_offset;
    }

    row.cards = std::move(sliced_tiled);
    row.float_cards = std::move(floating_cards);

    int total_sliced_w = 0;
    for (size_t i = 0; i < row.cards.size(); ++i) {
        total_sliced_w += row.cards[i].width + (i + 1 < row.cards.size() ? cfg.card_gap : 0);
    }
    row.right_span = std::max(viewport_w, total_sliced_w - row.left_width);
    return row;
}

// Вычисляет 1–2 id окон, на которые нужно перевести фокус после перемещения карточки,
// чтобы якорное окно осталось в той же половине экрана (левой или правой).
std::vector<uint64_t> computeViewportRestoreSequence(
    const std::vector<WindowCard>& all_windows,
    uint64_t ws_id,
    uint64_t anchor_win_id,
    const WindowCard& moved_win,
    int new_col_idx,
    bool is_moved_into_ws,
    int monitor_width,
    const LayoutConfig& cfg) {
    int viewport_w = static_cast<int>(std::lround(monitor_width * cfg.scale_k));
    std::vector<const WindowCard*> tiled;
    for (const auto& w : all_windows) {
        if (w.workspace_id == ws_id && !w.is_floating && w.col > 0) {
            tiled.push_back(&w);
        }
    }
    std::sort(tiled.begin(), tiled.end(), [](const WindowCard* a, const WindowCard* b) {
        if (a->col != b->col) return a->col < b->col;
        return a->row < b->row;
    });

    int total_w = 0;
    std::vector<CardBound> bounds = computeBounds(tiled, monitor_width, cfg, total_w);

    auto anchor_it = std::find_if(bounds.begin(), bounds.end(), [anchor_win_id](const CardBound& b) {
        return b.win->id == anchor_win_id;
    });
    if (anchor_it == bounds.end() || anchor_it->width >= viewport_w) {
        return {anchor_win_id};
    }

    int view_left = 0;
    if (total_w > viewport_w) {
        std::vector<CardBound> ordered = bounds;
        std::sort(ordered.begin(), ordered.end(), [anchor_win_id](const CardBound& a, const CardBound& b) {
            bool is_a = (a.win->id == anchor_win_id);
            bool is_b = (b.win->id == anchor_win_id);
            if (is_a != is_b) return is_b;
            return a.win->focus_timestamp_ns < b.win->focus_timestamp_ns;
        });
        for (const auto& item : ordered) {
            if (item.x_start < view_left) view_left = item.x_start;
            else if (item.x_end > view_left + viewport_w) view_left = item.x_end - viewport_w;
        }
        view_left = std::max(0, std::min(view_left, total_w - viewport_w));
    }

    int dist_left = std::abs(anchor_it->x_start - view_left);
    int dist_right = std::abs((view_left + viewport_w) - anchor_it->x_end);
    bool was_on_right = dist_right < dist_left && anchor_it->x_start > view_left;

    std::vector<uint64_t> post_ids;
    post_ids.reserve(tiled.size() + 1);
    for (const WindowCard* w : tiled) {
        if (w->id != moved_win.id) post_ids.push_back(w->id);
    }
    if (is_moved_into_ws && !moved_win.is_floating) {
        int insert_idx = std::max(0, std::min(new_col_idx - 1, static_cast<int>(post_ids.size())));
        post_ids.insert(post_ids.begin() + insert_idx, moved_win.id);
    }

    auto pos = std::find(post_ids.begin(), post_ids.end(), anchor_win_id);
    if (pos == post_ids.end()) return {anchor_win_id};
    size_t idx = static_cast<size_t>(pos - post_ids.begin());

    if (was_on_right && idx > 0) {
        return {post_ids[idx - 1], anchor_win_id};
    }
    if (!was_on_right && idx + 1 < post_ids.size()) {
        return {post_ids[idx + 1], anchor_win_id};
    }
    return {anchor_win_id};
}

} // namespace tabmgr
