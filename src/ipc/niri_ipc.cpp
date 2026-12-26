#include "ipc/niri_ipc.hpp"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <iostream>
#include <nlohmann/json.hpp>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace tabmgr {

namespace {

// Открывает клиентское подключение к UNIX-сокету (опционально неблокирующее).
int connectUnixSocket(const std::string& path, bool nonblocking) {
    if (path.empty() || path.size() >= sizeof(sockaddr_un::sun_path)) return -1;

    int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;

    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, path.c_str(), sizeof(addr.sun_path) - 1);

    if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        ::close(fd);
        return -1;
    }

    if (nonblocking) {
        int flags = ::fcntl(fd, F_GETFL, 0);
        if (flags >= 0) ::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    } else {
        timeval tv{2, 0}; // Таймаут 2 сек на блокирующий IPC-запрос, чтобы демон не завис навечно.
        ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    }
    return fd;
}

// Гарантированно отправляет всю строку в сокет (повторяя при частичной записи или EINTR).
bool writeAll(int fd, const std::string& data) {
    size_t sent = 0;
    while (sent < data.size()) {
        ssize_t n = ::send(fd, data.data() + sent, data.size() - sent, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        sent += static_cast<size_t>(n);
    }
    return true;
}

} // namespace

NiriIpc::NiriIpc(WindowStore& store) : store_(store) {
    if (const char* env = std::getenv("NIRI_SOCKET"); env && *env) {
        socket_path_ = env;
    }
}

NiriIpc::~NiriIpc() {
    disconnect();
}

// Закрывает сокет потока событий Niri и очищает буфер чтения.
void NiriIpc::disconnect() {
    if (event_fd_ >= 0) {
        ::close(event_fd_);
        event_fd_ = -1;
    }
    read_buf_.clear();
}

// Запрашивает начальный снимок воркспейсов/окон и подписывается на постоянный EventStream.
bool NiriIpc::connect() {
    disconnect();
    if (socket_path_.empty()) {
        std::cerr << "[niri] NIRI_SOCKET is not set\n";
        return false;
    }

    refreshSnapshot();

    int fd = connectUnixSocket(socket_path_, false);
    if (fd < 0) {
        std::cerr << "[niri] Failed to connect event stream to " << socket_path_ << "\n";
        return false;
    }
    if (!writeAll(fd, "\"EventStream\"\n")) {
        ::close(fd);
        return false;
    }

    int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags >= 0) ::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    event_fd_ = fd;
    return true;
}

