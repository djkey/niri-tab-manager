#include "input/input.hpp"
#include "ipc/niri_ipc.hpp"
#include "core/process_control.hpp"

#include <algorithm>
#include <cmath>
#include <linux/input-event-codes.h>
#include <xkbcommon/xkbcommon-keysyms.h>

namespace tabmgr {

// Сбрасывает состояние перетаскивания, меню, выделения, hover и скролла при новом открытии карты.
void InputController::reset(const MapLayout& layout, uint64_t active_win_id, double max_scroll_row) {
    drag_ = {};
    drop_target_ = {};
    between_rows_ws_idx_ = 0;
    between_rows_elapsed_ = 0.0;
    radial_menu_.cancel();
    list_menu_.cancel();
    multi_selected_.clear();
    new_ws_hovered_ = false;
    new_ws_hover_t_ = 0.0;
    hovered_card_id_ = 0;
    initial_active_win_id_ = active_win_id;
    col_scroll_map_.clear();
    row_slide_px_.clear();
    drop_anim_ = {};
    closing_cards_.clear();
    animating_ = false;
    double initial = static_cast<double>(layout.rowIndexForActive());
    if (max_scroll_row >= 0.0) initial = std::max(0.0, std::min(max_scroll_row, initial));
    vscroll_row_ = initial;
    vscroll_target_ = initial;
}

// Синхронизирует флаг is_selected на всех карточках:
// - всегда подсвечивает окна из multi_selected_ (multi_select);
// - при зажатых app_select / row_select подсвечивает всю выборку относительно карточки под курсором.
void InputController::syncSelectionFlags(const MapLayout&, NiriIpc& niri) const {
    std::unordered_set<uint64_t> preview = multi_selected_;

    if (drag_.is_dragging) {
        for (uint64_t id : drag_.moving_ids) preview.insert(id);
    } else if ((mods_.app_select || mods_.row_select) && hovered_card_id_ != 0) {
        if (const WindowCard* hovered = niri.store().findWindowById(hovered_card_id_)) {
            for (uint64_t id : resolveTargetWindows(hovered, mods_, niri)) {
                preview.insert(id);
            }
        }
    }

    for (auto& w : niri.store().windowsMut()) {
        w.is_selected = (preview.count(w.id) > 0);
    }
}

// Единая функция выбора целевых окон для ЛКМ, СКМ и ПКМ по активным биндам выбора ([binds]).
std::vector<uint64_t> InputController::resolveTargetWindows(
    const WindowCard* card,
    const Modifiers& mods,
    const NiriIpc& niri) const {
    std::vector<uint64_t> result;
    if (!card) return result;

    if (mods.app_select || mods.row_select) {
        for (const auto& w : niri.store().windows()) {
            bool match_app = !mods.app_select || (w.app_id == card->app_id);
            bool match_row = !mods.row_select || (w.workspace_id == card->workspace_id);
            if (match_app && match_row) {
                result.push_back(w.id);
            }
        }
    } else {
        result.push_back(card->id);
    }

    if (mods.multi_select && !multi_selected_.empty()) {
        std::unordered_set<uint64_t> merged(result.begin(), result.end());
        for (uint64_t id : multi_selected_) {
            if (merged.insert(id).second) result.push_back(id);
        }
    }
    return result;
}

// Обновляет активные модификаторы. При отпускании multi_select без активного drag и открытого меню сбрасывает мультивыбор.
InputResult InputController::onModifiersChanged(const Modifiers& mods, MapLayout& layout) {
    NiriIpc& niri = niri_;
    InputResult res;
    bool multi_released = mods_.multi_select && !mods.multi_select;
    bool changed = (mods_.app_select != mods.app_select) || (mods_.row_select != mods.row_select) || (mods_.multi_select != mods.multi_select);
    mods_ = mods;

    if (multi_released && !drag_.active_press && !isAnyMenuOpen() && !multi_selected_.empty()) {
        multi_selected_.clear();
        res.dirty = true;
    }
    if (changed) {
        syncSelectionFlags(layout, niri);
        res.dirty = true;
    }
    return res;
}

// Обрабатывает движение курсора: обновление radial/list меню, drag-and-drop или hover.
InputResult InputController::onPointerMotion(double x, double y, MapLayout& layout, const Config& cfg) {
    NiriIpc& niri = niri_;
    InputResult res;
    cursor_x_ = x;
    cursor_y_ = y;

    if (radial_menu_.isOpen()) {
        if (radial_menu_.updateCursor(x, y)) {
            if (radial_menu_.openProgress() < 1.0) animating_ = true;
            res.dirty = true;
        }
        return res;
    }

    if (list_menu_.isOpen()) {
        if (list_menu_.updateCursor(x, y, layout.monitor_w, layout.monitor_h)) {
            if (list_menu_.openProgress() < 1.0 || list_menu_.subOpenProgress() < 1.0) {
                animating_ = true;
            }
            res.dirty = true;
        }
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
            if (const WorkspaceRow* fz = layout.hitTestFloatZone(ix, iy)) {
                drag_.float_target_ws_idx = fz->ws_idx;
                drop_target_ = {};
                between_rows_ws_idx_ = 0;
                between_rows_elapsed_ = 0.0;
            } else {
                drag_.float_target_ws_idx = 0;
                DropTarget next_dt = layout.computeDropTarget(ix, iy, drag_.source_ws_idx, drag_.orig_slot_idx, cfg.layout);
                if (next_dt.is_between_rows && next_dt.valid) {
                    if (next_dt.target_ws_idx != between_rows_ws_idx_) {
                        between_rows_ws_idx_ = next_dt.target_ws_idx;
                        between_rows_elapsed_ = 0.0;
                    }
                    next_dt.valid = (between_rows_elapsed_ >= kBetweenRowsDelaySec);
                    if (!next_dt.valid) animating_ = true;
                } else {
                    between_rows_ws_idx_ = 0;
                    between_rows_elapsed_ = 0.0;
                }
                drop_target_ = next_dt;
            }
            res.dirty = true;
        }
        return res;
    }

