// 语音片段播放实现：扫描 TF 卡上按标签分目录的 PCM 裸流，随机挑一条播出。
//
// 播放走的是和提示音完全相同的一条链路（抢播放门 → 准备 codec → 开扬声器 →
// 写 I2S → 归还），不引入任何新音频通道，也不需要实时流协议。
#include "voice_clip.h"

#include "audio_chime_policy.h"
#include "audio_services.h"
#include "audio_services_internal.h"
#include "battery_runtime_state.h"
#include "chime_runtime_state.h"
#include "codec_bsp.h"
#include "engine_api.h"
#include "ota_runtime_state.h"

#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_random.h>
#include <freertos/FreeRTOS.h>
#include <freertos/idf_additions.h>
#include <freertos/task.h>

#include <atomic>
#include <cstdio>
#include <cstring>

#include <dirent.h>

namespace {

constexpr const char *TAG = "voice_clip";

constexpr const char *kVoiceRoot = "/sdcard/voice";
constexpr const char *kFallbackTag = "default";
constexpr size_t kTagMaxBytes = 16;
constexpr int kMaxClipsPerTag = 8;
constexpr size_t kPathMaxBytes = 96;
// 与火山 TTS 默认输出一致：s16le 单声道 16 kHz。选 16k 而不是卡上提示音的
// 24k，是为了让合成结果能直接落盘，不再多做一次重采样。
constexpr int kVoiceSampleRate = 16000;
constexpr int kChunkFrames = 320;              // 20ms
constexpr int kLeadSilenceFrames = 960;        // 60ms 预热，避开 ES8311 起播爆音
constexpr int kTailSilenceFrames = 640;        // 40ms 收尾，别切断尾音
constexpr int kFadeInFrames = 128;             // 8ms
constexpr int kFadeOutFrames = 288;            // 18ms
constexpr uint32_t kTaskStackBytes = 6144;
// 内部 RAM 兜底栈：AI 页常驻 LVGL + WiFi + 音频缓冲后，内部 RAM 的连续块
// 经常不够 6KB，xTaskCreate 会直接失败（表现为 vclErr=TASK）。所以主路径用
// PSRAM 栈，内部 RAM 只留一个更小的兜底。
constexpr uint32_t kFallbackStackBytes = 3072;
constexpr UBaseType_t kTaskPriority = 4;
constexpr BaseType_t kTaskCore = 1;
constexpr uint32_t kBackgroundYieldTimeoutMs = 800;
// codec 重建的重试节奏：刚被上一个音源 deinit 就立刻 init，I2S 通道会偶发
// 开不出来。三次递增退避，总共约 0.5 秒 —— 比让用户再点一遍划算。
constexpr int kPrepareAttempts = 3;
constexpr uint32_t kPrepareRetryDelayMs = 120;

static_assert(kChunkFrames > 0, "voice chunk must be positive");
static_assert(kTagMaxBytes > 1, "voice tag buffer must hold at least one char");
static_assert(kMaxClipsPerTag > 0, "voice clip list must be non-empty");
static_assert(kTaskPriority > tskIDLE_PRIORITY, "voice task priority must exceed idle");

// 同一时刻只播一条：两条语音叠在一起既听不清，也会互相抢播放门。
std::atomic<bool> s_busy{false};
// 片段路径由调用方写进静态缓冲再传给任务，避免任务栈上放路径。
char s_pending_path[kPathMaxBytes] = {};
// 栈是从 PSRAM 借的，任务自己必须用配对的删除接口还回去。
bool s_task_stack_in_psram = false;
const char *s_last_error = "";
int16_t s_chunk[kChunkFrames] = {};

void set_error(const char *reason)
{
    s_last_error = reason ? reason : "";
}

// 只接受小写字母、数字、下划线和连字符。这条白名单同时挡住路径穿越
// （"../"）和网络侧传入的任意字符串。
bool sanitize_tag(const char *tag, char *out)
{
    if (!tag || !tag[0]) return false;
    size_t n = 0;
    for (const char *p = tag; *p; ++p) {
        const char c = *p;
        const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' ||
                        c == '-';
        if (!ok || n + 1 >= kTagMaxBytes) return false;
        out[n++] = c;
    }
    out[n] = '\0';
    return n > 0;
}

bool ends_with_pcm(const char *name)
{
    const size_t len = std::strlen(name);
    if (len < 5) return false;
    const char *ext = name + len - 4;
    return ext[0] == '.' && (ext[1] == 'p' || ext[1] == 'P') &&
           (ext[2] == 'c' || ext[2] == 'C') && (ext[3] == 'm' || ext[3] == 'M');
}

int collect_clips(const char *tag, char paths[][kPathMaxBytes])
{
    // 目录名是自己拼的，最长 /sdcard/voice + 15 字节标签；d_name 走 FATFS LFN
    // 最多 255 字节，但我们的片段文件名是固定收的英文短名，所以这里用精度
    // 上限截断而不是留一个理论上够大却挡不住编译器的缓冲。
    char dir[kPathMaxBytes];
    std::snprintf(dir, sizeof(dir), "%.*s/%.*s", 32, kVoiceRoot, static_cast<int>(kTagMaxBytes - 1),
                  tag);
    DIR *handle = opendir(dir);
    if (!handle) return 0;
    int count = 0;
    while (count < kMaxClipsPerTag) {
        struct dirent *entry = readdir(handle);
        if (!entry) break;
        if (entry->d_name[0] == '.') continue;
        if (!ends_with_pcm(entry->d_name)) continue;
        std::snprintf(paths[count], kPathMaxBytes, "%.*s/%.*s",
                      static_cast<int>(kPathMaxBytes / 2 - 1), dir,
                      static_cast<int>(kPathMaxBytes / 2 - 1), entry->d_name);
        ++count;
    }
    closedir(handle);
    return count;
}

bool write_silence(CodecPort *codec, int frames)
{
    std::memset(s_chunk, 0, sizeof(s_chunk));
    while (frames > 0) {
        // 静音段比缓冲长，必须分块写：一次 memset 超过 s_chunk 长度会把
        // 旁边的静态区踩掉。
        const int batch = frames < kChunkFrames ? frames : kChunkFrames;
        const int bytes = batch * static_cast<int>(sizeof(int16_t));
        if (codec->CodecPort_PlayWrite(s_chunk, bytes) != ESP_CODEC_DEV_OK) {
            return false;
        }
        frames -= batch;
    }
    return true;
}

// 边读边写。文件是裸 PCM，长度靠 ftell 得到，用来算淡出的位置。
bool stream_file(CodecPort *codec, FILE *file, size_t total_frames)
{
    size_t frame_cursor = 0;
    for (;;) {
        const size_t want = static_cast<size_t>(kChunkFrames);
        const size_t got = fread(s_chunk, sizeof(int16_t), want, file);
        if (got == 0) break;
        for (size_t i = 0; i < got; ++i) {
            const size_t index = frame_cursor + i;
            int32_t sample = s_chunk[i];
            if (index < static_cast<size_t>(kFadeInFrames)) {
                sample = sample * static_cast<int32_t>(index) / kFadeInFrames;
            }
            const size_t left = total_frames > index ? total_frames - index : 0;
            if (left < static_cast<size_t>(kFadeOutFrames)) {
                sample = sample * static_cast<int32_t>(left) / kFadeOutFrames;
            }
            s_chunk[i] = static_cast<int16_t>(sample);
        }
        const int bytes = static_cast<int>(got * sizeof(int16_t));
        if (codec->CodecPort_PlayWrite(s_chunk, bytes) != ESP_CODEC_DEV_OK) {
            set_error("WRITE");
            return false;
        }
        frame_cursor += got;
    }
    return true;
}

void play_one(const char *path)
{
    set_error("");
    FILE *file = std::fopen(path, "rb");
    if (!file) {
        set_error("OPEN");
        s_busy.store(false, std::memory_order_release);
        return;
    }
    const long bytes = [&]() {
        std::fseek(file, 0, SEEK_END);
        const long size = std::ftell(file);
        std::fseek(file, 0, SEEK_SET);
        return size;
    }();
    if (bytes <= 0) {
        std::fclose(file);
        set_error("EMPTY");
        s_busy.store(false, std::memory_order_release);
        return;
    }
    const size_t total_frames = static_cast<size_t>(bytes) / sizeof(int16_t);

    // 后台音乐可能正占着播放门和 codec，先请它收尾让位（和闹钟同一套顺序）。
    (void)audio_yield_background_playback(kBackgroundYieldTimeoutMs);
    if (!audio_try_mark_playing()) {
        std::fclose(file);
        set_error("BUSY");
        s_busy.store(false, std::memory_order_release);
        return;
    }
    CodecPort *codec = audio_prepare_codec_for_playback();
    for (int attempt = 1; !codec && attempt < kPrepareAttempts; ++attempt) {
        // codec 刚被上一个音源释放就立刻重建，I2S 通道偶发开不出来。递增退避
        // 重试比让用户再点一遍划算，代价只是晚 0.1~0.2 秒出声。
        ESP_LOGW(TAG, "codec prepare failed: %s, retry %d/%d",
                 audio_prepare_failure_reason(), attempt, kPrepareAttempts - 1);
        vTaskDelay(pdMS_TO_TICKS(kPrepareRetryDelayMs * static_cast<uint32_t>(attempt)));
        codec = audio_prepare_codec_for_playback();
    }
    if (!codec) {
        // 把失败原因和当时的内存账面一起报上去：codec 初始化失败大多是
        // I2S 通道拿不到内部 RAM，只有看到最大连续块才知道差多少。
        static char diag[64];
        std::snprintf(diag, sizeof(diag), "%s L=%u F=%u",
                      audio_prepare_failure_reason(),
                      static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)),
                      static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)));
        set_error(diag);
        audio_finish_playback();
        std::fclose(file);
        s_busy.store(false, std::memory_order_release);
        return;
    }
    bool done = false;
    do {
        if (!codec->CodecPort_OpenXiaozhiSpeaker(kVoiceSampleRate)) {
            set_error("SPK");
            break;
        }
        codec->CodecPort_SetSpeakerVol(chime_runtime_volume_percent());
        if (!write_silence(codec, kLeadSilenceFrames)) {
            set_error("WRITE");
            break;
        }
        if (!stream_file(codec, file, total_frames)) break;
        if (!write_silence(codec, kTailSilenceFrames)) {
            set_error("WRITE");
            break;
        }
        done = true;
    } while (false);
    codec->CodecPort_CloseSpeaker();
    audio_finish_playback();
    std::fclose(file);
    s_busy.store(false, std::memory_order_release);
    if (done) {
        ESP_LOGI(TAG, "played %s (%u frames)", path, static_cast<unsigned>(total_frames));
    } else {
        ESP_LOGW(TAG, "voice clip failed at %s", s_last_error);
    }
}

