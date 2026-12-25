#pragma once

#include <cstdlib>
#include <string>
#include <unistd.h>

namespace tabmgr::paths {

// Возвращает путь к config.ini ($XDG_CONFIG_HOME/nirimap/config.ini или ~/.config/nirimap/config.ini).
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

// Возвращает путь к app_colors.ini ($XDG_STATE_HOME/nirimap/app_colors.ini или ~/.local/state/nirimap/app_colors.ini).
inline std::string defaultAppColorsPath() {
    if (const char* xdg = std::getenv("XDG_STATE_HOME"); xdg && *xdg) {
        return std::string(xdg) + "/nirimap/app_colors.ini";
    }
    if (const char* home = std::getenv("HOME"); home && *home) {
        return std::string(home) + "/.local/state/nirimap/app_colors.ini";
    }
    return "app_colors.ini";
}

} // namespace tabmgr::paths
