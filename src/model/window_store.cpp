#include "model/window_store.hpp"
#include "core/paths.hpp"
#include "core/process_control.hpp"
#include "core/state_store.hpp"
#include "core/string_util.hpp"

#include <algorithm>
#include <nlohmann/json.hpp>

namespace tabmgr {

namespace {

// Разбирает один объект рабочего стола из JSON-ответа Niri.
WorkspaceInfo parseWorkspace(const nlohmann::json& j) {
    WorkspaceInfo ws;
    ws.id = j.value("id", uint64_t{0});
    ws.idx = j.value("idx", 0);
    ws.name = (j.contains("name") && j["name"].is_string()) ? j["name"].get<std::string>() : "";
    ws.output = (j.contains("output") && j["output"].is_string()) ? j["output"].get<std::string>() : "";
    ws.is_active = j.value("is_active", false);
    ws.is_focused = j.value("is_focused", false);
    if (j.contains("active_window_id") && j["active_window_id"].is_number_unsigned()) {
        ws.active_window_id = j["active_window_id"].get<uint64_t>();
    }
    return ws;
}

} // namespace

WindowStore::WindowStore() {
    desktop_entries_.load();
    loadAppColors();
}

// Возвращает id текущего фокусного окна (или активного окна активного стола как запасной вариант).
uint64_t WindowStore::activeWindowId() const {
    for (const auto& w : windows_) {
        if (w.is_focused) return w.id;
    }
    for (const auto& ws : workspaces_) {
        if (ws.is_focused && ws.active_window_id != 0) return ws.active_window_id;
    }
    for (const auto& ws : workspaces_) {
        if (ws.is_active && ws.active_window_id != 0) return ws.active_window_id;
    }
    return 0;
}

const WorkspaceInfo* WindowStore::findWorkspaceByIdx(int idx) const {
    for (const auto& ws : workspaces_) {
        if (ws.idx == idx) return &ws;
    }
    return nullptr;
}

const WorkspaceInfo* WindowStore::findWorkspaceById(uint64_t id) const {
    for (const auto& ws : workspaces_) {
        if (ws.id == id) return &ws;
    }
    return nullptr;
}

const WindowCard* WindowStore::findWindowById(uint64_t id) const {
    for (const auto& w : windows_) {
        if (w.id == id) return &w;
    }
    return nullptr;
}

// Обновляет кэшированный статус заморозки (/proc/<pid>/stat) для всех окон вне цикла рендера.
void WindowStore::refreshFrozenStates() {
    for (auto& w : windows_) {
        w.is_frozen = process_control::isFrozen(w.pid);
    }
}

// Загружает пользовательские цвета программ из app_colors.ini.
void WindowStore::loadAppColors(const std::string& path) {
    const std::string target = path.empty() ? paths::defaultAppColorsPath() : path;
    saved_app_colors_.clear();
    state_store::loadAppColors(target, saved_app_colors_);
    for (const auto& [key, col] : saved_app_colors_) {
        if (auto it = apps_.find(key); it != apps_.end()) {
            it->second->custom_color = col;
        }
    }
}

// Сохраняет пользовательские цвета всех программ в app_colors.ini.
void WindowStore::saveAppColors(const std::string& path) const {
    const std::string target = path.empty() ? paths::defaultAppColorsPath() : path;
    std::unordered_map<std::string, Color> merged = saved_app_colors_;
    for (const auto& [key, app] : apps_) {
        if (app->custom_color.has_value()) merged[key] = *app->custom_color;
        else merged.erase(key);
    }
    state_store::saveAppColors(target, merged);
}

// Применяет пользовательские переопределения имён из секции [apps] (app_id -> display_name).
void WindowStore::applyAppOverrides(const std::unordered_map<std::string, std::string>& overrides) {
    app_name_overrides_.clear();
    for (const auto& [k, v] : overrides) {
        app_name_overrides_[strutil::toLower(k)] = v;
    }
    for (auto& [key, app] : apps_) {
        std::string lower = strutil::toLower(app->app_id);
        if (auto it = app_name_overrides_.find(lower); it != app_name_overrides_.end()) {
            app->display_name = it->second;
        } else if (const auto* de = desktop_entries_.find(app->app_id); de && !de->name.empty()) {
            app->display_name = de->name;
        } else {
            app->display_name = AppInfo::makeDisplayName(app->app_id);
        }
    }
}

// Возвращает существующий AppInfo для app_id или создаёт новый (1 на программу).
AppInfo* WindowStore::getOrCreateApp(const std::string& app_id) {
    const std::string key = strutil::appKey(app_id);
    auto it = apps_.find(key);
    if (it != apps_.end()) return it->second.get();
    auto app = std::make_unique<AppInfo>(app_id);

    const DesktopEntryInfo* de = desktop_entries_.find(app_id);
    if (de) {
        if (!de->name.empty()) app->display_name = de->name;
        if (!de->icon.empty()) app->icon_name = de->icon;
    }
    if (auto ov = app_name_overrides_.find(strutil::toLower(app_id)); ov != app_name_overrides_.end()) {
        app->display_name = ov->second;
    }

    if (auto cit = saved_app_colors_.find(key); cit != saved_app_colors_.end()) {
        app->custom_color = cit->second;
    }
    auto inserted = apps_.emplace(key, std::move(app));
    return inserted.first->second.get();
}

// Связывает окно WindowCard с общим объектом программы AppInfo.
void WindowStore::attachApp(WindowCard& card) {
    card.app = getOrCreateApp(card.app_id);
}

// Сортирует рабочие столы по монитору (output) и индексу (idx).
void WindowStore::sortWorkspaces() {
    std::sort(workspaces_.begin(), workspaces_.end(), [](const WorkspaceInfo& a, const WorkspaceInfo& b) {
        if (a.output != b.output) return a.output < b.output;
        return a.idx < b.idx;
    });
}

bool WindowStore::replaceWorkspacesList(const nlohmann::json& list) {
    if (!list.is_array()) return false;
    workspaces_.clear();
    for (const auto& item : list) {
        if (item.is_object()) workspaces_.push_back(parseWorkspace(item));
    }
    sortWorkspaces();
    return true;
}

// Пересобирает список windows_, сохраняя локальные custom_color, is_fullscreen и is_frozen по id.
void WindowStore::replaceWindowsList(const nlohmann::json& list) {
    std::unordered_map<uint64_t, std::optional<Color>> saved_colors;
    std::unordered_map<uint64_t, bool> saved_fs;
    std::unordered_map<uint64_t, bool> saved_frozen;
    for (const auto& w : windows_) {
        if (w.custom_color.has_value()) saved_colors[w.id] = w.custom_color;
        if (w.is_fullscreen) saved_fs[w.id] = true;
        if (w.is_frozen) saved_frozen[w.id] = true;
    }
    windows_.clear();
    for (const auto& item : list) {
        if (!item.is_object()) continue;
        WindowCard card;
        card.updateFromJson(item);
        if (auto it = saved_colors.find(card.id); it != saved_colors.end()) {
            card.custom_color = it->second;
        }
        if (saved_fs.count(card.id) > 0) card.is_fullscreen = true;
        if (saved_frozen.count(card.id) > 0) card.is_frozen = true;
        attachApp(card);
        windows_.push_back(std::move(card));
    }
}

bool WindowStore::applyWorkspaceActivated(const nlohmann::json& data) {
    uint64_t id = data.value("id", uint64_t{0});
    bool focused = data.value("focused", false);
    std::string target_output;
    bool found = false;
    for (const auto& ws : workspaces_) {
        if (ws.id == id) {
            target_output = ws.output;
            found = true;
            break;
        }
    }
    if (!found) return false;
    for (auto& ws : workspaces_) {
        if (ws.output == target_output) ws.is_active = (ws.id == id);
        if (focused) ws.is_focused = (ws.id == id);
    }
    return true;
}

bool WindowStore::applyWorkspaceActiveWindowChanged(const nlohmann::json& data) {
    uint64_t ws_id = data.value("workspace_id", uint64_t{0});
    uint64_t win_id = 0;
    if (data.contains("active_window_id") && data["active_window_id"].is_number_unsigned()) {
        win_id = data["active_window_id"].get<uint64_t>();
    }
    for (auto& ws : workspaces_) {
        if (ws.id == ws_id) {
            ws.active_window_id = win_id;
            return true;
        }
    }
    return false;
}

bool WindowStore::applyWindowOpenedOrChanged(const nlohmann::json& item) {
    uint64_t id = item.value("id", uint64_t{0});
    auto it = std::find_if(windows_.begin(), windows_.end(), [id](const WindowCard& w) {
        return w.id == id;
    });
    if (it != windows_.end()) {
        it->updateFromJson(item);
        attachApp(*it);
    } else {
        WindowCard card;
        card.updateFromJson(item);
        attachApp(card);
        windows_.push_back(std::move(card));
    }
    return true;
}

bool WindowStore::applyWindowClosed(const nlohmann::json& data) {
    uint64_t id = data.value("id", uint64_t{0});
    auto old_size = windows_.size();
    windows_.erase(std::remove_if(windows_.begin(), windows_.end(), [id](const WindowCard& w) {
        return w.id == id;
    }), windows_.end());
    for (auto& ws : workspaces_) {
        if (ws.active_window_id == id) ws.active_window_id = 0;
    }
    return windows_.size() != old_size;
}

bool WindowStore::applyWindowFocusChanged(const nlohmann::json& data) {
    uint64_t id = 0;
    if (data.contains("id") && data["id"].is_number_unsigned()) {
        id = data["id"].get<uint64_t>();
    }
    uint64_t focused_ws_id = 0;
    for (auto& w : windows_) {
        w.is_focused = (w.id == id);
        if (w.is_focused) focused_ws_id = w.workspace_id;
    }
    if (focused_ws_id != 0) {
        for (auto& ws : workspaces_) {
            if (ws.id == focused_ws_id) {
                ws.active_window_id = id;
                break;
            }
        }
    }
    return true;
}

bool WindowStore::applyWindowFocusTimestampChanged(const nlohmann::json& data) {
    uint64_t id = data.value("id", uint64_t{0});
    uint64_t ts_ns = 0;
    if (data.contains("focus_timestamp") && data["focus_timestamp"].is_object()) {
        ts_ns = WindowCard::parseFocusTimestampNs(data["focus_timestamp"]);
    }
    for (auto& w : windows_) {
        if (w.id == id) {
            w.focus_timestamp_ns = ts_ns;
            return true;
        }
    }
    return false;
}

bool WindowStore::applyWindowLayoutsChanged(const nlohmann::json& data) {
    const auto& changes = data.value("changes", nlohmann::json::array());
    if (!changes.is_array()) return false;
    bool any = false;
    for (const auto& pair : changes) {
        if (!pair.is_array() || pair.size() < 2 || !pair[0].is_number_unsigned() || !pair[1].is_object()) continue;
        uint64_t id = pair[0].get<uint64_t>();
        for (auto& w : windows_) {
            if (w.id == id) {
                w.updateLayoutFromJson(pair[1]);
                any = true;
                break;
            }
        }
    }
    return any;
}

void WindowStore::setFullscreenFlag(uint64_t id, bool toggle) {
    for (auto& w : windows_) {
        if (w.id == id) {
            w.is_fullscreen = toggle ? !w.is_fullscreen : true;
            break;
        }
    }
}

} // namespace tabmgr
