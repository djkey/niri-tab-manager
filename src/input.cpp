#include "input.hpp"
#include "process_control.hpp"

#include <algorithm>
#include <cmath>
#include <linux/input-event-codes.h>
#include <xkbcommon/xkbcommon-keysyms.h>

namespace tabmgr {

// Сбрасывает состояние перетаскивания, меню, выделения, hover и скролла при новом открытии карты.
void InputController::reset(const MapLayout& layout, uint64_t active_win_id) {
    drag_ = {};
    drop_target_ = {};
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
    vscroll_row_ = static_cast<double>(layout.rowIndexForActive());
    vscroll_target_ = vscroll_row_;
}

// Добавляет начальное смещение (в пикселях) для плавного горизонтального сдвига строки.
void InputController::seedRowSlide(uint64_t ws_id, double delta_px) {
    if (std::abs(delta_px) < 1.0) return;
    row_slide_px_[ws_id] += delta_px;
    animating_ = true;
}

// Запускает анимацию наклона (как будто карточка потеряла одну опору) для закрываемых окон.
void InputController::startClosingAnim(const std::vector<uint64_t>& ids, const NiriIpc& niri) {
    for (uint64_t id : ids) {
        if (closing_cards_.count(id) > 0) continue;
        if (const WindowCard* w = niri.findWindowById(id)) {
            if (w->rect.w <= 0 || w->rect.h <= 0) continue;
            ClosingCardAnim anim;
            anim.card = *w;
            closing_cards_.emplace(id, std::move(anim));
            animating_ = true;
        }
    }
}

// Проверяет, есть ли среди закрываемых карточек окно, уже пропавшее из Niri.
bool InputController::hasPendingClosingFade(const NiriIpc& niri) const {
    for (const auto& [id, anim] : closing_cards_) {
        if (anim.gone_from_niri || niri.findWindowById(id) == nullptr) return true;
    }
    return false;
}

// Продвигает анимации: скролл и hover (ease-out), раскрытие radial/list меню, доводку drag и наклон/fade закрываемых карточек.
bool InputController::stepAnimations(double dt, NiriIpc& niri, const MapLayout& layout) {
    if (dt <= 0.0) return animating_;
    if (dt > 0.05) dt = 0.05; // защита от скачков после паузы

    bool any_active = false;
    bool changed = false;

    // 1. Вертикальный скролл (ease-out к vscroll_target_)
    const double v_factor = 1.0 - std::exp(-18.0 * dt);
    if (std::abs(vscroll_target_ - vscroll_row_) > 0.002) {
        vscroll_row_ += (vscroll_target_ - vscroll_row_) * v_factor;
        any_active = true;
        changed = true;
    } else if (vscroll_row_ != vscroll_target_) {
        vscroll_row_ = vscroll_target_;
        changed = true;
    }

    // 2. Горизонтальный сдвиг строк (плавное затухание смещения к 0)
    const double h_factor = 1.0 - std::exp(-18.0 * dt);
    for (auto it = row_slide_px_.begin(); it != row_slide_px_.end(); ) {
        if (std::abs(it->second) > 0.5) {
            it->second *= (1.0 - h_factor);
            any_active = true;
            changed = true;
            ++it;
        } else {
            it = row_slide_px_.erase(it);
            changed = true;
        }
    }

    // 3. Hover-подсветка карточек и слота "+ New"
    const double hover_factor = 1.0 - std::exp(-22.0 * dt);
    for (auto& w : niri.windowsMut()) {
        double target = w.is_hovered ? 1.0 : 0.0;
        if (std::abs(target - w.hover_t) > 0.005) {
            w.hover_t += (target - w.hover_t) * hover_factor;
            any_active = true;
            changed = true;
        } else if (w.hover_t != target) {
            w.hover_t = target;
            changed = true;
        }
    }
    double new_target = new_ws_hovered_ ? 1.0 : 0.0;
    if (std::abs(new_target - new_ws_hover_t_) > 0.005) {
        new_ws_hover_t_ += (new_target - new_ws_hover_t_) * hover_factor;
        any_active = true;
        changed = true;
    } else if (new_ws_hover_t_ != new_target) {
        new_ws_hover_t_ = new_target;
        changed = true;
    }

    // 4. Мягкая доводка карточки после отпускания drag-and-drop
    if (drop_anim_.active) {
        drop_anim_.elapsed += dt;
        // Обновляем цель по реальному положению карточки в layout, если Niri уже перенёс окно.
        for (const auto& row : layout.rows) {
            for (const auto& rc : row.cards) {
                if (rc.card && rc.card->id == drop_anim_.target_id) {
                    drop_anim_.target_x = rc.card->rect.x;
                    drop_anim_.target_y = rc.card->rect.y;
                    break;
                }
            }
        }
        if (drop_anim_.elapsed >= drop_anim_.duration) {
            drop_anim_ = {};
            changed = true;
        } else {
            any_active = true;
            changed = true;
        }
    }

    // 5. Круговое раскрытие меню ПКМ (1-й и 2-й уровни)
    if (radial_menu_.isOpen() && radial_menu_.stepAnimation(dt)) {
        any_active = true;
        changed = true;
    }

    // 5b. Выпадающая анимация списка list-меню и его подменю (от 1-го пункта вниз)
    if (list_menu_.isOpen() && list_menu_.stepAnimation(dt)) {
        any_active = true;
        changed = true;
    }

    // 6. Карточки, закрываемые через СКМ / HardKill:
    //    - tilt_t быстро доходит до 1.0 и НЕ замедляется;
    //    - fade_t запускается только когда окно реально исчезло из Niri.
    constexpr double kTiltDuration = 0.16;
    constexpr double kFadeDuration = 0.18;
    for (auto it = closing_cards_.begin(); it != closing_cards_.end(); ) {
        auto& anim = it->second;
        if (const WindowCard* live = niri.findWindowById(it->first)) {
            if (live->rect.w > 0 && live->rect.h > 0) anim.card.rect = live->rect;
        } else {
            anim.gone_from_niri = true;
        }

        if (anim.tilt_t < 1.0) {
            anim.tilt_t = std::min(1.0, anim.tilt_t + dt / kTiltDuration);
            any_active = true;
            changed = true;
        }
        if (anim.gone_from_niri) {
            anim.fade_t = std::min(1.0, anim.fade_t + dt / kFadeDuration);
            changed = true;
            if (anim.fade_t >= 1.0) {
                it = closing_cards_.erase(it);
                continue;
            }
            any_active = true;
        }
        ++it;
    }

    animating_ = any_active;
    return changed;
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

// Единая функция выбора целевых окон для ЛКМ, СКМ и ПКМ по активным биндам выбора ([binds]).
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

// Обновляет активные модификаторы. При отпускании multi_select без активного drag и открытого меню сбрасывает мультивыбор.
InputResult InputController::onModifiersChanged(const Modifiers& mods, MapLayout& layout, NiriIpc& niri) {
    InputResult res;
    bool alt_released = mods_.alt && !mods.alt;
    bool changed = (mods_.shift != mods.shift) || (mods_.ctrl != mods.ctrl) || (mods_.alt != mods.alt);
    mods_ = mods;

    if (alt_released && !drag_.active_press && !isAnyMenuOpen() && !multi_selected_.empty()) {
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
InputResult InputController::onPointerMotion(double x, double y, MapLayout& layout, NiriIpc& niri, const Config& cfg) {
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

// Выполняет действие, выбранное в любом контекстном меню (RadialMenu или ListMenu), для всех целевых окон.
void InputController::applyMenuResult(
    const MenuResult& rr,
    const std::vector<uint64_t>& ids,
    bool apply_to_app,
    NiriIpc& niri) {
    MenuAction act = rr.action;
    if (act == MenuAction::None || ids.empty()) return;

    if (act == MenuAction::Freeze) {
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

    if (act == MenuAction::HardKill) {
        std::vector<int32_t> pids;
        for (uint64_t id : ids) {
            if (const WindowCard* w = niri.findWindowById(id)) {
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

    if (act == MenuAction::ApplyColor && rr.color.has_value()) {
        bool saved_any = false;
        for (uint64_t id : ids) {
            for (auto& w : niri.windowsMut()) {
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
        if (saved_any) niri.saveAppColors();
        return;
    }

    if (act == MenuAction::ResetColor) {
        bool saved_any = false;
        for (uint64_t id : ids) {
            for (auto& w : niri.windowsMut()) {
                if (w.id != id) continue;
                w.custom_color.reset();
                if (w.app && apply_to_app) {
                    w.app->custom_color.reset();
                    saved_any = true;
                }
                break;
            }
        }
        if (saved_any) niri.saveAppColors();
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
    if (WindowCard* card = layout.hitTestCard(ix, iy)) {
        auto targets = resolveTargetWindows(card, mods, niri);
        startClosingAnim(targets, niri);
        for (uint64_t id : targets) niri.closeWindow(id);
        if (!mods.alt && !multi_selected_.empty()) {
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
        if (WindowCard* card = layout.hitTestCard(ix, iy)) {
            drag_ = {};
            drop_target_ = {};
            auto targets = resolveTargetWindows(card, mods, niri);
            bool any_frozen = false;
            bool any_floating = false;
            for (uint64_t id : targets) {
                if (const WindowCard* w = niri.findWindowById(id)) {
                    if (w->effectiveFrozen()) any_frozen = true;
                    if (w->is_floating) any_floating = true;
                }
            }
            bool apply_to_app = (targets.size() == 1 && !mods.ctrl) || mods.shift;
            bool is_fs = false;
            if (targets.size() == 1) {
                if (const WindowCard* w = niri.findWindowById(targets.front())) {
                    is_fs = w->is_fullscreen;
                }
            }

            if (cfg.general.context_menu == ContextMenuMode::List) {
                radial_menu_.cancel();
                list_menu_.open(cursor_x_, cursor_y_, layout.monitor_w, layout.monitor_h,
                                std::move(targets), any_frozen, any_floating, apply_to_app, is_fs);
                animating_ = true;
                res.dirty = true;
                return res;
            }

            list_menu_.cancel();
            double init_prop = (card->tile_w > 0 && layout.monitor_w > 0)
                ? (static_cast<double>(card->tile_w) / static_cast<double>(layout.monitor_w))
                : 0.5;
            radial_menu_.open(cursor_x_, cursor_y_, std::move(targets), any_frozen, any_floating, init_prop, apply_to_app, is_fs);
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
        applyMenuResult(rr, targets, apply_to_app, niri);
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
                        applyMenuResult(rr, targets, apply_to_app, niri);
                        if (!mods.alt && !multi_selected_.empty()) {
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
        if (close_on_empty_click) res.request_close = true;
        else res.dirty = true;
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
    const Config& cfg,
    bool close_on_empty_click) {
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
InputResult InputController::onKey(uint32_t keysym, bool pressed, MapLayout& layout, NiriIpc& niri, const Config& cfg) {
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
