// 声明 Wi-Fi 射频和连接等待的轻量生命周期接口。
#pragma once

#include <stdint.h>

bool start_wifi_radio(bool enable_setup_portal);
void stop_wifi_radio(bool force_setup_portal = false);
void request_wifi_radio_stop_when_idle();
void request_wifi_radio_stop_if_running();
bool wait_for_wifi_connected(uint32_t timeout_ms, uint32_t cancel_bits = 0);
// 文件服务期间 Wi-Fi 常驻且关闭 Modem 省电（上传吞吐要求低延迟）。
// active=true 在射频开着时切 WIFI_PS_NONE；false 恢复默认省电模式。
// 射频没开时不动，交给 start_wifi_radio 的既有配置链。
void wifi_radio_set_power_save_for_file_service(bool file_service_active);
