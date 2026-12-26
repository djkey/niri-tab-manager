#include "core/state_store.hpp"
#include "core/string_util.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>

namespace tabmgr::state_store {

// Загружает пользовательские цвета программ (app_id -> Color) из app_colors.ini.
void loadAppColors(const std::string& path, std::unordered_map<std::string, Color>& out_colors) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) return;
    auto fsize = std::filesystem::file_size(path, ec);
    if (ec || fsize > 1024 * 1024) {
        std::cerr << "[state] App colors file too large or unreadable: " << path << "\n";
        return;
    }
    std::ifstream file(path);
    if (!file.is_open()) return;

    std::string line;
    while (std::getline(file, line)) {
        line = strutil::trim(line);
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = strutil::trim(line.substr(0, eq));
        std::string val = strutil::trim(line.substr(eq + 1));
        if (key.empty() || !strutil::isValidHexColor(val)) continue;
        out_colors[key] = Color::hex(val);
    }
}

// Сохраняет пользовательские цвета программ в app_colors.ini.
bool saveAppColors(const std::string& path, const std::unordered_map<std::string, Color>& colors) {
    std::error_code ec;
    std::filesystem::path p(path);
    if (p.has_parent_path()) std::filesystem::create_directories(p.parent_path(), ec);

    std::ofstream out(path);
    if (!out.is_open()) {
        std::cerr << "[state] Failed to save app colors to " << path << "\n";
        return false;
    }

    out << "# Пользовательские цвета программ (nirimap)\n";
    for (const auto& [key, col] : colors) {
        if (key.find('\n') != std::string::npos || key.find('\r') != std::string::npos ||
            key.find('=') != std::string::npos) {
            continue;
        }
        out << key << " = " << col.toHex() << "\n";
    }
    return out.good();
}

} // namespace tabmgr::state_store
