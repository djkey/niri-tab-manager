#include "list_menu.hpp"

#include <algorithm>
#include <cmath>

namespace tabmgr {

// Открывает основное выпадающее меню в точке (x, y) с ограничением по размерам монитора.
void ListMenu::open(
    double x,
    double y,
    int monitor_w,
    int monitor_h,
    std::vector<uint64_t> targets,
    bool any_frozen,
    bool any_floating,
    bool apply_to_app,
    bool is_fullscreen) {
    cancel();
    open_ = true;
    open_progress_ = 0.0;
    apply_to_app_ = apply_to_app;
    is_fullscreen_ = is_fullscreen;
    target_ids_ = std::move(targets);
    bool is_group = target_ids_.size() > 1;

    items_ = {
        {MenuAction::Freeze, any_frozen ? "Resume" : "Freeze", true, any_frozen, false, std::nullopt, 1.0},
        {MenuAction::Color, "Color", true, false, true, std::nullopt, 1.0},
        {MenuAction::Size, "Size", !is_group, false, true, std::nullopt, 1.0},
        {MenuAction::ToggleFloat, "Float", true, any_floating, false, std::nullopt, 1.0},
        {MenuAction::HardKill, "Hard Kill", true, false, false, std::nullopt, 1.0},
    };

    int total_h = static_cast<int>(items_.size()) * kItemHeight + static_cast<int>(kPadY * 2.0);
    x_ = std::max(4.0, std::min(static_cast<double>(monitor_w - kWidth - 4), x));
    y_ = std::max(4.0, std::min(static_cast<double>(monitor_h - total_h - 4), y));
}

// Раскрывает подменю Color или Size рядом с основным списком.
void ListMenu::openSubmenu(int parent_idx, int monitor_w, int monitor_h) {
    const auto& parent = items_[parent_idx];
    sub_open_ = true;
    sub_parent_idx_ = parent_idx;
    sub_hovered_idx_ = -1;
    sub_open_progress_ = 0.0;
    sub_items_.clear();

    if (parent.action == MenuAction::Color) {
        sub_items_ = {
            {MenuAction::ResetColor, "Reset", true, false, false, std::nullopt, 1.0},
            {MenuAction::ApplyColor, "Red", true, false, false, Color::hex("#e53935"), 1.0},
            {MenuAction::ApplyColor, "Orange", true, false, false, Color::hex("#fb8c00"), 1.0},
            {MenuAction::ApplyColor, "Yellow", true, false, false, Color::hex("#fdd835"), 1.0},
            {MenuAction::ApplyColor, "Green", true, false, false, Color::hex("#43a047"), 1.0},
            {MenuAction::ApplyColor, "Cyan", true, false, false, Color::hex("#00acc1"), 1.0},
            {MenuAction::ApplyColor, "Blue", true, false, false, Color::hex("#1e88e5"), 1.0},
            {MenuAction::ApplyColor, "Purple", true, false, false, Color::hex("#8e24aa"), 1.0},
            {MenuAction::ApplyColor, "Pink", true, false, false, Color::hex("#d81b60"), 1.0},
        };
    } else if (parent.action == MenuAction::Size) {
        sub_items_ = {
            {MenuAction::Fullscreen, "Full", true, is_fullscreen_, false, std::nullopt, 1.0},
            {MenuAction::ApplyWidth, "25% (1/4)", true, false, false, std::nullopt, menu_const::kWidthSnaps[0]},
            {MenuAction::ApplyWidth, "33% (1/3)", true, false, false, std::nullopt, menu_const::kWidthSnaps[1]},
            {MenuAction::ApplyWidth, "50% (1/2)", true, false, false, std::nullopt, menu_const::kWidthSnaps[2]},
            {MenuAction::ApplyWidth, "67% (2/3)", true, false, false, std::nullopt, menu_const::kWidthSnaps[3]},
            {MenuAction::ApplyWidth, "75% (3/4)", true, false, false, std::nullopt, menu_const::kWidthSnaps[4]},
            {MenuAction::ApplyWidth, "100%", true, false, false, std::nullopt, menu_const::kWidthSnaps[5]},
        };
    }

    int sub_h = static_cast<int>(sub_items_.size()) * kItemHeight + static_cast<int>(kPadY * 2.0);
    double right_x = x_ + kWidth + 4.0;
    if (right_x + kSubWidth + 4.0 <= monitor_w) {
        sub_x_ = right_x;
    } else {
        sub_x_ = std::max(4.0, x_ - kSubWidth - 4.0);
    }
    double desired_y = y_ + static_cast<double>(parent_idx) * kItemHeight;
    sub_y_ = std::max(4.0, std::min(static_cast<double>(monitor_h - sub_h - 4), desired_y));
}

// Проверяет попадание точки (x, y) внутрь основной панели или открытого подменю.
bool ListMenu::containsPoint(double x, double y) const {
    if (!open_) return false;
    int total_h = static_cast<int>(items_.size()) * kItemHeight + static_cast<int>(kPadY * 2.0);
    if (x >= x_ && x <= x_ + kWidth && y >= y_ && y <= y_ + total_h) return true;
    if (sub_open_) {
        int sub_h = static_cast<int>(sub_items_.size()) * kItemHeight + static_cast<int>(kPadY * 2.0);
        if (x >= sub_x_ && x <= sub_x_ + kSubWidth && y >= sub_y_ && y <= sub_y_ + sub_h) return true;
    }
    return false;
}

// Обновляет наведение курсора и раскрывает/прячет подменю.
bool ListMenu::updateCursor(double x, double y, int monitor_w, int monitor_h) {
    if (!open_) return false;
    bool changed = false;

    // 1. Проверяем попадание в открытое подменю (используем std::floor, чтобы верхний отступ не давал 0).
    int next_sub = -1;
    bool in_sub = false;
    if (sub_open_) {
        int sub_h = static_cast<int>(sub_items_.size()) * kItemHeight + static_cast<int>(kPadY * 2.0);
        if (x >= sub_x_ && x <= sub_x_ + kSubWidth && y >= sub_y_ && y <= sub_y_ + sub_h) {
            in_sub = true;
            int idx = static_cast<int>(std::floor((y - (sub_y_ + kPadY)) / kItemHeight));
            if (idx >= 0 && idx < static_cast<int>(sub_items_.size())) {
                next_sub = idx;
            }
        }
    }
    if (next_sub != sub_hovered_idx_) {
        sub_hovered_idx_ = next_sub;
        changed = true;
    }
    if (in_sub) return changed;

    // 2. Проверяем попадание в основное меню (используем std::floor, чтобы верхний отступ не давал 0).
    int next_idx = -1;
    int total_h = static_cast<int>(items_.size()) * kItemHeight + static_cast<int>(kPadY * 2.0);
    if (x >= x_ && x <= x_ + kWidth && y >= y_ && y <= y_ + total_h) {
        int idx = static_cast<int>(std::floor((y - (y_ + kPadY)) / kItemHeight));
        if (idx >= 0 && idx < static_cast<int>(items_.size())) {
            next_idx = idx;
        }
    }

    if (next_idx != hovered_idx_) {
        hovered_idx_ = next_idx;
        changed = true;
        if (next_idx >= 0 && items_[next_idx].enabled && items_[next_idx].has_submenu) {
            if (!sub_open_ || sub_parent_idx_ != next_idx) {
                openSubmenu(next_idx, monitor_w, monitor_h);
            }
        } else if (next_idx >= 0) {
            sub_open_ = false;
            sub_parent_idx_ = -1;
            sub_hovered_idx_ = -1;
            sub_items_.clear();
        }
    }
    return changed;
}

// Обрабатывает клик ЛКМ: на активном пункте — заполняет out_result, закрывает меню и возвращает true;
// на disabled-пункте, заголовке подменю, отступе или вне меню — возвращает false (не закрывает).
bool ListMenu::handleClick(
    MenuResult& out_result,
    std::vector<uint64_t>& out_targets,
    bool& out_apply_to_app) {
    out_result = {};
    if (!open_) return false;

    if (sub_open_ && sub_hovered_idx_ >= 0 && sub_hovered_idx_ < static_cast<int>(sub_items_.size())) {
        const auto& item = sub_items_[sub_hovered_idx_];
        if (!item.enabled) return false;
        out_result.action = item.action;
        out_result.color = item.color;
        out_result.width_proportion = item.width_proportion;
        out_targets = target_ids_;
        out_apply_to_app = apply_to_app_;
        cancel();
        return true;
    }

    if (hovered_idx_ >= 0 && hovered_idx_ < static_cast<int>(items_.size())) {
        const auto& item = items_[hovered_idx_];
        if (!item.enabled || item.has_submenu) return false;
        out_result.action = item.action;
        out_targets = target_ids_;
        out_apply_to_app = apply_to_app_;
        cancel();
        return true;
    }

    return false;
}

// Продвигает анимацию выпадающего раскрытия списка и подменю (0.0 -> 1.0). Возвращает true, если кадр обновился.
bool ListMenu::stepAnimation(double dt) {
    bool active = false;
    if (open_ && open_progress_ < 1.0) {
        open_progress_ = std::min(1.0, open_progress_ + dt / menu_const::kOpenDurationSec);
        active = true;
    }
    if (sub_open_ && sub_open_progress_ < 1.0) {
        sub_open_progress_ = std::min(1.0, sub_open_progress_ + dt / menu_const::kOpenDurationSec);
        active = true;
    }
    return active;
}

// Закрывает основное меню и подменю без выполнения действия.
void ListMenu::cancel() {
    open_ = false;
    apply_to_app_ = false;
    hovered_idx_ = -1;
    open_progress_ = 1.0;
    is_fullscreen_ = false;
    target_ids_.clear();
    items_.clear();
    sub_open_ = false;
    sub_parent_idx_ = -1;
    sub_hovered_idx_ = -1;
    sub_open_progress_ = 1.0;
    sub_items_.clear();
}

} // namespace tabmgr