    uint64_t new_hover_id = layout.hitTestCard(ix, iy);
    bool new_ws_hover = (layout.hitTestNewWsRow(ix, iy) != nullptr);

    if (new_hover_id != hovered_card_id_ || new_ws_hover != new_ws_hovered_) {
        for (auto& w : niri.store().windowsMut()) {
            w.is_hovered = (w.id == new_hover_id);
        }
        hovered_card_id_ = new_hover_id;
        new_ws_hovered_ = new_ws_hover;
        if (mods_.app_select || mods_.row_select) {
            syncSelectionFlags(layout, niri);
        }
        animating_ = true;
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

    int insert_slot = (is_same_ws && drag_.orig_slot_idx >= 0 && dt.slot > drag_.orig_slot_idx)
        ? (dt.slot - 1) : dt.slot;

    std::vector<const RowCard*> others;
    for (const auto& rc : target_row->cards) {
        if (rc.card_id != 0 && rc.card_id != moved_id && rc.col > 0) others.push_back(&rc);
    }
    if (others.empty()) return 1;
    if (insert_slot <= 0) {
        return std::max(1, others.front()->col > 0 ? others.front()->col : 1);
    }
    if (insert_slot >= static_cast<int>(others.size())) {
        int last_col = others.back()->col > 0 ? others.back()->col : static_cast<int>(others.size());
        return (is_same_ws && drag_.orig_slot_idx >= 0) ? last_col : (last_col + 1);
    }
    int right_col = others[insert_slot]->col > 0 ? others[insert_slot]->col : (insert_slot + 1);
    if (is_same_ws && moved_col > 0 && moved_col < right_col) {
        return std::max(1, right_col - 1);
    }
    return right_col;
}

// Выполняет действие, выбранное в любом контекстном меню (RadialMenu или ListMenu), для всех целевых окон.
void InputController::applyMenuResult(
    const MenuResult& rr,
    const std::vector<uint64_t>& ids,
    bool apply_to_app,
    NiriIpc& niri,
    int monitor_w,
    int monitor_h) {
    MenuAction act = rr.action;
    if (act == MenuAction::None || ids.empty()) return;

    if (act == MenuAction::Freeze) {
        std::vector<int32_t> pids;
        bool any_frozen = false;
        for (uint64_t id : ids) {
            if (const WindowCard* w = niri.store().findWindowById(id)) {
                if (w->effectiveFrozen()) any_frozen = true;
                if (w->pid > 0) pids.push_back(w->pid);
            }
        }
        const bool next_frozen = !any_frozen;
        process_control::setFrozen(pids, next_frozen);
        // Обновляем локальный статус оптимистично (доставка сигнала в Linux асинхронна,
        // немедленное чтение /proc/<pid>/stat могло бы вернуть старое состояние).
        for (auto& w : niri.store().windowsMut()) {
            if (w.pid > 0 && std::find(pids.begin(), pids.end(), w.pid) != pids.end()) {
                w.is_frozen = next_frozen;
            }
        }
        return;
    }

    if (act == MenuAction::HardKill) {
        std::vector<int32_t> pids;
        for (uint64_t id : ids) {
            if (const WindowCard* w = niri.store().findWindowById(id)) {
                if (w->pid > 0) pids.push_back(w->pid);
            }
        }
        startClosingAnim(ids, niri);
        process_control::hardKill(pids);
        return;
    }

    if (act == MenuAction::ToggleFloat) {
        for (uint64_t id : ids) {
            niri.toggleWindowFloating(id);
        }
        return;
    }

    if (act == MenuAction::Fullscreen && ids.size() == 1) {
        niri.fullscreenWindow(ids.front());
        return;
    }

    if (act == MenuAction::ApplyWidth && ids.size() == 1) {
        niri.setWindowWidthProportion(ids.front(), rr.width_proportion);
        return;
    }

    if (act == MenuAction::ApplyFloatLayout && ids.size() == 1) {
        constexpr double kMargin = 16.0;
        const double mw = (monitor_w > 0) ? static_cast<double>(monitor_w) : 1920.0;
        const double mh = (monitor_h > 0) ? static_cast<double>(monitor_h) : 1080.0;
        const FloatSnapRect r = computeFloatSnapRect(rr.float_snap, 0.0, 0.0, mw, mh, kMargin);
        niri.setFloatingWindowGeometry(
            ids.front(),
            static_cast<int>(std::lround(r.x)),
            static_cast<int>(std::lround(r.y)),
            static_cast<int>(std::lround(r.w)),
            static_cast<int>(std::lround(r.h)));
        return;
    }

    if (act == MenuAction::ApplyColor && rr.color.has_value()) {
        bool saved_any = false;
        for (uint64_t id : ids) {
            for (auto& w : niri.store().windowsMut()) {
                if (w.id != id) continue;
                if (w.app && apply_to_app) {
                    w.app->custom_color = rr.color;
                    w.custom_color.reset();
                    saved_any = true;
                } else {
                    w.custom_color = rr.color;
                }
                break;
            }
        }
        if (saved_any) niri.store().saveAppColors();
        return;
    }

    if (act == MenuAction::ResetColor) {
        bool saved_any = false;
        for (uint64_t id : ids) {
            for (auto& w : niri.store().windowsMut()) {
                if (w.id != id) continue;
                w.custom_color.reset();
                if (w.app && apply_to_app) {
                    w.app->custom_color.reset();
                    saved_any = true;
                }
                break;
            }
        }
        if (saved_any) niri.store().saveAppColors();
        return;
    }
}

// СКМ — мягкое закрытие (CloseWindow) для выбранного окна или группы.
// Если открыто list-меню — закрываем его и сразу выполняем действие.
InputResult InputController::handleMiddleClick(int ix, int iy, const Modifiers& mods, MapLayout& layout, NiriIpc& niri) {
    InputResult res;
    if (radial_menu_.isOpen()) {
        radial_menu_.cancel();
        res.dirty = true;
        return res;
    }
    if (list_menu_.isOpen()) {
        list_menu_.cancel();
        res.dirty = true;
    }
    if (uint64_t hit_id = layout.hitTestCard(ix, iy)) {
        const WindowCard* card = niri.store().findWindowById(hit_id);
        if (!card) return res;
        auto targets = resolveTargetWindows(card, mods, niri);
        startClosingAnim(targets, niri);
        for (uint64_t id : targets) niri.closeWindow(id);
        if (!mods.multi_select && !multi_selected_.empty()) {
            multi_selected_.clear();
            syncSelectionFlags(layout, niri);
        }
        res.dirty = true;
    }
    return res;
}

// ПКМ — круговое меню (context_menu = radial) или классический список (context_menu = list).
InputResult InputController::handleRightButton(
    bool pressed, int ix, int iy, const Modifiers& mods, MapLayout& layout, NiriIpc& niri, const Config& cfg) {
    InputResult res;
    if (pressed) {
        if (uint64_t hit_id = layout.hitTestCard(ix, iy)) {
            const WindowCard* card = niri.store().findWindowById(hit_id);
            if (!card) return res;
            drag_ = {};
            drop_target_ = {};
            auto targets = resolveTargetWindows(card, mods, niri);
            MenuContext ctx;
            ctx.is_group = (targets.size() > 1);
            for (uint64_t id : targets) {
                if (const WindowCard* w = niri.store().findWindowById(id)) {
                    if (w->effectiveFrozen()) ctx.any_frozen = true;
                    if (w->is_floating) ctx.any_floating = true;
                }
            }
            ctx.apply_to_app = (targets.size() == 1 && !mods.row_select) || mods.app_select;
            if (targets.size() == 1) {
                if (const WindowCard* w = niri.store().findWindowById(targets.front())) {
                    ctx.is_fullscreen = w->is_fullscreen;
                }
            }
            int w_dim = card->tile_w > 0 ? card->tile_w : card->window_w;
            ctx.initial_width_prop = (w_dim > 0 && layout.monitor_w > 0)
                ? (static_cast<double>(w_dim) / static_cast<double>(layout.monitor_w))
                : 0.5;

            if (cfg.general.context_menu == ContextMenuMode::List) {
                radial_menu_.cancel();
                list_menu_.open(cursor_x_, cursor_y_, layout.monitor_w, layout.monitor_h,
                                std::move(targets), ctx, cfg.menu.items);
                animating_ = true;
                res.dirty = true;
                return res;
            }

            list_menu_.cancel();
            radial_menu_.open(cursor_x_, cursor_y_, std::move(targets), ctx, cfg.menu.items);
            animating_ = true;
            res.dirty = true;
        } else if (list_menu_.isOpen()) {
            list_menu_.cancel();
            res.dirty = true;
        }
        return res;
    }

    if (radial_menu_.isOpen()) {
        auto targets = radial_menu_.targetWindowIds();
        bool apply_to_app = radial_menu_.applyToApp();
        MenuResult rr = radial_menu_.closeAndTakeResult();
        applyMenuResult(rr, targets, apply_to_app, niri, layout.monitor_w, layout.monitor_h);
        if (rr.action != MenuAction::None && !mods.multi_select && !multi_selected_.empty()) {
            multi_selected_.clear();
            syncSelectionFlags(layout, niri);
        }
        res.dirty = true;
    }
    return res;
}

// ЛКМ — фокус, multi_select-мультивыбор, "+ New", перетаскивание одного окна/группы или закрытие кликом мимо.
InputResult InputController::handleLeftButton(
    bool pressed, int ix, int iy, const Modifiers& mods, MapLayout& layout, NiriIpc& niri, const Config& cfg, bool close_on_empty_click) {
    InputResult res;

    if (pressed) {
        if (list_menu_.isOpen()) {
            // Если клик внутри панели меню/подменю — обрабатываем пункт (или поглощаем бортик/disabled/заголовок).
            if (list_menu_.containsPoint(cursor_x_, cursor_y_)) {
                MenuResult rr;
                std::vector<uint64_t> targets;
                bool apply_to_app = false;
                if (list_menu_.handleClick(rr, targets, apply_to_app)) {
                    if (rr.action != MenuAction::None) {
                        applyMenuResult(rr, targets, apply_to_app, niri, layout.monitor_w, layout.monitor_h);
                        if (!mods.multi_select && !multi_selected_.empty()) {
                            multi_selected_.clear();
                            syncSelectionFlags(layout, niri);
                        }
                    }
                    res.dirty = true;
                }
                return res;
            }
            // Клик мимо меню — закрываем список и сразу продолжаем обычное действие (фокус/drag/закрытие карты).
            list_menu_.cancel();
            res.dirty = true;
        }
        if (uint64_t hit_id = layout.hitTestCard(ix, iy)) {
            const WindowCard* card = niri.store().findWindowById(hit_id);
            if (!card) return res;
            drag_.active_press = true;
            drag_.is_dragging = false;
            drag_.float_target_ws_idx = 0;
            drag_.source_card_id = card->id;
            drag_.ghost_card = *card;
            drag_.source_ws_idx = card->ws_idx;
            drag_.orig_slot_idx = (card->is_floating || card->col <= 0) ? -1 : card->slot_idx;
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
            if (initial_active_win_id_ == 0) initial_active_win_id_ = niri.store().activeWindowId();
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
        if (close_on_empty_click) res.request_close = true;
        else res.dirty = true;
        return res;
    }

    if (!drag_.active_press) return res;

    if (drag_.is_dragging) {
        if (drag_.float_target_ws_idx > 0 && !drag_.moving_ids.empty()) {
            int target_ws_idx = drag_.float_target_ws_idx;
            const auto& ids = drag_.moving_ids;
            for (size_t i = 0; i < ids.size(); ++i) {
                uint64_t id = ids[i];
                if (i > 0) {
                    niri.refreshSnapshot();
                    layout.rows.clear();
                    if (const WindowCard* first_moved = niri.store().findWindowById(ids[0])) {
                        if (const WorkspaceInfo* real_ws = niri.store().findWorkspaceById(first_moved->workspace_id)) {
                            target_ws_idx = real_ws->idx;
                        }
                    }
                }
                const WindowCard* w = niri.store().findWindowById(id);
                if (!w) continue;
                bool was_floating = w->is_floating;
                const WorkspaceInfo* cur_ws = niri.store().findWorkspaceById(w->workspace_id);
                if (!cur_ws || cur_ws->idx != target_ws_idx) {
                    niri.moveWindowToWorkspace(id, target_ws_idx, false);
                }
                if (!was_floating) {
                    niri.toggleWindowFloating(id);
                }
            }
            drag_ = {};
            drop_target_ = {};
            between_rows_ws_idx_ = 0;
            between_rows_elapsed_ = 0.0;
            if (!mods.multi_select && !multi_selected_.empty()) {
                multi_selected_.clear();
                syncSelectionFlags(layout, niri);
            }
            res.dirty = true;
            return res;
        }
        if (drop_target_.valid && drop_target_.is_between_rows && !drag_.moving_ids.empty()) {
            const int target_insert_idx = drop_target_.target_ws_idx;
            int new_ws_idx = 1;
            for (const auto& ws : niri.store().workspaces()) {
                new_ws_idx = std::max(new_ws_idx, ws.idx + 1);
            }
            const auto& ids = drag_.moving_ids;
            niri.moveWindowToWorkspace(ids[0], new_ws_idx, false);
            niri.store().refreshFrozenStates();
            niri.refreshSnapshot();
            int actual_new_ws_idx = new_ws_idx;
            if (const WindowCard* first_moved = niri.store().findWindowById(ids[0])) {
                if (const WorkspaceInfo* real_ws = niri.store().findWorkspaceById(first_moved->workspace_id)) {
                    actual_new_ws_idx = real_ws->idx;
                }
            }
            for (size_t i = 1; i < ids.size(); ++i) {
                niri.moveWindowToWorkspace(ids[i], actual_new_ws_idx, false);
                niri.refreshSnapshot();
                if (const WindowCard* first_moved = niri.store().findWindowById(ids[0])) {
                    if (const WorkspaceInfo* real_ws = niri.store().findWorkspaceById(first_moved->workspace_id)) {
                        actual_new_ws_idx = real_ws->idx;
                    }
                }
            }
            niri.focusWindow(ids[0]);
            niri.moveWorkspaceToIndex(target_insert_idx);
            if (initial_active_win_id_ != 0 && initial_active_win_id_ != ids[0]) {
                niri.focusWindow(initial_active_win_id_);
            }
            layout.rows.clear();
            drag_ = {};
            drop_target_ = {};
            between_rows_ws_idx_ = 0;
            between_rows_elapsed_ = 0.0;
            if (!mods.multi_select && !multi_selected_.empty()) {
                multi_selected_.clear();
                syncSelectionFlags(layout, niri);
            }
            res.dirty = true;
            return res;
        }
        if (drop_target_.valid && !drag_.moving_ids.empty()) {
            int target_ws_idx = drop_target_.target_ws_idx;
            int col_idx = computeTargetColIndex(layout, drop_target_, drag_.source_card_id);
            const auto& ids = drag_.moving_ids;

            // Если перетаскиваем плавающее окно обратно в левую тайловую область — снимаем float и обновляем снимок,
            // чтобы moveWindowToWorkspaceAndColumn() увидел актуальный is_floating == false.
            bool unfloated_any = false;
            for (uint64_t id : ids) {
                if (const WindowCard* w = niri.store().findWindowById(id)) {
                    if (w->is_floating) {
                        niri.toggleWindowFloating(id);
                        unfloated_any = true;
                    }
                }
            }
            if (unfloated_any) {
                niri.refreshSnapshot();
                layout.rows.clear();
            }

            niri.moveWindowToWorkspaceAndColumn(
                ids[0], target_ws_idx, col_idx,
                initial_active_win_id_, layout.monitor_w, cfg.layout);

            if (ids.size() > 1) {
                for (size_t i = 1; i < ids.size(); ++i) {
                    // После каждого переноса старый стол мог опустеть и схлопнуться — перечитываем снимок и idx.
                    niri.refreshSnapshot();
                    // Сбрасываем старые строки раскладки перед обновлением цели следующего переноса.
                    layout.rows.clear();
                    int next_col = col_idx + static_cast<int>(i);
                    if (const WindowCard* first_moved = niri.store().findWindowById(ids[0])) {
                        if (const WorkspaceInfo* real_ws = niri.store().findWorkspaceById(first_moved->workspace_id)) {
                            target_ws_idx = real_ws->idx;
                        }
                        if (first_moved->col > 0) {
                            next_col = first_moved->col + static_cast<int>(i);
                        }
                        // Если переносимое окно сейчас стоит левее целевой позиции на том же столе,
                        // его извлечение сдвинет индексы правых колонок влево на 1.
                        if (const WindowCard* cur_i = niri.store().findWindowById(ids[i])) {
                            if (cur_i->workspace_id == first_moved->workspace_id &&
                                !cur_i->is_floating && cur_i->col > 0 && cur_i->col < next_col) {
                                --next_col;
                            }
                        }
                    }
                    niri.moveWindowToWorkspaceAndColumn(
                        ids[i], target_ws_idx, next_col,
                        initial_active_win_id_, layout.monitor_w, cfg.layout);
                }
            }
            if (drop_target_.valid && drag_.ghost_card && !drag_.moving_ids.empty()) {
                drop_anim_.active = true;
                drop_anim_.target_id = drag_.moving_ids[0];
                drop_anim_.card = drag_.ghost_card;
                drop_anim_.start_x = cursor_x_ - drag_.grab_offset_x;
                drop_anim_.start_y = cursor_y_ - drag_.grab_offset_y;
                drop_anim_.target_x = drop_target_.indicator_x;
                drop_anim_.target_y = drop_target_.indicator_y;
                drop_anim_.w = drag_.ghost_w;
                drop_anim_.h = drag_.ghost_h;
                drop_anim_.elapsed = 0.0;
                drop_anim_.duration = 0.16;
                animating_ = true;
            }
        }
        drag_ = {};
        drop_target_ = {};
        if (!mods.multi_select && !multi_selected_.empty()) {
            multi_selected_.clear();
            syncSelectionFlags(layout, niri);
        }
        res.dirty = true;
        return res;
    }

    uint64_t clicked_id = drag_.source_card_id;
    drag_ = {};
    drop_target_ = {};

    if (mods.multi_select) {
        if (const WindowCard* card = niri.store().findWindowById(clicked_id)) {
            Modifiers grp_mods{mods.app_select, mods.row_select, false};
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

    if (const WindowCard* card = niri.store().findWindowById(clicked_id)) {
        col_scroll_map_.erase(card->workspace_id);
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
    const Config& cfg,
    bool close_on_empty_click) {
    NiriIpc& niri = niri_;
    mods_ = mods;
    int ix = static_cast<int>(cursor_x_);
    int iy = static_cast<int>(cursor_y_);

    if (button == BTN_MIDDLE) return pressed ? handleMiddleClick(ix, iy, mods, layout, niri) : InputResult{};
    if (button == BTN_RIGHT)  return handleRightButton(pressed, ix, iy, mods, layout, niri, cfg);
    if (button == BTN_LEFT)   return handleLeftButton(pressed, ix, iy, mods, layout, niri, cfg, close_on_empty_click);
    return InputResult{};
}

// Обрабатывает прокрутку: обычная — вверх/вниз по столам, с Shift/горизонтальная — по окнам строки.
// Если открыто list-меню — закрывает его и сразу выполняет прокрутку.
InputResult InputController::onScroll(double dx, double dy, bool shift_held, MapLayout& layout, const Config& cfg) {
    InputResult res;
    if (radial_menu_.isOpen()) return res;
    if (list_menu_.isOpen()) {
        list_menu_.cancel();
        res.dirty = true;
    }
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
            animating_ = true;
            res.dirty = true;
            return res;
        }
        return res;
    }

    double max_row = layout.maxScrollRow(cfg);
    double step = (dy > 0) ? 1.0 : (dy < 0 ? -1.0 : 0.0);
    double next = std::max(0.0, std::min(max_row, vscroll_target_ + step));
    if (next != vscroll_target_ || next != vscroll_row_) {
        vscroll_target_ = next;
        animating_ = true;
        res.dirty = true;
    }
    return res;
}

// Обрабатывает клавиши: Esc закрывает открытое меню (radial или list) или карту, Enter закрывает карту,
// вверх/вниз скроллят столы, влево/вправо/Tab меняют фокус.
InputResult InputController::onKey(uint32_t keysym, bool pressed, MapLayout& layout, const Config& cfg) {
    NiriIpc& niri = niri_;
    InputResult res;
    if (!pressed) return res;

    if (keysym == XKB_KEY_Escape) {
        if (isAnyMenuOpen()) {
            radial_menu_.cancel();
            list_menu_.cancel();
            res.dirty = true;
            return res;
        }
        drag_ = {};
        drop_target_ = {};
        between_rows_ws_idx_ = 0;
        between_rows_elapsed_ = 0.0;
        multi_selected_.clear();
        syncSelectionFlags(layout, niri);
        res.request_close = true;
        return res;
    }

    if (keysym == XKB_KEY_Return || keysym == XKB_KEY_KP_Enter) {
        if (isAnyMenuOpen()) return res;
        res.request_close = true;
        return res;
    }

    if (keysym == XKB_KEY_Up || keysym == XKB_KEY_Down) {
        if (isAnyMenuOpen()) return res;
        double max_row = layout.maxScrollRow(cfg);
        double next = vscroll_target_ + (keysym == XKB_KEY_Down ? 1.0 : -1.0);
        next = std::max(0.0, std::min(max_row, next));
        if (next != vscroll_target_ || next != vscroll_row_) {
            vscroll_target_ = next;
            animating_ = true;
            res.dirty = true;
        }
        return res;
    }

    if (keysym == XKB_KEY_Left || keysym == XKB_KEY_Right || keysym == XKB_KEY_Tab) {
        if (isAnyMenuOpen()) return res;
        uint64_t active_id = niri.store().activeWindowId();
        for (const auto& row : layout.rows) {
            if (row.is_new_ws_row || (row.cards.empty() && row.float_cards.empty())) continue;
            std::vector<uint64_t> row_ids;
            row_ids.reserve(row.cards.size() + row.float_cards.size());
            for (const auto& rc : row.cards) {
                if (rc.card_id != 0) row_ids.push_back(rc.card_id);
            }
            for (const auto& rc : row.float_cards) {
                if (rc.card_id != 0) row_ids.push_back(rc.card_id);
            }
            for (size_t i = 0; i < row_ids.size(); ++i) {
                if (row_ids[i] == active_id) {
                    size_t next_i = (keysym == XKB_KEY_Left)
                        ? ((i == 0) ? (row_ids.size() - 1) : (i - 1))
                        : ((i + 1) % row_ids.size());
                    uint64_t next_id = row_ids[next_i];
                    if (const WindowCard* next_card = niri.store().findWindowById(next_id)) {
                        col_scroll_map_.erase(next_card->workspace_id);
                    }
                    niri.focusWindow(next_id);
                    initial_active_win_id_ = next_id;
                    res.dirty = true;
                    return res;
                }
            }
        }
    }

    return res;
}

} // namespace tabmgr
