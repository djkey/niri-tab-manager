#include "core/process_control.hpp"

#include <csignal>
#include <fstream>
#include <string>
#include <unistd.h>
#include <unordered_set>

namespace tabmgr::process_control {

namespace {

// Отправляет сигнал каждому уникальному положительному PID.
void sendToUnique(const std::vector<int32_t>& pids, int sig) {
    std::unordered_set<int32_t> seen;
    for (int32_t pid : pids) {
        if (pid <= 0 || pid == ::getpid()) continue;
        if (seen.insert(pid).second) {
            ::kill(pid, sig);
        }
    }
}

} // namespace

// Замораживает (SIGSTOP) или размораживает (SIGCONT) список процессов.
void setFrozen(const std::vector<int32_t>& pids, bool freeze) {
    sendToUnique(pids, freeze ? SIGSTOP : SIGCONT);
}

// Жёстко завершает (SIGKILL) список процессов.
void hardKill(const std::vector<int32_t>& pids) {
    sendToUnique(pids, SIGKILL);
}

// Проверяет реальное состояние процесса в Linux через /proc/<pid>/stat.
// Формат: "<pid> (<comm>) <state> ..." — ищем последнюю ')', затем символ состояния.
bool isFrozen(int32_t pid) {
    if (pid <= 0) return false;
    std::ifstream file("/proc/" + std::to_string(pid) + "/stat");
    if (!file.is_open()) return false;
    std::string line;
    if (!std::getline(file, line)) return false;
    size_t rparen = line.rfind(')');
    if (rparen == std::string::npos || rparen + 2 >= line.size()) return false;
    char state = line[rparen + 2];
    return state == 'T' || state == 't';
}

} // namespace tabmgr::process_control
