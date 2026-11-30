// 音乐播放引擎实现：独立任务边解码边写 I2S，支持播放/暂停/切歌/循环/随机/音量。
#include "music_player.h"

#include "music_store.h"

#include "audio/audio_services_internal.h"
#include "audio_services.h"
#include "battery_runtime_state.h"
#include "codec_bsp.h"

#include "esp_audio_simple_dec.h"
#include "esp_audio_simple_dec_default.h"
#include "esp_audio_dec_reg.h"
#include "decoder/impl/esp_aac_dec.h"
#include "decoder/impl/esp_mp3_dec.h"
#include "simple_dec/impl/esp_m4a_dec.h"
#include "simple_dec/impl/esp_wav_dec.h"

#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_random.h>
#include <esp_timer.h>
#include <nvs.h>

#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>

namespace {

constexpr char TAG[] = "music_player";

constexpr uint32_t kPlayerTaskStack = 12288;
constexpr UBaseType_t kPlayerTaskPriority = 4;
constexpr BaseType_t kPlayerTaskCore = 1;
constexpr int kCmdQueueLen = 12;
constexpr size_t kInChunk = 2048;
constexpr size_t kOutChunk = 16384;
// 后台播放的回收策略：暂停超过这个时长就结束会话，把 codec / I2S /
// 电源锁 / 播放门全部还给系统。暂停时任务仍在写静音喂 DMA，
// 不回收会一直占着扬声器通道，闹钟和游戏都拿不到音频。
constexpr int64_t kPausedIdleReleaseUs = 5 * 60 * 1000 * 1000;

std::mutex s_status_mu;
MusicPlayerStatus s_status = {};
QueueHandle_t s_cmd_queue = nullptr;
TaskHandle_t s_task = nullptr;
bool s_decoders_registered = false;
// 进入暂停的时刻（esp_timer 微秒），0 表示当前不在暂停态。
std::atomic<int64_t> s_paused_since_us{0};

// 设置页改音量的通道：设置页只写这个值，播放任务在下一个解码轮次取走，
// 免得在 UI 线程里直接摸 codec。负数表示没有待应用的改动。
std::atomic<int> s_pending_volume{-1};

// 播放器要等第一次进音乐页才 init，设置页可能在它之前就打开。
// 这里缓存一份落盘音量，init 之前读状态也能看到真实的 6 而不是 0。
std::atomic<int> s_cached_volume{-1};
bool s_status_ready = false;

// 音量落盘。以前每次开机固定回 6，面板两个键又够不着音量，
// 用户调过的值必须记住。
constexpr char kVolumeNvsNamespace[] = "music";
constexpr char kVolumeNvsKey[] = "vol";
constexpr int kDefaultVolume = 6;

int load_saved_volume();

int current_volume()
{
    int cached = s_cached_volume.load(std::memory_order_relaxed);
    if (cached < 0) {
        cached = load_saved_volume();
        s_cached_volume.store(cached, std::memory_order_relaxed);
    }
    return cached;
}

int load_saved_volume()
{
    nvs_handle_t handle = 0;
    if (nvs_open(kVolumeNvsNamespace, NVS_READONLY, &handle) != ESP_OK) {
        return kDefaultVolume;
    }
    uint8_t stored = 0;
    int volume = kDefaultVolume;
    if (nvs_get_u8(handle, kVolumeNvsKey, &stored) == ESP_OK && stored <= 10) {
        volume = stored;
    }
    nvs_close(handle);
    return volume;
}

void save_volume(int volume)
{
    nvs_handle_t handle = 0;
    if (nvs_open(kVolumeNvsNamespace, NVS_READWRITE, &handle) != ESP_OK) {
        ESP_LOGW(TAG, "volume not persisted: nvs open failed");
        return;
    }
    if (nvs_set_u8(handle, kVolumeNvsKey, static_cast<uint8_t>(volume)) == ESP_OK) {
        (void)nvs_commit(handle);
    }
    nvs_close(handle);
}

// ---------- 状态快照 helpers ----------
void status_set_state(MusicPlayState st)
{
    std::lock_guard<std::mutex> lk(s_status_mu);
    s_status.state = st;
    ++s_status.version;
}

void status_refresh_track()
{
    std::lock_guard<std::mutex> lk(s_status_mu);
    const MusicTrack *t = music_store_track(s_status.current);
    if (t) {
        std::snprintf(s_status.title, sizeof(s_status.title), "%s", t->title);
        std::snprintf(s_status.artist, sizeof(s_status.artist), "%s",
                      t->artist[0] ? t->artist : "未知歌手");
        std::snprintf(s_status.album, sizeof(s_status.album), "%s",
                      t->album[0] ? t->album : "未知专辑");
        s_status.duration_ms = t->duration_ms;
    } else {
        s_status.title[0] = '\0';
        s_status.artist[0] = '\0';
        s_status.album[0] = '\0';
        s_status.duration_ms = 0;
    }
    s_status.position_ms = 0;
    ++s_status.version;
}

void status_set_position(uint32_t ms)
{
    std::lock_guard<std::mutex> lk(s_status_mu);
    // 只在秒数变化时 bump version，避免 UI 每帧重绘
    if (ms / 1000 != s_status.position_ms / 1000) ++s_status.version;
    s_status.position_ms = ms;
}

// ---------- 解码器按需注册 ----------
void ensure_decoders()
{
    if (s_decoders_registered) return;
    // mp3/aac 是 frame decoder，simple dec 的 AAC/MP3 类型依赖它们
    esp_mp3_dec_register();
    esp_aac_dec_register();
    // m4a/wav 是容器 simple decoder；m4a 内部复用已注册的 aac frame decoder
    esp_m4a_dec_register();
    esp_wav_dec_register();
    s_decoders_registered = true;
    ESP_LOGI(TAG, "decoders registered: mp3 aac m4a wav");
}

esp_audio_simple_dec_type_t dec_type_of(MusicFormat fmt)
{
    switch (fmt) {
        case MUSIC_FMT_MP3: return ESP_AUDIO_SIMPLE_DEC_TYPE_MP3;
        case MUSIC_FMT_AAC: return ESP_AUDIO_SIMPLE_DEC_TYPE_AAC;
        case MUSIC_FMT_M4A: return ESP_AUDIO_SIMPLE_DEC_TYPE_M4A;
        case MUSIC_FMT_WAV: return ESP_AUDIO_SIMPLE_DEC_TYPE_WAV;
        default: return ESP_AUDIO_SIMPLE_DEC_TYPE_NONE;
    }
}

// AAC / M4A 打开 aac-plus；MP3/WAV 用空配置。
struct DecCfgUnion {
    esp_aac_dec_cfg_t aac;
    esp_m4a_dec_cfg_t m4a;
};

void fill_dec_cfg(esp_audio_simple_dec_cfg_t &cfg, DecCfgUnion &u, MusicFormat fmt)
{
    std::memset(&u, 0, sizeof(u));
    std::memset(&cfg, 0, sizeof(cfg));
    cfg.dec_type = dec_type_of(fmt);
    cfg.use_frame_dec = false;
    if (fmt == MUSIC_FMT_AAC) {
        u.aac.aac_plus_enable = true;
        cfg.dec_cfg = &u.aac;
        cfg.cfg_size = sizeof(u.aac);
    } else if (fmt == MUSIC_FMT_M4A) {
        u.m4a.aac_plus_enable = true;
        cfg.dec_cfg = &u.m4a;
        cfg.cfg_size = sizeof(u.m4a);
    }
}

// 单曲播放结果
enum TrackResult {
    TRACK_END = 0,   // 正常播完
    TRACK_NEXT,
    TRACK_PREV,
    TRACK_STOP,
};

// 播放会话内轮询命令。cmd 为待处理命令，out 写要立即响应的结果。
TrackResult poll_commands(MusicCommand cmd, CodecPort *codec,
                          bool &paused, int &volume)
{
    // 设置页改的音量在这里落地：UI 线程只写 s_pending_volume，
    // codec 句柄始终只由播放任务碰。
    const int pending = s_pending_volume.exchange(-1, std::memory_order_relaxed);
    if (pending >= 0 && pending != volume) {
        volume = pending;
        codec->CodecPort_SetSpeakerVol(volume * 10);
        std::lock_guard<std::mutex> lk(s_status_mu);
        s_status.volume = volume;
        ++s_status.version;
        ESP_LOGI(TAG, "volume %d (settings)", volume);
    }
    switch (cmd) {
        case MUSIC_CMD_TOGGLE_PLAY:
            paused = !paused;
            // 暂停起点由这里维护：后台播放时页面已经退出，没人能帮它计时，
            // 必须记在播放任务自己的状态里才能到点回收。
            s_paused_since_us.store(paused ? esp_timer_get_time() : 0,
                                    std::memory_order_relaxed);
            status_set_state(paused ? MUSIC_PAUSED : MUSIC_PLAYING);
            ESP_LOGI(TAG, "playback %s", paused ? "paused" : "resumed");
            break;
        case MUSIC_CMD_NEXT:
            return TRACK_NEXT;
        case MUSIC_CMD_PREV:
            return TRACK_PREV;
        case MUSIC_CMD_STOP:
            return TRACK_STOP;
        case MUSIC_CMD_VOL_UP:
        case MUSIC_CMD_VOL_DOWN: {
            if (cmd == MUSIC_CMD_VOL_UP) volume = volume >= 10 ? 10 : volume + 1;
            else volume = volume <= 0 ? 0 : volume - 1;
            codec->CodecPort_SetSpeakerVol(volume * 10);
            // 立刻同步到状态快照：界面靠这个值画右侧 10 格音量条，
            // 只在会话结束时写回会导致音量条一直停在旧值。
            {
                std::lock_guard<std::mutex> lk(s_status_mu);
                s_status.volume = volume;
                ++s_status.version;
            }
            ESP_LOGI(TAG, "volume %d", volume);
            break;
        }
        case MUSIC_CMD_LOOP: {
            std::lock_guard<std::mutex> lk(s_status_mu);
            s_status.loop = s_status.loop == MUSIC_LOOP_OFF ? MUSIC_LOOP_ALL
                            : s_status.loop == MUSIC_LOOP_ALL ? MUSIC_LOOP_ONE
                                                              : MUSIC_LOOP_OFF;
            ++s_status.version;
            break;
        }
        case MUSIC_CMD_SHUFFLE: {
            std::lock_guard<std::mutex> lk(s_status_mu);
            s_status.shuffle = !s_status.shuffle;
            ++s_status.version;
            break;
        }
        default:
            break;
    }
    return TRACK_END;
}

TrackResult play_one_track(const MusicTrack *t, CodecPort *codec, bool &paused, int &volume)
{
    FILE *f = fopen(t->path, "rb");
    if (!f) {
        ESP_LOGW(TAG, "open failed: %s", t->path);
        return TRACK_NEXT;
    }

    DecCfgUnion ucfg;
    esp_audio_simple_dec_cfg_t cfg;
    fill_dec_cfg(cfg, ucfg, music_track_format(t));
    esp_audio_simple_dec_handle_t dec = nullptr;
    esp_audio_err_t derr = esp_audio_simple_dec_open(&cfg, &dec);
    if (derr != ESP_AUDIO_ERR_OK) {
        ESP_LOGW(TAG, "dec open failed: %d fmt=%d", (int)derr, (int)music_track_format(t));
        fclose(f);
        return TRACK_NEXT;
    }

    uint8_t *in_buf = (uint8_t *)heap_caps_malloc(kInChunk, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    uint8_t *out_buf = (uint8_t *)heap_caps_malloc(kOutChunk, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    uint8_t *silence = (uint8_t *)heap_caps_calloc(4096, 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!in_buf || !out_buf || !silence) {
        ESP_LOGW(TAG, "decode buffer alloc failed");
        if (in_buf) heap_caps_free(in_buf);
        if (out_buf) heap_caps_free(out_buf);
        if (silence) heap_caps_free(silence);
        esp_audio_simple_dec_close(dec);
        fclose(f);
        return TRACK_STOP;
    }

    TrackResult result = TRACK_END;
    bool speaker_open = false;
    uint32_t sample_rate = 0;
    uint8_t channels = 0;
    uint8_t bits = 16;
    uint64_t pcm_bytes = 0;

    for (;;) {
        MusicCommand cmd;
        while (xQueueReceive(s_cmd_queue, &cmd, 0) == pdTRUE) {
            const TrackResult r = poll_commands(cmd, codec, paused, volume);
            if (r != TRACK_END) { result = r; break; }
        }
        if (result != TRACK_END) break;

        // 后台播放的回收点。页面退出后没有任何 UI 帧会跑，只有播放循环
        // 自己知道「已经暂停多久」，所以收尾条件必须判在这里：
        //   1) 暂停超过 5 分钟 —— 用户多半已经走开，不该继续占着扬声器通道
        //   2) 进入低电量模式 —— 和整点提示音同一套策略，优先保续航
        // 两种情况都走 TRACK_STOP，由 play_session 统一释放 codec/电源锁/播放门。
        if (paused) {
            const int64_t since =
                s_paused_since_us.load(std::memory_order_relaxed);
            if (since != 0 && esp_timer_get_time() - since >= kPausedIdleReleaseUs) {
                ESP_LOGI(TAG, "paused over %d min, releasing audio resources",
                         (int)(kPausedIdleReleaseUs / 60000000));
                result = TRACK_STOP;
                break;
            }
        }
        if (battery_low_mode_load()) {
            ESP_LOGI(TAG, "low battery mode, releasing audio resources");
            result = TRACK_STOP;
            break;
        }

        if (paused) {
            // 暂停时写静音维持 DMA，避免 I2S underrun 噪声
            if (speaker_open) {
                size_t n = 2048 < kOutChunk ? 2048 : kOutChunk;
                if (n > 4096) n = 4096;
                codec->CodecPort_PlayWrite(silence, (int)n);
            }
            vTaskDelay(pdMS_TO_TICKS(30));
            continue;
        }

        const size_t got = fread(in_buf, 1, kInChunk, f);
        if (got == 0) break;  // EOF

        esp_audio_simple_dec_raw_t raw = {};
        raw.buffer = in_buf;
        raw.len = (uint32_t)got;
        raw.eos = (got < kInChunk);

        while (raw.len > 0) {
            esp_audio_simple_dec_out_t out = {};
            out.buffer = out_buf;
            out.len = kOutChunk;
            esp_audio_err_t r = esp_audio_simple_dec_process(dec, &raw, &out);
            if (r == ESP_AUDIO_ERR_BUFF_NOT_ENOUGH) break;  // 缓冲区已足够大，异常
            if (r != ESP_AUDIO_ERR_OK) break;
            if (out.decoded_size) {
                if (!speaker_open) {
                    esp_audio_simple_dec_info_t info = {};
                    if (esp_audio_simple_dec_get_info(dec, &info) == ESP_AUDIO_ERR_OK &&
                        info.sample_rate && info.channel) {
                        sample_rate = info.sample_rate;
                        channels = info.channel > 2 ? 2 : info.channel;
                        bits = info.bits_per_sample ? info.bits_per_sample : 16;
                        // 文件头没时长时用码率估一个
                        std::lock_guard<std::mutex> lk(s_status_mu);
                        if (s_status.duration_ms == 0 && info.bitrate) {
                            s_status.duration_ms =
                                (uint32_t)((uint64_t)t->file_size * 8 * 1000 / info.bitrate);
                            ++s_status.version;
                        }
                    }
                    if (!sample_rate) { sample_rate = 44100; channels = 2; bits = 16; }
                    if (!codec->CodecPort_SetInfo("es8311", 1, (int)sample_rate,
                                                  (int)channels, (int)bits)) {
                        ESP_LOGW(TAG, "speaker open failed sr=%u ch=%u", sample_rate, channels);
                        result = TRACK_STOP;
                        break;
                    }
                    codec->CodecPort_SetSpeakerVol(volume * 10);
                    speaker_open = true;
                    ESP_LOGI(TAG, "playing %s sr=%u ch=%u bits=%u vol=%d",
                             t->title, sample_rate, channels, bits, volume);
                }
                codec->CodecPort_PlayWrite(out_buf, (int)out.decoded_size);
                pcm_bytes += out.decoded_size;
                if (sample_rate && channels && bits) {
                    const uint64_t bytes_per_sec = (uint64_t)sample_rate * channels * (bits / 8);
                    status_set_position((uint32_t)(pcm_bytes * 1000 / bytes_per_sec));
                }
            }
            const uint32_t consumed = raw.consumed ? raw.consumed : raw.len;
            raw.len -= consumed;
            raw.buffer += consumed;
        }
        if (result != TRACK_END) break;
        if (raw.eos) break;
    }

    if (speaker_open) codec->CodecPort_CloseSpeaker();
    esp_audio_simple_dec_close(dec);
    fclose(f);
    heap_caps_free(in_buf);
    heap_caps_free(out_buf);
    heap_caps_free(silence);
    return result;
}

int next_index(int cur)
{
    const int n = music_store_count();
    if (n <= 0) return -1;
    bool shuffle = false;
    {
        std::lock_guard<std::mutex> lk(s_status_mu);
        shuffle = s_status.shuffle;
    }
    if (shuffle && n > 1) {
        int idx = esp_random() % n;
        if (idx == cur) idx = (idx + 1) % n;
        return idx;
    }
    return (cur + 1) % n;
}

int prev_index(int cur)
{
    const int n = music_store_count();
    if (n <= 0) return -1;
    return (cur - 1 + n) % n;
}

void play_session()
{
    if (!audio_try_mark_playing()) {
        ESP_LOGW(TAG, "audio busy, playback skipped");
        status_set_state(MUSIC_STOPPED);
        return;
    }
    CodecPort *codec = audio_prepare_codec_for_playback();
    if (!codec) {
        audio_clear_playing();
        status_set_state(MUSIC_STOPPED);
        return;
    }

    status_set_state(MUSIC_PLAYING);
    bool paused = false;
    s_paused_since_us.store(0, std::memory_order_relaxed);
    int volume = 0;
    {
        std::lock_guard<std::mutex> lk(s_status_mu);
        volume = s_status.volume;
    }

    int idx = 0;
    {
        std::lock_guard<std::mutex> lk(s_status_mu);
        idx = s_status.current;
    }
    if (idx < 0 || idx >= music_store_count()) idx = 0;

    for (;;) {
        {
            std::lock_guard<std::mutex> lk(s_status_mu);
            s_status.current = idx;
        }
        status_refresh_track();
        const MusicTrack *t = music_store_track(idx);
        if (!t) break;

        const TrackResult r = play_one_track(t, codec, paused, volume);
        if (r == TRACK_STOP) break;

        MusicLoopMode loop = MUSIC_LOOP_OFF;
        {
            std::lock_guard<std::mutex> lk(s_status_mu);
            loop = s_status.loop;
        }
        if (r == TRACK_NEXT) {
            idx = next_index(idx);
        } else if (r == TRACK_PREV) {
            idx = prev_index(idx);
        } else {  // TRACK_END
            if (loop == MUSIC_LOOP_ONE) continue;
            const int nidx = next_index(idx);
            // loop off 且顺序播放到末尾（非随机）时停止
            bool shuffle = false;
            {
                std::lock_guard<std::mutex> lk(s_status_mu);
                shuffle = s_status.shuffle;
            }
            if (loop == MUSIC_LOOP_OFF && !shuffle && nidx <= idx) break;
            idx = nidx;
        }
        if (idx < 0) break;
    }

    {
        std::lock_guard<std::mutex> lk(s_status_mu);
        s_status.volume = volume;
    }
    audio_finish_playback();  // 内部释放 codec + 电源锁 + 音频门 + 停播后 park GPIO
    s_paused_since_us.store(0, std::memory_order_relaxed);
    status_set_state(MUSIC_STOPPED);
    ESP_LOGI(TAG, "playback session ended");
}

void player_task(void *)
{
    for (;;) {
        MusicCommand cmd;
        if (xQueueReceive(s_cmd_queue, &cmd, portMAX_DELAY) != pdTRUE) continue;
        bool start = false;
        if (cmd == MUSIC_CMD_PLAY) {
            start = true;
        } else if (cmd == MUSIC_CMD_TOGGLE_PLAY) {
            MusicPlayState st;
            {
                std::lock_guard<std::mutex> lk(s_status_mu);
                st = s_status.state;
            }
            if (st == MUSIC_STOPPED) start = true;
            else {
                // 会话内会处理暂停切换
                xQueueSend(s_cmd_queue, &cmd, 0);
            }
        }
        if (start) play_session();
    }
}

}  // namespace

bool music_player_init()
{
    if (s_task) return true;
    ensure_decoders();
    if (!s_cmd_queue) s_cmd_queue = xQueueCreate(kCmdQueueLen, sizeof(MusicCommand));
    if (!s_cmd_queue) return false;

    {
        std::lock_guard<std::mutex> lk(s_status_mu);
        s_status.state = MUSIC_STOPPED;
        s_status.current = 0;
        s_status.count = music_store_count();
        s_status.loop = MUSIC_LOOP_ALL;
        s_status.shuffle = false;
        s_status.volume = current_volume();
        s_status.position_ms = 0;
        s_status.duration_ms = 0;
        s_status.title[0] = '\0';
        s_status.artist[0] = '\0';
        s_status.album[0] = '\0';
        s_status.version = 0;
    }

    const BaseType_t ok = xTaskCreatePinnedToCore(player_task, "music_play",
                                                  kPlayerTaskStack, nullptr,
                                                  kPlayerTaskPriority, &s_task,
                                                  kPlayerTaskCore);
    if (ok != pdPASS) {
        s_task = nullptr;
        return false;
    }
    // 注册「让位」回调：闹钟/整点报时/游戏抢播放门之前会先 call 它，
    // 让后台音乐主动收尾，避免它们被静音或和音乐抢同一个 CodecPort。
    audio_set_background_yield(music_player_yield_audio);
    {
        std::lock_guard<std::mutex> lk(s_status_mu);
        s_status_ready = true;
    }
    ESP_LOGI(TAG, "player task started");
    return true;
}

bool music_player_command(MusicCommand cmd)
{
    if (!s_cmd_queue) return false;
    return xQueueSend(s_cmd_queue, &cmd, 0) == pdTRUE;
}

void music_player_set_volume(int volume)
{
    if (volume < 0) volume = 0;
    if (volume > 10) volume = 10;
    s_cached_volume.store(volume, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lk(s_status_mu);
        if (s_status.volume == volume) return;
        s_status.volume = volume;
        ++s_status.version;
    }
    // 正在播时由播放任务在下一轮 poll_commands 里应用，没在播就等下次播放读状态。
    s_pending_volume.store(volume, std::memory_order_relaxed);
    save_volume(volume);
    ESP_LOGI(TAG, "volume set to %d", volume);
}

MusicPlayerStatus music_player_status()
{
    std::lock_guard<std::mutex> lk(s_status_mu);
    MusicPlayerStatus st = s_status;
    if (!s_status_ready) {
        // 还没 init（没进过音乐页）：音量取落盘值，别的字段保持零值。
        st.volume = current_volume();
    }
    return st;
}

bool music_player_active()
{
    return s_task != nullptr;
}

bool music_player_session_active()
{
    std::lock_guard<std::mutex> lk(s_status_mu);
    return s_status.state != MUSIC_STOPPED;
}

bool music_player_yield_audio(uint32_t timeout_ms)
{
    {
        std::lock_guard<std::mutex> lk(s_status_mu);
        // 没在播也没在暂停：音频资源本来就在系统手里，直接放行。
        if (s_status.state == MUSIC_STOPPED) return true;
    }
    if (!s_cmd_queue) return true;

    const MusicCommand stop = MUSIC_CMD_STOP;
    if (xQueueSend(s_cmd_queue, &stop, pdMS_TO_TICKS(20)) != pdTRUE) {
        ESP_LOGW(TAG, "yield: command queue full");
        return false;
    }
    // 等播放门真正归还：会话在 audio_finish_playback() 里依次释放 codec、
    // 电源锁和播放门，只看状态位有可能返回得太早，必须盯播放门。
    const TickType_t deadline = xTaskGetTickCount() + pdMS_TO_TICKS(timeout_ms);
    while (is_audio_playing()) {
        if ((int32_t)(xTaskGetTickCount() - deadline) >= 0) {
            ESP_LOGW(TAG, "yield: audio still busy after %u ms", (unsigned)timeout_ms);
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    ESP_LOGI(TAG, "audio yielded to higher priority source");
    return true;
}
