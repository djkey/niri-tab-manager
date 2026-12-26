#pragma once

#include "core/config.hpp"
#include "model/app_info.hpp"
#include "model/desktop_entries.hpp"
#include "model/window_card.hpp"
#include "model/workspace_row.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>
#include <nlohmann/json_fwd.hpp>

namespace tabmgr {

// Хранилище состояния окон, рабочих столов, приложений (1:N), .desktop и пользовательских цветов.
// Отделено от UNIX-сокета NiriIpc, чтобы модель и транспорт жили раздельно.
class WindowStore {
public:
    WindowStore();
    WindowStore(const WindowStore&) = delete;
    WindowStore& operator=(const WindowStore&) = delete;

    const std::vector<WindowCard>& windows() const { return windows_; }
    std::vector<WindowCard>& windowsMut() { return windows_; }
    const std::vector<WorkspaceInfo>& workspaces() const { return workspaces_; }

    uint64_t activeWindowId() const;
    const WorkspaceInfo* findWorkspaceByIdx(int idx) const;
    const WorkspaceInfo* findWorkspaceById(uint64_t id) const;
    const WindowCard* findWindowById(uint64_t id) const;

    // Приложения (1:N), переопределения [apps] и персистентные цвета.
    void applyAppOverrides(const std::unordered_map<std::string, std::string>& overrides);
    AppInfo* getOrCreateApp(const std::string& app_id);
    void attachApp(WindowCard& card);
    void loadAppColors(const std::string& path = "");
    void saveAppColors(const std::string& path = "") const;
    void refreshFrozenStates();

    // Обновление состояния из разобранных JSON-снимков и событий Niri.
    bool replaceWorkspacesList(const nlohmann::json& list);
    void replaceWindowsList(const nlohmann::json& list);
    bool applyWorkspaceActivated(const nlohmann::json& data);
    bool applyWorkspaceActiveWindowChanged(const nlohmann::json& data);
    bool applyWindowOpenedOrChanged(const nlohmann::json& item);
    bool applyWindowClosed(const nlohmann::json& data);
    bool applyWindowFocusChanged(const nlohmann::json& data);
    bool applyWindowFocusTimestampChanged(const nlohmann::json& data);
    bool applyWindowLayoutsChanged(const nlohmann::json& data);
    void setFullscreenFlag(uint64_t id, bool toggle);

private:
    void sortWorkspaces();

    std::vector<WindowCard> windows_;
    std::vector<WorkspaceInfo> workspaces_;
    std::unordered_map<std::string, std::unique_ptr<AppInfo>> apps_;
    std::unordered_map<std::string, Color> saved_app_colors_;
    std::unordered_map<std::string, std::string> app_name_overrides_;
    DesktopEntries desktop_entries_;
};

} // namespace tabmgr
