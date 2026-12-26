#include "model/app_info.hpp"

namespace tabmgr {

AppInfo::AppInfo(std::string id)
    : app_id(std::move(id)), display_name(makeDisplayName(app_id)) {}

// Запасное короткое имя по app_id (если не задано ни в [apps], ни в .desktop).
std::string AppInfo::makeDisplayName(const std::string& app_id) {
    if (app_id.empty()) return "app";
    size_t dot = app_id.rfind('.');
    return (dot != std::string::npos && dot + 1 < app_id.size()) ? app_id.substr(dot + 1) : app_id;
}

} // namespace tabmgr
