#pragma once

#include "core/config.hpp"

#include <optional>
#include <string>

namespace tabmgr {

// Представляет программу (один экземпляр на уникальный app_id).
// Все окна одной программы (WindowCard) ссылаются на общий AppInfo через указатель (связь 1:N),
// поэтому глобальные параметры (цвет, категория) сразу действуют на все её окна.
class AppInfo {
public:
    explicit AppInfo(std::string app_id);

    std::string app_id;
    std::string display_name;
    std::string icon_name;

    // Глобальные переопределения для всех окон этой программы.
    std::optional<Color> custom_color;
    std::string category;

    // Форматирует запасное имя программы по хвосту app_id после последней точки.
    static std::string makeDisplayName(const std::string& app_id);
};

} // namespace tabmgr
