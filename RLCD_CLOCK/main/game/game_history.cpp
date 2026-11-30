#include "game_history.h"

#include "game_config.h"

#include <esp_log.h>
#include <nvs.h>
#include <nvs_flash.h>

#include <string.h>
#include <time.h>

namespace {

constexpr char kLogTag[] = "GameHistory";
constexpr const char *kLastEpochKey = "last_epoch";
constexpr const char *kTotalSecKey = "total_sec";
constexpr const char *kLastRomKey = "last_rom";
// 今日累计（主菜单游戏卡）。日期键与阅读页同一个口径：本地 YYYYMMDD，
// RTC 还没对上（年份 < 2024）时给 0，此时不做跨天归零，免得时钟没同步
// 就把当天数据清空。
constexpr const char *kDayKeyKey = "day_key";
constexpr const char *kDaySecKey = "day_sec";

GameHistorySnapshot s_cache = {};
bool s_loaded = false;
uint32_t s_today_key = 0;   // 今日累计对应的本地日期（YYYYMMDD）
uint32_t s_today_sec = 0;

uint32_t today_date_key(void)
{
    const time_t now = time(nullptr);
    struct tm t = {};
    localtime_r(&now, &t);
    if (t.tm_year + 1900 < 2024) return 0;
    return (uint32_t)((t.tm_year + 1900) * 10000 + (t.tm_mon + 1) * 100 + t.tm_mday);
}

void load_locked()
{
    if (s_loaded) return;
    s_loaded = true;
    s_cache = {};

    nvs_handle_t handle = 0;
    if (nvs_open(game_config::kNvsNamespace, NVS_READONLY, &handle) != ESP_OK) {
        return;
    }
    int64_t epoch = 0;
    if (nvs_get_i64(handle, kLastEpochKey, &epoch) == ESP_OK) {
        s_cache.last_epoch = epoch;
        s_cache.valid = epoch > 0;
    }
    uint32_t total = 0;
    if (nvs_get_u32(handle, kTotalSecKey, &total) == ESP_OK) {
        s_cache.total_seconds = total;
    }
    size_t len = sizeof(s_cache.last_rom);
    if (nvs_get_str(handle, kLastRomKey, s_cache.last_rom, &len) != ESP_OK) {
        s_cache.last_rom[0] = '\0';
    }
    if (nvs_get_u32(handle, kDayKeyKey, &s_today_key) != ESP_OK) {
        s_today_key = 0;
    }
    if (nvs_get_u32(handle, kDaySecKey, &s_today_sec) != ESP_OK) {
        s_today_sec = 0;
    }
    nvs_close(handle);
}

bool open_write(nvs_handle_t *out)
{
    if (nvs_open(game_config::kNvsNamespace, NVS_READWRITE, out) != ESP_OK) {
        ESP_LOGW(kLogTag, "nvs open failed, history not persisted");
        return false;
    }
    return true;
}

}  // namespace

void game_history_load(GameHistorySnapshot *out)
{
    if (!out) return;
    load_locked();
    *out = s_cache;
}

uint32_t game_history_today_seconds(void)
{
    load_locked();
    const uint32_t today = today_date_key();
    // 日期对不上（跨天了，或时钟刚同步成别的日子）就是 0，不读盘也不再改盘：
    // 归零动作留到下一次结算时做，和阅读页的策略一致。
    if (today != 0 && s_today_key != today) return 0;
    return s_today_sec;
}

void game_history_note_start(const char *rom_name, int64_t epoch)
{
    load_locked();

    s_cache.valid = true;
    s_cache.last_epoch = epoch > 0 ? epoch : 0;
    if (rom_name && rom_name[0]) {
        strncpy(s_cache.last_rom, rom_name, sizeof(s_cache.last_rom) - 1);
        s_cache.last_rom[sizeof(s_cache.last_rom) - 1] = '\0';
    }

    nvs_handle_t handle = 0;
    if (!open_write(&handle)) return;
    (void)nvs_set_i64(handle, kLastEpochKey, s_cache.last_epoch);
    if (s_cache.last_rom[0]) (void)nvs_set_str(handle, kLastRomKey, s_cache.last_rom);
    (void)nvs_commit(handle);
    nvs_close(handle);
    ESP_LOGI(kLogTag, "session start: '%s'", s_cache.last_rom);
}

void game_history_note_stop(uint32_t seconds)
{
    load_locked();
    if (seconds == 0) return;

    // 上限一年。uint32 本来就能装下 136 年，但界面上"累计 9999h"已经没意义，
    // 夹一下也能防住时钟/计时异常把数字写爆。
    constexpr uint32_t kMaxSeconds = 365u * 24u * 3600u;
    if (s_cache.total_seconds < kMaxSeconds) {
        uint64_t sum = (uint64_t)s_cache.total_seconds + seconds;
        s_cache.total_seconds = sum > kMaxSeconds ? kMaxSeconds : (uint32_t)sum;
    }

    // 今日累计同样夹一下上限，并做跨天归零。
    const uint32_t today = today_date_key();
    if (today != 0 && s_today_key != today) {
        s_today_sec = 0;
        s_today_key = today;
    }
    if (s_today_sec < kMaxSeconds) {
        uint64_t sum = (uint64_t)s_today_sec + seconds;
        s_today_sec = sum > kMaxSeconds ? kMaxSeconds : (uint32_t)sum;
    }
    // 时钟没对上时 today 是 0，此时只在内存里累加、不写日期键：
    // 等 RTC 同步后第一次结算才把日期定下来，不会拿 1970 去覆盖真日期。
    if (today != 0) {
        s_today_key = today;
    }

    nvs_handle_t handle = 0;
    if (!open_write(&handle)) return;
    (void)nvs_set_u32(handle, kTotalSecKey, s_cache.total_seconds);
    if (s_today_key != 0) {
        (void)nvs_set_u32(handle, kDayKeyKey, s_today_key);
        (void)nvs_set_u32(handle, kDaySecKey, s_today_sec);
    }
    (void)nvs_commit(handle);
    nvs_close(handle);
    ESP_LOGI(kLogTag, "session end: +%us, total %us, today %us",
             (unsigned)seconds, (unsigned)s_cache.total_seconds,
             (unsigned)s_today_sec);
}
