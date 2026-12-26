#include "menu/radial_menu.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace tabmgr {

namespace {

constexpr double kPi = std::numbers::pi;
constexpr double kMinProp = 0.00; // Визуальная шкала 0%..100% (равномерная, 50% ровно внизу)
constexpr double kMaxProp = 1.00;
constexpr double kDialStartDeg = 230.0; // слева-вверх (0%)
constexpr double kDialSpanDeg = 280.0;  // длина дуги (идём ПРОТИВ часовой стрелки: 230° -> 90° -> 310°)

// Переводит градусы в радианы.
double degToRad(double d) { return d * kPi / 180.0; }

// Нормализует угол в диапазон [0, 2π).
double normalizeAngle(double a) {
    while (a < 0.0) a += 2.0 * kPi;
    while (a >= 2.0 * kPi) a -= 2.0 * kPi;
    return a;
}

// Проверяет, попадает ли угол a внутрь дуги от a0 до a1 (с учётом перехода через 0).
bool angleInArc(double a, double a0, double a1) {
    a = normalizeAngle(a);
    a0 = normalizeAngle(a0);
    a1 = normalizeAngle(a1);
    if (a0 <= a1) return a >= a0 && a <= a1;
    return a >= a0 || a <= a1;
}

// Магнитит ширину к ближайшей стандартной насечке из menu_const::kWidthSnaps.
double snapProportion(double p) {
    for (double s : menu_const::kWidthSnaps) {
        if (std::abs(p - s) <= 0.025) return s;
    }
    return p;
}

} // namespace

// Возвращает начальный угол дуги регулятора ширины (0%).
double RadialMenu::dialStartAngle() { return degToRad(kDialStartDeg); }
// Возвращает конечный угол дуги регулятора ширины (100%).
double RadialMenu::dialEndAngle() { return degToRad(kDialStartDeg - kDialSpanDeg); }

// Честная линейная шкала 0%..100%: 50% всегда ровно внизу (90°), все насечки идеально симметричны.
double RadialMenu::proportionToAngle(double p) {
    double t = std::max(0.0, std::min(1.0, (p - kMinProp) / (kMaxProp - kMinProp)));
    return degToRad(kDialStartDeg - t * kDialSpanDeg);
}

// Возвращает текущий угол шарика на дуге ширины.
double RadialMenu::dialKnobAngle() const {
    return proportionToAngle(dial_proportion_);
}

// Открывает 1-й уровень кругового меню.
// Все секторы равного размера (2π / N); первый пункт центрирован ровно внизу (90°),
// если в списке есть HardKill — он ставится первым (снизу), чтобы не смещать опорную кнопку.
void RadialMenu::open(
    double x,
    double y,
    std::vector<uint64_t> targets,
    const MenuContext& ctx,
    const std::vector<std::string>& menu_items) {
    cancel();
    open_ = true;
    apply_to_app_ = ctx.apply_to_app;
    is_fullscreen_ = ctx.is_fullscreen;
    is_floating_single_ = (ctx.any_floating && !ctx.is_group);
    level_ = RadialLevel::Root;
    cx_ = x;
    cy_ = y;
    open_progress_ = 0.0;
    hovered_idx_ = -1;
    target_ids_ = std::move(targets);
    initial_width_prop_ = std::max(kMinProp, std::min(kMaxProp, ctx.initial_width_prop));
    dial_proportion_ = initial_width_prop_;
    dial_on_arc_ = false;
    dial_on_full_ = false;
    float_snap_ = FloatSnap::CenterFull;
    float_snap_active_ = false;

    auto built = buildRootMenuItems(ctx, menu_items);
    items_.clear();
    items_.reserve(built.size());
    for (const auto& b : built) {
        items_.push_back({b.action, b.label, b.enabled, b.alt_icon, 0.0, 0.0});
    }
    // Если HardKill присутствует — всегда держим его в позиции 0 (строго внизу, 90°).
    auto hk = std::find_if(items_.begin(), items_.end(), [](const RadialItem& it) {
        return it.action == MenuAction::HardKill;
    });
    if (hk != items_.end() && hk != items_.begin()) {
        std::rotate(items_.begin(), hk, items_.end());
    }

    const double slice = (2.0 * kPi) / static_cast<double>(items_.size());
    const double base_mid = kPi / 2.0; // 90° = строго вниз
    for (size_t i = 0; i < items_.size(); ++i) {
        double mid = base_mid + static_cast<double>(i) * slice;
        items_[i].a0 = normalizeAngle(mid - slice / 2.0);
        items_[i].a1 = normalizeAngle(mid + slice / 2.0);
    }
}

