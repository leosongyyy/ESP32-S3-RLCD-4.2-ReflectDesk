// HachimoDock 兼容板服务端：语音长连接（mode 13 握手之后的 RTC 记录层）。
//
// 协议实现参照 HachimoDock（Copyright (C) 2026 Yizheng Wang，非商业个人使用许可）。
// 本文件按其固件的 RTC 记录层改写而来，按许可证要求保留上述声明并标注「已修改」。
//
// A 段范围（本轮）：下行播放（kind 1/4/5/6，含回 kind 5）、双向 KEEPALIVE/CLOSE、
// 激活门闸、会话超时与 busy 位。
// 2026-12-07 补：设备侧固定 500ms 心跳。客户端 RECEIVE_TIMEOUT=2200ms，
// 没有上行音频时全靠这条心跳续命，否则会话在激活后 2.2 秒必被对方判死。
// B 段范围（下一轮）：麦克风采集 + 上行 kind 1（flags=3）+ 半双工门闸 + 结束流程。
// 本轮不做：kind 7 HUD、kind 9 字幕、按住说话（ptt）、mode 20 控制面。
#include "lan_rtc.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <atomic>

#include <esp_codec_dev_types.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/idf_additions.h>
#include <freertos/task.h>
#include <lwip/sockets.h>
#include <mbedtls/gcm.h>
#include <mbedtls/platform_util.h>

#include "audio_services.h"
#include "audio_services_internal.h"
#include "codec_bsp.h"

