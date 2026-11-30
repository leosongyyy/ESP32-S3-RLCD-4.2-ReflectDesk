// 音乐数据层实现：扫描 /sdcard/music，解析文件名与容器内元数据。
// 具体标签/时长解析在 music_meta.cpp（纯 C++，可主机测试），这里负责目录扫描、
// 文件打开、PSRAM 分配器注入和 tag 缺失时的文件名兜底。
#include "music_store.h"

#include "engine_api.h"  // 门面：SD 挂载由 ROM 模块提供（rom_store_mount）
#include "music_meta.h"

#include <esp_heap_caps.h>
#include <esp_log.h>

#include <dirent.h>
#include <sys/stat.h>
#include <strings.h>

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

constexpr char TAG[] = "music_store";
constexpr const char *kMusicDir = "/sdcard/music";
constexpr int kMaxTracks = 128;

MusicTrack *s_tracks = nullptr;
int s_count = 0;
bool s_ready = false;
char s_diag[96] = "not scanned";

void set_diag(const char *msg)
{
    std::snprintf(s_diag, sizeof(s_diag), "%s", msg);
}

void *psram_alloc(size_t n)
{
    void *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p ? p : std::malloc(n);  // PSRAM 不可用时退回内部 RAM
}

void psram_release(void *p)
{
    heap_caps_free(p);
}

bool has_audio_ext(const char *name)
{
    const char *dot = std::strrchr(name, '.');
    if (!dot) return false;
    // 逐字节比较扩展名，避免 FATFS 中文名编码下 strcasecmp 的区域设置问题
    static const char *const exts[] = {"mp3", "m4a", "aac", "wav", "mp4"};
    char ext[8] = {};
    size_t n = 0;
    for (const char *p = dot + 1; *p && n < sizeof(ext) - 1; ++p) {
        char c = *p;
        if (c >= 'A' && c <= 'Z') c = c - 'A' + 'a';
        ext[n++] = c;
    }
    ext[n] = '\0';
    for (const char *e : exts)
        if (std::strcmp(ext, e) == 0) return true;
    return false;
}

MusicFormat format_of(const char *name)
{
    const char *dot = std::strrchr(name, '.');
    if (!dot) return MUSIC_FMT_NONE;
    if (strcasecmp(dot + 1, "mp3") == 0) return MUSIC_FMT_MP3;
    if (strcasecmp(dot + 1, "m4a") == 0 || strcasecmp(dot + 1, "mp4") == 0) return MUSIC_FMT_M4A;
    if (strcasecmp(dot + 1, "aac") == 0) return MUSIC_FMT_AAC;
    if (strcasecmp(dot + 1, "wav") == 0) return MUSIC_FMT_WAV;
    return MUSIC_FMT_NONE;
}

int meta_format_of(MusicFormat fmt)
{
    switch (fmt) {
        case MUSIC_FMT_MP3: return MUSIC_META_MP3;
        case MUSIC_FMT_M4A: return MUSIC_META_M4A;
        case MUSIC_FMT_AAC: return MUSIC_META_AAC;
        case MUSIC_FMT_WAV: return MUSIC_META_WAV;
        default: return -1;
    }
}

// 按文件头嗅探真实容器，扩展名只作兜底。
// 实际遇到过把 m4a 命名成 .mp3 的文件，扩展名不可信。
MusicFormat sniff_format(FILE *f, const char *name)
{
    uint8_t h[16] = {};
    if (fseek(f, 0, SEEK_SET) != 0) return format_of(name);
    const size_t n = fread(h, 1, sizeof(h), f);
    fseek(f, 0, SEEK_SET);
    if (n < 8) return format_of(name);

    if (std::memcmp(h, "RIFF", 4) == 0 && std::memcmp(h + 8, "WAVE", 4) == 0)
        return MUSIC_FMT_WAV;
    if (std::memcmp(h + 4, "ftyp", 4) == 0) return MUSIC_FMT_M4A;
    if (h[0] == 0xFF && (h[1] & 0xF6) == 0xF0) return MUSIC_FMT_AAC;      // ADTS
    if (h[0] == 0xFF && (h[1] & 0xE0) == 0xE0 && ((h[1] >> 1) & 3) != 0)  // MPEG 音频帧
        return MUSIC_FMT_MP3;

    if (std::memcmp(h, "ID3", 3) == 0) {
        // 有 ID3v2 时跳过标签再看音频帧
        const uint32_t sz = ((uint32_t)(h[6] & 0x7F) << 21) | ((uint32_t)(h[7] & 0x7F) << 14) |
                            ((uint32_t)(h[8] & 0x7F) << 7) | (h[9] & 0x7F);
        uint8_t probe[4] = {};
        if (fseek(f, (long)(10 + sz), SEEK_SET) == 0 && fread(probe, 1, 4, f) == 4) {
            fseek(f, 0, SEEK_SET);
            if (probe[0] == 0xFF && (probe[1] & 0xF6) == 0xF0) return MUSIC_FMT_AAC;
            if (probe[0] == 0xFF && (probe[1] & 0xE0) == 0xE0) return MUSIC_FMT_MP3;
        }
        fseek(f, 0, SEEK_SET);
        return format_of(name);
    }
    return format_of(name);
}

