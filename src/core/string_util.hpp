#pragma once

#include <algorithm>
#include <cctype>
#include <string>

namespace tabmgr::strutil {

// Ключ кэша/таблицы для окон без app_id.
inline constexpr const char* kUnknownAppKey = "__unknown__";

// Возвращает ключ кэша/таблицы для app_id (с заменой пустого на kUnknownAppKey).
inline std::string appKey(const std::string& app_id) {
    return app_id.empty() ? std::string(kUnknownAppKey) : app_id;
}

// Нормализует алиасы модификаторов ("control" -> "ctrl", "mod"/"meta" -> "super").
inline std::string canonicalBindName(const std::string& b) {
    if (b == "control") return "ctrl";
    if (b == "mod" || b == "meta") return "super";
    return b;
}

// Удаляет пробелы/табы/переводы строк по краям строки.
inline std::string trim(std::string s) {
    auto not_space = [](unsigned char ch) { return !std::isspace(ch); };
    s.erase(s.begin(), std::find_if(s.begin(), s.end(), not_space));
    s.erase(std::find_if(s.rbegin(), s.rend(), not_space).base(), s.end());
    return s;
}

// Переводит строку в нижний регистр.
inline std::string toLower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// Проверяет, что строка имеет формат "#RRGGBB", "RRGGBB", "#RRGGBBAA" или "RRGGBBAA".
inline bool isValidHexColor(const std::string& val) {
    if (val.empty()) return false;
    size_t start = (val[0] == '#') ? 1 : 0;
    size_t len = val.size() - start;
    if (len != 6 && len != 8) return false;
    for (size_t i = start; i < val.size(); ++i) {
        if (!std::isxdigit(static_cast<unsigned char>(val[i]))) return false;
    }
    return true;
}

} // namespace tabmgr::strutil
