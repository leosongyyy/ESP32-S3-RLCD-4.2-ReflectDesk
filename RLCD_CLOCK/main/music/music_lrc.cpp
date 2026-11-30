// LRC 歌词解析实现。见 music_lrc.h。
//
// 支持的行格式（时间戳必须在行首，允许多个连用）：
//   [mm:ss]文本  [mm:ss.xx]文本  [mm:ss.xxx]文本
//   [00:12.00][01:20.50]同一句文本
// [ti:xxx] 这类元数据标签没有合法时间戳，自动跳过。
// 空文本行跳过，避免歌词区出现空洞。
#include "music_lrc.h"

#include "engine_api.h"  // 门面：TF 卡挂载（rom_store_mount）

#include <esp_heap_caps.h>
#include <esp_log.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace {

constexpr char TAG[] = "music_lrc";
constexpr uint32_t kMaxFileBytes = 96 * 1024;  // 歌词文本上限，超了不载
constexpr int kMaxLines = 1024;                // 行数上限（一句歌 ~60 行，余量足够）

struct LrcEntry {
    uint32_t time_ms;
    uint32_t text_off;  // 行文本在 s_text 内的偏移
};

uint8_t *s_raw = nullptr;      // .lrc 原始内容
LrcEntry *s_entries = nullptr;
char *s_text = nullptr;        // 所有行文本顺序存放，NUL 结尾
int s_count = 0;
bool s_ready = false;
char s_loaded_path[280] = {};  // 已载入歌词对应的音频路径（幂等判断用）

void *psram_alloc(size_t n)
{
    void *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p ? p : std::malloc(n);  // PSRAM 不可用时退回内部 RAM
}

void lrc_release()
{
    if (s_raw) heap_caps_free(s_raw);
    if (s_entries) heap_caps_free(s_entries);
    if (s_text) heap_caps_free(s_text);
    s_raw = nullptr;
    s_entries = nullptr;
    s_text = nullptr;
    s_count = 0;
    s_ready = false;
    s_loaded_path[0] = '\0';
}

// 解析 "[mm:ss(.fraction)]" 里 '[' 后面的部分。成功返回毫秒并让 *end 指向
// ']' 之后，失败返回 -1。
int64_t parse_time(const char *p, const char **end)
{
    int value = 0, digits = 0;
    while (*p >= '0' && *p <= '9') {
        value = value * 10 + (*p - '0');
        ++p;
        ++digits;
    }
    if (digits == 0 || digits > 3 || *p != ':') return -1;  // 分钟
    const int minutes = value;
    ++p;
    value = 0;
    digits = 0;
    while (*p >= '0' && *p <= '9') {
        value = value * 10 + (*p - '0');
        ++p;
        ++digits;
    }
    if (digits == 0 || digits > 2 || value >= 60) return -1;  // 秒
    const int seconds = value;
    int frac_ms = 0;
    if (*p == '.') {
        ++p;
        digits = 0;
        int frac = 0;
        while (*p >= '0' && *p <= '9') {
            if (digits < 3) frac = frac * 10 + (*p - '0');
            ++p;
            ++digits;
        }
        if (digits == 0) return -1;
        // 1 位=十分秒，2 位=百分秒，3 位=毫秒
        frac_ms = digits == 1 ? frac * 100 : digits == 2 ? frac * 10 : frac;
    }
    if (*p != ']') return -1;
    *end = p + 1;
    return static_cast<int64_t>(minutes) * 60000 + seconds * 1000 + frac_ms;
}

bool is_space(char c)
{
    return c == ' ' || c == '\t';
}

}  // namespace

void music_lrc_unload()
{
    lrc_release();
}

