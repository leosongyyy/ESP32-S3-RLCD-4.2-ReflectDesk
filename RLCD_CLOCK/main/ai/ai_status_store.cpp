// AI 状态数据层实现。数据源：PC 端 WorkBuddy 状态服务 GET /status。
// 同步任务一次性创建，自己管 WiFi 生命周期；失败保留上一次快照但把
// connected 置 false，UI 据此显示「未连接 · 按 A 同步」。
#include "ai_status_store.h"

#include "network/network_http_client.h"
#include "network/network_json_root.h"
#include "network/network_task_guards.h"
#include "network/wifi_radio_services.h"
#include "ui_task_notify.h"

#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <nvs.h>

#include <atomic>
#include <cstdio>
#include <cstring>

namespace {

constexpr char TAG[] = "ai_status_store";
// 出厂默认的 PC 地址。DHCP 换租之后这个 IP 会失效，整页就显示「未连接」，
// 所以真正生效的地址从 NVS 读，默认值只作首次兜底。
constexpr const char *kStatusUrlDefault = "http://192.168.31.91:8791/status";
constexpr const char *kStatusUrlNvsNamespace = "ai_status";
constexpr const char *kStatusUrlNvsKey = "url";
constexpr size_t kStatusUrlMaxBytes = 96;
constexpr uint32_t kWifiConnectTimeoutMs = 20000;
constexpr size_t kResponseBufLen = 1024;

std::atomic<bool> s_syncing{false};
std::atomic<bool> s_abort{false};
std::atomic<bool> s_prepared{false};
std::atomic<int> s_active{0};
std::atomic<uint32_t> s_version{0};
std::atomic<uint32_t> s_rtt_ms{0};
std::atomic<bool> s_connected{false};
SemaphoreHandle_t s_mutex = nullptr;
TaskHandle_t s_sync_task = nullptr;
AiStatusSnapshot s_slots[2] = {};

void ensure_mutex()
{
    if (!s_mutex) s_mutex = xSemaphoreCreateMutex();
}

void copy_string(const cJSON *root, const char *key, char *dst, size_t cap)
{
    const cJSON *item = root ? cJSON_GetObjectItemCaseSensitive(root, key)
                             : nullptr;
    const char *value = item ? cJSON_GetStringValue(item) : nullptr;
    if (!value) return;
    std::strncpy(dst, value, cap - 1);
    dst[cap - 1] = '\0';
}

int copy_int(const cJSON *root, const char *key, int fallback)
{
    const cJSON *item = root ? cJSON_GetObjectItemCaseSensitive(root, key)
                             : nullptr;
    const double value = item && cJSON_IsNumber(item)
                             ? cJSON_GetNumberValue(item)
                             : 0.0;
    if (!item || !cJSON_IsNumber(item)) return fallback;
    return static_cast<int>(value);
}

uint64_t copy_uint64(const cJSON *root, const char *key)
{
    const cJSON *item = root ? cJSON_GetObjectItemCaseSensitive(root, key)
                             : nullptr;
    if (!item || !cJSON_IsNumber(item)) return 0;
    return static_cast<uint64_t>(cJSON_GetNumberValue(item));
}

bool parse_status(const char *response, AiStatusSnapshot *out)
{
    NetworkJsonRoot json(response);
    const cJSON *root = json.get();
    if (!root || !cJSON_IsObject(root)) return false;
    const cJSON *state = cJSON_GetObjectItemCaseSensitive(root, "state");
    const cJSON *state_text =
        cJSON_GetObjectItemCaseSensitive(root, "state_text");
    const bool has_state = state && cJSON_GetStringValue(state);
    const bool has_state_text = state_text && cJSON_GetStringValue(state_text);
    if (!has_state && !has_state_text) return false;

    std::memset(out, 0, sizeof(*out));
    copy_string(root, "source", out->source, sizeof(out->source));
    copy_string(root, "state", out->state, sizeof(out->state));
    copy_string(root, "state_text", out->state_text, sizeof(out->state_text));
    copy_string(root, "session_title", out->session_title,
                sizeof(out->session_title));
    copy_string(root, "detail", out->detail, sizeof(out->detail));
    copy_string(root, "updated_at", out->updated_at, sizeof(out->updated_at));
    out->used = copy_int(root, "used", 0);
    out->size = copy_int(root, "size", 0);
    out->pct = copy_int(root, "pct", 0);
    if (out->pct < 0) out->pct = 0;
    if (out->pct > 100) out->pct = 100;
    out->ts_ms = copy_uint64(root, "ts_ms");
    return true;
}

void publish(const AiStatusSnapshot *parsed, uint32_t rtt_ms)
{
    const bool locked = s_mutex && xSemaphoreTake(s_mutex, pdMS_TO_TICKS(200)) == pdTRUE;
    const int current = s_active.load(std::memory_order_acquire);
    AiStatusSnapshot &next = s_slots[1 - current];
    if (parsed) {
        next = *parsed;
    } else {
        // HTTP / 解析失败：保留上次内容，只把连接标记与 RTT 清掉。
        next = s_slots[current];
    }
    const uint32_t version = s_version.load(std::memory_order_relaxed) + 1;
    next.version = version;
    s_rtt_ms.store(parsed ? rtt_ms : 0, std::memory_order_release);
    s_connected.store(parsed != nullptr, std::memory_order_release);
    s_version.store(version, std::memory_order_release);
    // 索引最后翻转：读方要么看到旧缓冲 + 旧版本，要么看到新缓冲 + 新版本。
    s_active.store(1 - current, std::memory_order_release);
    if (locked) xSemaphoreGive(s_mutex);
}

// 离开页面时即使 WiFi 还没起来也发一次 idle 停机请求，和网络任务其它
// 同步路径一致（由网络任务自己决定何时真正关射频）。
struct RadioStopGuard {
    ~RadioStopGuard() { request_wifi_radio_stop_when_idle(); }
};

void sync_task(void *)
{
    NetworkAwakeLockGuard awake_lock;
    RadioStopGuard stop_guard;
    AiStatusSnapshot parsed = {};
    bool ok = false;
    uint32_t rtt_ms = 0;

    if (!awake_lock.locked()) {
        ESP_LOGW(TAG, "network awake lock unavailable");
    } else if (!start_wifi_radio(false)) {
        ESP_LOGW(TAG, "wifi radio start failed");
    } else if (s_abort.load(std::memory_order_acquire)) {
        ESP_LOGI(TAG, "sync aborted before connect");
    } else if (!wait_for_wifi_connected(kWifiConnectTimeoutMs)) {
        ESP_LOGW(TAG, "wifi connect timeout after %ums", kWifiConnectTimeoutMs);
    } else if (s_abort.load(std::memory_order_acquire)) {
        ESP_LOGI(TAG, "sync aborted after connect");
    } else {
        char status_url[kStatusUrlMaxBytes] = {};
        if (!ai_status_get_url(status_url, sizeof(status_url))) {
            std::snprintf(status_url, sizeof(status_url), "%s", kStatusUrlDefault);
        }
        char response[kResponseBufLen] = {};
        const int64_t started_us = esp_timer_get_time();
        const esp_err_t err = http_get_text(status_url, response,
                                            sizeof(response));
        const int64_t elapsed_us = esp_timer_get_time() - started_us;
        if (err != ESP_OK || response[0] == '\0') {
            ESP_LOGW(TAG, "status fetch failed err=%s", esp_err_to_name(err));
        } else if (s_abort.load(std::memory_order_acquire)) {
            ESP_LOGI(TAG, "sync aborted after fetch");
        } else if (parse_status(response, &parsed)) {
            rtt_ms = static_cast<uint32_t>(elapsed_us / 1000);
            ok = true;
            ESP_LOGI(TAG, "status synced: state=%s pct=%d rtt=%ums",
                     parsed.state, parsed.pct, rtt_ms);
        } else {
            ESP_LOGW(TAG, "status response parse failed");
        }
    }

    publish(ok ? &parsed : nullptr, rtt_ms);
    s_syncing.store(false, std::memory_order_release);
    s_sync_task = nullptr;
    notify_ui_task();
    vTaskDelete(nullptr);
}

} // namespace

