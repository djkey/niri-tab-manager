#pragma once

#include <functional>
#include <string>

namespace tabmgr {

// Лёгкий UNIX-сокет управления для niri-tab-manager-ctl и внешних программ (например, будущего лаунчера).
// Команды: open | close | toggle | status | reload
class CtlServer {
public:
    using CommandHandler = std::function<std::string(const std::string&)>;

    CtlServer() = default;
    ~CtlServer();

    static std::string defaultSocketPath();

    bool start(const std::string& path = defaultSocketPath());
    void stop();
    int fd() const { return listen_fd_; }

    void acceptAndHandle(const CommandHandler& handler);

private:
    std::string socket_path_;
    int listen_fd_ = -1;
};

} // namespace tabmgr
