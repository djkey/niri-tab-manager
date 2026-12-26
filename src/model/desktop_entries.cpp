#include "model/desktop_entries.hpp"
#include "core/paths.hpp"
#include "core/string_util.hpp"

#include <filesystem>
#include <fstream>
#include <vector>

namespace fs = std::filesystem;

namespace tabmgr {

namespace {

bool parseDesktopFile(const fs::path& path, DesktopEntryInfo& out_info, std::string& out_wm_class) {
    std::error_code ec;
    auto fsize = fs::file_size(path, ec);
    if (ec || fsize > 256 * 1024) return false;

    std::ifstream file(path);
    if (!file.is_open()) return false;

    bool in_main_section = false;
    bool found_main = false;
    bool hidden = false;
    std::string line;
    while (std::getline(file, line)) {
        line = strutil::trim(line);
        if (line.empty() || line[0] == '#') continue;
        if (line.front() == '[' && line.back() == ']') {
            std::string sec = strutil::trim(line.substr(1, line.size() - 2));
            in_main_section = (sec == "Desktop Entry");
            if (in_main_section) found_main = true;
            continue;
        }
        if (!in_main_section) continue;

        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = strutil::trim(line.substr(0, eq));
        std::string val = strutil::trim(line.substr(eq + 1));

        if (key == "Name" && out_info.name.empty()) {
            out_info.name = std::move(val);
        } else if (key == "Icon" && out_info.icon.empty()) {
            out_info.icon = std::move(val);
        } else if (key == "StartupWMClass" && out_wm_class.empty()) {
            out_wm_class = std::move(val);
        } else if (key == "Hidden" && strutil::toLower(val) == "true") {
            hidden = true;
        }
    }
    return found_main && !hidden && (!out_info.name.empty() || !out_info.icon.empty());
}

} // namespace

void DesktopEntries::load() {
    entries_.clear();

    std::vector<std::string> data_dirs = paths::xdgDataDirs();

    std::error_code ec;
    for (const auto& base : data_dirs) {
        fs::path app_dir = fs::path(base) / "applications";
        if (!fs::is_directory(app_dir, ec)) {
            ec.clear();
            continue;
        }

        for (const auto& entry : fs::directory_iterator(app_dir, fs::directory_options::skip_permission_denied, ec)) {
            if (ec) {
                ec.clear();
                continue;
            }
            std::error_code entry_ec;
            if (!entry.is_regular_file(entry_ec) || entry_ec) continue;
            if (entry.path().extension() != ".desktop") continue;

            DesktopEntryInfo info;
            std::string wm_class;
            if (!parseDesktopFile(entry.path(), info, wm_class)) continue;

            // Пользовательские каталоги идут первыми — не перезаписываем их системными.
            std::string stem_key = strutil::toLower(entry.path().stem().string());
            if (!stem_key.empty() && entries_.find(stem_key) == entries_.end()) {
                entries_[stem_key] = info;
            }
            if (!wm_class.empty()) {
                std::string wm_key = strutil::toLower(wm_class);
                if (entries_.find(wm_key) == entries_.end()) {
                    entries_[wm_key] = info;
                }
            }
        }
    }
}

const DesktopEntryInfo* DesktopEntries::find(const std::string& app_id) const {
    if (app_id.empty()) return nullptr;
    std::string lower = strutil::toLower(app_id);
    if (auto it = entries_.find(lower); it != entries_.end()) return &it->second;

    size_t dot = lower.rfind('.');
    if (dot != std::string::npos && dot + 1 < lower.size()) {
        std::string tail = lower.substr(dot + 1);
        if (auto it = entries_.find(tail); it != entries_.end()) return &it->second;
    }
    return nullptr;
}

} // namespace tabmgr