// Переводит цвет из HSV (оттенок 0..360°, насыщенность и яркость 0..1) в RGB.
Color RadialMenu::hsvToRgb(double h_deg, double s, double v) {
    while (h_deg < 0.0) h_deg += 360.0;
    while (h_deg >= 360.0) h_deg -= 360.0;
    double c = v * s;
    double x = c * (1.0 - std::abs(std::fmod(h_deg / 60.0, 2.0) - 1.0));
    double m = v - c;
    double r = 0.0, g = 0.0, b = 0.0;
    if (h_deg < 60.0) { r = c; g = x; }
    else if (h_deg < 120.0) { r = x; g = c; }
    else if (h_deg < 180.0) { g = c; b = x; }
    else if (h_deg < 240.0) { g = x; b = c; }
    else if (h_deg < 300.0) { r = x; b = c; }
    else { r = c; b = x; }
    return Color{r + m, g + m, b + m, 1.0};
}

// Возвращает RGB-цвет для текущего угла на градиентном цветовом кольце.
Color RadialMenu::colorFromHue() const {
    return hsvToRgb(color_hue_deg_, menu_const::kColorSat, menu_const::kColorVal);
}

// Раскрывает 2-й уровень: непрерывное градиентное цветовое кольцо вокруг иконки Color.
void RadialMenu::enterColorLevel(double new_cx, double new_cy) {
    level_ = RadialLevel::ColorPicker;
    cx_ = new_cx;
    cy_ = new_cy;
    open_progress_ = 0.0;
    hovered_idx_ = -1;
    items_.clear();
    color_on_ring_ = false;
    color_on_reset_ = false;
}

// Раскрывает 2-й уровень кругового регулятора ширины вокруг иконки Size.
void RadialMenu::enterSizeLevel(double new_cx, double new_cy) {
    level_ = RadialLevel::SizeDial;
    cx_ = new_cx;
    cy_ = new_cy;
    open_progress_ = 0.0;
    hovered_idx_ = -1;
    items_.clear();
    dial_proportion_ = initial_width_prop_;
    dial_on_arc_ = false;
    dial_on_full_ = false;
}

// Раскрывает 2-й уровень размеров и позиций для плавающего окна (8 направлений + центр).
void RadialMenu::enterFloatSizeLevel(double new_cx, double new_cy) {
    level_ = RadialLevel::FloatSizeDial;
    cx_ = new_cx;
    cy_ = new_cy;
    open_progress_ = 0.0;
    hovered_idx_ = -1;
    items_.clear();
    float_snap_ = FloatSnap::CenterFull;
    float_snap_active_ = false;
}

