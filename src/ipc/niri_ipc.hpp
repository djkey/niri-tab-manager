#pragma once

#include "core/config.hpp"
#include "model/window_store.hpp"

#include <cstdint>
#include <string>
#include <nlohmann/json_fwd.hpp>

namespace tabmgr {

// Транспорт UNIX-сокета $NIRI_SOCKET (EventStream + отправка Action).
// Состояние окон, столов, приложений и цветов живёт отдельно в WindowStore.
class NiriIpc {
public:
    explicit NiriIpc(WindowStore& store);
    ~NiriIpc();
    NiriIpc(const NiriIpc&) = delete;
    NiriIpc& operator=(const NiriIpc&) = delete;

    WindowStore& store() { return store_; }
    const WindowStore& store() const { return store_; }

    bool connect();
    void disconnect();
    int eventFd() const { return event_fd_; }

    // Читает доступные события из EventStream и применяет их к WindowStore.
    bool processEvents();
    // Перечитывает текущий снимок столов и окон из $NIRI_SOCKET.
    void refreshSnapshot();

    // Прямая отправка действий в Niri
    bool focusWindow(uint64_t id);
    bool focusWorkspace(int idx);
    bool closeWindow(uint64_t id);
    bool toggleWindowFloating(uint64_t id);
    bool fullscreenWindow(uint64_t id);
    bool setWindowWidthProportion(uint64_t id, double proportion);
    bool setFloatingWindowGeometry(uint64_t id, int x, int y, int w, int h);
    bool moveWindowToWorkspace(uint64_t win_id, int target_ws_idx, bool focus = false);
    bool moveWorkspaceToIndex(int idx);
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

    WindowStore& store_;
    std::string socket_path_;
    int event_fd_ = -1;
    std::string read_buf_;
};

} // namespace tabmgr
