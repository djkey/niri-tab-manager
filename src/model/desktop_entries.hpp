#pragma once

#include <string>
#include <unordered_map>

namespace tabmgr {

struct DesktopEntryInfo {
    std::string name;
    std::string icon;
};

// Лёгкий справочник системных .desktop-файлов (Name=, Icon=, StartupWMClass=) без GTK.
// Загружается один раз из $XDG_DATA_HOME/applications и $XDG_DATA_DIRS/applications.
class DesktopEntries {
public:
    void load();
    // Ищет запись по app_id (точное совпадение, lower-case, StartupWMClass или хвост после точки).
    const DesktopEntryInfo* find(const std::string& app_id) const;

private:
    std::unordered_map<std::string, DesktopEntryInfo> entries_;
};

} // namespace tabmgr
