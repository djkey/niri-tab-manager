// Крошечный клиент управления демоном niri-tab-manager (без GUI-зависимостей).
// Использование: niri-tab-manager-ctl [toggle|open|close|status|reload]

#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

// Точка входа клиента niri-tab-manager-ctl: отправляет одну команду в UNIX-сокет демона.
int main(int argc, char** argv) {
    std::string cmd = (argc > 1) ? argv[1] : "toggle";

    const char* xdg = std::getenv("XDG_RUNTIME_DIR");
    std::string path = (xdg && *xdg)
        ? (std::string(xdg) + "/niri-tab-manager.sock")
        : "/tmp/niri-tab-manager.sock";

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

    cmd.push_back('\n');
    if (::send(fd, cmd.data(), cmd.size(), MSG_NOSIGNAL) < 0) {
        ::close(fd);
        return 1;
    }

    char buf[512];
    ssize_t n = ::read(fd, buf, sizeof(buf) - 1);
    if (n > 0) {
        buf[n] = '\0';
        std::cout << buf;
    }
    ::close(fd);
    return 0;
}
