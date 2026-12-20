#include "niri_ipc.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <iostream>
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

NiriIpc::NiriIpc() {
    if (const char* env = std::getenv("NIRI_SOCKET"); env && *env) {
        socket_path_ = env;
    }
}

NiriIpc::~NiriIpc() {
    disconnect();
}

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

    // Начальный синхронный снимок окон и воркспейсов
    nlohmann::json reply;
    if (sendRequest("Workspaces", &reply) && reply.contains("Ok") && reply["Ok"].contains("Workspaces")) {
        workspaces_.clear();
        for (const auto& item : reply["Ok"]["Workspaces"]) {
            workspaces_.push_back(parseWorkspace(item));
        }
        sortWorkspaces();
    }
    if (sendRequest("Windows", &reply) && reply.contains("Ok") && reply["Ok"].contains("Windows")) {
        windows_.clear();
        for (const auto& item : reply["Ok"]["Windows"]) {
            WindowCard card;
            card.updateFromJson(item);
            windows_.push_back(std::move(card));
        }
    }

    // Подписка на постоянный EventStream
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

    std::string resp;
    char buf[4096];
    while (true) {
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
    return sendRequest(req);
}

// Вычитывает все доступные строки JSON из EventStream и обновляет состояние окон/столов.
bool NiriIpc::processEvents() {
    if (event_fd_ < 0) return false;

    char buf[8192];
    bool changed = false;

    while (true) {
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

    size_t pos = 0;
    while ((pos = read_buf_.find('\n')) != std::string::npos) {
        std::string line = read_buf_.substr(0, pos);
        read_buf_.erase(0, pos + 1);
        if (line.empty()) continue;
        try {
            auto j = nlohmann::json::parse(line);
            if (applyEvent(j)) changed = true;
        } catch (const std::exception& e) {
            std::cerr << "[niri] Event parse error: " << e.what() << "\n";
        }
    }

    return changed;
}

// Сортирует рабочие столы по монитору (output) и индексу (idx).
void NiriIpc::sortWorkspaces() {
    std::sort(workspaces_.begin(), workspaces_.end(), [](const WorkspaceInfo& a, const WorkspaceInfo& b) {
        if (a.output != b.output) return a.output < b.output;
        return a.idx < b.idx;
    });
}

// Применяет одно входящее событие Niri (изменение фокуса, окон, столов или геометрии).
bool NiriIpc::applyEvent(const nlohmann::json& ev) {
    if (!ev.is_object()) return false;

    if (ev.contains("WorkspacesChanged")) {
        const auto& list = ev["WorkspacesChanged"]["workspaces"];
        workspaces_.clear();
        for (const auto& item : list) {
            workspaces_.push_back(parseWorkspace(item));
        }
        sortWorkspaces();
        return true;
    }

    if (ev.contains("WorkspaceActivated")) {
        const auto& data = ev["WorkspaceActivated"];
        uint64_t id = data.value("id", uint64_t{0});
        bool focused = data.value("focused", false);
        std::string target_output;
        for (const auto& ws : workspaces_) {
            if (ws.id == id) target_output = ws.output;
        }
        for (auto& ws : workspaces_) {
            if (ws.output == target_output) ws.is_active = (ws.id == id);
            if (focused) ws.is_focused = (ws.id == id);
        }
        return true;
    }

    if (ev.contains("WorkspaceActiveWindowChanged")) {
        const auto& data = ev["WorkspaceActiveWindowChanged"];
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

    if (ev.contains("WindowsChanged")) {
        const auto& list = ev["WindowsChanged"]["windows"];
        windows_.clear();
        for (const auto& item : list) {
            WindowCard card;
            card.updateFromJson(item);
            windows_.push_back(std::move(card));
        }
        return true;
    }

    if (ev.contains("WindowOpenedOrChanged")) {
        const auto& item = ev["WindowOpenedOrChanged"]["window"];
        uint64_t id = item.value("id", uint64_t{0});
        auto it = std::find_if(windows_.begin(), windows_.end(), [id](const WindowCard& w) {
            return w.id == id;
        });
        if (it != windows_.end()) {
            it->updateFromJson(item);
        } else {
            WindowCard card;
            card.updateFromJson(item);
            windows_.push_back(std::move(card));
        }
        return true;
    }

    if (ev.contains("WindowClosed")) {
        uint64_t id = ev["WindowClosed"].value("id", uint64_t{0});
        auto old_size = windows_.size();
        windows_.erase(std::remove_if(windows_.begin(), windows_.end(), [id](const WindowCard& w) {
            return w.id == id;
        }), windows_.end());
        return windows_.size() != old_size;
    }

    if (ev.contains("WindowFocusChanged")) {
        uint64_t id = 0;
        const auto& field = ev["WindowFocusChanged"]["id"];
        if (field.is_number_unsigned()) id = field.get<uint64_t>();
        for (auto& w : windows_) {
            w.is_focused = (w.id == id);
        }
        return true;
    }

    if (ev.contains("WindowFocusTimestampChanged")) {
        const auto& data = ev["WindowFocusTimestampChanged"];
        uint64_t id = data.value("id", uint64_t{0});
        uint64_t ts_ns = 0;
        if (data.contains("focus_timestamp") && data["focus_timestamp"].is_object()) {
            const auto& ts = data["focus_timestamp"];
            ts_ns = ts.value("secs", uint64_t{0}) * 1000000000ULL + ts.value("nanos", uint64_t{0});
        }
        for (auto& w : windows_) {
            if (w.id == id) {
                w.focus_timestamp_ns = ts_ns;
                return true;
            }
        }
        return false;
    }

    if (ev.contains("WindowLayoutsChanged")) {
        const auto& changes = ev["WindowLayoutsChanged"]["changes"];
        bool any = false;
        for (const auto& pair : changes) {
            if (!pair.is_array() || pair.size() < 2) continue;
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

    return false;
}

// Возвращает id текущего фокусного окна (или активного окна активного стола как запасной вариант).
uint64_t NiriIpc::activeWindowId() const {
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

const WorkspaceInfo* NiriIpc::findWorkspaceByIdx(int idx) const {
    for (const auto& ws : workspaces_) {
        if (ws.idx == idx) return &ws;
    }
    return nullptr;
}

const WorkspaceInfo* NiriIpc::findWorkspaceById(uint64_t id) const {
    for (const auto& ws : workspaces_) {
        if (ws.id == id) return &ws;
    }
    return nullptr;
}

const WindowCard* NiriIpc::findWindowById(uint64_t id) const {
    for (const auto& w : windows_) {
        if (w.id == id) return &w;
    }
    return nullptr;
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

bool NiriIpc::moveWindowToWorkspace(uint64_t win_id, int target_ws_idx, bool focus) {
    return sendAction({
        {"MoveWindowToWorkspace", {
            {"window_id", win_id},
            {"reference", {{"Index", target_ws_idx}}},
            {"focus", focus},
        }}
    });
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
    const WindowCard* current_win = findWindowById(win_id);
    if (!current_win) return;

    const WorkspaceInfo* current_ws = findWorkspaceById(current_win->workspace_id);
    const WorkspaceInfo* target_ws = findWorkspaceByIdx(target_ws_idx);
    uint64_t target_orig_active = target_ws ? target_ws->active_window_id : 0;
    uint64_t effective_keep = keep_active_win_id != 0 ? keep_active_win_id : activeWindowId();

    if (current_win->is_floating) {
        if (!current_ws || current_ws->idx != target_ws_idx) {
            moveWindowToWorkspace(win_id, target_ws_idx, false);
        }
        return;
    }

    bool is_same_ws = current_ws && (current_ws->idx == target_ws_idx);
    bool shared_col = false;
    if (is_same_ws && current_win->col > 0) {
        for (const auto& w : windows_) {
            if (w.id != win_id && w.workspace_id == current_win->workspace_id && w.col == current_win->col) {
                shared_col = true;
                break;
            }
        }
    }

    int target_tiled_count = 0;
    if (target_ws) {
        for (const auto& w : windows_) {
            if (w.workspace_id == target_ws->id && !w.is_floating) ++target_tiled_count;
        }
    }
    // В Niri MoveWindowToWorkspace вставляет окно справа от активной колонки целевого стола,
    // а НЕ в самый конец ленты. Поэтому пропускаем MoveColumnToIndex только для пустого стола.
    bool is_target_empty = !is_same_ws && (target_tiled_count == 0);

    if (!is_same_ws) {
        moveWindowToWorkspace(win_id, target_ws_idx, false);
        if (is_target_empty) return;
    } else if (shared_col) {
        consumeOrExpelWindowRight(win_id);
    }

    focusWindow(win_id);
    moveColumnToIndex(std::max(1, col_idx));

    if (target_ws && target_orig_active != 0 &&
        target_orig_active != win_id && target_orig_active != effective_keep) {
        auto seq = computeViewportRestoreSequence(
            windows_, target_ws->id, target_orig_active, *current_win,
            col_idx, true, monitor_width, cfg);
        for (uint64_t id : seq) focusWindow(id);
    }

    if (effective_keep != 0 && effective_keep != win_id) {
        const WindowCard* keep_win = findWindowById(effective_keep);
        if (keep_win) {
            auto seq = computeViewportRestoreSequence(
                windows_, keep_win->workspace_id, effective_keep, *current_win,
                col_idx, target_ws && target_ws->id == keep_win->workspace_id, monitor_width, cfg);
            for (uint64_t id : seq) focusWindow(id);
        } else {
            focusWindow(effective_keep);
        }
    }
}

} // namespace tabmgr
