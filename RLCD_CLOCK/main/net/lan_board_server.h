// HachimoDock 兼容板服务端（局域网「被识别」段）的对外开关。
//
// 实现文件是 lan_board_server.cpp：本工程的数据层头文件（wifi_radio_services.h
// 带 C++ 默认参数、power_services.h 带 [[nodiscard]]、app_event_group.h 带
// inline constexpr）只能被 C++ 编译单元包含，所以实现必须是 C++；
// 这里仍用 C 兼容声明，方便其它语言侧调用。
#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// 服务开关（默认关）。true = 拉起服务并常开射频；false = 停服务并归还射频。
// 只能由外部（页面或编排层）调用，内部任务轮询该状态，不阻塞调用方。
void lan_board_server_set_enabled(bool enabled);

bool lan_board_server_enabled(void);

// 是否已经真正跑起来：射频已连接、端口已监听。
bool lan_board_server_running(void);

// 解除本机保存的局域网配对密钥（幂等：没有密钥也当成功，不报错）。
// 返回 true 表示重置前确实处于「已配对」状态，调用方据此决定要不要让页面失效一次。
bool lan_board_server_reset_pairing(void);

#ifdef __cplusplus
}
#endif
