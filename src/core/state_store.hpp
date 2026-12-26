#pragma once

#include "core/config.hpp"

#include <string>
#include <unordered_map>

namespace tabmgr::state_store {

// Загружает пользовательские цвета программ (app_id -> Color) из app_colors.ini.
void loadAppColors(const std::string& path, std::unordered_map<std::string, Color>& out_colors);

// Сохраняет пользовательские цвета программ в app_colors.ini.
bool saveAppColors(const std::string& path, const std::unordered_map<std::string, Color>& colors);

} // namespace tabmgr::state_store
