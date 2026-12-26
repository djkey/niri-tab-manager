#pragma once

#include "model/app_info.hpp"
#include "core/config.hpp"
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

// Прямое подключение к UNIX-сокету $NIRI_SOCKET без вызова подпроцессов (niri msg).
class NiriIpc {
public:
    NiriIpc();
    ~NiriIpc();
    NiriIpc(const NiriIpc&) = delete;
    NiriIpc& operator=(const NiriIpc&) = delete;

    bool connect();
    void disconnect();
    int eventFd() const { return event_fd_; }

    // Читает доступные события из EventStream. Возвращает true, если состояние изменилось.
    bool processEvents();

    const std::vector<WindowCard>& windows() const { return windows_; }
    std::vector<WindowCard>& windowsMut() { return windows_; }
    const std::vector<WorkspaceInfo>& workspaces() const { return workspaces_; }

    uint64_t activeWindowId() const;
    const WorkspaceInfo* findWorkspaceByIdx(int idx) const;
    const WorkspaceInfo* findWorkspaceById(uint64_t id) const;
    const WindowCard* findWindowById(uint64_t id) const;

    // Прямая отправка действий в Niri
    bool focusWindow(uint64_t id);
    bool focusWorkspace(int idx);
    bool closeWindow(uint64_t id);
    bool toggleWindowFloating(uint64_t id);
    bool fullscreenWindow(uint64_t id);
    bool setWindowWidthProportion(uint64_t id, double proportion);
    bool setFloatingWindowGeometry(uint64_t id, int x, int y, int w, int h);
    bool moveWindowToWorkspace(uint64_t win_id, int target_ws_idx, bool focus = false);
    bool moveColumnToIndex(int col_idx);
    bool consumeOrExpelWindowRight(uint64_t win_id);

    // Применяет пользовательские переопределения имён из секции [apps] (app_id -> display_name).
    void applyAppOverrides(const std::unordered_map<std::string, std::string>& overrides);
    // Возвращает существующий AppInfo по app_id или создаёт новый (связь 1:N с WindowCard).
    AppInfo* getOrCreateApp(const std::string& app_id);
    // Привязывает card.app к соответствующему AppInfo.
    void attachApp(WindowCard& card);
    // Путь к app_colors.ini ($XDG_STATE_HOME/nirimap/app_colors.ini, иначе ~/.local/state/nirimap/app_colors.ini, иначе "app_colors.ini").
    static std::string appColorsPath();
    // Загружает и сохраняет пользовательские цвета программ (переживают перезапуск).
    void loadAppColors(const std::string& path = appColorsPath());
    void saveAppColors(const std::string& path = appColorsPath()) const;
    // Перечитывает текущий снимок столов и окон из $NIRI_SOCKET (нужно после группового переноса).
    void refreshSnapshot();
    // Обновляет кэшированный флаг is_frozen (/proc/<pid>/stat) для всех окон.
    void refreshFrozenStates();

    // Комплексный перенос окна на другой стол/колонку с восстановлением вьюпорта
    void moveWindowToWorkspaceAndColumn(
        uint64_t win_id,
        int target_ws_idx,
        int col_idx,
        uint64_t keep_active_win_id,
        int monitor_width,
        const LayoutConfig& cfg);

private:
    bool sendRequest(const nlohmann::json& req, nlohmann::json* reply = nullptr);
    bool sendAction(const nlohmann::json& action);
    bool applyEvent(const nlohmann::json& ev);
    void replaceWindowsList(const nlohmann::json& list);
    void sortWorkspaces();

    std::string socket_path_;
    int event_fd_ = -1;
    std::string read_buf_;

    std::vector<WindowCard> windows_;
    std::vector<WorkspaceInfo> workspaces_;
    std::unordered_map<std::string, std::unique_ptr<AppInfo>> apps_;
    std::unordered_map<std::string, Color> saved_app_colors_;
    std::unordered_map<std::string, std::string> app_name_overrides_;
    DesktopEntries desktop_entries_;
};

} // namespace tabmgr
