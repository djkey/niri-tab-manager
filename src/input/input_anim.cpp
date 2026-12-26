#include "input/input.hpp"
#include "ipc/niri_ipc.hpp"

#include <algorithm>
#include <cmath>

namespace tabmgr {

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
        if (const WindowCard* w = niri.store().findWindowById(id)) {
            if (w->rect.w <= 0 || w->rect.h <= 0) continue;
            ClosingCardAnim anim;
            anim.card = *w;
            closing_cards_.emplace(id, std::move(anim));
            animating_ = true;
        }
    }
}

// Проверяет, есть ли среди закрываемых карточек окно, уже пропавшее из Niri.
bool InputController::hasPendingClosingFade() const {
    const NiriIpc& niri = niri_;
    for (const auto& [id, anim] : closing_cards_) {
        if (anim.gone_from_niri || niri.store().findWindowById(id) == nullptr) return true;
    }
    return false;
}

// Продвигает анимации: скролл и hover (ease-out), раскрытие radial/list меню, доводку drag и наклон/fade закрываемых карточек.
bool InputController::stepAnimations(double dt, const MapLayout& layout) {
    NiriIpc& niri = niri_;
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
    for (auto& w : niri.store().windowsMut()) {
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
        bool found_target = false;
        for (const auto& row : layout.rows) {
            auto checkList = [&](const std::vector<RowCard>& list) {
                for (const auto& rc : list) {
                    if (rc.card_id == drop_anim_.target_id) {
                        drop_anim_.target_x = rc.rect.x;
                        drop_anim_.target_y = rc.rect.y;
                        found_target = true;
                        break;
                    }
                }
            };
            checkList(row.cards);
            if (!found_target) checkList(row.float_cards);
            if (found_target) break;
        }
        if (drop_anim_.elapsed >= drop_anim_.duration) {
            drop_anim_ = {};
            changed = true;
        } else {
            any_active = true;
            changed = true;
        }
    }

    // 4b. Задержка перед показом линии вставки нового стола ------[+]------ при удержании между строками.
    if (drag_.is_dragging && drop_target_.is_between_rows && !drop_target_.valid) {
        between_rows_elapsed_ += dt;
        if (between_rows_elapsed_ >= kBetweenRowsDelaySec) {
            drop_target_.valid = true;
            changed = true;
        } else {
            any_active = true;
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
        if (const WindowCard* live = niri.store().findWindowById(it->first)) {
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

} // namespace tabmgr
