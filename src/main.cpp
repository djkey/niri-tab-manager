#include "config.hpp"
#include "ctl_server.hpp"
#include "icon_cache.hpp"
#include "input.hpp"
#include "layout.hpp"
#include "niri_ipc.hpp"
#include "renderer.hpp"
#include "wayland_app.hpp"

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

} // namespace

// Точка входа демона niri-tab-manager: инициализирует модули и крутит главный цикл poll().
int main() {
    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);

    tabmgr::Config cfg;
    cfg.load();

    tabmgr::NiriIpc niri;
    if (!niri.connect()) {
        std::cerr << "[main] Warning: initial Niri IPC connection failed\n";
    }

    tabmgr::CtlServer ctl;
    if (!ctl.start()) {
        std::cerr << "[main] Failed to start control socket\n";
        return 1;
    }

    tabmgr::IconCache icons;
    tabmgr::MapLayout layout;
    tabmgr::InputController input;
    tabmgr::Renderer renderer(icons);
    tabmgr::WaylandApp wayland(cfg, niri, layout, input, renderer);

    if (!wayland.init()) {
        std::cerr << "[main] Failed to initialize Wayland\n";
        return 1;
    }

    auto handleCtl = [&](const std::string& cmd) -> std::string {
        if (cmd == "open") {
            wayland.show();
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
        if (cmd == "reload") {
            cfg = tabmgr::Config{};
            bool loaded = cfg.load();
            wayland.markDirty();
            return loaded ? "ok" : "defaults";
        }
        if (cmd == "status") {
            return std::string("{\"visible\":") + (wayland.isVisible() ? "true" : "false") +
                   ",\"windows\":" + std::to_string(niri.windows().size()) +
                   ",\"workspaces\":" + std::to_string(niri.workspaces().size()) + "}";
        }
        return "err: unknown command";
    };

    std::cout << "[niri-tab-manager] started (socket: " << tabmgr::CtlServer::defaultSocketPath() << ")\n";

    while (g_running) {
        wayland.redrawIfNeeded();
        wayland.flush();

        std::vector<pollfd> fds;
        fds.push_back({wayland.displayFd(), POLLIN, 0});
        fds.push_back({ctl.fd(), POLLIN, 0});
        int niri_fd = niri.eventFd();
        if (niri_fd >= 0) {
            fds.push_back({niri_fd, POLLIN, 0});
        }

        int ret = ::poll(fds.data(), fds.size(), -1);
        if (ret < 0) {
            if (errno == EINTR) continue;
            break;
        }

        if (fds[0].revents & (POLLIN | POLLERR | POLLHUP)) {
            if (fds[0].revents & (POLLERR | POLLHUP)) break;
            wayland.dispatchPending();
        }
        if (fds[1].revents & POLLIN) {
            ctl.acceptAndHandle(handleCtl);
        }
        if (niri_fd >= 0 && fds.size() > 2 && (fds[2].revents & (POLLIN | POLLERR | POLLHUP))) {
            if (niri.processEvents()) {
                wayland.markDirty();
            }
            if (niri.eventFd() < 0) {
                niri.connect();
            }
        }
    }

    return 0;
}
