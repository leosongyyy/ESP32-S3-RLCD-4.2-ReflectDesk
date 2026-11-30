// 负责工作页开关、顺序和上一版页面数据的 NVS 读写。
#include "network_page_storage.h"

#include "network_page_storage_policy.h"
#include "ui_work_page_catalog.h"

#include <string.h>

namespace network_page_storage {
namespace {
bool saved_page_order_matches(nvs_handle_t nvs,
                              const uint8_t *page_order,
                              size_t page_order_size)
{
    uint8_t saved_order[kWorkPageCount] = {};
    size_t stored_len = sizeof(saved_order);
    return page_order &&
           page_order_size == sizeof(saved_order) &&
           nvs_get_blob(nvs,
                        kPageOrderV6Key,
                        saved_order,
                        &stored_len) == ESP_OK &&
           stored_len == sizeof(saved_order) &&
           memcmp(saved_order, page_order, page_order_size) == 0;
}
} // namespace

uint8_t read_saved_page_mask(nvs_handle_t nvs)
{
    uint8_t page_mask = kCurrentKnownPageMask;
    // v7 是现行布局（bit0 天气时钟 / bit1 游戏），原样用，不做 remap。
    // 必须排在最前：v6 里可能残留着被当成旧布局 remap 过的值，先读 v6 会把
    // 游戏位再丢一次。
    if (nvs_get_u8(nvs, kPageMaskV7Key, &page_mask) == ESP_OK) {
        return normalize_work_page_enabled_mask(page_mask);
    }
    if (nvs_get_u8(nvs, kPageMaskV6Key, &page_mask) == ESP_OK) {
        // v6 掩码是旧 8 位布局，需要把游戏页（旧 6）搬到新 1 位。
        return normalize_work_page_enabled_mask(
            remap_legacy_page_mask(page_mask));
    }
    if (nvs_get_u8(nvs, kPageMaskV5Key, &page_mask) == ESP_OK) {
        return normalize_work_page_enabled_mask(
            remap_legacy_page_mask(static_cast<uint8_t>(
                page_mask | (1U << 7))));
    }
    if (nvs_get_u8(nvs, kPageMaskV4Key, &page_mask) == ESP_OK) {
        return normalize_work_page_enabled_mask(
            migrate_v4_page_mask(page_mask));
    }
    return page_mask;
}

bool read_saved_page_order(nvs_handle_t nvs, uint8_t *page_order, size_t page_order_size)
{
    if (!page_order || page_order_size != kWorkPageCount) {
        return false;
    }
    size_t stored_len = page_order_size;
    if (nvs_get_blob(nvs, kPageOrderV6Key, page_order, &stored_len) == ESP_OK &&
        stored_len == page_order_size) {
        return true;
    }
    // 旧版顺序 blob 长度是 7/8 字节，与现行 2 页布局不匹配，直接忽略，
    // 交由上层 normalize_work_page_order() 回退到默认顺序。
    return false;
}

esp_err_t write_work_page_order_nvs(nvs_handle_t nvs,
                                    esp_err_t err,
                                    const uint8_t *page_order,
                                    size_t page_order_size,
                                    bool *changed)
{
    if (changed) {
        *changed = false;
    }
    if (err != ESP_OK) {
        return err;
    }
    if (saved_page_order_matches(nvs, page_order, page_order_size)) {
        return ESP_OK;
    }
    esp_err_t write_err = nvs_set_blob(nvs, kPageOrderV6Key, page_order, page_order_size);
    if (write_err == ESP_OK && changed) {
        *changed = true;
    }
    return write_err;
}
} // namespace network_page_storage