namespace {

constexpr char kTag[] = "lan_rtc";

// 记录层几何：8 字节头 + 密文 + 16 字节 tag，头本身是 AAD。
constexpr size_t kRecordHeader = 8;
constexpr size_t kTagSize = 16;
constexpr size_t kNonceSize = 12;
constexpr size_t kKeySize = 16;
// 下行最大一条记录只有 644 字节（turn + 640 PCM），没必要留 8KB。
// 收发各一块，尺寸压缩到 4KB / 1KB，避免内部堆不够导致会话刚建就释放。
constexpr size_t kRxBufferBytes = 4096;
constexpr size_t kTxBufferBytes = 1024;
constexpr size_t kMaxPayload = kRxBufferBytes - kRecordHeader - kTagSize;

// 音频：16 kHz / 单声道 / S16LE，640 字节 = 20ms；下行 body = turn u32 + PCM。
constexpr size_t kPcmFrameBytes = 640;
constexpr size_t kAudioBodyBytes = 4 + kPcmFrameBytes;
constexpr int kPcmFrameMs = 20;
constexpr int kSpeakerSampleRate = 16000;

constexpr uint32_t kTaskStack = 8192;       // PSRAM 栈
constexpr uint32_t kFallbackStack = 4096;   // 退回内部 RAM 时的栈
constexpr UBaseType_t kTaskPriority = tskIDLE_PRIORITY + 2;
constexpr int64_t kWriteTimeoutUs = 1500000;       // 单帧写超时 1.5s
constexpr int64_t kDownstreamTimeoutUs = 1500000;  // 1500ms 没有有效下行就自杀
constexpr int64_t kSessionLimitUs = 15LL * 60 * 1000000;  // 15 分钟硬上限

// 心跳：客户端的 realtime_chat/wifi.rs 里 RECEIVE_TIMEOUT = 2200ms，
// 只要 2.2 秒收不到设备任何一条记录，就判「连接已中断」并结束本轮对话。
// 参考固件靠麦克风音频不间断上行天然满足这个条件，我们 A 段没有上行，
// 所以必须自己按固定节拍发 KEEPALIVE，否则会话活不到第一帧语音。
constexpr int64_t kHeartbeatUs = 500000;  // 固定 500ms 一条
constexpr int64_t kPollWaitUs = 200000;   // 单次轮询最多等 200ms，心跳才能准时插进去

// kind 表（只写本轮用得到的）。
constexpr uint8_t kKindAudio = 1;
constexpr uint8_t kKindKeepalive = 2;
constexpr uint8_t kKindClose = 3;
constexpr uint8_t kKindPlayBegin = 4;
constexpr uint8_t kKindPlayEnd = 5;
constexpr uint8_t kKindPlayFlush = 6;
constexpr uint8_t kKindHud = 7;
constexpr uint8_t kKindPttReady = 8;
constexpr uint8_t kKindCaption = 9;  // 语音字幕：接入后填到 AI 页右侧用户气泡

// 方向字节：客户端 → 设备 1，设备 → 客户端 2。
constexpr uint8_t kDirToDevice = 1;
constexpr uint8_t kDirToClient = 2;

std::atomic<bool> s_busy{false};
std::atomic<bool> s_stop{false};
// 最近一次失败的简短原因。没有串口的时候，这条字符串会显示在 AI 页面上，
// 让「为什么没出声」变成一句能读出来的话，而不是靠猜。
char s_last_error[40] = {};
// 任务栈放在 PSRAM 时，删除必须走 vTaskDeleteWithCaps。
bool s_task_caps = false;

void set_last_error(const char *reason)
{
    snprintf(s_last_error, sizeof(s_last_error), "%s", reason);
}

int64_t clock_us()
{
    return esp_timer_get_time();
}

// 带截止时间的阻塞读写（与 lan_board_server.cpp 同款，各自独立不共享状态）。
bool conn_io(int fd, void *buffer, size_t size, bool write, int64_t deadline)
{
    uint8_t *cursor = static_cast<uint8_t *>(buffer);
    while (size) {
        const int64_t remaining = deadline - clock_us();
        if (remaining <= 0) return false;
        struct timeval timeout = {};
        timeout.tv_sec = static_cast<time_t>(remaining / 1000000);
        timeout.tv_usec = static_cast<suseconds_t>(remaining % 1000000);
        fd_set ready;
        FD_ZERO(&ready);
        FD_SET(fd, &ready);
        const int selected =
            select(fd + 1, write ? nullptr : &ready, write ? &ready : nullptr, nullptr, &timeout);
        if (selected < 0 && errno == EINTR) continue;
        if (selected <= 0) return false;
        const int n = write ? send(fd, cursor, size, 0) : recv(fd, cursor, size, 0);
        if (n < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) continue;
        if (n <= 0) return false;
        cursor += n;
        size -= static_cast<size_t>(n);
    }
    return true;
}

// nonce = 'R','T','C',0x01, dir, 0,0,0, seq(u32 BE)；两个方向 seq 各自从 0 递增。
void rtc_nonce(uint8_t dir, uint32_t seq, uint8_t nonce[kNonceSize])
{
    nonce[0] = 'R';
    nonce[1] = 'T';
    nonce[2] = 'C';
    nonce[3] = 0x01;
    nonce[4] = dir;
    nonce[5] = 0;
    nonce[6] = 0;
    nonce[7] = 0;
    nonce[8] = static_cast<uint8_t>(seq >> 24);
    nonce[9] = static_cast<uint8_t>(seq >> 16);
    nonce[10] = static_cast<uint8_t>(seq >> 8);
    nonce[11] = static_cast<uint8_t>(seq);
}

uint32_t read_be32(const uint8_t *p)
{
    return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) | static_cast<uint32_t>(p[3]);
}

void write_be32(uint8_t *p, uint32_t value)
{
    p[0] = static_cast<uint8_t>(value >> 24);
    p[1] = static_cast<uint8_t>(value >> 16);
    p[2] = static_cast<uint8_t>(value >> 8);
    p[3] = static_cast<uint8_t>(value);
}