// Обновляет активный сектор / положение шарика регулятора и выполняет автоматический переход на 2-й уровень.
bool RadialMenu::updateCursor(double x, double y) {
    if (!open_) return false;

    double dx = x - cx_;
    double dy = y - cy_;
    double dist = std::hypot(dx, dy);

    if (level_ == RadialLevel::ColorPicker) {
        bool prev_ring = color_on_ring_;
        bool prev_reset = color_on_reset_;
        double prev_hue = color_hue_deg_;

        color_on_ring_ = false;
        color_on_reset_ = false;

        if (dist >= kInnerRadius) {
            double deg = normalizeAngle(std::atan2(dy, dx)) * 180.0 / kPi;
            if (deg >= menu_const::kColorGapStartDeg && deg <= menu_const::kColorGapEndDeg) {
                color_on_reset_ = true; // Верхний разрыв = сброс цвета
            } else {
                // Цвет зависит только от угла курсора (расстояние от центра не влияет).
                color_hue_deg_ = deg;
                color_on_ring_ = true;
            }
        }
        return (prev_ring != color_on_ring_) || (prev_reset != color_on_reset_) ||
               (std::abs(prev_hue - color_hue_deg_) > 0.5);
    }

    if (level_ == RadialLevel::FloatSizeDial) {
        bool prev_active = float_snap_active_;
        FloatSnap prev_snap = float_snap_;

        float_snap_active_ = false;
        if (dist <= kFloatCenterRadius) {
            float_snap_ = FloatSnap::CenterFull;
            float_snap_active_ = true;
        } else if (dist >= kInnerRadius) {
            double deg = normalizeAngle(std::atan2(dy, dx)) * 180.0 / kPi;
            int sector = static_cast<int>(std::floor((deg + 22.5) / 45.0)) % 8;
            float_snap_ = static_cast<FloatSnap>(sector);
            float_snap_active_ = true;
        }
        return (prev_active != float_snap_active_) || (prev_snap != float_snap_);
    }

    if (level_ == RadialLevel::SizeDial) {
        bool prev_arc = dial_on_arc_;
        bool prev_full = dial_on_full_;
        double prev_prop = dial_proportion_;

        dial_on_arc_ = false;
        dial_on_full_ = false;

        if (dist >= kInnerRadius) {
            double deg = normalizeAngle(std::atan2(dy, dx)) * 180.0 / kPi;
            if (deg >= menu_const::kSizeGapStartDeg && deg <= menu_const::kSizeGapEndDeg) {
                dial_on_full_ = true; // Верхний разрыв = кнопка Fullscreen
            } else if (deg > kDialStartDeg && deg < menu_const::kSizeGapStartDeg) {
                // Левый зазор между 0% (230°) и Full (240°): прижимаем к 0%, а не перебрасываем на 100%.
                dial_proportion_ = kMinProp;
                dial_on_arc_ = true;
            } else {
                // Против часовой стрелки от 230° (0%) через низ 90° (50%) к 310° (100%)
                double rel = kDialStartDeg - deg;
                if (rel < 0.0) rel += 360.0;
                double t = std::max(0.0, std::min(1.0, rel / kDialSpanDeg));
                double raw_p = kMinProp + t * (kMaxProp - kMinProp);
                dial_proportion_ = snapProportion(raw_p);
                dial_on_arc_ = true;
            }
        }
        return (prev_arc != dial_on_arc_) || (prev_full != dial_on_full_) || (std::abs(prev_prop - dial_proportion_) > 0.001);
    }

    int next_idx = -1;
    if (dist >= kInnerRadius) {
        double angle = normalizeAngle(std::atan2(dy, dx));
        for (size_t i = 0; i < items_.size(); ++i) {
            if (angleInArc(angle, items_[i].a0, items_[i].a1)) {
                if (items_[i].enabled) next_idx = static_cast<int>(i);
                break;
            }
        }
    }

    // Автоматический переход на 2-й уровень при входе в сектор Color или Size
    if (level_ == RadialLevel::Root && next_idx >= 0) {
        const auto& item = items_[next_idx];
        double a0 = item.a0;
        double a1 = item.a1;
        if (a1 < a0) a1 += 2.0 * kPi;
        double mid = (a0 + a1) / 2.0;
        double r_mid = (kInnerRadius + kOuterRadius) / 2.0;
        double new_cx = cx_ + std::cos(mid) * r_mid;
        double new_cy = cy_ + std::sin(mid) * r_mid;

        if (item.action == MenuAction::Color) {
            enterColorLevel(new_cx, new_cy);
            return true;
        }
        if (item.action == MenuAction::Size) {
            if (is_floating_single_) enterFloatSizeLevel(new_cx, new_cy);
            else enterSizeLevel(new_cx, new_cy);
            return true;
        }
    }

    if (next_idx != hovered_idx_) {
        hovered_idx_ = next_idx;
        return true;
    }
    return false;
}

// Закрывает меню и возвращает выбранное действие с параметрами.
MenuResult RadialMenu::closeAndTakeResult() {
    MenuResult res;
    if (!open_) {
        cancel();
        return res;
    }

    if (level_ == RadialLevel::ColorPicker) {
        if (color_on_reset_) {
            res.action = MenuAction::ResetColor;
        } else if (color_on_ring_) {
            res.action = MenuAction::ApplyColor;
            res.color = colorFromHue();
        }
        cancel();
        return res;
    }

    if (level_ == RadialLevel::FloatSizeDial) {
        if (float_snap_active_) {
            res.action = MenuAction::ApplyFloatLayout;
            res.float_snap = float_snap_;
        }
        cancel();
        return res;
    }

    if (level_ == RadialLevel::SizeDial) {
        if (dial_on_full_) {
            res.action = MenuAction::Fullscreen;
        } else if (dial_on_arc_) {
            res.action = MenuAction::ApplyWidth;
            res.width_proportion = dial_proportion_;
        }
        cancel();
        return res;
    }

    if (hovered_idx_ >= 0 && hovered_idx_ < static_cast<int>(items_.size())) {
        const auto& item = items_[hovered_idx_];
        res.action = item.action;
    }
    cancel();
    return res;
}

// Продвигает анимацию кругового раскрытия меню (0.0 -> 1.0). Возвращает true, если кадр обновился.
bool RadialMenu::stepAnimation(double dt) {
    if (!open_ || open_progress_ >= 1.0) return false;
    open_progress_ = std::min(1.0, open_progress_ + dt / menu_const::kOpenDurationSec);
    return true;
}

// Принудительно закрывает меню без выполнения действия.
void RadialMenu::cancel() {
    open_ = false;
    apply_to_app_ = false;
    open_progress_ = 1.0;
    is_fullscreen_ = false;
    is_floating_single_ = false;
    level_ = RadialLevel::Root;
    hovered_idx_ = -1;
    dial_on_arc_ = false;
    dial_on_full_ = false;
    color_on_ring_ = false;
    color_on_reset_ = false;
    float_snap_ = FloatSnap::CenterFull;
    float_snap_active_ = false;
    target_ids_.clear();
    items_.clear();
}

} // namespace tabmgr
