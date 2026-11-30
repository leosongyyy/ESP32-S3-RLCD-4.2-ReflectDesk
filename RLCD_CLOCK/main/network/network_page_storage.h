// 声明工作页开关与顺序的 NVS 存储边界。
#pragma once

#include <esp_err.h>
#include <nvs.h>
#include <stddef.h>
#include <stdint.h>

namespace network_page_storage {
inline constexpr const char *kPageMaskV1Key = "page_mask_v1";
inline constexpr const char *kPageMaskV2Key = "page_mask_v2";
inline constexpr const char *kPageMaskV3Key = "page_mask_v3";
inline constexpr const char *kPageMaskV4Key = "page_mask_v4";
inline constexpr const char *kPageMaskV5Key = "page_mask_v5";
inline constexpr const char *kPageMaskV6Key = "page_mask_v6";
// v7 存的才是「现行布局」的掩码（bit0 天气时钟、bit1 游戏）。
// v6 及更早的键是旧 8 位布局（游戏在 bit6），读的时候必须过 remap_legacy_page_mask；
// 新写入一律进 v7，否则写进去的 bit1 下次开机被 remap 当成旧布局第 2 页直接丢掉，
// 表现就是「设置里开着游戏页，重启后又变回只有天气时钟」。
inline constexpr const char *kPageMaskV7Key = "page_mask_v7";
inline constexpr const char *kPageOrderV1Key = "page_order_v1";
inline constexpr const char *kPageOrderV2Key = "page_order_v2";
inline constexpr const char *kPageOrderV3Key = "page_order_v3";
inline constexpr const char *kPageOrderV4Key = "page_order_v4";
inline constexpr const char *kPageOrderV5Key = "page_order_v5";
inline constexpr const char *kPageOrderV6Key = "page_order_v6";

uint8_t read_saved_page_mask(nvs_handle_t nvs);
bool read_saved_page_order(nvs_handle_t nvs, uint8_t *page_order, size_t page_order_size);
esp_err_t write_work_page_order_nvs(nvs_handle_t nvs,
                                    esp_err_t err,
                                    const uint8_t *page_order,
                                    size_t page_order_size,
                                    bool *changed);
} // namespace network_page_storage