void copy_str(char *dst, size_t cap, const char *src)
{
    if (cap == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    // 带精度的 %.*s：源串更长时按目标容量截断，不会触发告警
    std::snprintf(dst, cap, "%.*s", (int)(cap - 1), src);
}

// 去掉扩展名
void stem_of(char *dst, size_t cap, const char *name)
{
    const char *dot = std::strrchr(name, '.');
    const size_t len = dot ? (size_t)(dot - name) : std::strlen(name);
    const size_t n = len < cap - 1 ? len : cap - 1;
    std::memcpy(dst, name, n);
    dst[n] = '\0';
}

// 标签缺失时的兜底：从文件名拆「歌名-歌手」。
// 常见命名是「歌名-歌手」，也有「歌手 - 歌名」，这里按前者处理，只填空缺字段。
void filename_fallback(MusicTrack &t, const char *name)
{
    char stem[128];
    stem_of(stem, sizeof(stem), name);

    char *sep = nullptr;
    for (char *p = stem; *p; ++p) {
        if (*p == '-' && p > stem) {  // 跳过开头的负号
            sep = p;
            break;
        }
    }
    if (!sep) {
        if (!t.title[0]) copy_str(t.title, sizeof(t.title), stem);
        return;
    }

    char left[128], right[128];
    size_t ln = (size_t)(sep - stem);
    while (ln > 0 && stem[ln - 1] == ' ') --ln;
    std::memcpy(left, stem, ln);
    left[ln] = '\0';
    const char *rp = sep + 1;
    while (*rp == ' ') ++rp;
    copy_str(right, sizeof(right), rp);

    if (!t.title[0] && left[0]) copy_str(t.title, sizeof(t.title), left);
    if (!t.artist[0] && right[0]) copy_str(t.artist, sizeof(t.artist), right);
}

int cmp_track(const void *a, const void *b)
{
    const MusicTrack *ta = (const MusicTrack *)a;
    const MusicTrack *tb = (const MusicTrack *)b;
    return strcasecmp(ta->title, tb->title);
}

}  // namespace

MusicFormat music_track_format(const MusicTrack *track)
{
    if (!track) return MUSIC_FMT_NONE;
    if (track->format != MUSIC_FMT_NONE) return (MusicFormat)track->format;
    return format_of(track->path);
}

int music_store_scan()
{
    s_count = 0;
    s_ready = false;

    music_meta_set_allocator(psram_alloc, psram_release);

    bool mounted = rom_store_mount();
    for (int i = 0; i < 10 && !mounted; ++i) {
        vTaskDelay(pdMS_TO_TICKS(100));
        mounted = rom_store_mount();
    }
    if (!mounted) {
        set_diag("未检测到 TF 卡");
        return 0;
    }

    DIR *d = opendir(kMusicDir);
    if (!d) {
        // 尝试创建目录，方便用户拷歌
        mkdir(kMusicDir, 0775);
        d = opendir(kMusicDir);
        if (!d) {
            set_diag("无法打开 /sdcard/music");
            return 0;
        }
    }

    if (!s_tracks) {
        s_tracks = (MusicTrack *)heap_caps_malloc(sizeof(MusicTrack) * kMaxTracks,
                                                  MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!s_tracks) {
            closedir(d);
            set_diag("歌单内存不足");
            return 0;
        }
    }

    while (auto *e = readdir(d)) {
        if (e->d_name[0] == '.') continue;
        if (!has_audio_ext(e->d_name)) continue;
        if (s_count >= kMaxTracks) break;

        char path[256];
        std::snprintf(path, sizeof(path), "%.200s/%.48s", kMusicDir, e->d_name);
        struct stat st = {};
        if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) continue;

        MusicTrack &t = s_tracks[s_count];
        std::memset(&t, 0, sizeof(t));
        copy_str(t.path, sizeof(t.path), path);
        t.file_size = (uint32_t)st.st_size;

        MusicFormat fmt = format_of(e->d_name);
        FILE *f = fopen(path, "rb");
        if (f) {
            fmt = sniff_format(f, e->d_name);  // 扩展名可能撒谎，按文件头定容器
            const int meta_fmt = meta_format_of(fmt);
            MusicMeta meta = {};
            if (meta_fmt >= 0 && music_meta_parse(f, (long)st.st_size, meta_fmt, &meta)) {
                copy_str(t.title, sizeof(t.title), meta.title);
                copy_str(t.artist, sizeof(t.artist), meta.artist);
                copy_str(t.album, sizeof(t.album), meta.album);
                t.duration_ms = meta.duration_ms;
            }
            fclose(f);
        }
        t.format = (int)fmt;
        if (fmt == MUSIC_FMT_NONE) continue;  // 嗅探后仍不认识，跳过
        // 没有任何标签时用文件名兜底，至少标题不为空
        filename_fallback(t, e->d_name);

        ++s_count;
    }
    closedir(d);

    if (s_count > 1) qsort(s_tracks, s_count, sizeof(MusicTrack), cmp_track);

    s_ready = s_count > 0;
    if (s_count == 0) {
        set_diag("歌单为空，拷 mp3/m4a/aac/wav 到 /sdcard/music");
        return 0;
    }
    set_diag("ok");
    ESP_LOGI(TAG, "scanned %d tracks in %s", s_count, kMusicDir);
    for (int i = 0; i < s_count; ++i) {
        ESP_LOGI(TAG, "  [%d] %s | %s | %s | %us",
                 i, s_tracks[i].title, s_tracks[i].artist, s_tracks[i].album,
                 (unsigned)(s_tracks[i].duration_ms / 1000));
    }
    return s_count;
}

int music_store_count()
{
    return s_count;
}

const MusicTrack *music_store_track(int index)
{
    if (index < 0 || index >= s_count || !s_tracks) return nullptr;
    return &s_tracks[index];
}

bool music_store_ready()
{
    return s_ready;
}

const char *music_store_diag()
{
    return s_diag;
}
