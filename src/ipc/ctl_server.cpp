#include "ipc/ctl_server.hpp"
#include "core/paths.hpp"

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

namespace tabmgr {

CtlServer::~CtlServer() {
    stop();
}

// Возвращает путь к UNIX-сокету управления ($XDG_RUNTIME_DIR/nirimap.sock, иначе /tmp/nirimap-<uid>.sock).
std::string CtlServer::defaultSocketPath() {
    return paths::defaultSocketPath();
}

// Создаёт и начинает слушать неблокирующий UNIX-сокет управления.
// Если на пути уже слушает живой экземпляр демона — возвращает false и не затирает сокет.
bool CtlServer::start(const std::string& path) {
    stop();
    if (path.empty() || path.size() >= sizeof(sockaddr_un::sun_path)) return false;

    // Проверка на уже запущенный экземпляр (защита от дублей)
    int probe = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (probe >= 0) {
        sockaddr_un probe_addr{};
        probe_addr.sun_family = AF_UNIX;
        std::strncpy(probe_addr.sun_path, path.c_str(), sizeof(probe_addr.sun_path) - 1);
        if (::connect(probe, reinterpret_cast<sockaddr*>(&probe_addr), sizeof(probe_addr)) == 0) {
            ::close(probe);
            std::cerr << "[ctl] Another instance is already running at " << path << "\n";
            return false;
        }
        int err = errno;
        ::close(probe);
        if (err == ECONNREFUSED || err == ENOENT) {
            struct stat st{};
            if (::lstat(path.c_str(), &st) == 0) {
                if (S_ISSOCK(st.st_mode) && st.st_uid == ::getuid()) {
                    ::unlink(path.c_str());
                } else {
                    std::cerr << "[ctl] Refusing to unlink non-socket or foreign file: " << path << "\n";
                    return false;
                }
            }
        } else {
            std::cerr << "[ctl] Cannot probe socket " << path << ": " << std::strerror(err) << "\n";
            return false;
        }
    }

    int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) return false;

    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, path.c_str(), sizeof(addr.sun_path) - 1);

    mode_t old_umask = ::umask(0077);
    int bind_rc = ::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
    int bind_err = errno;
    ::umask(old_umask);
    if (bind_rc < 0) {
        std::cerr << "[ctl] bind failed on " << path << ": " << std::strerror(bind_err) << "\n";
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
        int client = ::accept4(listen_fd_, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
        if (client < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            if (errno == EINTR) continue;
            break;
        }

        // Разрешаем команды только от того же пользователя.
        ucred cred{};
        socklen_t cred_len = sizeof(cred);
        if (::getsockopt(client, SOL_SOCKET, SO_PEERCRED, &cred, &cred_len) != 0 || cred.uid != ::getuid()) {
            ::close(client);
            continue;
        }

        char buf[512];
        ssize_t n = ::read(client, buf, sizeof(buf) - 1);
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            pollfd pfd{client, POLLIN, 0};
            if (::poll(&pfd, 1, 50) > 0 && (pfd.revents & POLLIN)) {
                n = ::read(client, buf, sizeof(buf) - 1);
            }
        }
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