void ai_status_prepare()
{
    ensure_mutex();
    const bool first = !s_prepared.exchange(true, std::memory_order_acq_rel);
    if (first) {
        if (s_mutex && xSemaphoreTake(s_mutex, pdMS_TO_TICKS(200)) == pdTRUE) {
            std::memset(&s_slots[0], 0, sizeof(s_slots[0]));
            std::memset(&s_slots[1], 0, sizeof(s_slots[1]));
            s_active.store(0, std::memory_order_release);
            s_version.store(0, std::memory_order_release);
            xSemaphoreGive(s_mutex);
        }
        s_connected.store(false, std::memory_order_release);
        s_rtt_ms.store(0, std::memory_order_release);
    }
    // 快速退出再进入时，上一轮同步可能还带着 abort 标志在收尾：清掉它，
    // 让这次进入能拿到结果；已在同步中就不重复起任务。
    if (ai_status_sync_in_progress()) {
        s_abort.store(false, std::memory_order_release);
        return;
    }
    // 首次进入必拉一次；之前同步失败时再进也重试一次。
    if (first || !ai_status_connected()) {
        ai_status_sync_start();
    }
}

const AiStatusSnapshot &ai_status_snapshot()
{
    return s_slots[s_active.load(std::memory_order_acquire) != 0 ? 1 : 0];
}