struct RtcSession {
    int fd = -1;
    mbedtls_gcm_context gcm = {};
    bool gcm_ready = false;
    uint8_t key[kKeySize] = {};
    uint32_t tx_seq = 0;
    uint32_t rx_seq = 0;
    bool activated = false;
    bool playing = false;
    uint32_t turn = 0;
    int64_t next_play_us = 0;
    uint32_t audio_frames = 0;
    uint32_t upstream_frames = 0;
    uint32_t heartbeats = 0;
    // 收发必须分开两块缓冲：心跳随时可能插进半条还没读完的入站记录中间，
    // 共用一块会把对方的密文覆盖掉。
    uint8_t *rxbuf = nullptr;  // 入站单条记录：8B 头 + 密文 + 16B tag
    uint8_t *txbuf = nullptr;  // 出站单条记录，同尺寸
    uint8_t *plain = nullptr;
    size_t rx_have = 0;     // 当前记录已收字节数
    size_t rx_goal = kRecordHeader;  // 当前记录目标总字节数
    size_t rx_payload = 0;  // 头解析出的明文长度
    int64_t last_send_us = 0;
    CodecPort *codec = nullptr;
};

// 下行一条记录：头 + 密文 + tag，头是 AAD，nonce 用 dir=2 与 tx_seq。
bool send_record(RtcSession *s, uint8_t kind, uint8_t flags, const uint8_t *body, size_t len,
                 int64_t deadline)
{
    if (!s->gcm_ready || len > kMaxPayload) return false;
    static const uint8_t kEmpty[1] = {0};
    if (!body || !len) body = kEmpty;
    uint8_t nonce[kNonceSize];
    rtc_nonce(kDirToClient, s->tx_seq, nonce);
    uint8_t *frame = s->txbuf;
    frame[0] = kind;
    frame[1] = flags;
    frame[2] = static_cast<uint8_t>(len >> 8);
    frame[3] = static_cast<uint8_t>(len & 0xff);
    write_be32(frame + 4, s->tx_seq);
    if (mbedtls_gcm_crypt_and_tag(&s->gcm, MBEDTLS_GCM_ENCRYPT, len, nonce, kNonceSize, frame,
                                  kRecordHeader, body, frame + kRecordHeader, kTagSize,
                                  frame + kRecordHeader + len) != 0) {
        return false;
    }
    if (!conn_io(s->fd, frame, kRecordHeader + len + kTagSize, true, deadline)) return false;
    s->tx_seq += 1;
    s->last_send_us = clock_us();
    return true;
}

enum RecordStatus {
    kRecordPending,  // 这一段没凑齐，下次接着读（不是错误）
    kRecordReady,    // 拿到一条完整可解密记录
    kRecordFatal,    // 真断链：对端关闭 / 长度非法 / 解密失败
};

// 增量读一条记录。可以被打断（最多等 wait_us），半条记录的进度留在 session 里，
// 这样心跳才有机会插进来。绝不重试解密失败的帧。
RecordStatus poll_record(RtcSession *s, int64_t wait_us, uint8_t *kind, uint8_t *flags, size_t *len)
{
    const int64_t deadline = clock_us() + wait_us;
    for (;;) {
        const int64_t remaining = deadline - clock_us();
        if (remaining <= 0) return kRecordPending;
        struct timeval timeout = {};
        timeout.tv_sec = static_cast<time_t>(remaining / 1000000);
        timeout.tv_usec = static_cast<suseconds_t>(remaining % 1000000);
        fd_set ready;
        FD_ZERO(&ready);
        FD_SET(s->fd, &ready);
        const int selected = select(s->fd + 1, &ready, nullptr, nullptr, &timeout);
        if (selected < 0 && errno == EINTR) continue;
        if (selected < 0) {
            set_last_error("SEL");
            return kRecordFatal;
        }
        if (selected == 0) return kRecordPending;
        while (s->rx_have < s->rx_goal) {
            const int n = recv(s->fd, s->rxbuf + s->rx_have, s->rx_goal - s->rx_have, 0);
            if (n < 0) {
                if (errno == EINTR) continue;
                if (errno == EAGAIN || errno == EWOULDBLOCK) break;
                set_last_error("RECV");
                return kRecordFatal;
            }
            if (n == 0) {
                set_last_error("EOF");
                return kRecordFatal;  // 对端关闭
            }
            s->rx_have += static_cast<size_t>(n);
        }
        if (s->rx_have < s->rx_goal) continue;  // 还没凑齐，再等一轮
        if (s->rx_goal == kRecordHeader) {
            const size_t payload = (static_cast<size_t>(s->rxbuf[2]) << 8) | s->rxbuf[3];
            if (payload > kMaxPayload) {
                ESP_LOGW(kTag, "record len=%u out of range", static_cast<unsigned>(payload));
                set_last_error("LEN");
                return kRecordFatal;
            }
            s->rx_payload = payload;
            s->rx_goal = kRecordHeader + payload + kTagSize;
            continue;
        }
        uint8_t nonce[kNonceSize];
        rtc_nonce(kDirToDevice, s->rx_seq, nonce);
        if (mbedtls_gcm_auth_decrypt(&s->gcm, s->rx_payload, nonce, kNonceSize, s->rxbuf,
                                     kRecordHeader, s->rxbuf + kRecordHeader + s->rx_payload, kTagSize,
                                     s->rxbuf + kRecordHeader, s->plain) != 0) {
            ESP_LOGW(kTag, "record auth failed seq=%u", static_cast<unsigned>(s->rx_seq));
            set_last_error("AUTH");
            return kRecordFatal;
        }
        *kind = s->rxbuf[0];
        *flags = s->rxbuf[1];
        *len = s->rx_payload;
        s->rx_seq += 1;
        s->rx_have = 0;
        s->rx_goal = kRecordHeader;
        s->rx_payload = 0;
        return kRecordReady;
    }
}

