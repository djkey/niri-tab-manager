#include "input.hpp"
#include "process_control.hpp"

#include <algorithm>
#include <linux/input-event-codes.h>
#include <xkbcommon/xkbcommon-keysyms.h>

namespace tabmgr {

// Сбрасывает состояние перетаскивания, меню, выделения, hover и скролла при новом открытии карты.
void InputController::reset(const MapLayout& layout, uint64_t active_win_id) {
    drag_ = {};
    drop_target_ = {};
    radial_menu_.cancel();
    multi_selected_.clear();
    new_ws_hovered_ = false;
    hovered_card_id_ = 0;
    initial_active_win_id_ = active_win_id;
    col_scroll_map_.clear();
    vscroll_row_ = static_cast<double>(layout.rowIndexForActive());
}

// Синхронизирует флаг is_selected на всех карточках:
// - всегда подсвечивает окна из multi_selected_ (Alt);
// - при зажатых Shift / Ctrl подсвечивает всю выборку относительно карточки под курсором.
void InputController::syncSelectionFlags(const MapLayout&, NiriIpc& niri) const {
    std::unordered_set<uint64_t> preview = multi_selected_;

    if (drag_.is_dragging) {
        for (uint64_t id : drag_.moving_ids) preview.insert(id);
    } else if ((mods_.shift || mods_.ctrl) && hovered_card_id_ != 0) {
        if (const WindowCard* hovered = niri.findWindowById(hovered_card_id_)) {
            for (uint64_t id : resolveTargetWindows(hovered, mods_, niri)) {
                preview.insert(id);
            }
        }
    }

    for (auto& w : niri.windowsMut()) {
        w.is_selected = (preview.count(w.id) > 0);
    }
}

// Единая функция выбора целевых окон для ЛКМ, СКМ и ПКМ по модификаторам Shift/Ctrl/Alt.
std::vector<uint64_t> InputController::resolveTargetWindows(
    const WindowCard* card,
    const Modifiers& mods,
    const NiriIpc& niri) const {
    std::vector<uint64_t> result;
    if (!card) return result;

    if (mods.shift || mods.ctrl) {
        for (const auto& w : niri.windows()) {
            bool match_app = !mods.shift || (w.app_id == card->app_id);
            bool match_row = !mods.ctrl || (w.workspace_id == card->workspace_id);
            if (match_app && match_row) {
                result.push_back(w.id);
            }
        }
    } else {
        result.push_back(card->id);
    }

    if (mods.alt && !multi_selected_.empty()) {
        std::unordered_set<uint64_t> merged(result.begin(), result.end());
        for (uint64_t id : multi_selected_) {
            if (merged.insert(id).second) result.push_back(id);
        }
    }
    return result;
}

// Обновляет активные модификаторы. При отпускании Alt без активного drag сбрасывает мультивыбор.
InputResult InputController::onModifiersChanged(const Modifiers& mods, MapLayout& layout, NiriIpc& niri) {
    InputResult res;
    bool alt_released = mods_.alt && !mods.alt;
    bool changed = (mods_.shift != mods.shift) || (mods_.ctrl != mods.ctrl) || (mods_.alt != mods.alt);
    mods_ = mods;

    if (alt_released && !drag_.active_press && !radial_menu_.isOpen() && !multi_selected_.empty()) {
        multi_selected_.clear();
        res.dirty = true;
    }
    if (changed) {
        syncSelectionFlags(layout, niri);
        res.dirty = true;
    }
    return res;
}

// Обрабатывает движение курсора: обновление кругового меню, drag-and-drop или hover.
InputResult InputController::onPointerMotion(double x, double y, MapLayout& layout, NiriIpc& niri, const Config& cfg) {
    InputResult res;
    cursor_x_ = x;
    cursor_y_ = y;

    if (radial_menu_.isOpen()) {
        if (radial_menu_.updateCursor(x, y)) res.dirty = true;
        return res;
    }

    int ix = static_cast<int>(x);
    int iy = static_cast<int>(y);

    if (drag_.active_press) {
        double dx = x - drag_.press_x;
        double dy = y - drag_.press_y;
        double thresh = static_cast<double>(cfg.layout.drag_threshold_px);
        if (!drag_.is_dragging && (dx * dx + dy * dy > thresh * thresh)) {
            drag_.is_dragging = true;
            res.dirty = true;
        }
        if (drag_.is_dragging) {
            drop_target_ = layout.computeDropTarget(ix, iy, drag_.source_ws_idx, drag_.orig_slot_idx, cfg.layout);
            res.dirty = true;
        }
        return res;
    }

    WindowCard* hit = layout.hitTestCard(ix, iy);
    uint64_t new_hover_id = hit ? hit->id : 0;
    bool new_ws_hover = (layout.hitTestNewWsRow(ix, iy) != nullptr);

    if (new_hover_id != hovered_card_id_ || new_ws_hover != new_ws_hovered_) {
        for (const auto& row : layout.rows) {
            for (const auto& rc : row.cards) {
                if (rc.card) rc.card->is_hovered = (rc.card->id == new_hover_id);
            }
        }
        hovered_card_id_ = new_hover_id;
        new_ws_hovered_ = new_ws_hover;
        if (mods_.shift || mods_.ctrl) {
            syncSelectionFlags(layout, niri);
        }
        res.dirty = true;
    }
    return res;
}

// Вычисляет индекс колонки в Niri (1-based) для целевого слота вставки.
int InputController::computeTargetColIndex(
    const MapLayout& layout,
    const DropTarget& dt,
    uint64_t moved_id) const {
    if (dt.is_new_ws_row) return 1;
    const WorkspaceRow* target_row = nullptr;
    for (const auto& row : layout.rows) {
        if (row.ws_idx == dt.target_ws_idx) {
            target_row = &row;
            break;
        }
    }
    if (!target_row) return 1;

    bool is_same_ws = (target_row->ws_idx == drag_.source_ws_idx);
    int moved_col = drag_.ghost_card ? drag_.ghost_card->col : 0;

    int insert_slot = (is_same_ws && dt.slot > drag_.orig_slot_idx) ? (dt.slot - 1) : dt.slot;

    std::vector<const WindowCard*> others;
    for (const auto& rc : target_row->cards) {
        if (rc.card && rc.card->id != moved_id) others.push_back(rc.card);
    }
    if (others.empty()) return 1;
    if (insert_slot <= 0) {
        return std::max(1, others.front()->col > 0 ? others.front()->col : 1);
    }
    if (insert_slot >= static_cast<int>(others.size())) {
        int last_col = others.back()->col > 0 ? others.back()->col : static_cast<int>(others.size());
        return is_same_ws ? last_col : (last_col + 1);
    }
    int right_col = others[insert_slot]->col > 0 ? others[insert_slot]->col : (insert_slot + 1);
    if (is_same_ws && moved_col > 0 && moved_col < right_col) {
        return std::max(1, right_col - 1);
    }
    return right_col;
}

// Выполняет действие, выбранное в круговом меню (1-го или 2-го уровня), для всех целевых окон.
void InputController::applyRadialResult(
    const RadialResult& rr,
    const std::vector<uint64_t>& ids,
    bool apply_to_app,
    NiriIpc& niri) {
    RadialAction act = rr.action;
    if (act == RadialAction::None || ids.empty()) return;

    if (act == RadialAction::Freeze) {
        std::vector<int32_t> pids;
        bool any_frozen = false;
        for (uint64_t id : ids) {
            if (const WindowCard* w = niri.findWindowById(id)) {
                if (w->effectiveFrozen()) any_frozen = true;
                if (w->pid > 0) pids.push_back(w->pid);
            }
        }
        process_control::setFrozen(pids, !any_frozen);
        return;
    }

    if (act == RadialAction::HardKill) {
        std::vector<int32_t> pids;
        for (uint64_t id : ids) {
            if (const WindowCard* w = niri.findWindowById(id)) {
                if (w->pid > 0) pids.push_back(w->pid);
            }
        }
        process_control::hardKill(pids);
        return;
    }

    if (act == RadialAction::ToggleFloat) {
        for (uint64_t id : ids) {
            niri.toggleWindowFloating(id);
        }
        return;
    }

    if (act == RadialAction::Fullscreen && ids.size() == 1) {
        niri.fullscreenWindow(ids.front());
        return;
    }

    if (act == RadialAction::ApplyWidth && ids.size() == 1) {
        niri.setWindowWidthProportion(ids.front(), rr.width_proportion);
        return;
    }

    if (act == RadialAction::ApplyColor && rr.color.has_value()) {
        for (uint64_t id : ids) {
            for (auto& w : niri.windowsMut()) {
                if (w.id != id) continue;
                if (w.app && apply_to_app) {
                    w.app->custom_color = rr.color;
                    w.custom_color.reset();
                } else {
                    w.custom_color = rr.color;
                }
                break;
            }
        }
        return;
    }

    if (act == RadialAction::ResetColor) {
        for (uint64_t id : ids) {
            for (auto& w : niri.windowsMut()) {
                if (w.id != id) continue;
                w.custom_color.reset();
                if (w.app) w.app->custom_color.reset();
                break;
            }
        }
        return;
    }
}

// СКМ — мягкое закрытие (CloseWindow) для выбранного окна или группы.
InputResult InputController::handleMiddleClick(int ix, int iy, const Modifiers& mods, MapLayout& layout, NiriIpc& niri) {
    InputResult res;
    if (WindowCard* card = layout.hitTestCard(ix, iy)) {
        auto targets = resolveTargetWindows(card, mods, niri);
        for (uint64_t id : targets) niri.closeWindow(id);
        if (!mods.alt && !multi_selected_.empty()) {
            multi_selected_.clear();
            syncSelectionFlags(layout, niri);
        }
        res.dirty = true;
    }
    return res;
}

// ПКМ — круговое меню (работает, пока зажата ПКМ).
InputResult InputController::handleRightButton(bool pressed, int ix, int iy, const Modifiers& mods, MapLayout& layout, NiriIpc& niri) {
    InputResult res;
    if (pressed) {
        if (WindowCard* card = layout.hitTestCard(ix, iy)) {
            auto targets = resolveTargetWindows(card, mods, niri);
            bool any_frozen = false;
            bool any_floating = false;
            for (uint64_t id : targets) {
                if (const WindowCard* w = niri.findWindowById(id)) {
                    if (w->effectiveFrozen()) any_frozen = true;
                    if (w->is_floating) any_floating = true;
                }
            }
            double init_prop = (card->tile_w > 0 && layout.monitor_w > 0)
                ? (static_cast<double>(card->tile_w) / static_cast<double>(layout.monitor_w))
                : 0.5;
            bool apply_to_app = (targets.size() == 1) || mods.shift;
            radial_menu_.open(cursor_x_, cursor_y_, std::move(targets), any_frozen, any_floating, init_prop, apply_to_app);
            res.dirty = true;
        }
        return res;
    }

    if (radial_menu_.isOpen()) {
        auto targets = radial_menu_.targetWindowIds();
        bool apply_to_app = radial_menu_.applyToApp();
        RadialResult rr = radial_menu_.closeAndTakeResult();
        applyRadialResult(rr, targets, apply_to_app, niri);
        if (!mods.alt && !multi_selected_.empty()) {
            multi_selected_.clear();
            syncSelectionFlags(layout, niri);
        }
        res.dirty = true;
    }
    return res;
}

// ЛКМ — фокус, Alt-мультивыбор, "+ New", перетаскивание одного окна/группы или закрытие кликом мимо.
InputResult InputController::handleLeftButton(
    bool pressed, int ix, int iy, const Modifiers& mods, MapLayout& layout, NiriIpc& niri, const Config& cfg) {
    InputResult res;

    if (pressed) {
        if (WindowCard* card = layout.hitTestCard(ix, iy)) {
            drag_.active_press = true;
            drag_.is_dragging = false;
            drag_.source_card_id = card->id;
            drag_.ghost_card = *card;
            drag_.source_ws_idx = card->ws_idx;
            drag_.orig_slot_idx = card->slot_idx;
            drag_.ghost_w = card->rect.w;
            drag_.ghost_h = card->rect.h;
            drag_.press_x = cursor_x_;
            drag_.press_y = cursor_y_;
            drag_.grab_offset_x = cursor_x_ - card->rect.x;
            drag_.grab_offset_y = cursor_y_ - card->rect.y;
            drag_.moving_ids = resolveTargetWindows(card, mods, niri);
            // Гарантируем, что карточка, с которой началось перетаскивание, идёт первой (ids[0]),
            // чтобы computeTargetColIndex() точно совпадал с первым переносимым окном.
            if (drag_.moving_ids.size() > 1) {
                auto it = std::find(drag_.moving_ids.begin(), drag_.moving_ids.end(), drag_.source_card_id);
                if (it != drag_.moving_ids.end() && it != drag_.moving_ids.begin()) {
                    std::iter_swap(drag_.moving_ids.begin(), it);
                }
            }
            drop_target_ = {};
            if (initial_active_win_id_ == 0) initial_active_win_id_ = niri.activeWindowId();
            return res;
        }
        if (const WorkspaceRow* new_row = layout.hitTestNewWsRow(ix, iy)) {
            niri.focusWorkspace(new_row->ws_idx);
            res.request_close = true;
            return res;
        }
        drag_ = {};
        drop_target_ = {};
        multi_selected_.clear();
        syncSelectionFlags(layout, niri);
        res.request_close = true;
        return res;
    }

    if (!drag_.active_press) return res;

    if (drag_.is_dragging) {
        if (drop_target_.valid && !drag_.moving_ids.empty()) {
            int target_ws_idx = drop_target_.target_ws_idx;
            int col_idx = computeTargetColIndex(layout, drop_target_, drag_.source_card_id);
            const auto& ids = drag_.moving_ids;

            niri.moveWindowToWorkspaceAndColumn(
                ids[0], target_ws_idx, col_idx,
                initial_active_win_id_, layout.monitor_w, cfg.layout);

            if (ids.size() > 1) {
                // После переноса 1-го окна старый стол мог опустеть и схлопнуться — узнаём реальный idx.
                niri.refreshSnapshot();
                // refreshSnapshot() пересоздаёт вектор окон, поэтому сырые WindowCard* в layout.rows устаревают.
                layout.rows.clear();
                if (const WindowCard* first_moved = niri.findWindowById(ids[0])) {
                    if (const WorkspaceInfo* real_ws = niri.findWorkspaceById(first_moved->workspace_id)) {
                        target_ws_idx = real_ws->idx;
                    }
                }
                for (size_t i = 1; i < ids.size(); ++i) {
                    niri.moveWindowToWorkspaceAndColumn(
                        ids[i], target_ws_idx, col_idx + static_cast<int>(i),
                        initial_active_win_id_, layout.monitor_w, cfg.layout);
                }
            }
        }
        drag_ = {};
        drop_target_ = {};
        if (!mods_.alt && !multi_selected_.empty()) {
            multi_selected_.clear();
            syncSelectionFlags(layout, niri);
        }
        res.dirty = true;
        return res;
    }

    uint64_t clicked_id = drag_.source_card_id;
    drag_ = {};
    drop_target_ = {};

    if (mods.alt) {
        if (const WindowCard* card = niri.findWindowById(clicked_id)) {
            Modifiers grp_mods{mods.shift, mods.ctrl, false};
            auto group = resolveTargetWindows(card, grp_mods, niri);
            bool all_selected = !group.empty();
            for (uint64_t id : group) {
                if (multi_selected_.count(id) == 0) { all_selected = false; break; }
            }
            for (uint64_t id : group) {
                if (all_selected) multi_selected_.erase(id);
                else multi_selected_.insert(id);
            }
            syncSelectionFlags(layout, niri);
            res.dirty = true;
            return res;
        }
    }

    niri.focusWindow(clicked_id);
    initial_active_win_id_ = clicked_id;
    res.dirty = true;
    return res;
}

// Диспетчер нажатий кнопок мыши (СКМ / ПКМ / ЛКМ).
InputResult InputController::onPointerButton(
    uint32_t button,
    bool pressed,
    const Modifiers& mods,
    MapLayout& layout,
    NiriIpc& niri,
    const Config& cfg) {
    mods_ = mods;
    int ix = static_cast<int>(cursor_x_);
    int iy = static_cast<int>(cursor_y_);

    if (button == BTN_MIDDLE) return pressed ? handleMiddleClick(ix, iy, mods, layout, niri) : InputResult{};
    if (button == BTN_RIGHT)  return handleRightButton(pressed, ix, iy, mods, layout, niri);
    if (button == BTN_LEFT)   return handleLeftButton(pressed, ix, iy, mods, layout, niri, cfg);
    return InputResult{};
}

// Обрабатывает прокрутку: обычная — вверх/вниз по столам, с Shift/горизонтальная — по окнам строки.
InputResult InputController::onScroll(double dx, double dy, bool shift_held, MapLayout& layout, const Config& cfg) {
    InputResult res;
    bool horizontal = shift_held || (std::abs(dx) > std::abs(dy) && std::abs(dx) > 0.1);

    if (horizontal) {
        double delta = shift_held ? (std::abs(dy) > 0.1 ? dy : dx) : dx;
        int dir = (delta > 0) ? 1 : (delta < 0 ? -1 : 0);
        if (dir == 0) return res;

        int iy = static_cast<int>(cursor_y_);
        for (const auto& row : layout.rows) {
            if (row.is_new_ws_row || row.opacity <= 0.01) continue;
            if (iy < row.y || iy > row.y + row.height) continue;
            if (row.min_scroll_step == row.max_scroll_step) return res;

            int cur_scroll = col_scroll_map_[row.ws_id];
            int next_scroll = std::max(row.min_scroll_step, std::min(row.max_scroll_step, cur_scroll + dir));
            if (next_scroll == cur_scroll) return res;

            col_scroll_map_[row.ws_id] = next_scroll;
            res.dirty = true;
            return res;
        }
        return res;
    }

    double max_row = layout.maxScrollRow(cfg);
    double step = (dy > 0) ? 1.0 : (dy < 0 ? -1.0 : 0.0);
    double next = std::max(0.0, std::min(max_row, vscroll_row_ + step));
    if (next != vscroll_row_) {
        vscroll_row_ = next;
        res.dirty = true;
    }
    return res;
}

// Обрабатывает клавиши: Esc/Enter закрывают, вверх/вниз скроллят столы, влево/вправо/Tab меняют фокус.
InputResult InputController::onKey(uint32_t keysym, bool pressed, MapLayout& layout, NiriIpc& niri, const Config& cfg) {
    InputResult res;
    if (!pressed) return res;

    if (keysym == XKB_KEY_Escape) {
        drag_ = {};
        drop_target_ = {};
        radial_menu_.cancel();
        multi_selected_.clear();
        syncSelectionFlags(layout, niri);
        res.request_close = true;
        return res;
    }

    if (keysym == XKB_KEY_Return || keysym == XKB_KEY_KP_Enter) {
        res.request_close = true;
        return res;
    }

    if (keysym == XKB_KEY_Up || keysym == XKB_KEY_Down) {
        double max_row = layout.maxScrollRow(cfg);
        double next = vscroll_row_ + (keysym == XKB_KEY_Down ? 1.0 : -1.0);
        next = std::max(0.0, std::min(max_row, next));
        if (next != vscroll_row_) {
            vscroll_row_ = next;
            res.dirty = true;
        }
        return res;
    }

    if (keysym == XKB_KEY_Left || keysym == XKB_KEY_Right || keysym == XKB_KEY_Tab) {
        uint64_t active_id = niri.activeWindowId();
        for (const auto& row : layout.rows) {
            if (row.is_new_ws_row || row.cards.empty()) continue;
            for (size_t i = 0; i < row.cards.size(); ++i) {
                if (row.cards[i].card && row.cards[i].card->id == active_id) {
                    size_t next_i = i;
                    if (keysym == XKB_KEY_Left) {
                        next_i = (i == 0) ? (row.cards.size() - 1) : (i - 1);
                    } else {
                        next_i = (i + 1) % row.cards.size();
                    }
                    if (row.cards[next_i].card) {
                        niri.focusWindow(row.cards[next_i].card->id);
                        res.dirty = true;
                    }
                    return res;
                }
            }
        }
    }

    return res;
}

} // namespace tabmgr