bool music_lrc_load_for_track(const char *audio_path)
{
    if (!audio_path || !audio_path[0]) {
        lrc_release();
        return false;
    }
    // 幂等：同一首歌重复请求直接成功
    if (s_ready && std::strcmp(s_loaded_path, audio_path) == 0) return true;
    lrc_release();

    // 派生同名 .lrc 路径：替换最后一个 '.' 之后的扩展名
    char lrc_path[280];
    const char *dot = std::strrchr(audio_path, '.');
    if (!dot) return false;
    const int stem = static_cast<int>(dot - audio_path);
    if (stem + 5 > static_cast<int>(sizeof(lrc_path))) return false;
    std::memcpy(lrc_path, audio_path, stem);
    std::memcpy(lrc_path + stem, ".lrc", 5);

    if (!rom_store_mount()) {
        ESP_LOGW(TAG, "sd not mounted, lrc stays unloaded");
        return false;
    }
    FILE *fp = std::fopen(lrc_path, "rb");
    if (!fp) {
        ESP_LOGI(TAG, "no lrc for %s", audio_path);
        return false;
    }
    std::fseek(fp, 0, SEEK_END);
    const long size = std::ftell(fp);
    std::fseek(fp, 0, SEEK_SET);
    if (size <= 0 || size > static_cast<long>(kMaxFileBytes)) {
        std::fclose(fp);
        ESP_LOGW(TAG, "lrc size %ld out of range", size);
        return false;
    }
    s_raw = static_cast<uint8_t *>(psram_alloc(static_cast<size_t>(size) + 1));
    s_entries = static_cast<LrcEntry *>(psram_alloc(sizeof(LrcEntry) * kMaxLines));
    s_text = static_cast<char *>(psram_alloc(static_cast<size_t>(size) + 1));
    if (!s_raw || !s_entries || !s_text) {
        std::fclose(fp);
        lrc_release();
        ESP_LOGW(TAG, "no memory for lrc");
        return false;
    }
    const size_t got = std::fread(s_raw, 1, static_cast<size_t>(size), fp);
    std::fclose(fp);
    s_raw[got] = '\0';

    // 逐行解析：行首收集全部 [mm:ss.xx] 时间戳，剩余部分为文本
    uint32_t text_len = 0;
    const char *p = reinterpret_cast<const char *>(s_raw);
    bool utf8_bom = got >= 3 && s_raw[0] == 0xEF && s_raw[1] == 0xBB && s_raw[2] == 0xBF;
    if (utf8_bom) p += 3;
    while (*p && s_count < kMaxLines) {
        const char *line_end = std::strchr(p, '\n');
        const char *line_stop = line_end ? line_end : p + std::strlen(p);
        const char *q = p;
        // 收集行首的连续时间戳
        int64_t stamps[8];
        int stamp_n = 0;
        for (;;) {
            while (q < line_stop && is_space(*q)) ++q;
            if (q >= line_stop || *q != '[') break;
            const char *after = nullptr;
            const int64_t ms = parse_time(q + 1, &after);
            if (ms < 0) break;               // 不是时间戳（[ti:xxx] 等），停止收集
            if (stamp_n < static_cast<int>(sizeof(stamps) / sizeof(stamps[0])))
                stamps[stamp_n++] = ms;
            q = after;
        }
        // 剩余部分是文本：去掉行尾 \r 与首尾空格
        const char *txt_end = line_stop;
        while (txt_end > q && (txt_end[-1] == '\r' || is_space(txt_end[-1]))) --txt_end;
        if (stamp_n > 0 && txt_end > q) {
            const uint32_t len = static_cast<uint32_t>(txt_end - q);
            const uint32_t off = text_len;
            std::memcpy(s_text + text_len, q, len);
            text_len += len;
            s_text[text_len++] = '\0';
            for (int i = 0; i < stamp_n; ++i) {
                if (s_count >= kMaxLines) break;
                s_entries[s_count].time_ms = static_cast<uint32_t>(stamps[i]);
                s_entries[s_count].text_off = off;
                ++s_count;
            }
        }
        if (!line_end) break;
        p = line_end + 1;
    }

    if (s_count == 0) {
        lrc_release();
        ESP_LOGW(TAG, "no timed lines in %s", lrc_path);
        return false;
    }
    std::sort(s_entries, s_entries + s_count,
              [](const LrcEntry &a, const LrcEntry &b) { return a.time_ms < b.time_ms; });
    s_ready = true;
    std::snprintf(s_loaded_path, sizeof(s_loaded_path), "%s", audio_path);
    ESP_LOGI(TAG, "loaded %s: %d lines, %u bytes text", lrc_path, s_count,
             static_cast<unsigned>(text_len));
    return true;
}

int music_lrc_count()
{
    return s_count;
}

bool music_lrc_ready()
{
    return s_ready;
}

int music_lrc_index_at(uint32_t position_ms)
{
    if (!s_ready || s_count == 0) return -1;
    // 二分找最后一个 time_ms <= position_ms 的行
    int lo = 0, hi = s_count - 1, ans = -1;
    while (lo <= hi) {
        const int mid = (lo + hi) / 2;
        if (s_entries[mid].time_ms <= position_ms) {
            ans = mid;
            lo = mid + 1;
        } else {
            hi = mid - 1;
        }
    }
    return ans;
}

const char *music_lrc_line(int index)
{
    if (!s_ready || index < 0 || index >= s_count) return nullptr;
    return s_text + s_entries[index].text_off;
}