// 打开 16k 扬声器。游戏音频锁死 32000Hz（game_audio.cpp 的 static_assert），两套采样率
// 不能同开，所以先把后台音源让出去再占住播放门。
bool start_playback(RtcSession *s)
{
    (void)audio_yield_background_playback(1500);
    // 播放门是二值的，提示音 / 音乐 / 游戏音频都可能短暂占着它。
    // 抢不到就退避重试，别一上来就判死（上一版正是这么失败的）。
    bool got = false;
    for (int attempt = 0; attempt < 8 && !got; ++attempt) {
        got = audio_try_mark_playing();
        if (!got) vTaskDelay(pdMS_TO_TICKS(150));
    }
    if (!got) {
        ESP_LOGW(kTag, "playback gate busy, rtc audio unavailable");
        set_last_error(is_audio_playing() ? "GATE/HELD" : "GATE");
        return false;
    }
    CodecPort *codec = nullptr;
    for (int attempt = 0; attempt < 3 && !codec; ++attempt) {
        codec = audio_prepare_codec_for_playback();
        if (!codec) {
            ESP_LOGW(kTag, "codec prepare failed (attempt %d)", attempt);
            vTaskDelay(pdMS_TO_TICKS(120));
        }
    }
    if (!codec) {
        snprintf(s_last_error, sizeof(s_last_error), "CODEC/%s", audio_prepare_failure_reason());
        audio_finish_playback();
        return false;
    }
    bool opened = false;
    for (int attempt = 0; attempt < 3 && !opened; ++attempt) {
        opened = codec->CodecPort_OpenXiaozhiSpeaker(kSpeakerSampleRate);
        if (!opened) {
            ESP_LOGW(kTag, "speaker open failed (%d Hz, attempt %d)", kSpeakerSampleRate, attempt);
            vTaskDelay(pdMS_TO_TICKS(120));
        }
    }
    if (!opened) {
        set_last_error("OPEN");
        audio_finish_playback();
        return false;
    }
    s->codec = codec;
    return true;
}

void stop_playback(RtcSession *s)
{
    if (s->codec) {
        s->codec = nullptr;
        audio_finish_playback();
    }
}

