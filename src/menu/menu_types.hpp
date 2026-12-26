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
    ApplyWidth,   // Задать ширину колонки
    Fullscreen,   // FullscreenWindow
};

// Результат выбора пункта в любом контекстном меню.
struct MenuResult {
    MenuAction action = MenuAction::None;
    std::optional<Color> color;
    double width_proportion = 1.0;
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
