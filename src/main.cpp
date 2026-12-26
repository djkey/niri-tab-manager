#include "core/config.hpp"
#include "core/paths.hpp"
#include "ipc/ctl_server.hpp"
#include "ui/icon_cache.hpp"
#include "input/input.hpp"
#include "model/layout.hpp"
#include "ipc/niri_ipc.hpp"
#include "ui/renderer.hpp"
#include "ui/wayland_app.hpp"

#include <csignal>
#include <iostream>
#include <poll.h>
#include <vector>

namespace {

volatile sig_atomic_t g_running = 1;

// Обработчик SIGINT/SIGTERM: ставит флаг остановки главного цикла.
void onSignal(int) {
    g_running = 0;
}

// Выводит справку по запуску демона nirimap.
void printHelp() {
    std::cout
        << "Usage: nirimap [OPTION]\n\n"
        << "2D scrolling tab manager daemon for Niri (pure Wayland, C++20).\n\n"
        << "Options:\n"
        << "  -h, --help, help   Show this help message\n\n"
        << "Control the running daemon with nirimapctl:\n"
        << "  toggle, open, pin, close, status, reload, reset, config, help\n\n"
        << "Files:\n"
        << "  Config:     " << tabmgr::paths::defaultConfigPath() << "\n"
        << "  App colors: " << tabmgr::paths::defaultAppColorsPath() << "\n";
}

} // namespace

// Точка входа демона nirimap: инициализирует модули и крутит главный цикл poll().
int main(int argc, char** argv) {
    if (argc > 1) {
        std::string arg = argv[1];
        if (arg == "-h" || arg == "--help" || arg == "help") {
            printHelp();
            return 0;
        }
    }

    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);

    tabmgr::Config cfg;
    cfg.load();

    tabmgr::WindowStore store;
    tabmgr::NiriIpc niri(store);
    store.applyAppOverrides(cfg.apps);
    if (!niri.connect()) {
        std::cerr << "[main] Warning: initial Niri IPC connection failed\n";
    }

    tabmgr::CtlServer ctl;
    if (!ctl.start()) {
        std::cerr << "[main] Failed to start control socket\n";
        return 1;
    }

    tabmgr::IconCache icons;
    icons.setIconPack(cfg.general.icon_pack);
    tabmgr::MapLayout layout;
    tabmgr::InputController input(niri);
    tabmgr::Renderer renderer(icons);
    tabmgr::WaylandApp wayland(cfg, store, layout, input, renderer);

    if (!wayland.init()) {
        std::cerr << "[main] Failed to initialize Wayland\n";
        return 1;
    }

    // Прогреваем кэш иконок, fontconfig/Pango и SVG-маски, чтобы первый показ карты был мгновенным.
    icons.warmup(store.windows(), 64);
    renderer.warmup(cfg);

    auto handleCtl = [&](const std::string& cmd) -> std::string {
        if (cmd == "open") {
            wayland.show(false);
            return "ok";
        }
        if (cmd == "pin") {
            wayland.show(true);
            return "ok";
        }
        if (cmd == "close") {
            wayland.hide();
            return "ok";
        }
        if (cmd == "toggle" || cmd.empty()) {
            wayland.toggle();
            return "ok";
        }
        auto applyReloaded = [&](tabmgr::Config fresh) {
            tabmgr::Config prev = cfg;
            cfg = std::move(fresh);
            store.applyAppOverrides(cfg.apps);
            icons.setIconPack(cfg.general.icon_pack);
            wayland.applyConfigChanges(prev);
        };
        if (cmd == "reload") {
            tabmgr::Config fresh;
            bool loaded = fresh.load();
            applyReloaded(std::move(fresh));
            return loaded ? "ok" : "defaults";
        }
        if (cmd == "reset") {
            tabmgr::Config fresh;
            bool ok = fresh.writeDefault();
            applyReloaded(std::move(fresh));
            return ok ? "ok" : "err: failed to write config";
        }
        if (cmd == "status") {
            return std::string("{\"visible\":") + (wayland.isVisible() ? "true" : "false") +
                   ",\"pinned\":" + (wayland.isPinned() ? "true" : "false") +
                   ",\"windows\":" + std::to_string(store.windows().size()) +
                   ",\"workspaces\":" + std::to_string(store.workspaces().size()) + "}";
        }
        return "err: unknown command";
    };

    std::cout << "[nirimap] started (socket: " << tabmgr::paths::defaultSocketPath() << ")\n";

    while (g_running) {
        wayland.redrawIfNeeded();
        if (!wayland.prepareRead()) break;
        wayland.flush();

        std::vector<pollfd> fds;
        fds.push_back({wayland.displayFd(), POLLIN, 0});
        fds.push_back({ctl.fd(), POLLIN, 0});
        int niri_fd = niri.eventFd();
        if (niri_fd >= 0) {
            fds.push_back({niri_fd, POLLIN, 0});
        }

        // В покое спим бесконечно (-1, 0% CPU): при анимациях нас будит wl_surface_frame().
        // При закрытии (closing) ставим 16 мс, чтобы карта гарантированно закрылась даже без frame callback.
        // В режиме hover-триггера просыпаемся к концу hover_delay_ms.
        // Если соединение с Niri потеряно (niri_fd < 0), пробуем переподключиться раз в 2 секунды.
        int timeout_ms = wayland.nextTimeoutMs();
        if (timeout_ms < 0 && niri_fd < 0) timeout_ms = 2000;
        int ret = ::poll(fds.data(), fds.size(), timeout_ms);
        if (ret < 0) {
            wayland.cancelRead();
            if (errno == EINTR) continue;
            break;
        }
        if (ret == 0) {
            wayland.cancelRead();
            wayland.handleTimeout();
            if (!wayland.isClosing() && niri_fd < 0) {
                layout.rows.clear();
                if (niri.connect()) wayland.markDirty();
            }
            continue;
        }

        if (fds[0].revents & (POLLIN | POLLERR | POLLHUP)) {
            if (fds[0].revents & (POLLERR | POLLHUP)) {
                wayland.cancelRead();
                break;
            }
            if (!wayland.readAndDispatch()) break;
        } else {
            wayland.cancelRead();
        }
        if (fds[1].revents & POLLIN) {
            ctl.acceptAndHandle(handleCtl);
        }
        if (niri_fd >= 0 && fds.size() > 2 && (fds[2].revents & (POLLIN | POLLERR | POLLHUP))) {
            if (niri.processEvents()) {
                // Сбрасываем старые строки раскладки после обновления списка окон.
                layout.rows.clear();
                wayland.markDirty();
            }
            if (niri.eventFd() < 0) {
                layout.rows.clear();
                niri.connect();
                wayland.markDirty();
            }
        }
    }

    return 0;
}