void voice_task(void *)
{
    play_one(s_pending_path);
    if (s_task_stack_in_psram) {
        vTaskDeleteWithCaps(nullptr);
    } else {
        vTaskDelete(nullptr);
    }
}

} // namespace

bool voice_clip_play(const char *tag)
{
    set_error("");
    char safe_tag[kTagMaxBytes] = {};
    if (!sanitize_tag(tag, safe_tag)) {
        std::snprintf(safe_tag, sizeof(safe_tag), "%s", kFallbackTag);
    }
    static char paths[kMaxClipsPerTag][kPathMaxBytes];
    int count = collect_clips(safe_tag, paths);
    if (count == 0 && std::strcmp(safe_tag, kFallbackTag) != 0) {
        // 没装这个标签的片段就退回通用回话，别让一次触发彻底安静。
        std::snprintf(safe_tag, sizeof(safe_tag), "%s", kFallbackTag);
        count = collect_clips(safe_tag, paths);
    }
    if (count == 0) {
        // 卡没挂上时先挂一次再扫，第一次触发常常发生在刚开机还没进过音乐页。
        if (!rom_store_mount()) {
            set_error("NOSD");
            return false;
        }
        count = collect_clips(safe_tag, paths);
        if (count == 0) {
            set_error("NOTAG");
            return false;
        }
    }
    bool expected = false;
    if (!s_busy.compare_exchange_strong(expected, true, std::memory_order_acq_rel,
                                        std::memory_order_acquire)) {
        set_error("BUSY");
        return false;
    }
    const int pick = static_cast<int>(esp_random() % static_cast<uint32_t>(count));
    std::snprintf(s_pending_path, sizeof(s_pending_path), "%s", paths[pick]);
    s_task_stack_in_psram = true;
    BaseType_t created = xTaskCreateWithCaps(voice_task, "voice_clip", kTaskStackBytes, nullptr,
                                             kTaskPriority, nullptr, MALLOC_CAP_SPIRAM);
    if (created != pdPASS) {
        // PSRAM 不可用时退回内部 RAM 的小栈（缓冲区都在静态区，栈只要放得下
        // FATFS 的一层调用就够）。
        s_task_stack_in_psram = false;
        created = xTaskCreatePinnedToCore(voice_task, "voice_clip", kFallbackStackBytes, nullptr,
                                          kTaskPriority, nullptr, kTaskCore);
    }
    if (created != pdPASS) {
        set_error("TASK");
        s_busy.store(false, std::memory_order_release);
        return false;
    }
    return true;
}

int voice_clip_available(const char *tag)
{
    char safe_tag[kTagMaxBytes] = {};
    if (!sanitize_tag(tag, safe_tag)) {
        std::snprintf(safe_tag, sizeof(safe_tag), "%s", kFallbackTag);
    }
    static char paths[kMaxClipsPerTag][kPathMaxBytes];
    int count = collect_clips(safe_tag, paths);
    if (count == 0) {
        (void)rom_store_mount();
        count = collect_clips(safe_tag, paths);
    }
    return count;
}

bool voice_clip_busy(void)
{
    return s_busy.load(std::memory_order_acquire);
}

const char *voice_clip_last_error(void)
{
    return s_last_error;
}