// 按 20ms 节拍写一帧 PCM：640 字节正好一帧，写快了会让 codec 缓冲堆积。
bool play_pcm(RtcSession *s, const uint8_t *pcm, size_t len)
{
    if (!s->codec) return false;
    const int64_t now = clock_us();
    if (s->next_play_us > now) {
        const int64_t wait_ms = (s->next_play_us - now + 999) / 1000;
        if (wait_ms > 0) vTaskDelay(pdMS_TO_TICKS(wait_ms));
    } else {
        s->next_play_us = now;
    }
    s->next_play_us += kPcmFrameMs * 1000;
    const int ret =
        s->codec->CodecPort_PlayWrite(const_cast<uint8_t *>(pcm), static_cast<int>(len));
    if (ret != ESP_CODEC_DEV_OK) {
        ESP_LOGW(kTag, "codec write failed: %d", ret);
        return false;
    }
    s->audio_frames += 1;
    if (s->audio_frames % 250 == 0) {
        ESP_LOGI(kTag, "playing frames=%u turn=%u", static_cast<unsigned>(s->audio_frames),
                 static_cast<unsigned>(s->turn));
    }
    return true;
}

void rtc_release(RtcSession *s, bool send_close)
{
    if (s->gcm_ready && send_close) {
        (void)send_record(s, kKindClose, 0, nullptr, 0, clock_us() + kWriteTimeoutUs);
    }
    stop_playback(s);
    if (s->gcm_ready) {
        mbedtls_gcm_free(&s->gcm);
        s->gcm_ready = false;
    }
    mbedtls_platform_zeroize(s->key, sizeof(s->key));
    if (s->rxbuf) heap_caps_free(s->rxbuf);
    if (s->txbuf) heap_caps_free(s->txbuf);
    if (s->plain) heap_caps_free(s->plain);
    if (s->fd >= 0) close(s->fd);
    ESP_LOGI(kTag, "session closed (tx=%u rx=%u hb=%u audio=%u up=%u)",
             static_cast<unsigned>(s->tx_seq), static_cast<unsigned>(s->rx_seq),
             static_cast<unsigned>(s->heartbeats), static_cast<unsigned>(s->audio_frames),
             static_cast<unsigned>(s->upstream_frames));
    heap_caps_free(s);
    s_busy.store(false, std::memory_order_release);
}

// 处理一条已解密的记录；返回 false = 断链。
bool handle_record(RtcSession *s, uint8_t kind, uint8_t flags, size_t len)
{
    if (!s->activated) {
        // 激活门闸：客户端收到 mode 6 的 rtcKey（bit2=0）后第一帧就发 KEEPALIVE。
        // 激活前只认 kind 7（忽略）、2（激活）、3（关闭），其它一律断链。
        if (kind == kKindKeepalive) {
            s->activated = true;
            // TODO(B段)：这里开麦克风（CodecPort_OpenXiaozhiMic）+ 启动上行采集。
            ESP_LOGI(kTag, "activated (keepalive)");
            return send_record(s, kKindKeepalive, 0, nullptr, 0, clock_us() + kWriteTimeoutUs);
        }
        if (kind == kKindHud) return true;
        if (kind == kKindClose) return false;
        ESP_LOGW(kTag, "record kind=%u before activation, drop link", static_cast<unsigned>(kind));
        return false;
    }

    switch (kind) {
        case kKindKeepalive:
        case kKindHud:
        case kKindPttReady:
        case kKindCaption:  // 本轮不上报 rtcKey bit2 / 不开 ptt，收到就忽略
            return true;
        case kKindClose:
            return false;
        case kKindAudio: {  // 下行语音：body = turn u32 + 640 字节 PCM，直接按节拍播
            if (len != kAudioBodyBytes) {
                ESP_LOGW(kTag, "downlink audio len=%u", static_cast<unsigned>(len));
                return false;
            }
            s->turn = read_be32(s->plain);
            return play_pcm(s, s->plain + 4, kPcmFrameBytes);
        }
        case kKindPlayBegin:  // 4：开始一轮播放
            if (len != 4) return false;
            s->turn = read_be32(s->plain);
            s->playing = true;
            s->next_play_us = 0;
            ESP_LOGI(kTag, "play begin turn=%u", static_cast<unsigned>(s->turn));
            return true;
        case kKindPlayEnd: {  // 5：这一轮说完，回一条 kind 5 表示设备侧播完
            if (len != 4) return false;
            uint8_t body[4];
            write_be32(body, read_be32(s->plain));
            s->playing = false;
            ESP_LOGI(kTag, "play end turn=%u", static_cast<unsigned>(read_be32(s->plain)));
            return send_record(s, kKindPlayEnd, 0, body, sizeof(body), clock_us() + kWriteTimeoutUs);
        }
        case kKindPlayFlush:  // 6：冲刷未播内容
            if (len != 4) return false;
            // 我们是同步直写 codec，没有待播队列可冲；只把本轮标记结束。
            s->playing = false;
            ESP_LOGI(kTag, "play flush turn=%u", static_cast<unsigned>(read_be32(s->plain)));
            return true;
        default:
            ESP_LOGW(kTag, "unknown kind=%u flags=%u", static_cast<unsigned>(kind),
                     static_cast<unsigned>(flags));
            return false;
    }
}

