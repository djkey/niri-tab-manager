#pragma once

#include "core/config.hpp"
#include "menu/menu_types.hpp"

#include <cstdint>
#include <optional>
#include <vector>

namespace tabmgr {

enum class RadialLevel {
    Root,
    ColorPicker,
    SizeDial,
    FloatSizeDial,
};

struct RadialItem {
    MenuAction action = MenuAction::None;
    const char* label = "";
    bool enabled = true;
    bool alt_icon = false; // перечёркнутая версия иконки (Resume / Float)
    double a0 = 0.0; // начало дуги (радианы)
    double a1 = 0.0; // конец дуги (радианы)
};

// Состояние двухуровневого кругового меню, открывающегося при удержании ПКМ.
class RadialMenu {
public:
    static constexpr double kInnerRadius = 50.0;
    static constexpr double kOuterRadius = 96.0;
    static constexpr double kFloatCenterRadius = kInnerRadius * 0.30; // ~1/3 от радиуса пустого центра

    bool isOpen() const { return open_; }
    RadialLevel level() const { return level_; }
    double centerX() const { return cx_; }
    double centerY() const { return cy_; }
    double openProgress() const { return open_progress_; }
    bool stepAnimation(double dt);
    int hoveredIndex() const { return hovered_idx_; }
    bool applyToApp() const { return apply_to_app_; }
    const std::vector<RadialItem>& items() const { return items_; }
    const std::vector<uint64_t>& targetWindowIds() const { return target_ids_; }

    // Для подменю Color (непрерывное градиентное кольцо Hue 0..360°)
    double colorHueDeg() const { return color_hue_deg_; }
    bool colorOnRing() const { return color_on_ring_; }
    bool colorOnReset() const { return color_on_reset_; }
    Color colorFromHue() const;
    static Color hsvToRgb(double h_deg, double s, double v);

    // Для подменю Size (круговой регулятор ширины)
    double dialProportion() const { return dial_proportion_; }
    bool dialOnFullButton() const { return dial_on_full_; }
    bool dialActiveOnArc() const { return dial_on_arc_; }
    double dialKnobAngle() const;
    static double dialStartAngle();
    static double dialEndAngle();
    static double proportionToAngle(double p);

    // Для подменю Size у плавающих окон (8 направлений + центр)
    FloatSnap floatSnap() const { return float_snap_; }
    bool floatSnapActive() const { return float_snap_active_; }
    bool isFloatingSingle() const { return is_floating_single_; }

    // Открывает 1-й уровень меню в точке (x, y) для указанной группы окон.
    void open(
        double x,
        double y,
        std::vector<uint64_t> targets,
        const MenuContext& ctx,
        const std::vector<std::string>& menu_items = {});
    bool isFullscreen() const { return is_fullscreen_; }
    // Обновляет активный сектор / шарик регулятора. Возвращает true, если состояние изменилось.
    bool updateCursor(double x, double y);
    // Закрывает меню и возвращает выбранное действие с параметрами.
    MenuResult closeAndTakeResult();
    void cancel();

private:
    void enterColorLevel(double new_cx, double new_cy);
    void enterSizeLevel(double new_cx, double new_cy);
    void enterFloatSizeLevel(double new_cx, double new_cy);

    bool open_ = false;
    bool apply_to_app_ = false;
    bool is_fullscreen_ = false;
    bool is_floating_single_ = false;
    RadialLevel level_ = RadialLevel::Root;
    double cx_ = 0.0;
    double cy_ = 0.0;
    double open_progress_ = 1.0;
    int hovered_idx_ = -1;
    std::vector<uint64_t> target_ids_;
    std::vector<RadialItem> items_;

    double initial_width_prop_ = 0.5;
    double dial_proportion_ = 0.5;
    bool dial_on_arc_ = false;
    bool dial_on_full_ = false;

    double color_hue_deg_ = 180.0;
    bool color_on_ring_ = false;
    bool color_on_reset_ = false;

    FloatSnap float_snap_ = FloatSnap::CenterFull;
    bool float_snap_active_ = false;
};

} // namespace tabmgr
