#pragma once

#include "core/config.hpp"

#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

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
    ApplyWidth,       // Задать ширину колонки
    ApplyFloatLayout, // Задать размер и позицию плавающего окна (8 направлений + центр)
    Fullscreen,       // FullscreenWindow
};

// 8 направлений + центр для кругового меню размеров плавающих окон.
enum class FloatSnap {
    Right = 0,       // 0°   : 1/3 ширины, вся высота, справа
    BottomRight = 1, // 45°  : 1/3 ширины, 1/2 высоты, снизу-справа
    Bottom = 2,      // 90°  : вся ширина, 1/3 высоты, снизу
    BottomLeft = 3,  // 135° : 1/3 ширины, 1/2 высоты, снизу-слева
    Left = 4,        // 180° : 1/3 ширины, вся высота, слева
    TopLeft = 5,     // 225° : 1/3 ширины, 1/2 высоты, сверху-слева
    Top = 6,         // 270° : вся ширина, 1/3 высоты, сверху
    TopRight = 7,    // 315° : 1/3 ширины, 1/2 высоты, сверху-справа
    CenterFull = 8,  // центр: почти весь экран (с отступами)
};

struct FloatSnapRect {
    double x = 0.0;
    double y = 0.0;
    double w = 0.0;
    double h = 0.0;
};

// Единая геометрия для превью FloatSizeDial и реального размещения плавающего окна в Niri.
inline FloatSnapRect computeFloatSnapRect(
    FloatSnap snap,
    double box_x,
    double box_y,
    double box_w,
    double box_h,
    double pad) {
    const double avail_w = std::max(1.0, box_w - 2.0 * pad);
    const double avail_h = std::max(1.0, box_h - 2.0 * pad);
    const bool full_w = (snap == FloatSnap::Top || snap == FloatSnap::Bottom || snap == FloatSnap::CenterFull);
    const bool full_h = (snap == FloatSnap::Left || snap == FloatSnap::Right || snap == FloatSnap::CenterFull);
    const bool third_h = (snap == FloatSnap::Top || snap == FloatSnap::Bottom);
    const double rw = full_w ? avail_w : (avail_w / 3.0);
    const double rh = full_h ? avail_h : (third_h ? (avail_h / 3.0) : (avail_h / 2.0));
    const bool align_r = (snap == FloatSnap::Right || snap == FloatSnap::TopRight || snap == FloatSnap::BottomRight);
    const bool align_b = (snap == FloatSnap::Bottom || snap == FloatSnap::BottomLeft || snap == FloatSnap::BottomRight);
    const double rx = box_x + (align_r ? (box_w - pad - rw) : pad);
    const double ry = box_y + (align_b ? (box_h - pad - rh) : pad);
    return {rx, ry, rw, rh};
}

// Результат выбора пункта в любом контекстном меню.
struct MenuResult {
    MenuAction action = MenuAction::None;
    std::optional<Color> color;
    double width_proportion = 1.0;
    FloatSnap float_snap = FloatSnap::CenterFull;
};

// Контекст цели, собираемый один раз при открытии любого контекстного меню.
struct MenuContext {
    bool any_frozen = false;
    bool any_floating = false;
    bool is_group = false;
    bool apply_to_app = false;
    bool is_fullscreen = false;
    double initial_width_prop = 0.5;
};

// Описание одной зарегистрированной команды контекстного меню.
struct MenuCommandDef {
    const char* id;
    MenuAction action;
    const char* label;
    const char* alt_label;      // Подпись при активном флаге (например, Resume для Freeze)
    bool has_submenu;
    bool single_window_only;
    bool floating_only;         // Задел под контекстные пункты (например, unpin)
};

// Готовый пункт верхнего уровня меню, собранный по конфигу и контексту цели.
struct BuiltMenuItem {
    MenuAction action = MenuAction::None;
    const char* label = "";
    bool enabled = true;
    bool alt_icon = false;
    bool has_submenu = false;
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

// Единый реестр доступных команд верхнего уровня контекстного меню (в базовом порядке).
inline constexpr std::array<MenuCommandDef, 5> kAllMenuCommands = {{
    {"freeze",    MenuAction::Freeze,      "Freeze",    "Resume", false, false, false},
    {"color",     MenuAction::Color,       "Color",     nullptr,  true,  false, false},
    {"size",      MenuAction::Size,        "Size",      nullptr,  true,  true,  false},
    {"float",     MenuAction::ToggleFloat, "Float",     nullptr,  false, false, false},
    {"hard_kill", MenuAction::HardKill,    "Hard Kill", nullptr,  false, false, false},
}};

} // namespace menu_const

// Собирает список пунктов верхнего уровня меню из единого реестра с учётом порядка из конфига и контекста цели.
inline std::vector<BuiltMenuItem> buildRootMenuItems(
    const MenuContext& ctx,
    const std::vector<std::string>& configured_order) {
    std::vector<BuiltMenuItem> out;
    std::unordered_set<std::string> seen;

    auto appendById = [&](std::string_view id) {
        if (id.empty() || !seen.emplace(id).second) return;
        for (const auto& def : menu_const::kAllMenuCommands) {
            if (id != def.id) continue;
            if (def.floating_only && !ctx.any_floating) return;

            bool alt = false;
            if (def.action == MenuAction::Freeze) alt = ctx.any_frozen;
            else if (def.action == MenuAction::ToggleFloat) alt = ctx.any_floating;

            BuiltMenuItem item;
            item.action = def.action;
            item.label = (alt && def.alt_label) ? def.alt_label : def.label;
            item.enabled = !(def.single_window_only && ctx.is_group);
            item.alt_icon = alt;
            item.has_submenu = def.has_submenu;
            out.push_back(item);
            return;
        }
    };

    if (!configured_order.empty()) {
        for (const auto& id : configured_order) appendById(id);
    }
    if (out.empty()) {
        seen.clear();
        for (const auto& def : menu_const::kAllMenuCommands) appendById(def.id);
    }
    return out;
}

} // namespace tabmgr
