#pragma once

#include "config.hpp"
#include "window_card.hpp"
#include "workspace_row.hpp"

#include <cstdint>
#include <string>
#include <vector>
#include <nlohmann/json.hpp>

namespace tabmgr {

// Прямое подключение к UNIX-сокету $NIRI_SOCKET без вызова подпроцессов (niri msg).
class NiriIpc {
public:
    NiriIpc();
    ~NiriIpc();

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
    bool moveWindowToWorkspace(uint64_t win_id, int target_ws_idx, bool focus = false);
    bool moveColumnToIndex(int col_idx);
    bool consumeOrExpelWindowRight(uint64_t win_id);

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
    void sortWorkspaces();

    std::string socket_path_;
    int event_fd_ = -1;
    std::string read_buf_;

    std::vector<WindowCard> windows_;
    std::vector<WorkspaceInfo> workspaces_;
};

} // namespace tabmgr
