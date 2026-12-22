#pragma once

#include "config.hpp"

#include <cstdint>
#include <optional>
#include <vector>

namespace tabmgr {

enum class RadialLevel {
    Root,
    ColorPicker,
    SizeDial,
};

enum class RadialAction {
    None,
    Freeze,       // SIGSTOP / SIGCONT
    Color,        // Переход на 2-й уровень (кольцо цветов)
    Size,         // Переход на 2-й уровень (круговой регулятор ширины)
    ToggleFloat,  // ToggleWindowFloating
    HardKill,     // SIGKILL
    ApplyColor,   // Применить цвет из 2-го уровня
    ResetColor,   // Сбросить custom_color
    ApplyWidth,   // Задать ширину колонки (dial_proportion_)
    Fullscreen,   // FullscreenWindow (кнопка Full на уровне Size)
};

struct RadialItem {
    RadialAction action = RadialAction::None;
    const char* label = "";
    bool enabled = true;
    bool alt_icon = false; // перечёркнутая версия иконки (Resume / Tile)
    double a0 = 0.0; // начало дуги (радианы)
    double a1 = 0.0; // конец дуги (радианы)
    std::optional<Color> swatch; // цвет сектора для подменю Color
};

struct RadialResult {
    RadialAction action = RadialAction::None;
    std::optional<Color> color;
    double width_proportion = 1.0;
};

// Состояние двухуровневого кругового меню, открывающегося при удержании ПКМ.
class RadialMenu {
public:
    static constexpr double kInnerRadius = 50.0;
    static constexpr double kOuterRadius = 96.0;

    bool isOpen() const { return open_; }
    RadialLevel level() const { return level_; }
    double centerX() const { return cx_; }
    double centerY() const { return cy_; }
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

    // Открывает 1-й уровень меню в точке (x, y) для указанной группы окон.
    void open(
        double x,
        double y,
        std::vector<uint64_t> targets,
        bool any_frozen,
        bool any_floating = false,
        double initial_width_prop = 0.5,
        bool apply_to_app = false);
    // Обновляет активный сектор / шарик регулятора. Возвращает true, если состояние изменилось.
    bool updateCursor(double x, double y);
    // Закрывает меню и возвращает выбранное действие с параметрами.
    RadialResult closeAndTakeResult();
    void cancel();

private:
    void enterColorLevel(double new_cx, double new_cy);
    void enterSizeLevel(double new_cx, double new_cy);

    bool open_ = false;
    bool apply_to_app_ = false;
    RadialLevel level_ = RadialLevel::Root;
    double cx_ = 0.0;
    double cy_ = 0.0;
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
};

} // namespace tabmgr