// Отправляет одиночный JSON-запрос в $NIRI_SOCKET и (если нужно) читает одну строку ответа.
bool NiriIpc::sendRequest(const nlohmann::json& req, nlohmann::json* reply) {
    int fd = connectUnixSocket(socket_path_, false);
    if (fd < 0) return false;

    std::string payload = req.dump() + "\n";
    if (!writeAll(fd, payload)) {
        ::close(fd);
        return false;
    }

    constexpr size_t kMaxRespBytes = 8 * 1024 * 1024;
    std::string resp;
    char buf[4096];
    while (resp.size() < kMaxRespBytes) {
        ssize_t n = ::read(fd, buf, sizeof(buf));
        if (n > 0) {
            resp.append(buf, static_cast<size_t>(n));
            if (resp.find('\n') != std::string::npos) break;
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else {
            break;
        }
    }
    ::close(fd);

    if (resp.empty()) return false;
    try {
        auto parsed = nlohmann::json::parse(resp);
        if (reply) *reply = std::move(parsed);
        return true;
    } catch (...) {
        return false;
    }
}

// Обёртка для отправки действия Niri в формате {"Action": ...}.
bool NiriIpc::sendAction(const nlohmann::json& action) {
    nlohmann::json req = {{"Action", action}};
    nlohmann::json reply;
    if (!sendRequest(req, &reply)) return false;
    return reply.is_object() && !reply.contains("Err");
}

// Вычитывает все доступные строки JSON из EventStream и обновляет состояние окон/столов.
bool NiriIpc::processEvents() {
    if (event_fd_ < 0) return false;

    constexpr size_t kMaxEventBuf = 8 * 1024 * 1024;
    char buf[8192];
    bool changed = false;

    while (read_buf_.size() < kMaxEventBuf) {
        ssize_t n = ::read(event_fd_, buf, sizeof(buf));
        if (n > 0) {
            read_buf_.append(buf, static_cast<size_t>(n));
        } else if (n == 0) {
            disconnect();
            return changed;
        } else {
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            if (errno == EINTR) continue;
            disconnect();
            return changed;
        }
    }
    if (read_buf_.size() >= kMaxEventBuf && read_buf_.find('\n') == std::string::npos) {
        std::cerr << "[niri] EventStream buffer overflow (>8 MiB without newline), reconnecting\n";
        disconnect();
        return changed;
    }

    size_t offset = 0;
    size_t pos = 0;
    while ((pos = read_buf_.find('\n', offset)) != std::string::npos) {
        std::string_view line(read_buf_.data() + offset, pos - offset);
        offset = pos + 1;
        if (line.empty()) continue;
        try {
            auto j = nlohmann::json::parse(line);
            if (applyEvent(j)) changed = true;
        } catch (const std::exception& e) {
            std::cerr << "[niri] Event parse error: " << e.what() << "\n";
        }
    }
    if (offset > 0) {
        read_buf_.erase(0, offset);
    }

    return changed;
}

// Применяет одно входящее событие Niri к WindowStore.
bool NiriIpc::applyEvent(const nlohmann::json& ev) {
    if (!ev.is_object()) return false;

    try {
        if (ev.contains("WorkspacesChanged") && ev["WorkspacesChanged"].is_object()) {
            return store_.replaceWorkspacesList(ev["WorkspacesChanged"].value("workspaces", nlohmann::json::array()));
        }
        if (ev.contains("WorkspaceActivated") && ev["WorkspaceActivated"].is_object()) {
            return store_.applyWorkspaceActivated(ev["WorkspaceActivated"]);
        }
        if (ev.contains("WorkspaceActiveWindowChanged") && ev["WorkspaceActiveWindowChanged"].is_object()) {
            return store_.applyWorkspaceActiveWindowChanged(ev["WorkspaceActiveWindowChanged"]);
        }
        if (ev.contains("WindowsChanged") && ev["WindowsChanged"].is_object()) {
            const auto& list = ev["WindowsChanged"].value("windows", nlohmann::json::array());
            if (!list.is_array()) return false;
            store_.replaceWindowsList(list);
            return true;
        }
        if (ev.contains("WindowOpenedOrChanged") && ev["WindowOpenedOrChanged"].is_object() &&
            ev["WindowOpenedOrChanged"].contains("window") && ev["WindowOpenedOrChanged"]["window"].is_object()) {
            return store_.applyWindowOpenedOrChanged(ev["WindowOpenedOrChanged"]["window"]);
        }
        if (ev.contains("WindowClosed") && ev["WindowClosed"].is_object()) {
            return store_.applyWindowClosed(ev["WindowClosed"]);
        }
        if (ev.contains("WindowFocusChanged") && ev["WindowFocusChanged"].is_object()) {
            return store_.applyWindowFocusChanged(ev["WindowFocusChanged"]);
        }
        if (ev.contains("WindowFocusTimestampChanged") && ev["WindowFocusTimestampChanged"].is_object()) {
            return store_.applyWindowFocusTimestampChanged(ev["WindowFocusTimestampChanged"]);
        }
        if (ev.contains("WindowLayoutsChanged") && ev["WindowLayoutsChanged"].is_object()) {
            return store_.applyWindowLayoutsChanged(ev["WindowLayoutsChanged"]);
        }
    } catch (const std::exception& e) {
        std::cerr << "[niri] Event apply error: " << e.what() << "\n";
    }

    return false;
}

// Синхронно перечитывает списки воркспейсов и окон из $NIRI_SOCKET.
void NiriIpc::refreshSnapshot() {
    nlohmann::json reply;
    try {
        if (sendRequest("Workspaces", &reply) &&
            reply.is_object() && reply.contains("Ok") && reply["Ok"].is_object() &&
            reply["Ok"].contains("Workspaces") && reply["Ok"]["Workspaces"].is_array()) {
            store_.replaceWorkspacesList(reply["Ok"]["Workspaces"]);
        }
        if (sendRequest("Windows", &reply) &&
            reply.is_object() && reply.contains("Ok") && reply["Ok"].is_object() &&
            reply["Ok"].contains("Windows") && reply["Ok"]["Windows"].is_array()) {
            store_.replaceWindowsList(reply["Ok"]["Windows"]);
            store_.refreshFrozenStates();
        }
    } catch (const std::exception& e) {
        std::cerr << "[niri] Snapshot parse error: " << e.what() << "\n";
    }
}

bool NiriIpc::focusWindow(uint64_t id) {
    return sendAction({{"FocusWindow", {{"id", id}}}});
}

bool NiriIpc::focusWorkspace(int idx) {
    return sendAction({{"FocusWorkspace", {{"reference", {{"Index", idx}}}}}});
}

bool NiriIpc::closeWindow(uint64_t id) {
    return sendAction({{"CloseWindow", {{"id", id}}}});
}

bool NiriIpc::toggleWindowFloating(uint64_t id) {
    return sendAction({{"ToggleWindowFloating", {{"id", id}}}});
}

bool NiriIpc::fullscreenWindow(uint64_t id) {
    bool ok = sendAction({{"FullscreenWindow", {{"id", id}}}});
    if (ok) store_.setFullscreenFlag(id, true);
    return ok;
}

bool NiriIpc::setWindowWidthProportion(uint64_t id, double proportion) {
    uint64_t prev_active = store_.activeWindowId();
    int pct = std::max(10, std::min(100, static_cast<int>(std::lround(proportion * 100.0))));
    if (!focusWindow(id)) return false;
    bool ok = sendAction({{"SetColumnWidth", {{"change", {{"SetProportion", static_cast<double>(pct)}}}}}});
    if (prev_active != 0 && prev_active != id) {
        focusWindow(prev_active);
    }
    return ok;
}

bool NiriIpc::setFloatingWindowGeometry(uint64_t id, int x, int y, int w, int h) {
    bool ok1 = sendAction({{"SetWindowWidth", {{"id", id}, {"change", {{"SetFixed", std::max(1, w)}}}}}});
    bool ok2 = sendAction({{"SetWindowHeight", {{"id", id}, {"change", {{"SetFixed", std::max(1, h)}}}}}});
    bool ok3 = sendAction({{"MoveFloatingWindow", {
        {"id", id},
        {"x", {{"SetFixed", static_cast<double>(x)}}},
        {"y", {{"SetFixed", static_cast<double>(y)}}},
    }}});
    return ok1 && ok2 && ok3;
}

bool NiriIpc::moveWindowToWorkspace(uint64_t win_id, int target_ws_idx, bool focus) {
    return sendAction({
        {"MoveWindowToWorkspace", {
            {"window_id", win_id},
            {"reference", {{"Index", target_ws_idx}}},
            {"focus", focus},
        }}
    });
}

bool NiriIpc::moveWorkspaceToIndex(int idx) {
    return sendAction({{"MoveWorkspaceToIndex", {{"index", std::max(1, idx)}}}});
}

bool NiriIpc::moveColumnToIndex(int col_idx) {
    return sendAction({{"MoveColumnToIndex", {{"index", col_idx}}}});
}

bool NiriIpc::consumeOrExpelWindowRight(uint64_t win_id) {
    return sendAction({{"ConsumeOrExpelWindowRight", {{"id", win_id}}}});
}

// Переносит окно на целевой стол/колонку и при необходимости восстанавливает вьюпорт.
void NiriIpc::moveWindowToWorkspaceAndColumn(
    uint64_t win_id,
    int target_ws_idx,
    int col_idx,
    uint64_t keep_active_win_id,
    int monitor_width,
    const LayoutConfig& cfg) {
    const WindowCard* current_win = store_.findWindowById(win_id);
    if (!current_win) return;

    const WorkspaceInfo* current_ws = store_.findWorkspaceById(current_win->workspace_id);
    const WorkspaceInfo* target_ws = store_.findWorkspaceByIdx(target_ws_idx);
    uint64_t target_orig_active = target_ws ? target_ws->active_window_id : 0;
    uint64_t effective_keep = keep_active_win_id != 0 ? keep_active_win_id : store_.activeWindowId();

    if (current_win->is_floating) {
        if (!current_ws || current_ws->idx != target_ws_idx) {
            moveWindowToWorkspace(win_id, target_ws_idx, false);
        }
        return;
    }

    bool is_same_ws = current_ws && (current_ws->idx == target_ws_idx);
    bool shared_col = false;
    if (is_same_ws && current_win->col > 0) {
        for (const auto& w : store_.windows()) {
            if (w.id != win_id && w.workspace_id == current_win->workspace_id && !w.is_floating && w.col == current_win->col) {
                shared_col = true;
                break;
            }
        }
    }

    int target_tiled_count = 0;
    if (target_ws) {
        for (const auto& w : store_.windows()) {
            if (w.workspace_id == target_ws->id && !w.is_floating && w.col > 0) ++target_tiled_count;
        }
    }
    bool is_target_empty = !is_same_ws && (target_tiled_count == 0);

    if (!is_same_ws) {
        moveWindowToWorkspace(win_id, target_ws_idx, false);
        if (is_target_empty) return;
    } else if (shared_col) {
        consumeOrExpelWindowRight(win_id);
    }

    focusWindow(win_id);
    moveColumnToIndex(std::max(1, col_idx));

    const LayoutConfig scaled_cfg = cfg.scaled();
    if (target_ws && target_orig_active != 0 &&
        target_orig_active != win_id && target_orig_active != effective_keep) {
        auto seq = computeViewportRestoreSequence(
            store_.windows(), target_ws->id, target_orig_active, *current_win,
            col_idx, true, monitor_width, scaled_cfg);
        for (uint64_t id : seq) focusWindow(id);
    }

    if (effective_keep != 0 && effective_keep != win_id) {
        const WindowCard* keep_win = store_.findWindowById(effective_keep);
        if (keep_win) {
            auto seq = computeViewportRestoreSequence(
                store_.windows(), keep_win->workspace_id, effective_keep, *current_win,
                col_idx, target_ws && target_ws->id == keep_win->workspace_id, monitor_width, scaled_cfg);
            for (uint64_t id : seq) focusWindow(id);
        } else {
            focusWindow(effective_keep);
        }
    }
}

} // namespace tabmgr
