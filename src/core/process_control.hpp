#pragma once

#include <cstdint>
#include <vector>

namespace tabmgr {

// Утилиты управления процессами по PID (SIGSTOP/SIGCONT/SIGKILL).
// Отправляют сигналы уникальным PID без дублирования.
namespace process_control {

// Ставит указанные процессы на паузу (SIGSTOP) или возобновляет их (SIGCONT).
void setFrozen(const std::vector<int32_t>& pids, bool freeze);

// Жёстко завершает указанные процессы (SIGKILL) на случай зависания.
void hardKill(const std::vector<int32_t>& pids);

// Читает реальное состояние процесса из /proc/<pid>/stat ('T' / 't' = остановлен SIGSTOP).
bool isFrozen(int32_t pid);

} // namespace process_control

} // namespace tabmgr
