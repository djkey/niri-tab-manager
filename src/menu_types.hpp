#pragma once

#include "config.hpp"

#include <array>
#include <optional>

namespace tabmgr {

// Единый список действий для всех контекстных меню (RadialMenu и ListMenu) и статусных бейджей.
enum class MenuAction {
    None,
    Freeze,       // SIGSTOP / SIGCONT
    Color,        // Переход в выбор цвета
    Size,         // Переход в выбор размера
    ToggleFloat,  // ToggleWindowFloating
    HardKill,     // SIGKILL
    ApplyColor,   // Применить выбранный цвет
    ResetColor,   // Сбросить custom_color
    ApplyWidth,   // Задать ширину колонки
    Fullscreen,   // FullscreenWindow
};

// Результат выбора пункта в любом контекстном меню.
struct MenuResult {
    MenuAction action = MenuAction::None;
    std::optional<Color> color;
    double width_proportion = 1.0;
};

// Единые константы меню (общий источник истины для RadialMenu, ListMenu и Renderer).
namespace menu_const {

inline constexpr double kOpenDurationSec = 0.18;

// Фиксированные пропорции ширины (используются в насечках SizeDial и пунктах ListMenu).
inline constexpr std::array<double, 6> kWidthSnaps = {
    0.25, 1.0 / 3.0, 0.5, 2.0 / 3.0, 0.75, 1.0
};

// Геометрия верхних разрывов колец (в градусах) и насыщенность/яркость HSV.
inline constexpr double kColorGapStartDeg = 245.0;
inline constexpr double kColorGapEndDeg = 295.0;
inline constexpr double kSizeGapStartDeg = 240.0;
inline constexpr double kSizeGapEndDeg = 300.0;
inline constexpr double kColorSat = 0.85;
inline constexpr double kColorVal = 0.95;

} // namespace menu_const

} // namespace tabmgr
