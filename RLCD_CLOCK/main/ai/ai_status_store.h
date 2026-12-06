// AI 状态数据层：向本机 WorkBuddy 状态服务取一次 /status 快照。
// 只有一次性同步任务写数据，UI / 输入任务只读快照；双缓冲 + 原子索引
// 保证读方总能拿到一份完整快照，不会读到写了一半的字段。
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// 与 PC 端 192.168.31.91:8791/status 的字段上界一一对应（UTF-8 字节）。
struct AiStatusSnapshot {
    char source[32];
    char state[24];
    char state_text[16];
    char session_title[40];
    char detail[30];
    char updated_at[8];
    int used;
    int size;
    int pct;
    uint64_t ts_ms;
    uint32_t version;
};

// 进入 AI 页时调用（幂等）：首次进入自动拉起一次同步，之后不再自动重复。
void ai_status_prepare();

// 当前只读快照。返回引用指向双缓冲中的一份，调用方应立即拷贝所需字段。
const AiStatusSnapshot &ai_status_snapshot();

// 数据版本号：每次成功/失败同步都会递增，UI 据此判脏。
uint32_t ai_status_store_version();

// 手动同步（BOOT 单击 / 手柄 A）。已在同步中则忽略，不阻塞。
void ai_status_sync_start();

// 离开 AI 页时请求中止；同步任务在等待点检查后收尾（含停 WiFi）。
void ai_status_request_abort();

// 最近一次 HTTP 往返耗时（毫秒），失败时为 0。
uint32_t ai_status_rtt_ms();

// 最近一次同步是否成功拿到 PC 状态。
bool ai_status_connected();

// 后台同步是否正在进行（主菜单卡片可据此显示「同步中」）。
bool ai_status_sync_in_progress();

// PC 状态服务地址。固件里硬编码的那个 IP 只是出厂默认值：家里 DHCP 一换租，
// 整页就会变成「未连接」，所以允许从外部改，持久化在 NVS。
// setter 只接受 http:// 开头、长度受限的字符串，成功后返回 true。
bool ai_status_set_url(const char *url);
// 取当前生效地址（NVS 里没存就是默认值），返回 false 表示参数非法。
bool ai_status_get_url(char *out, size_t capacity);

// AI 页停留期间的定时轮询间隔（毫秒）。改这里即可调整刷新频率：
// 数值越小越实时，但 WiFi 射频与 HTTP 请求更频繁，耗电与内存压力上升。
// 5000 = 每 5 秒自动同步一次；离开 AI 页后轮询自动停止。
inline constexpr uint32_t kAiStatusPollIntervalMs = 5000;
