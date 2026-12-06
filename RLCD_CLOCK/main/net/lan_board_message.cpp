// LAN 文字快照的存储实现：一份受互斥量保护的结构 + 一个原子版本号。
#include "lan_board_message.h"

#include <atomic>
#include <cstring>

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

namespace {

constexpr TickType_t kLockTimeout = pdMS_TO_TICKS(50);

// 函数内静态量在 C++11 下线程安全初始化，首次调用时创建即可，无竞态。
SemaphoreHandle_t message_lock()
{
    static StaticSemaphore_t buffer;
    static SemaphoreHandle_t handle = xSemaphoreCreateMutexStatic(&buffer);
    return handle;
}

LanBoardMessage s_message = {};
std::atomic<uint32_t> s_version{0};

}  // namespace

void lan_board_message_publish(const LanBoardMessage *message)
{
    SemaphoreHandle_t lock = message_lock();
    if (!lock || xSemaphoreTake(lock, kLockTimeout) != pdTRUE) return;
    if (message) {
        s_message = *message;
        const uint32_t version = s_version.load(std::memory_order_relaxed) + 1;
        s_message.version = version;
        // 先写内容再放版号：读方看到新版号时内容一定已经就位。
        s_version.store(version, std::memory_order_release);
    } else {
        s_message = {};
        s_version.store(0, std::memory_order_release);
    }
    xSemaphoreGive(lock);
}

LanBoardMessage lan_board_message_snapshot()
{
    SemaphoreHandle_t lock = message_lock();
    if (!lock || xSemaphoreTake(lock, kLockTimeout) != pdTRUE) return LanBoardMessage{};
    LanBoardMessage copy = s_message;
    xSemaphoreGive(lock);
    return copy;
}

uint32_t lan_board_message_version()
{
    return s_version.load(std::memory_order_acquire);
}

bool lan_board_message_state(char *dst, size_t capacity)
{
    if (!dst || capacity < 1) return false;
    dst[0] = '\0';
    SemaphoreHandle_t lock = message_lock();
    if (!lock || xSemaphoreTake(lock, kLockTimeout) != pdTRUE) return false;
    size_t out = 0;
    for (; s_message.state[out] && out + 1 < capacity; ++out) {
        dst[out] = s_message.state[out];
    }
    dst[out] = '\0';
    xSemaphoreGive(lock);
    return true;
}

void lan_board_message_clear()
{
    lan_board_message_publish(nullptr);
}
