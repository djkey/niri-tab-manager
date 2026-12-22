#include "app_info.hpp"

#include <cctype>

namespace tabmgr {

namespace {

// Переводит строку в нижний регистр.
std::string toLower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

} // namespace

AppInfo::AppInfo(std::string id)
    : app_id(std::move(id)), display_name(makeDisplayName(app_id)) {}

// Превращает технический app_id в короткое имя для отображения на карточках.
std::string AppInfo::makeDisplayName(const std::string& app_id) {
    if (app_id.empty()) return "app";
    std::string s = toLower(app_id);
    if (s.find("code") != std::string::npos) return "VS Code";
    if (s.find("chrome") != std::string::npos) return "Chrome";
    if (s.find("foot") != std::string::npos) return "Foot";
    if (s.find("kitty") != std::string::npos) return "Kitty";
    if (s.find("nautilus") != std::string::npos) return "Files";
    if (s.find("steam") != std::string::npos) return "Steam";
    if (s.find("telegram") != std::string::npos) return "Telegram";

    size_t dot = app_id.rfind('.');
    return (dot != std::string::npos && dot + 1 < app_id.size()) ? app_id.substr(dot + 1) : app_id;
}

} // namespace tabmgr
