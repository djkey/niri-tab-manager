#include "ctl_server.hpp"

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace tabmgr {

CtlServer::~CtlServer() {
    stop();
}

// Возвращает путь к UNIX-сокету управления ($XDG_RUNTIME_DIR/niri-tab-manager.sock).
std::string CtlServer::defaultSocketPath() {
    if (const char* xdg = std::getenv("XDG_RUNTIME_DIR"); xdg && *xdg) {
        return std::string(xdg) + "/niri-tab-manager.sock";
    }
    return "/tmp/niri-tab-manager.sock";
}

// Создаёт и начинает слушать неблокирующий UNIX-сокет управления.
bool CtlServer::start(const std::string& path) {
    stop();
    if (path.empty() || path.size() >= sizeof(sockaddr_un::sun_path)) return false;

    ::unlink(path.c_str());

    int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) return false;

    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, path.c_str(), sizeof(addr.sun_path) - 1);

    if (::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        std::cerr << "[ctl] bind failed on " << path << ": " << std::strerror(errno) << "\n";
        ::close(fd);
        return false;
    }

    if (::listen(fd, 16) < 0) {
        ::close(fd);
        ::unlink(path.c_str());
        return false;
    }

    socket_path_ = path;
    listen_fd_ = fd;
    return true;
}

// Закрывает слушающий сокет и удаляет файл сокета с диска.
void CtlServer::stop() {
    if (listen_fd_ >= 0) {
        ::close(listen_fd_);
        listen_fd_ = -1;
    }
    if (!socket_path_.empty()) {
        ::unlink(socket_path_.c_str());
        socket_path_.clear();
    }
}

// Принимает все ожидающие подключения, читает команду, вызывает handler и отправляет ответ.
void CtlServer::acceptAndHandle(const CommandHandler& handler) {
    if (listen_fd_ < 0) return;

    while (true) {
        int client = ::accept4(listen_fd_, nullptr, nullptr, SOCK_CLOEXEC);
        if (client < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            if (errno == EINTR) continue;
            break;
        }

        char buf[512];
        ssize_t n = ::read(client, buf, sizeof(buf) - 1);
        if (n > 0) {
            buf[n] = '\0';
            std::string cmd(buf);
            while (!cmd.empty() && (cmd.back() == '\n' || cmd.back() == '\r' || cmd.back() == ' ')) {
                cmd.pop_back();
            }
            std::string reply = handler(cmd);
            if (reply.empty() || reply.back() != '\n') reply.push_back('\n');
            (void)::send(client, reply.data(), reply.size(), MSG_NOSIGNAL);
        }
        ::close(client);
    }
}

} // namespace tabmgr
