// 语音长连接（mode 13 握手之后的 RTC 记录层）的会话任务。
//
// 协议实现参照 HachimoDock（Copyright (C) 2026 Yizheng Wang，非商业个人使用许可）。
// 本文件按其固件的记录层改写而来，按许可证要求保留上述声明并标注「已修改」。
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// 接管一条已经完成 mode 13 握手的连接。返回 true 表示任务已接手 fd，
// 调用方（局域网服务任务）绝对不能再 close 它；返回 false 时 fd 仍归调用方。
// key 是 16 字节媒体密钥，函数内部自己拷一份，调用方可以立即清零。
bool lan_rtc_start(int fd, const uint8_t key[16]);

// 是否有 RTC 会话在跑（mode 6 的 wirelessRealtimeBusy 位）。
bool lan_rtc_busy(void);

// 请求会话退出（服务停用 / 切页时调），非阻塞：任务最多 1.2s 内收尾。
void lan_rtc_request_stop(void);

// 上一次会话退出的简短原因（SPK/IDLE/AUTH/EOF/ALLOC/TASK…），空串表示没出错。
// 没有串口的时候，这条字符串会直接显示在 AI 页面上。
const char *lan_rtc_last_error(void);

#ifdef __cplusplus
}
#endif
