// Крошечный клиент управления демоном nirimap (без GUI-зависимостей).
// Использование: nirimapctl [toggle|open|pin|close|status|reload|reset|config|help]

#include "core/paths.hpp"

#include <cstdlib>
#include <cstring>
#include <iostream>
#include <sstream>
#include <string>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <vector>

namespace {

// Выводит справку по командам клиента nirimapctl.
void printHelp() {
    std::cout
        << "Usage: nirimapctl [COMMAND]\n\n"
        << "Commands:\n"
        << "  toggle       Toggle the tab manager overlay (default)\n"
        << "  open         Open the tab manager overlay\n"
        << "  pin          Open pinned (clicks above pass through, empty clicks don't close)\n"
        << "  close        Close the tab manager overlay\n"
        << "  status       Print current state as JSON\n"
        << "  reload       Reload config.ini without restarting the daemon\n"
        << "  reset        Overwrite config.ini with defaults and apply immediately\n"
        << "  config       Open config.ini in the default editor ($VISUAL/$EDITOR/xdg-open)\n"
        << "  help         Show this help message (-h, --help)\n";
}

// Возвращает путь к config.ini (аналогично Config::defaultPath()).
std::string configPath() {
    return tabmgr::paths::defaultConfigPath();
}

} // namespace

// Точка входа клиента nirimapctl: отправляет одну команду в UNIX-сокет демона.
int main(int argc, char** argv) {
    std::string cmd = (argc > 1) ? argv[1] : "toggle";

    if (cmd == "-h" || cmd == "--help" || cmd == "help") {
        printHelp();
        return 0;
    }

    if (cmd == "config") {
        std::string cfg = configPath();
        const char* editor = std::getenv("VISUAL");
        if (!editor || !*editor) editor = std::getenv("EDITOR");
        if (editor && *editor) {
            std::vector<std::string> parts;
            std::istringstream iss(editor);
            std::string tok;
            while (iss >> tok) parts.push_back(std::move(tok));
            if (!parts.empty()) {
                std::vector<char*> argv_exec;
                for (auto& p : parts) argv_exec.push_back(p.data());
                argv_exec.push_back(const_cast<char*>("--"));
                argv_exec.push_back(cfg.data());
                argv_exec.push_back(nullptr);
                ::execvp(argv_exec[0], argv_exec.data());
            }
        }
        // Если $VISUAL/$EDITOR не задан или не запустился — открываем через системный xdg-open
        // (стандартный xdg-open из xdg-utils не поддерживает разделитель "--").
        ::execlp("xdg-open", "xdg-open", cfg.c_str(), static_cast<char*>(nullptr));
        std::cerr << "Failed to open " << cfg << ": " << std::strerror(errno) << "\n";
        return 1;
    }

    std::string path = tabmgr::paths::defaultSocketPath();

    if (path.size() >= sizeof(sockaddr_un::sun_path)) {
        std::cerr << "Socket path too long\n";
        return 1;
    }

    int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return 1;

    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, path.c_str(), sizeof(addr.sun_path) - 1);

    if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        std::cerr << "Failed to connect to " << path << ": " << std::strerror(errno) << "\n";
        ::close(fd);
        return 1;
    }

    // Проверяем, что сервер на другом конце сокета запущен от нашего же UID.
    ucred cred{};
    socklen_t cred_len = sizeof(cred);
    if (::getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &cred_len) != 0 || cred.uid != ::getuid()) {
        std::cerr << "Refusing connection to socket owned by another user\n";
        ::close(fd);
        return 1;
    }

    cmd.push_back('\n');
    if (::send(fd, cmd.data(), cmd.size(), MSG_NOSIGNAL) < 0) {
        ::close(fd);
        return 1;
    }

    char buf[512];
    ssize_t n = ::read(fd, buf, sizeof(buf) - 1);
    ::close(fd);
    if (n > 0) {
        buf[n] = '\0';
        std::string reply(buf);
        if (reply.rfind("err:", 0) == 0) {
            std::cerr << reply;
            return 1;
        }
        std::cout << reply;
    }
    return 0;
}
