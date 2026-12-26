#include "ipc/niri_ipc.hpp"
#include "core/paths.hpp"
#include "core/process_control.hpp"
#include "core/state_store.hpp"
#include "core/string_util.hpp"

#include <algorithm>
#include <cctype>
#include <cerrno>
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
    desktop_entries_.load();
    loadAppColors();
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

    // Начальный синхронный снимок окон и воркспейсов
    refreshSnapshot();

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

// Пересобирает список windows_, сохраняя локальные custom_color, is_fullscreen и is_frozen по id.
void NiriIpc::replaceWindowsList(const nlohmann::json& list) {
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

    try {
        if (ev.contains("WorkspacesChanged") && ev["WorkspacesChanged"].is_object()) {
            const auto& list = ev["WorkspacesChanged"].value("workspaces", nlohmann::json::array());
            if (!list.is_array()) return false;
            workspaces_.clear();
            for (const auto& item : list) {
                if (item.is_object()) workspaces_.push_back(parseWorkspace(item));
            }
            sortWorkspaces();
            return true;
        }

        if (ev.contains("WorkspaceActivated") && ev["WorkspaceActivated"].is_object()) {
            const auto& data = ev["WorkspaceActivated"];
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

        if (ev.contains("WorkspaceActiveWindowChanged") && ev["WorkspaceActiveWindowChanged"].is_object()) {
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

        if (ev.contains("WindowsChanged") && ev["WindowsChanged"].is_object()) {
            const auto& list = ev["WindowsChanged"].value("windows", nlohmann::json::array());
            if (!list.is_array()) return false;
            replaceWindowsList(list);
            return true;
        }

        if (ev.contains("WindowOpenedOrChanged") && ev["WindowOpenedOrChanged"].is_object() &&
            ev["WindowOpenedOrChanged"].contains("window") && ev["WindowOpenedOrChanged"]["window"].is_object()) {
            const auto& item = ev["WindowOpenedOrChanged"]["window"];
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

        if (ev.contains("WindowClosed") && ev["WindowClosed"].is_object()) {
            uint64_t id = ev["WindowClosed"].value("id", uint64_t{0});
            auto old_size = windows_.size();
            windows_.erase(std::remove_if(windows_.begin(), windows_.end(), [id](const WindowCard& w) {
                return w.id == id;
            }), windows_.end());
            for (auto& ws : workspaces_) {
                if (ws.active_window_id == id) ws.active_window_id = 0;
            }
            return windows_.size() != old_size;
        }

        if (ev.contains("WindowFocusChanged") && ev["WindowFocusChanged"].is_object()) {
            uint64_t id = 0;
            if (ev["WindowFocusChanged"].contains("id") && ev["WindowFocusChanged"]["id"].is_number_unsigned()) {
                id = ev["WindowFocusChanged"]["id"].get<uint64_t>();
            }
            uint64_t focused_ws_id = 0;
            for (auto& w : windows_) {
                w.is_focused = (w.id == id);
                if (w.is_focused) focused_ws_id = w.workspace_id;
            }
            // Сразу синхронизируем active_window_id стола, чтобы вьюпорт и бирюзовая рамка не разъезжались.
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

        if (ev.contains("WindowFocusTimestampChanged") && ev["WindowFocusTimestampChanged"].is_object()) {
            const auto& data = ev["WindowFocusTimestampChanged"];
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

        if (ev.contains("WindowLayoutsChanged") && ev["WindowLayoutsChanged"].is_object()) {
            const auto& changes = ev["WindowLayoutsChanged"].value("changes", nlohmann::json::array());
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
    } catch (const std::exception& e) {
        std::cerr << "[niri] Event apply error: " << e.what() << "\n";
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

// Переводит фокус Niri на окно с указанным id.
bool NiriIpc::focusWindow(uint64_t id) {
    return sendAction({{"FocusWindow", {{"id", id}}}});
}

// Переключает Niri на рабочий стол с указанным индексом.
bool NiriIpc::focusWorkspace(int idx) {
    return sendAction({{"FocusWorkspace", {{"reference", {{"Index", idx}}}}}});
}

// Обновляет кэшированный статус заморозки (/proc/<pid>/stat) для всех окон вне цикла рендера.
void NiriIpc::refreshFrozenStates() {
    for (auto& w : windows_) {
        w.is_frozen = process_control::isFrozen(w.pid);
    }
}

// Синхронно перечитывает списки воркспейсов и окон из $NIRI_SOCKET.
void NiriIpc::refreshSnapshot() {
    nlohmann::json reply;
    try {
        if (sendRequest("Workspaces", &reply) &&
            reply.is_object() && reply.contains("Ok") && reply["Ok"].is_object() &&
            reply["Ok"].contains("Workspaces") && reply["Ok"]["Workspaces"].is_array()) {
            workspaces_.clear();
            for (const auto& item : reply["Ok"]["Workspaces"]) {
                if (item.is_object()) workspaces_.push_back(parseWorkspace(item));
            }
            sortWorkspaces();
        }
        if (sendRequest("Windows", &reply) &&
            reply.is_object() && reply.contains("Ok") && reply["Ok"].is_object() &&
            reply["Ok"].contains("Windows") && reply["Ok"]["Windows"].is_array()) {
            replaceWindowsList(reply["Ok"]["Windows"]);
            refreshFrozenStates();
        }
    } catch (const std::exception& e) {
        std::cerr << "[niri] Snapshot parse error: " << e.what() << "\n";
    }
}

// Возвращает путь к app_colors.ini ($XDG_STATE_HOME/nirimap/app_colors.ini, иначе
// $HOME/.local/state/nirimap/app_colors.ini, иначе "app_colors.ini").
std::string NiriIpc::appColorsPath() {
    return paths::defaultAppColorsPath();
}

// Загружает пользовательские цвета программ из app_colors.ini.
void NiriIpc::loadAppColors(const std::string& path) {
    saved_app_colors_.clear();
    state_store::loadAppColors(path, saved_app_colors_);
    for (const auto& [key, col] : saved_app_colors_) {
        if (auto it = apps_.find(key); it != apps_.end()) {
            it->second->custom_color = col;
        }
    }
}

// Сохраняет пользовательские цвета всех программ в app_colors.ini.
void NiriIpc::saveAppColors(const std::string& path) const {
    std::unordered_map<std::string, Color> merged = saved_app_colors_;
    for (const auto& [key, app] : apps_) {
        if (app->custom_color.has_value()) merged[key] = *app->custom_color;
        else merged.erase(key);
    }
    state_store::saveAppColors(path, merged);
}

// Применяет пользовательские переопределения имён из секции [apps] (app_id -> display_name).
void NiriIpc::applyAppOverrides(const std::unordered_map<std::string, std::string>& overrides) {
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
AppInfo* NiriIpc::getOrCreateApp(const std::string& app_id) {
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
void NiriIpc::attachApp(WindowCard& card) {
    card.app = getOrCreateApp(card.app_id);
}

// Отправляет в Niri мягкое закрытие окна (CloseWindow).
bool NiriIpc::closeWindow(uint64_t id) {
    return sendAction({{"CloseWindow", {{"id", id}}}});
}

// Переключает окно между плавающим и тайловым режимом.
bool NiriIpc::toggleWindowFloating(uint64_t id) {
    return sendAction({{"ToggleWindowFloating", {{"id", id}}}});
}

// Переключает полноэкранный режим для выбранного окна и обновляет локальный флаг is_fullscreen.
bool NiriIpc::fullscreenWindow(uint64_t id) {
    bool ok = sendAction({{"FullscreenWindow", {{"id", id}}}});
    if (ok) {
        for (auto& w : windows_) {
            if (w.id == id) {
                w.is_fullscreen = !w.is_fullscreen;
                break;
            }
        }
    }
    return ok;
}

// Задаёт ширину колонки выбранного окна в долях экрана (10%..100%) и возвращает фокус обратно.
bool NiriIpc::setWindowWidthProportion(uint64_t id, double proportion) {
    uint64_t prev_active = activeWindowId();
    int pct = std::max(10, std::min(100, static_cast<int>(std::lround(proportion * 100.0))));
    if (!focusWindow(id)) return false;
    bool ok = sendAction({{"SetColumnWidth", {{"change", {{"SetProportion", static_cast<double>(pct)}}}}}});
    if (prev_active != 0 && prev_active != id) {
        focusWindow(prev_active);
    }
    return ok;
}

// Задаёт точные размер и позицию плавающего окна в пикселях экрана.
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

// Переносит окно на другой рабочий стол по индексу (с флагом переключения фокуса).
bool NiriIpc::moveWindowToWorkspace(uint64_t win_id, int target_ws_idx, bool focus) {
    return sendAction({
        {"MoveWindowToWorkspace", {
            {"window_id", win_id},
            {"reference", {{"Index", target_ws_idx}}},
            {"focus", focus},
        }}
    });
}

// Перемещает текущую активную колонку на указанный индекс (1-based).
bool NiriIpc::moveColumnToIndex(int col_idx) {
    return sendAction({{"MoveColumnToIndex", {{"index", col_idx}}}});
}

// Выталкивает окно из стека в отдельную колонку справа (или поглощает вправо).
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
            if (w.id != win_id && w.workspace_id == current_win->workspace_id && !w.is_floating && w.col == current_win->col) {
                shared_col = true;
                break;
            }
        }
    }

    int target_tiled_count = 0;
    if (target_ws) {
        for (const auto& w : windows_) {
            if (w.workspace_id == target_ws->id && !w.is_floating && w.col > 0) ++target_tiled_count;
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

    const LayoutConfig scaled_cfg = cfg.scaled();
    if (target_ws && target_orig_active != 0 &&
        target_orig_active != win_id && target_orig_active != effective_keep) {
        auto seq = computeViewportRestoreSequence(
            windows_, target_ws->id, target_orig_active, *current_win,
            col_idx, true, monitor_width, scaled_cfg);
        for (uint64_t id : seq) focusWindow(id);
    }

    if (effective_keep != 0 && effective_keep != win_id) {
        const WindowCard* keep_win = findWindowById(effective_keep);
        if (keep_win) {
            auto seq = computeViewportRestoreSequence(
                windows_, keep_win->workspace_id, effective_keep, *current_win,
                col_idx, target_ws && target_ws->id == keep_win->workspace_id, monitor_width, scaled_cfg);
            for (uint64_t id : seq) focusWindow(id);
        } else {
            focusWindow(effective_keep);
        }
    }
}

} // namespace tabmgr
