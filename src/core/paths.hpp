#pragma once

#include <cstdlib>
#include <sstream>
#include <string>
#include <unistd.h>
#include <vector>

namespace tabmgr::paths {

// Возвращает путь к config.ini ($XDG_CONFIG_HOME/nirimap/config.ini, ~/.config/nirimap/config.ini или "config.ini").
inline std::string defaultConfigPath() {
    if (const char* xdg = std::getenv("XDG_CONFIG_HOME"); xdg && *xdg) {
        return std::string(xdg) + "/nirimap/config.ini";
    }
    if (const char* home = std::getenv("HOME"); home && *home) {
        return std::string(home) + "/.config/nirimap/config.ini";
    }
    return "config.ini";
}

// Возвращает путь к UNIX-сокету управления ($XDG_RUNTIME_DIR/nirimap.sock или /tmp/nirimap-<uid>.sock).
inline std::string defaultSocketPath() {
    if (const char* xdg = std::getenv("XDG_RUNTIME_DIR"); xdg && *xdg) {
        return std::string(xdg) + "/nirimap.sock";
    }
    return "/tmp/nirimap-" + std::to_string(::getuid()) + ".sock";
}

// Возвращает путь к app_colors.ini ($XDG_STATE_HOME/nirimap/app_colors.ini, ~/.local/state/nirimap/app_colors.ini или "app_colors.ini").
inline std::string defaultAppColorsPath() {
    if (const char* xdg = std::getenv("XDG_STATE_HOME"); xdg && *xdg) {
        return std::string(xdg) + "/nirimap/app_colors.ini";
    }
    if (const char* home = std::getenv("HOME"); home && *home) {
        return std::string(home) + "/.local/state/nirimap/app_colors.ini";
    }
    return "app_colors.ini";
}

// Возвращает упорядоченный список базовых каталогов XDG data ($XDG_DATA_HOME + $XDG_DATA_DIRS).
inline std::vector<std::string> xdgDataDirs() {
    std::vector<std::string> data_dirs;
    if (const char* xdg_home = std::getenv("XDG_DATA_HOME"); xdg_home && *xdg_home) {
        data_dirs.push_back(xdg_home);
    } else if (const char* home = std::getenv("HOME"); home && *home) {
        data_dirs.push_back(std::string(home) + "/.local/share");
    }

    const char* env_dirs = std::getenv("XDG_DATA_DIRS");
    if (!env_dirs || !*env_dirs) {
        data_dirs.push_back("/run/current-system/sw/share");
        data_dirs.push_back("/usr/local/share");
        data_dirs.push_back("/usr/share");
    } else {
        std::stringstream ss(env_dirs);
        std::string item;
        while (std::getline(ss, item, ':')) {
            if (!item.empty()) data_dirs.push_back(std::move(item));
        }
    }
    return data_dirs;
}

} // namespace tabmgr::paths