void rtc_task(void *arg)
{
    RtcSession *s = static_cast<RtcSession *>(arg);
    const int one = 1;
    setsockopt(s->fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));

    s->rxbuf = static_cast<uint8_t *>(
        heap_caps_malloc(kRxBufferBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    s->txbuf = static_cast<uint8_t *>(
        heap_caps_malloc(kTxBufferBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    s->plain = static_cast<uint8_t *>(
        heap_caps_malloc(kMaxPayload + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!s->rxbuf) s->rxbuf = static_cast<uint8_t *>(heap_caps_malloc(kRxBufferBytes, MALLOC_CAP_8BIT));
    if (!s->txbuf) s->txbuf = static_cast<uint8_t *>(heap_caps_malloc(kTxBufferBytes, MALLOC_CAP_8BIT));
    if (!s->plain) s->plain = static_cast<uint8_t *>(heap_caps_malloc(kMaxPayload + 1, MALLOC_CAP_8BIT));
    if (!s->rxbuf || !s->txbuf || !s->plain) {
        ESP_LOGE(kTag, "record buffers alloc failed");
        snprintf(s_last_error, sizeof(s_last_error), "ALLOC i%uK p%uK",
                 static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
                 static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
        rtc_release(s, false);
        if (s_task_caps) vTaskDeleteWithCaps(nullptr); else vTaskDelete(nullptr);
        return;
    }

    mbedtls_gcm_init(&s->gcm);
    if (mbedtls_gcm_setkey(&s->gcm, MBEDTLS_CIPHER_ID_AES, s->key, 128) != 0) {
        ESP_LOGE(kTag, "gcm key setup failed");
        set_last_error("GCM");
        rtc_release(s, false);
        if (s_task_caps) vTaskDeleteWithCaps(nullptr); else vTaskDelete(nullptr);
        return;
    }
    s->gcm_ready = true;
    ESP_LOGI(kTag, "session up");

    // 语音会独占 codec：先让后台音乐让位、再按 16k 打开喇叭。
    // AEC 未实现，暂用半双工规避回声（B 段做上行时生效）；ES7210 有硬件回声消除
    // 能力（channel_mask 0x03 已启用），后续可放开成全双工。
    const bool audio_ok = start_playback(s);
    if (!audio_ok) {
        // 具体原因（GATE / CODEC / OPEN）已经由 start_playback 写进 s_last_error，
        // 这里绝对不能再覆盖成泛化的 "SPK"，否则等于把线索抹掉。
        ESP_LOGW(kTag, "no speaker, session runs without audio (%s)", s_last_error);
    } else {
        set_last_error("");
    }

    const int64_t started = clock_us();
    int64_t last_activity = started;
    s->last_send_us = started;
    for (;;) {
        if (s_stop.load(std::memory_order_acquire)) {
            ESP_LOGI(kTag, "stop requested");
            set_last_error("STOP");
            break;
        }
        int64_t now = clock_us();
        if (now - started > kSessionLimitUs) {
            ESP_LOGI(kTag, "session limit reached");
            set_last_error("LIMIT");
            break;
        }
        if (now - last_activity > kDownstreamTimeoutUs) {
            ESP_LOGW(kTag, "downlink idle timeout");
            set_last_error("IDLE");
            break;
        }
        // 心跳必须无条件按节拍发，不能只在「读不到东西」时才发：
        // 客户端推 PCM 时每 20ms 一条记录，我们一直在读，但一个字节也没往外写，
        // 它那边的 2.2 秒接收超时照样会到点，照样判死。
        if (now - s->last_send_us >= kHeartbeatUs) {
            if (!send_record(s, kKindKeepalive, 0, nullptr, 0, now + kWriteTimeoutUs)) {
                ESP_LOGW(kTag, "heartbeat send failed");
                set_last_error("HB");
                break;
            }
            s->heartbeats += 1;
            if (s->heartbeats == 1 || s->heartbeats % 20 == 0) {
                ESP_LOGI(kTag, "heartbeat #%u (rx=%u audio=%u)",
                         static_cast<unsigned>(s->heartbeats), static_cast<unsigned>(s->rx_seq),
                         static_cast<unsigned>(s->audio_frames));
            }
        }
        uint8_t kind = 0;
        uint8_t flags = 0;
        size_t len = 0;
        const RecordStatus status = poll_record(s, kPollWaitUs, &kind, &flags, &len);
        if (status == kRecordFatal) {
            ESP_LOGW(kTag, "record read failed");
            break;
        }
        if (status == kRecordReady) {
            last_activity = clock_us();
            if (!handle_record(s, kind, flags, len)) {
                ESP_LOGW(kTag, "record kind=%u ended session", static_cast<unsigned>(kind));
                if (!s_last_error[0]) set_last_error("KIND");
                break;
            }
        }
    }

    rtc_release(s, true);
    if (s_task_caps) vTaskDeleteWithCaps(nullptr); else vTaskDelete(nullptr);
}

}  // namespace

bool lan_rtc_busy(void)
{
    return s_busy.load(std::memory_order_acquire);
}

const char *lan_rtc_last_error(void)
{
    return s_last_error;
}

void lan_rtc_request_stop(void)
{
    s_stop.store(true, std::memory_order_release);
}

bool lan_rtc_start(int fd, const uint8_t key[16])
{
    if (!key) return false;
    if (s_busy.exchange(true, std::memory_order_acq_rel)) {
        ESP_LOGW(kTag, "rtc session already running, reject");
        set_last_error("BUSY");
        return false;
    }
    s_stop.store(false, std::memory_order_release);
    RtcSession *session = static_cast<RtcSession *>(
        heap_caps_calloc(1, sizeof(RtcSession), MALLOC_CAP_8BIT));
    if (!session) {
        ESP_LOGE(kTag, "session alloc failed");
        set_last_error("ALLOC");
        s_busy.store(false, std::memory_order_release);
        return false;
    }
    session->fd = fd;
    memcpy(session->key, key, kKeySize);
    // heap_caps_calloc 只清零，不跑默认成员初始化：rx_goal 不显式赋值就是 0，
    // 读帧逻辑会以为「已经读完一条记录」，拿空明文去解密，第一条必然 AUTH。
    session->rx_have = 0;
    session->rx_goal = kRecordHeader;
    session->rx_payload = 0;
    // 建任务时内部 RAM 已被 LCD / 音频占用，8KB 栈经常分不出来（真机上就是这里失败）。
    // 优先把栈放进 PSRAM；实在不行再退回内部 RAM，用更小的 4KB 栈。
    s_task_caps = xTaskCreateWithCaps(rtc_task, "lan_rtc", kTaskStack, session, kTaskPriority,
                                      nullptr, MALLOC_CAP_SPIRAM) == pdPASS;
    if (!s_task_caps &&
        xTaskCreate(rtc_task, "lan_rtc", kFallbackStack, session, kTaskPriority, nullptr) != pdPASS) {
        ESP_LOGE(kTag, "rtc task create failed");
        snprintf(s_last_error, sizeof(s_last_error), "TASK i%uK p%uK",
                 static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
                 static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
        mbedtls_platform_zeroize(session->key, sizeof(session->key));
        heap_caps_free(session);
        s_busy.store(false, std::memory_order_release);
        return false;
    }
    return true;
}
