#include "input.hpp"

#include <algorithm>
#include <linux/input-event-codes.h>
#include <xkbcommon/xkbcommon-keysyms.h>

namespace tabmgr {

// Сбрасывает состояние перетаскивания, hover и скролла при новом открытии карты.
void InputController::reset(const MapLayout& layout, uint64_t active_win_id) {
    drag_ = {};
    drop_target_ = {};
    new_ws_hovered_ = false;
    hovered_card_id_ = 0;
    initial_active_win_id_ = active_win_id;
    col_scroll_map_.clear();
    vscroll_row_ = static_cast<double>(layout.rowIndexForActive());
}

// Обрабатывает движение курсора: обновляет hover или переводит нажатие в drag-and-drop.
InputResult InputController::onPointerMotion(double x, double y, MapLayout& layout, const Config& cfg) {
    InputResult res;
    cursor_x_ = x;
    cursor_y_ = y;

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

    // dt.slot вычислен по исходному массиву target_row->cards (вместе с moved_id).
    // Если тянем вправо внутри той же строки, после удаления moved_id индекс сдвигается на -1.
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

// Обрабатывает нажатие/отпускание ЛКМ: начало/завершение перетаскивания, фокус, "+ New" или закрытие.
InputResult InputController::onPointerButton(
    uint32_t button,
    bool pressed,
    MapLayout& layout,
    NiriIpc& niri,
    const Config& cfg) {
    InputResult res;
    if (button != BTN_LEFT) return res;

    int ix = static_cast<int>(cursor_x_);
    int iy = static_cast<int>(cursor_y_);

    if (pressed) {
        if (WindowCard* card = layout.hitTestCard(ix, iy)) {
            drag_.active_press = true;
            drag_.is_dragging = false;
            drag_.source_card_id = card->id;
            drag_.ghost_card = card;
            drag_.source_ws_idx = card->ws_idx;
            drag_.orig_slot_idx = card->slot_idx;
            drag_.ghost_w = card->rect.w;
            drag_.ghost_h = card->rect.h;
            drag_.press_x = cursor_x_;
            drag_.press_y = cursor_y_;
            drag_.grab_offset_x = cursor_x_ - card->rect.x;
            drag_.grab_offset_y = cursor_y_ - card->rect.y;
            drop_target_ = {};
            if (initial_active_win_id_ == 0) initial_active_win_id_ = niri.activeWindowId();
            return res;
        }
        if (const WorkspaceRow* new_row = layout.hitTestNewWsRow(ix, iy)) {
            niri.focusWorkspace(new_row->ws_idx);
            res.request_close = true;
            return res;
        }
        // Клик ЛКМ мимо окон закрывает карту
        drag_ = {};
        drop_target_ = {};
        res.request_close = true;
        return res;
    }

    // Отпускание ЛКМ
    if (!drag_.active_press) return res;

    if (drag_.is_dragging) {
        if (drop_target_.valid) {
            int col_idx = computeTargetColIndex(layout, drop_target_, drag_.source_card_id);
            niri.moveWindowToWorkspaceAndColumn(
                drag_.source_card_id,
                drop_target_.target_ws_idx,
                col_idx,
                initial_active_win_id_,
                layout.monitor_w,
                cfg.layout);
        }
        drag_ = {};
        drop_target_ = {};
        res.dirty = true;
        return res;
    }

    // Короткий клик без движения: фокус на окно без закрытия карты
    uint64_t clicked_id = drag_.source_card_id;
    drag_ = {};
    drop_target_ = {};
    niri.focusWindow(clicked_id);
    initial_active_win_id_ = clicked_id;
    res.dirty = true;
    return res;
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

    // Обычный вертикальный скролл по строкам рабочих столов
    double max_row = layout.maxScrollRow(cfg);
    if (max_row <= 0.0) return res;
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
        res.request_close = true;
        return res;
    }

    if (keysym == XKB_KEY_Return || keysym == XKB_KEY_KP_Enter) {
        res.request_close = true;
        return res;
    }

    // Простая навигация стрелками/Tab по активной строке или между строками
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
                    niri.focusWindow(row.cards[next_i].card->id);
                    res.dirty = true;
                    return res;
                }
            }
        }
    }

    return res;
}

} // namespace tabmgr