uint32_t ai_status_store_version()
{
    return s_version.load(std::memory_order_acquire);
}

void ai_status_sync_start()
{
    ensure_mutex();
    bool expected = false;
    if (!s_syncing.compare_exchange_strong(expected, true,
                                           std::memory_order_acq_rel)) {
        return;
    }
    s_abort.store(false, std::memory_order_release);
    if (xTaskCreate(sync_task, "ai_status_sync", 12288, nullptr, 3,
                    &s_sync_task) != pdPASS) {
        s_sync_task = nullptr;
        s_syncing.store(false, std::memory_order_release);
        ESP_LOGW(TAG, "sync task create failed");
    }
}

void ai_status_request_abort()
{
    s_abort.store(true, std::memory_order_release);
}

uint32_t ai_status_rtt_ms()
{
    return s_rtt_ms.load(std::memory_order_acquire);
}

bool ai_status_connected()
{
    return s_connected.load(std::memory_order_acquire);
}

bool ai_status_sync_in_progress()
{
    return s_syncing.load(std::memory_order_acquire);
}

bool ai_status_get_url(char *out, size_t capacity)
{
    if (!out || capacity == 0) return false;
    out[0] = '\0';
    nvs_handle_t handle = 0;
    if (nvs_open(kStatusUrlNvsNamespace, NVS_READONLY, &handle) != ESP_OK) {
        return false;
    }
    size_t length = capacity;
    const esp_err_t err = nvs_get_str(handle, kStatusUrlNvsKey, out, &length);
    nvs_close(handle);
    if (err != ESP_OK || out[0] == '\0') {
        out[0] = '\0';
        return false;
    }
    return true;
}

bool ai_status_set_url(const char *url)
{
    if (!url || std::strncmp(url, "http://", 7) != 0) return false;
    const size_t length = std::strlen(url);
    if (length < 12 || length >= kStatusUrlMaxBytes) return false;
    nvs_handle_t handle = 0;
    if (nvs_open(kStatusUrlNvsNamespace, NVS_READWRITE, &handle) != ESP_OK) {
        return false;
    }
    const esp_err_t err = nvs_set_str(handle, kStatusUrlNvsKey, url);
    if (err == ESP_OK) {
        (void)nvs_commit(handle);
    }
    nvs_close(handle);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "status url save failed: %s", esp_err_to_name(err));
        return false;
    }
    ESP_LOGI(TAG, "status url set to %s", url);
    return true;
}
