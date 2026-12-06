// HachimoDock 兼容板服务端（局域网「被识别 / 配对 / 读状态」段）。
//
// 协议实现参照 HachimoDock（Copyright (C) 2026 Yizheng Wang，非商业个人使用许可）。
// 本文件是在其固件 pet_p4_lan.c / pet_p4_lan_context.h 基础上裁剪改写而来，
// 只保留 UDP 发现、TCP 首包 nonce 交换、AES-128-GCM 分帧、SRP-6a 配对、
// 设备状态查询与 mode 2 文字快照；按键 / 语音 / OTA 等分支已全部移除。
// 按许可证要求保留上述声明并标注「已修改」，请勿删除。
//
// 为什么是 .cpp：本工程的数据层头文件面向 C++ 编写（wifi_radio_services.h 的
// 默认参数、power_services.h 的 [[nodiscard]]、app_event_group.h 的
// inline constexpr 常量），C 编译单元无法包含，也无法按 C 名字链接。
#include "lan_board_server.h"

#include "app_event_group.h"
#include "app_metadata.h"
#include "ai_status_store.h"
#include "lan_board_message.h"
#include "lan_rtc.h"
#include "power_services.h"
#include "ui_task_notify.h"
#include "voice_clip.h"
#include "wifi_radio_services.h"
#include "wifi_radio_state.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <atomic>

#include "cJSON.h"
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_mac.h>
#include <esp_netif.h>
#include <esp_random.h>
#include <esp_srp.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <lwip/sockets.h>
#include <mbedtls/bignum.h>
#include <mbedtls/cipher.h>
#include <mbedtls/gcm.h>
#include <mbedtls/md.h>
#include <mbedtls/platform_util.h>
#include <mbedtls/sha512.h>
#include <nvs.h>

namespace {

constexpr char kTag[] = "lan_board";
constexpr char kDomain[] = "P4LAN1";
// mode 13 准入通过后派生媒体密钥的标签：HMAC(pair_key, 标签|cn|sn|body)。
constexpr char kRtcLabel[] = "P4LAN-RTC-v1";
constexpr uint8_t kRtcAdmit = 0x01;
constexpr char kPairingIdentity[] = "Hachimodock";
// PC 端把口令拼成 "Hachimodock" + ":" + 本常量；注意不是 4 位 PIN。
constexpr char kPairingContext[] = "Hachimodock-auto-v1";
constexpr char kDiscoveryPrefix[] = "HACHI-DISCOVER-1 ";
constexpr char kNvsNamespace[] = "p4_agent_lan";
constexpr char kNvsKey[] = "key";

constexpr uint16_t kLanPort = 29461;
constexpr uint16_t kDiscoveryPort = 29462;
constexpr size_t kMaxBody = 16384;
constexpr size_t kStatusMax = 576;
constexpr size_t kKeySize = 16;
constexpr size_t kTagSize = 16;
constexpr size_t kNonceSize = 16;
constexpr size_t kHeaderSize = 3;
constexpr size_t kSrpPublicBytes = 384;
constexpr size_t kSrpProofBytes = 64;
constexpr size_t kSrpSaltBytes = 16;
constexpr int64_t kSrpDeadlineUs = 8000000;  // 配对上限 8s，比客户端的 10s 先放弃
constexpr int64_t kIoDeadlineUs = 1800000;   // 单次连接 1.8s，比客户端 2.2s 先放弃
constexpr uint32_t kIdleDelayMs = 200;
constexpr uint32_t kStepDelayMs = 40;
constexpr uint32_t kRetryDelayMs = 2000;
constexpr uint32_t kWifiConnectTimeoutMs = 20000;
constexpr uint32_t kTaskStack = 8192;

std::atomic<bool> s_enabled{false};
std::atomic<bool> s_running{false};
std::atomic<bool> s_ready{false};
bool s_paired = false;                 // 仅由本任务改写
uint8_t s_key[kKeySize] = {};
char s_board_id[16] = {};              // p4- + 12 位小写 hex，共 15 字符
char s_boot_id[17] = {};               // 16 位小写 hex
int s_udp = -1;
int s_tcp = -1;
uint8_t *s_rx = nullptr;               // 收帧 / 发帧缓冲：kMaxBody + kTagSize
uint8_t *s_plain = nullptr;            // 明文 / 待加密 JSON：kMaxBody + 1
SemaphoreHandle_t s_start_lock = nullptr;
TaskHandle_t s_task = nullptr;

int64_t clock_us()
{
    return esp_timer_get_time();
}

// 带截止时间的阻塞读写；超时返回 false，调用方直接断开。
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

// 发现请求校验：前缀 + 恰好 32 位小写 hex，返回 nonce 指针供原样回显。
const char *discovery_nonce(const char *data, size_t size)
{
    const size_t prefix = sizeof(kDiscoveryPrefix) - 1;
    if (!data || size != prefix + 32 || memcmp(data, kDiscoveryPrefix, prefix) != 0) return nullptr;
    for (size_t i = prefix; i < size; ++i) {
        if (!((data[i] >= '0' && data[i] <= '9') || (data[i] >= 'a' && data[i] <= 'f'))) {
            return nullptr;
        }
    }
    return data + prefix;
}

// ---------------------------------------------------------------------------
// 绑定密钥持久化（命名空间与键名沿用 HachimoDock 的语义）
// ---------------------------------------------------------------------------
bool store_key(const uint8_t *key)
{
    nvs_handle_t handle = 0;
    if (nvs_open(kNvsNamespace, NVS_READWRITE, &handle) != ESP_OK) return false;
    esp_err_t result = key ? nvs_set_blob(handle, kNvsKey, key, kKeySize)
                           : nvs_erase_key(handle, kNvsKey);
    if (!key && result == ESP_ERR_NVS_NOT_FOUND) result = ESP_OK;
    if (result == ESP_OK) result = nvs_commit(handle);
    nvs_close(handle);
    return result == ESP_OK;
}

bool load_key()
{
    nvs_handle_t handle = 0;
    if (nvs_open(kNvsNamespace, NVS_READONLY, &handle) != ESP_OK) {
        s_paired = false;
        return false;
    }
    size_t size = sizeof(s_key);
    const esp_err_t result = nvs_get_blob(handle, kNvsKey, s_key, &size);
    nvs_close(handle);
    s_paired = result == ESP_OK && size == kKeySize;
    return s_paired;
}

// ---------------------------------------------------------------------------
// SRP-6a 服务端
// ---------------------------------------------------------------------------
// RFC 5054 Appendix A 的 3072 位群（与 ESP_NG_3072 / PC 端 SRP_PRIME 同一群）。
const uint8_t kSrpPrime[kSrpPublicBytes] = {
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xc9, 0x0f, 0xda, 0xa2, 0x21, 0x68, 0xc2, 0x34,
    0xc4, 0xc6, 0x62, 0x8b, 0x80, 0xdc, 0x1c, 0xd1, 0x29, 0x02, 0x4e, 0x08, 0x8a, 0x67, 0xcc, 0x74,
    0x02, 0x0b, 0xbe, 0xa6, 0x3b, 0x13, 0x9b, 0x22, 0x51, 0x4a, 0x08, 0x79, 0x8e, 0x34, 0x04, 0xdd,
    0xef, 0x95, 0x19, 0xb3, 0xcd, 0x3a, 0x43, 0x1b, 0x30, 0x2b, 0x0a, 0x6d, 0xf2, 0x5f, 0x14, 0x37,
    0x4f, 0xe1, 0x35, 0x6d, 0x6d, 0x51, 0xc2, 0x45, 0xe4, 0x85, 0xb5, 0x76, 0x62, 0x5e, 0x7e, 0xc6,
    0xf4, 0x4c, 0x42, 0xe9, 0xa6, 0x37, 0xed, 0x6b, 0x0b, 0xff, 0x5c, 0xb6, 0xf4, 0x06, 0xb7, 0xed,
    0xee, 0x38, 0x6b, 0xfb, 0x5a, 0x89, 0x9f, 0xa5, 0xae, 0x9f, 0x24, 0x11, 0x7c, 0x4b, 0x1f, 0xe6,
    0x49, 0x28, 0x66, 0x51, 0xec, 0xe4, 0x5b, 0x3d, 0xc2, 0x00, 0x7c, 0xb8, 0xa1, 0x63, 0xbf, 0x05,
    0x98, 0xda, 0x48, 0x36, 0x1c, 0x55, 0xd3, 0x9a, 0x69, 0x16, 0x3f, 0xa8, 0xfd, 0x24, 0xcf, 0x5f,
    0x83, 0x65, 0x5d, 0x23, 0xdc, 0xa3, 0xad, 0x96, 0x1c, 0x62, 0xf3, 0x56, 0x20, 0x85, 0x52, 0xbb,
    0x9e, 0xd5, 0x29, 0x07, 0x70, 0x96, 0x96, 0x6d, 0x67, 0x0c, 0x35, 0x4e, 0x4a, 0xbc, 0x98, 0x04,
    0xf1, 0x74, 0x6c, 0x08, 0xca, 0x18, 0x21, 0x7c, 0x32, 0x90, 0x5e, 0x46, 0x2e, 0x36, 0xce, 0x3b,
    0xe3, 0x9e, 0x77, 0x2c, 0x18, 0x0e, 0x86, 0x03, 0x9b, 0x27, 0x83, 0xa2, 0xec, 0x07, 0xa2, 0x8f,
    0xb5, 0xc5, 0x5d, 0xf0, 0x6f, 0x4c, 0x52, 0xc9, 0xde, 0x2b, 0xcb, 0xf6, 0x95, 0x58, 0x17, 0x18,
    0x39, 0x95, 0x49, 0x7c, 0xea, 0x95, 0x6a, 0xe5, 0x15, 0xd2, 0x26, 0x18, 0x98, 0xfa, 0x05, 0x10,
    0x15, 0x72, 0x8e, 0x5a, 0x8a, 0xaa, 0xc4, 0x2d, 0xad, 0x33, 0x17, 0x0d, 0x04, 0x50, 0x7a, 0x33,
    0xa8, 0x55, 0x21, 0xab, 0xdf, 0x1c, 0xba, 0x64, 0xec, 0xfb, 0x85, 0x04, 0x58, 0xdb, 0xef, 0x0a,
    0x8a, 0xea, 0x71, 0x57, 0x5d, 0x06, 0x0c, 0x7d, 0xb3, 0x97, 0x0f, 0x85, 0xa6, 0xe1, 0xe4, 0xc7,
    0xab, 0xf5, 0xae, 0x8c, 0xdb, 0x09, 0x33, 0xd7, 0x1e, 0x8c, 0x94, 0xe0, 0x4a, 0x25, 0x61, 0x9d,
    0xce, 0xe3, 0xd2, 0x26, 0x1a, 0xd2, 0xee, 0x6b, 0xf1, 0x2f, 0xfa, 0x06, 0xd9, 0x8a, 0x08, 0x64,
    0xd8, 0x76, 0x02, 0x73, 0x3e, 0xc8, 0x6a, 0x64, 0x52, 0x1f, 0x2b, 0x18, 0x17, 0x7b, 0x20, 0x0c,
    0xbb, 0xe1, 0x17, 0x57, 0x7a, 0x61, 0x5d, 0x6c, 0x77, 0x09, 0x88, 0xc0, 0xba, 0xd9, 0x46, 0xe2,
    0x08, 0xe2, 0x4f, 0xa0, 0x74, 0xe5, 0xab, 0x31, 0x43, 0xdb, 0x5b, 0xfc, 0xe0, 0xfd, 0x10, 0x8e,
    0x4b, 0x82, 0xd1, 0x20, 0xa9, 0x3a, 0xd2, 0xca, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
};

// IDF 的 esp_srp_gen_salt_verifier 会把随机 salt 的前导零剥掉，却仍按请求长度
// 参与证明计算，长度一变 M1 必然算错。这里自己定长生成 salt 与 verifier，
// 与 HachimoDock 固件的处理保持一致。
bool set_pair_verifier(esp_srp_handle_t *srp, const char *context, uint8_t salt[kSrpSaltBytes])
{
    char password[64];
    const int password_len = snprintf(password, sizeof(password), "%s:%s", kPairingIdentity, context);
    if (password_len <= 0 || static_cast<size_t>(password_len) >= sizeof(password)) return false;

    uint8_t input[kSrpSaltBytes + kSrpProofBytes];
    uint8_t hash[kSrpProofBytes];
    uint8_t verifier[kSrpPublicBytes];
    esp_fill_random(salt, kSrpSaltBytes);
    memcpy(input, salt, kSrpSaltBytes);

    mbedtls_mpi n;
    mbedtls_mpi g;
    mbedtls_mpi x;
    mbedtls_mpi v;
    mbedtls_mpi_init(&n);
    mbedtls_mpi_init(&g);
    mbedtls_mpi_init(&x);
    mbedtls_mpi_init(&v);
    const bool ok =
        mbedtls_sha512(reinterpret_cast<const unsigned char *>(password),
                       static_cast<size_t>(password_len), input + kSrpSaltBytes, 0) == 0 &&
        mbedtls_sha512(input, sizeof(input), hash, 0) == 0 &&
        mbedtls_mpi_read_binary(&n, kSrpPrime, sizeof(kSrpPrime)) == 0 &&
        mbedtls_mpi_lset(&g, 5) == 0 &&
        mbedtls_mpi_read_binary(&x, hash, sizeof(hash)) == 0 &&
        mbedtls_mpi_exp_mod(&v, &g, &x, &n, nullptr) == 0 &&
        mbedtls_mpi_write_binary(&v, verifier, sizeof(verifier)) == 0 &&
        esp_srp_set_salt_verifier(srp, reinterpret_cast<const char *>(salt), kSrpSaltBytes,
                                  reinterpret_cast<const char *>(verifier),
                                  sizeof(verifier)) == ESP_OK;
    mbedtls_mpi_free(&v);
    mbedtls_mpi_free(&x);
    mbedtls_mpi_free(&g);
    mbedtls_mpi_free(&n);
    mbedtls_platform_zeroize(verifier, sizeof(verifier));
    mbedtls_platform_zeroize(password, sizeof(password));
    mbedtls_platform_zeroize(input, sizeof(input));
    mbedtls_platform_zeroize(hash, sizeof(hash));
    return ok;
}

// 一次自动配对：A → salt + len + B → M1 → 落盘 → M2。
// 先把密钥写进 NVS 再回 M2：丢包后客户端会用只读 PROBE 重试，而不是重配对。
void pair_unconfigured(int fd, uint8_t *public_a, const uint8_t *transcript, size_t transcript_len)
{
    const int64_t deadline = clock_us() + kSrpDeadlineUs;
    if (!conn_io(fd, public_a, kSrpPublicBytes, false, deadline)) return;
    // 客户端保证 A < 2^3071：首字节最高位为 0，且不可能是 0/1 这种小值。
    unsigned prefix = 0;
    for (unsigned i = 0; i + 1 < kSrpPublicBytes; ++i) prefix |= public_a[i];
    if ((public_a[0] & 0x80) || (!prefix && public_a[kSrpPublicBytes - 1] < 2)) {
        ESP_LOGW(kTag, "pairing rejected: bad A");
        return;
    }
    if (s_paired) {
        ESP_LOGW(kTag, "pairing rejected: already paired");
        return;
    }

    ESP_LOGI(kTag, "pairing start");
    esp_srp_handle_t *srp = esp_srp_init(ESP_NG_3072);
    char *public_b = nullptr;
    char *secret = nullptr;
    uint8_t salt[kSrpSaltBytes];
    int public_b_len = 0;
    uint16_t secret_len = 0;
    uint8_t proof[kSrpProofBytes];
    uint8_t response[kSrpProofBytes];
    uint8_t master[32];

    bool ok = srp && set_pair_verifier(srp, kPairingContext, salt) &&
              esp_srp_srv_pubkey_from_salt_verifier(srp, &public_b, &public_b_len) == ESP_OK;
    if (ok && (public_b_len <= 0 || public_b_len > static_cast<int>(kSrpPublicBytes))) ok = false;

    if (ok) {
        // B 按实际长度（无前导零）发送：PC 端要求首字节非 0，并自行补零到
        // 384 字节再算 u / M1；esp_srp 内部同样按 len_n - len_B 补零，
        // 所以两边哈希输入一致。千万别在这里手动补零后再发，PC 会直接丢包。
        const uint8_t length[] = {static_cast<uint8_t>(public_b_len >> 8),
                                  static_cast<uint8_t>(public_b_len)};
        ok = conn_io(fd, salt, kSrpSaltBytes, true, deadline) &&
             conn_io(fd, const_cast<uint8_t *>(length), sizeof(length), true, deadline) &&
             conn_io(fd, public_b, static_cast<size_t>(public_b_len), true, deadline) &&
             esp_srp_get_session_key(srp, reinterpret_cast<char *>(public_a), kSrpPublicBytes,
                                     &secret, &secret_len) == ESP_OK &&
             secret_len == kSrpProofBytes &&
             conn_io(fd, proof, sizeof(proof), false, deadline) &&
             esp_srp_exchange_proofs(srp, const_cast<char *>(kPairingIdentity),
                                     sizeof(kPairingIdentity) - 1, reinterpret_cast<char *>(proof),
                                     reinterpret_cast<char *>(response)) == ESP_OK &&
             mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256),
                             reinterpret_cast<const unsigned char *>(secret), secret_len,
                             transcript, transcript_len, master) == 0;
    }
    if (ok) {
        if (store_key(master)) {
            memcpy(s_key, master, kKeySize);
            s_paired = true;
            ESP_LOGI(kTag, "pairing ok, key stored");
        } else {
            ESP_LOGE(kTag, "pairing failed: nvs write");
            ok = false;
        }
    } else if (srp) {
        ESP_LOGW(kTag, "pairing failed: srp exchange");
    }
    if (ok) conn_io(fd, response, sizeof(response), true, deadline);

    if (secret) mbedtls_platform_zeroize(secret, secret_len);
    if (srp) esp_srp_free(srp);
    mbedtls_platform_zeroize(master, sizeof(master));
    mbedtls_platform_zeroize(proof, sizeof(proof));
    mbedtls_platform_zeroize(response, sizeof(response));
}

// ---------------------------------------------------------------------------
// 回复封包
// ---------------------------------------------------------------------------
// 常规回复：[len u16 大端] + 密文 + 16 字节 tag，AAD = header || len。
bool send_sealed(int fd, mbedtls_gcm_context *gcm, const uint8_t *header, uint8_t *plain,
                 size_t length, int64_t deadline)
{
    if (length > kMaxBody) return false;
    uint8_t *cipher = s_rx;
    const uint8_t nonce[12] = {1};
    const uint8_t aad[5] = {header[0], header[1], header[2], static_cast<uint8_t>(length >> 8),
                            static_cast<uint8_t>(length & 0xff)};
    const bool sealed =
        mbedtls_gcm_crypt_and_tag(gcm, MBEDTLS_GCM_ENCRYPT, length, nonce, sizeof(nonce), aad,
                                  sizeof(aad), plain, cipher + 2, kTagSize,
                                  cipher + 2 + length) == 0;
    mbedtls_platform_zeroize(plain, length);
    memcpy(cipher, aad + 3, 2);
    return sealed && conn_io(fd, cipher, 2 + length + kTagSize, true, deadline);
}

// mode 0（PROBE）与 mode 2（SNAPSHOT）的回复没有 2 字节长度前缀，只有 16 字节
// tag —— 这一处和常规回复不同，弄反客户端会一直停在「未取得可验证的认证回执」。
bool send_empty_ack(int fd, mbedtls_gcm_context *gcm, const uint8_t *header, int64_t deadline)
{
    uint8_t *cipher = s_rx;
    const uint8_t nonce[12] = {1};
    if (mbedtls_gcm_crypt_and_tag(gcm, MBEDTLS_GCM_ENCRYPT, 0, nonce, sizeof(nonce), header,
                                  kHeaderSize, s_plain, cipher, kTagSize, cipher) != 0) {
        return false;
    }
    return conn_io(fd, cipher, kTagSize, true, deadline);
}

// ---------------------------------------------------------------------------
// mode 2（SNAPSHOT）：校验信封 → 抽出文字 → 交给 UI 任务渲染
// ---------------------------------------------------------------------------
// 以下常量与语义对齐 HachimoDock 固件：pet_p4_lan.c valid_source/valid_snapshot
// 与 pet_p4_protocol.c 的 handle_state_topic/handle_speech。
constexpr size_t kAgentMax = 64;           // PET_P4_AGENT_MAX
constexpr int kSessionQueueMax = 8;        // PET_P4_SESSION_QUEUE_MAX
constexpr size_t kSnapshotJsonDepth = 8;   // 与固件调用点传入的 max_depth 一致

// 逐字节扫描 JSON 文本：拒绝 NUL、字符串里的原始控制字符、\u0000 转义和超过
// 指定层数的容器。cJSON 解析是递归的，这一关是 8KB 任务栈的护栏。
bool json_depth_ok(const uint8_t *data, size_t length, size_t max_depth)
{
    bool quoted = false;
    size_t depth = 0;
    for (size_t i = 0; i < length;) {
        const unsigned c = data[i];
        if (!quoted) {
            if (!c) return false;
            if (c == '"') {
                quoted = true;
                i += 1;
                continue;
            }
            if (c == '{' || c == '[') {
                if (depth == max_depth) return false;
                depth += 1;
                i += 1;
                continue;
            }
            if (c == '}' || c == ']') {
                if (!depth) return false;
                depth -= 1;
                i += 1;
                continue;
            }
            i += 1;
            continue;
        }
        if (c < 0x20) return false;
        if (c == '"') {
            quoted = false;
            i += 1;
            continue;
        }
        if (c != '\\') {
            i += 1;
            continue;
        }
        if (length - i < 2) return false;
        if (data[i + 1] == 'u') {
            if (length - i < 6) return false;
            unsigned scalar = 0;
            for (size_t k = 0; k < 4; ++k) {
                const unsigned digit = data[i + 2 + k];
                unsigned value = 0;
                if (digit >= '0' && digit <= '9') value = digit - '0';
                else if (digit >= 'a' && digit <= 'f') value = digit - 'a' + 10;
                else if (digit >= 'A' && digit <= 'F') value = digit - 'A' + 10;
                else return false;
                scalar = (scalar << 4) | value;
            }
            if (!scalar) return false;  // \u0000 会在字符串里截断，直接拒
            i += 6;
            continue;
        }
        i += 2;
    }
    return !quoted && !depth;
}

bool valid_source(const cJSON *value)
{
    if (!cJSON_IsString(value) || !value->valuestring || !value->valuestring[0]) return false;
    const char *s = value->valuestring;
    if (strlen(s) >= kAgentMax) return false;
    for (; *s; ++s) {
        if (!((*s >= 'a' && *s <= 'z') || (*s >= '0' && *s <= '9') || *s == '-')) return false;
    }
    return true;
}

// 信封白名单：source 必填，status/sessions/speech/textPixels 可选，
// 出现任何其他键（或重复键，cJSON 会保留成两个成员）就整帧丢弃。
bool valid_snapshot(const cJSON *root)
{
    if (!cJSON_IsObject(root)) return false;
    const cJSON *source = cJSON_GetObjectItemCaseSensitive(root, "source");
    const cJSON *status = cJSON_GetObjectItemCaseSensitive(root, "status");
    const cJSON *sessions = cJSON_GetObjectItemCaseSensitive(root, "sessions");
    const cJSON *speech = cJSON_GetObjectItemCaseSensitive(root, "speech");
    const cJSON *pixels = cJSON_GetObjectItemCaseSensitive(root, "textPixels");
    const bool masks_only = cJSON_IsObject(pixels) &&
                            cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(pixels, "bodyMasks"));
    if (!valid_source(source) || (!status && !sessions && !speech && !masks_only) ||
        (status && !cJSON_IsObject(status)) || (speech && !cJSON_IsObject(speech))) {
        return false;
    }
    if (sessions) {
        const cJSON *agent = cJSON_GetObjectItemCaseSensitive(sessions, "agentId");
        const cJSON *rows = cJSON_GetObjectItemCaseSensitive(sessions, "sessions");
        if (!cJSON_IsObject(sessions) || !cJSON_IsString(agent) || !agent->valuestring ||
            strcmp(agent->valuestring, source->valuestring) != 0 || !cJSON_IsArray(rows) ||
            cJSON_GetArraySize(rows) > kSessionQueueMax) {
            return false;
        }
    }
    const int expected = 1 + (status != nullptr) + (sessions != nullptr) + (speech != nullptr) +
                         (pixels != nullptr);
    return (!pixels || cJSON_IsObject(pixels) || cJSON_IsFalse(pixels)) &&
           cJSON_GetArraySize(root) == expected;
}

const char *json_string(const cJSON *object, const char *key)
{
    const cJSON *item = object ? cJSON_GetObjectItemCaseSensitive(object, key) : nullptr;
    return cJSON_IsString(item) && item->valuestring ? item->valuestring : "";
}

const char *json_first_string(const cJSON *object, const char *const *keys, size_t count)
{
    for (size_t i = 0; i < count; ++i) {
        const char *value = json_string(object, keys[i]);
        if (value[0]) return value;
    }
    return "";
}

// 按码点拷贝：只在完整字符边界处截断，绝不切出半个汉字。
void copy_utf8(char *dst, size_t capacity, const char *source)
{
    if (!dst || capacity < 2) return;
    size_t out = 0;
    dst[0] = '\0';
    const auto *p = reinterpret_cast<const unsigned char *>(source);
    while (p && *p) {
        size_t length = 1;
        if (*p < 0x80) length = 1;
        else if ((*p & 0xE0) == 0xC0) length = 2;
        else if ((*p & 0xF0) == 0xE0) length = 3;
        else if ((*p & 0xF8) == 0xF0) length = 4;
        if (out + length >= capacity) break;
        memcpy(dst + out, p, length);
        out += length;
        p += length;
        dst[out] = '\0';
    }
}

// 解析 + 校验 + 抽文字 + 发布快照。返回 false 表示整帧无效（调用方不回执，
// 与固件一致：只有 ok 才发认证回执）。
bool apply_snapshot(const uint8_t *text, size_t size)
{
    if (!size || size > kMaxBody) return false;
    if (!json_depth_ok(text, size, kSnapshotJsonDepth)) return false;
    cJSON *root = cJSON_ParseWithLengthOpts(reinterpret_cast<const char *>(text), size + 1, nullptr, true);
    if (!root) return false;

    LanBoardMessage message = {};
    const bool ok = valid_snapshot(root);
    if (ok) {
        const cJSON *status = cJSON_GetObjectItemCaseSensitive(root, "status");
        const cJSON *speech = cJSON_GetObjectItemCaseSensitive(root, "speech");
        copy_utf8(message.source, sizeof(message.source), json_string(root, "source"));
        if (status) {
            // 固件 handle_state_topic：state / statusText；项目标题取 sessionTitle|title
            // （「跟随 Agent」那条报文把项目标题放在 status 里，lan_agent.rs:1291 同源），
            // displayTitle 放在最后兜底：它是跟随报文里那句话的另一个落点，
            // 少这一个键，跟随流程顶部就没标题可显示。这句话归顶部状态行，不进气泡。
            static const char *const kSessionTitles[] = {"sessionTitle", "title", "displayTitle"};
            static const char *const kStatusBodies[] = {"displayContent"};
            copy_utf8(message.state, sizeof(message.state), json_string(status, "state"));
            copy_utf8(message.status_text, sizeof(message.status_text),
                      json_string(status, "statusText"));
            copy_utf8(message.session_title, sizeof(message.session_title),
                      json_first_string(status, kSessionTitles, 3));
            copy_utf8(message.body, sizeof(message.body),
                      json_first_string(status, kStatusBodies, 1));
        }
        if (speech) {
            // 固件 handle_speech：AI 回复标题 displayTitle|sessionName|title|agent，
            // 正文 displayContent|text|message。标题只进 title（气泡侧），
            // 不再写 session_title，避免顶部和气泡显示同一句话。
            static const char *const kSpeechTitles[] = {"displayTitle", "sessionName", "title",
                                                        "agent"};
            static const char *const kSpeechBodies[] = {"displayContent", "text", "message"};
            const char *title = json_first_string(speech, kSpeechTitles, 4);
            if (title[0]) copy_utf8(message.title, sizeof(message.title), title);
            copy_utf8(message.body, sizeof(message.body),
                      json_first_string(speech, kSpeechBodies, 3));
            if (!message.session_title[0]) {
                copy_utf8(message.session_title, sizeof(message.session_title),
                          json_string(speech, "sessionTitle"));
            }
            const char *state = json_string(speech, "status");
            if (state[0]) copy_utf8(message.state, sizeof(message.state), state);
            const char *status_text = json_string(speech, "statusText");
            if (status_text[0]) copy_utf8(message.status_text, sizeof(message.status_text), status_text);
        }
    }
    cJSON_Delete(root);
    if (!ok) return false;
    if (!message.state[0]) copy_utf8(message.state, sizeof(message.state), "idle");
    lan_board_message_publish(&message);
    ESP_LOGI(kTag, "snapshot src=%s state=%s session=%u title=%u body=%u", message.source,
             message.state, static_cast<unsigned>(strlen(message.session_title)),
             static_cast<unsigned>(strlen(message.title)),
             static_cast<unsigned>(strlen(message.body)));
    return true;
}

// mode 6：PC 端的 6 个必填字段没有 serde 默认值，缺一个整条状态就解析失败。
bool send_device_status(int fd, mbedtls_gcm_context *gcm, const uint8_t *header, int64_t deadline)
{
    const EventBits_t bits = app_event_group_get_bits();
    const bool wifi = (bits & kWifiConnectedBit) != 0;
    const bool synced = (bits & kTimeSyncedBit) != 0;
    // 本段没有可上报的 HTTPS 统计与面板 / 组件能力，一律给 0 / false。
    // rtcKey = 0b01：bit0 按键邮箱可用，bit1（USB 抢占）必须为 0，
    // 否则 PC 会永久拒绝对这块板子做按键投递。bit2（HUD）本轮不上报，
    // 客户端才会在首帧后立刻发 KEEPALIVE 触发激活。
    char status_url[96] = {};
    if (!ai_status_get_url(status_url, sizeof(status_url))) {
        snprintf(status_url, sizeof(status_url), "http://192.168.31.91:8791/status");
    }
    const int length = snprintf(
        reinterpret_cast<char *>(s_plain), kMaxBody + 1,
        "{\"firmware\":\"%s\",\"boardDeviceId\":\"%s\",\"bootId\":\"%s\","
        "\"wifiConnected\":%s,\"clockSynchronized\":%s,"
        "\"httpsSuccesses\":%u,\"httpsFailures\":%u,"
        "\"trustedVolume\":false,\"controlTrusted\":true,"
        "\"ops\":false,\"wd\":false,\"ptt\":false,\"ac\":0,\"pf\":false,"
        "\"rebootSupported\":false,\"wirelessOta\":false,"
        "\"wirelessRealtime\":true,\"wirelessRealtimeBusy\":%s,\"rtcKey\":1,"
        // 诊断字段：客户端 serde 不开 deny_unknown_fields，多余键会被忽略。
        // 没有串口抓日志时，这是唯一能远程读到 RTC 失败原因的口子。
        "\"rtcErr\":\"%s\","
        // 语音片段（mode 30）的失败原因走同一个口子：受理是即时的，真正
        // 播放失败的现场在这里，反馈的 ok=1 之后还得再读一次这个字段。
        "\"vclErr\":\"%s\",\"vclBusy\":%s,\"statusUrl\":\"%s\"}",
        APP_VERSION, s_board_id, s_boot_id, wifi ? "true" : "false", synced ? "true" : "false",
        0u, 0u, lan_rtc_busy() ? "true" : "false", lan_rtc_last_error(),
        voice_clip_last_error(), voice_clip_busy() ? "true" : "false", status_url);
    if (length <= 0 || static_cast<size_t>(length) > kStatusMax) {
        ESP_LOGE(kTag, "status encode failed (%d)", length);
        return false;
    }
    ESP_LOGI(kTag, "status reply %d bytes (wifi=%d sync=%d)", length, (int)wifi, (int)synced);
    return send_sealed(fd, gcm, header, s_plain, static_cast<size_t>(length), deadline);
}

// mode 13 准入通过后派生媒体密钥：
//   K_rtc = HMAC-SHA256(pair_key, "P4LAN-RTC-v1" || client_nonce16 || server_nonce16 || body)[..16]
// body 参与派生，所以必须逐字节用握手时收到的原样 16 字节 bootId。
bool derive_rtc_key(uint8_t out[kKeySize], const uint8_t *client_nonce,
                    const uint8_t *server_nonce, const uint8_t *body, size_t body_len)
{
    uint8_t transcript[sizeof(kRtcLabel) - 1 + 2 * kNonceSize + 20] = {};
    size_t cursor = 0;
    memcpy(transcript, kRtcLabel, sizeof(kRtcLabel) - 1);
    cursor += sizeof(kRtcLabel) - 1;
    memcpy(transcript + cursor, client_nonce, kNonceSize);
    cursor += kNonceSize;
    memcpy(transcript + cursor, server_nonce, kNonceSize);
    cursor += kNonceSize;
    memcpy(transcript + cursor, body, body_len);
    cursor += body_len;
    uint8_t digest[32] = {};
    const bool ok =
        mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), s_key, sizeof(s_key),
                        transcript, cursor, digest) == 0;
    if (ok) memcpy(out, digest, kKeySize);
    mbedtls_platform_zeroize(digest, sizeof(digest));
    mbedtls_platform_zeroize(transcript, sizeof(transcript));
    return ok;
}

// ---------------------------------------------------------------------------
// 单条连接：16B 客户端 nonce → 16B 服务端 nonce → 一帧请求 → 一帧回复
// ---------------------------------------------------------------------------
// handed_off 置 true 表示 fd 被 lan_rtc 任务接管，调用方不能再 close。
void handle_peer(int fd, bool *handed_off)
{
    if (handed_off) *handed_off = false;
    const int64_t deadline = clock_us() + kIoDeadlineUs;
    uint8_t transcript[sizeof(kDomain) - 1 + 2 * kNonceSize] = {};
    memcpy(transcript, kDomain, sizeof(kDomain) - 1);
    uint8_t *client_nonce = transcript + sizeof(kDomain) - 1;
    uint8_t *server_nonce = client_nonce + kNonceSize;
    uint8_t header[kHeaderSize];

    if (!conn_io(fd, client_nonce, kNonceSize, false, deadline)) return;
    esp_fill_random(server_nonce, kNonceSize);
    if (!conn_io(fd, server_nonce, kNonceSize, true, deadline)) return;
    if (!conn_io(fd, header, sizeof(header), false, deadline)) return;

    const unsigned mode = header[0];
    const size_t size = (static_cast<size_t>(header[1]) << 8) | header[2];
    ESP_LOGI(kTag, "frame mode=%u len=%u", mode, static_cast<unsigned>(size));

    if (mode == 5) {
        if (size == kSrpPublicBytes) pair_unconfigured(fd, s_rx, transcript, sizeof(transcript));
        else ESP_LOGW(kTag, "mode 5 with unexpected len=%u", static_cast<unsigned>(size));
        return;
    }
    switch (mode) {
        case 0:  // PROBE：空 body
            if (size) return;
            break;
        case 2:  // SNAPSHOT：非空 JSON，上限 kMaxBody
            if (!size || size > kMaxBody) return;
            break;
        case 6:  // DEVICE_STATUS：空 body 或 [1]
            if (size > 1) return;
            break;
        case 13:  // RTC 握手：16 字节 bootId；20 字节 = 按住说话，本轮不收
            if (size != 16 && size != 20) return;
            break;
        case 30:  // VOICE：body 是标签串，如 "done"、"ack"
            if (!size || size > 16) return;
            break;
        case 31:  // SET_STATUS_URL：body 是 PC 状态服务地址，如 http://192.168.1.7:8791/status
            if (!size || size > 96) return;
            break;
        default:  // 其余 mode 属后续段（按键 / 语音 / OTA），未实现即断开
            ESP_LOGW(kTag, "unsupported mode %u", mode);
            return;
    }
    if (!conn_io(fd, s_rx, size + kTagSize, false, deadline)) return;

    if (!s_paired) {
        ESP_LOGW(kTag, "frame before pairing, dropped");
        return;
    }

    uint8_t master[kKeySize];
    memcpy(master, s_key, sizeof(master));
    uint8_t digest[32];
    const uint8_t nonce[12] = {0};
    mbedtls_gcm_context gcm;
    mbedtls_gcm_init(&gcm);
    const bool ok =
        mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), master, sizeof(master),
                        transcript, sizeof(transcript), digest) == 0 &&
        mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, digest, 128) == 0 &&
        mbedtls_gcm_auth_decrypt(&gcm, size, nonce, sizeof(nonce), header, sizeof(header),
                                 s_rx + size, kTagSize, s_rx, s_plain) == 0;
    mbedtls_platform_zeroize(digest, sizeof(digest));
    if (!ok) {
        ESP_LOGW(kTag, "frame auth failed mode=%u", mode);
        mbedtls_gcm_free(&gcm);
        mbedtls_platform_zeroize(master, sizeof(master));
        return;
    }
    s_plain[size] = 0;

    if (mode == 0) {
        if (!send_empty_ack(fd, &gcm, header, deadline)) ESP_LOGW(kTag, "probe ack failed");
    } else if (mode == 2) {
        // 信封不合法就不回执（客户端会当这次下发失败），和固件 ok 语义一致。
        if (!apply_snapshot(s_plain, size)) {
            ESP_LOGW(kTag, "snapshot rejected (%u bytes)",
                     static_cast<unsigned>(size));
        } else {
            // 快照已落到 UI 快照结构里，叫醒 UI 任务立刻重画一帧。
            notify_ui_task();
            if (!send_empty_ack(fd, &gcm, header, deadline)) {
                ESP_LOGW(kTag, "snapshot ack failed");
            }
        }
    } else if (mode == 13) {
        // 语音长连接准入：回执是 2 字节长度 + 1 字节密文 + tag（AAD 5 字节），
        // 明文 0x01 = 准入、0x00 = 拒绝。客户端最多等 2200ms。
        bool admit = false;
        uint8_t media_key[kKeySize] = {};
        if (size != 16) {
            ESP_LOGW(kTag, "rtc handshake rejected: ptt not supported (len=%u)",
                     static_cast<unsigned>(size));
        } else if (memcmp(s_plain, s_boot_id, 16) != 0) {
            ESP_LOGW(kTag, "rtc handshake rejected: boot id mismatch");
        } else if (lan_rtc_busy()) {
            ESP_LOGW(kTag, "rtc handshake rejected: busy");
        } else if (!derive_rtc_key(media_key, client_nonce, server_nonce, s_plain, size)) {
            ESP_LOGW(kTag, "rtc key derive failed");
        } else {
            admit = true;
        }
        s_plain[0] = admit ? kRtcAdmit : 0x00;
        if (!send_sealed(fd, &gcm, header, s_plain, 1, deadline)) {
            ESP_LOGW(kTag, "rtc handshake reply failed");
        } else if (admit) {
            // fd 从这里开始归 lan_rtc 任务，本函数绝不能再 close。
            if (handed_off && lan_rtc_start(fd, media_key)) {
                *handed_off = true;
                ESP_LOGI(kTag, "rtc session admitted");
            } else {
                ESP_LOGW(kTag, "rtc task start failed");
            }
        }
        mbedtls_platform_zeroize(media_key, sizeof(media_key));
    } else if (mode == 30) {
        // 语音片段触发：body 是标签串，设备按标签随机挑一条卡上的片段播出去。
        // 这里只负责受理，不等播完 —— 一条语音两三秒，等它会把客户端的
        // 单帧请求超时拖爆。回执带 ok / err / clips，err 是桥唯一能看到的
        // 设备侧失败原因（屏幕之外的第二个取证通道）。
        const char *tag = reinterpret_cast<const char *>(s_plain);
        const bool started = voice_clip_play(tag);
        char reply[128];
        const int length = snprintf(reply, sizeof(reply), "{\"ok\":%d,\"err\":\"%s\",\"clips\":%d}",
                                    started ? 1 : 0, voice_clip_last_error(),
                                    voice_clip_available(tag));
        if (length <= 0 ||
            !send_sealed(fd, &gcm, header, reinterpret_cast<uint8_t *>(reply),
                         static_cast<size_t>(length), deadline)) {
            ESP_LOGW(kTag, "voice clip reply failed");
        }
    } else if (mode == 31) {
        // 设置 PC 状态服务地址：出厂默认 IP 一旦被 DHCP 换掉，AI 页整页就
        // 变「未连接」。这里让桥把本机当前地址写进 NVS，省得重新烧固件。
        const char *url = reinterpret_cast<const char *>(s_plain);
        const bool saved = ai_status_set_url(url);
        char reply[160];
        char current[96] = {};
        (void)ai_status_get_url(current, sizeof(current));
        const int length = snprintf(reply, sizeof(reply),
                                    "{\"ok\":%d,\"url\":\"%s\"}", saved ? 1 : 0, current);
        if (length <= 0 ||
            !send_sealed(fd, &gcm, header, reinterpret_cast<uint8_t *>(reply),
                         static_cast<size_t>(length), deadline)) {
            ESP_LOGW(kTag, "status url reply failed");
        }
    } else if (!send_device_status(fd, &gcm, header, deadline)) {
        ESP_LOGW(kTag, "status reply failed");
    }

    mbedtls_gcm_free(&gcm);
    mbedtls_platform_zeroize(master, sizeof(master));
}

// ---------------------------------------------------------------------------
// 生命周期：射频 + 端口
// ---------------------------------------------------------------------------
void close_sockets()
{
    if (s_udp >= 0) {
        close(s_udp);
        s_udp = -1;
    }
    if (s_tcp >= 0) {
        close(s_tcp);
        s_tcp = -1;
    }
}

void tear_down(const char *reason)
{
    // 语音会话活得比这条 TCP 连接久，必须一起收掉，否则 codec 与 busy 位会漏。
    lan_rtc_request_stop();
    close_sockets();
    if (!s_running) return;
    s_running = false;
    release_network_awake_lock();
    // 交还给网络任务收口：此刻已不持唤醒锁，射频可以真正关掉。
    request_wifi_radio_stop_when_idle();
    ESP_LOGI(kTag, "server down (%s)", reason);
}

bool open_sockets()
{
    s_udp = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s_udp >= 0) {
        struct sockaddr_in local = {};
        local.sin_family = AF_INET;
        local.sin_port = htons(kDiscoveryPort);
        local.sin_addr.s_addr = htonl(INADDR_ANY);
        if (bind(s_udp, reinterpret_cast<struct sockaddr *>(&local), sizeof(local)) != 0 ||
            fcntl(s_udp, F_SETFL, O_NONBLOCK) < 0) {
            ESP_LOGW(kTag, "udp bind failed: %d", errno);
            close(s_udp);
            s_udp = -1;
        }
    }
    s_tcp = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s_tcp >= 0) {
        struct sockaddr_in local = {};
        local.sin_family = AF_INET;
        local.sin_port = htons(kLanPort);
        local.sin_addr.s_addr = htonl(INADDR_ANY);
        const int reuse = 1;
        setsockopt(s_tcp, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
        if (bind(s_tcp, reinterpret_cast<struct sockaddr *>(&local), sizeof(local)) != 0 ||
            listen(s_tcp, 2) != 0 || fcntl(s_tcp, F_SETFL, O_NONBLOCK) < 0) {
            ESP_LOGW(kTag, "tcp listen failed: %d", errno);
            close(s_tcp);
            s_tcp = -1;
        }
    }
    if (s_udp < 0 || s_tcp < 0) {
        close_sockets();
        return false;
    }
    return true;
}

bool station_has_ip()
{
    esp_netif_t *sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    esp_netif_ip_info_t info = {};
    if (sta) esp_netif_get_ip_info(sta, &info);
    return info.ip.addr != 0;
}

bool bring_up()
{
    // 本服务要求射频常开：持住网络唤醒锁，网络任务的 idle 停机请求会被推迟，
    // 其它页面也照常按需使用射频，只是不会被真的关掉。
    if (!acquire_network_awake_lock()) {
        ESP_LOGW(kTag, "network awake lock unavailable");
        return false;
    }
    if (!s_enabled.load()) {
        release_network_awake_lock();
        return false;
    }
    if (!wifi_radio_on_load()) {
        if (!start_wifi_radio(false)) {
            ESP_LOGW(kTag, "wifi radio start failed");
            release_network_awake_lock();
            request_wifi_radio_stop_when_idle();
            return false;
        }
    } else if (!station_has_ip()) {
        // 射频已被别的路径打开（典型是配网热点 APSTA）：绝不能再走一次
        // start_wifi_radio，否则会把模式切成 STA 并拆掉配网热点。
        // 这里只被动等 STA 拿到 IP，下一轮再看。
        ESP_LOGI(kTag, "radio already on without station ip, wait");
        release_network_awake_lock();
        return false;
    }
    if (!wait_for_wifi_connected(kWifiConnectTimeoutMs)) {
        ESP_LOGW(kTag, "wifi connect timeout");
        release_network_awake_lock();
        request_wifi_radio_stop_when_idle();
        return false;
    }
    if (!open_sockets()) {
        release_network_awake_lock();
        request_wifi_radio_stop_when_idle();
        return false;
    }
    load_key();
    s_running = true;
    esp_netif_t *sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    esp_netif_ip_info_t info = {};
    char address[16] = "0.0.0.0";
    if (sta) esp_netif_get_ip_info(sta, &info);
    if (info.ip.addr) inet_ntop(AF_INET, &info.ip, address, sizeof(address));
    ESP_LOGI(kTag, "server up id=%s ip=%s paired=%d", s_board_id, address, (int)s_paired);
    return true;
}

void handle_discovery(const esp_netif_ip_info_t *info)
{
    for (int i = 0; i < 8; ++i) {
        char query[80];
        struct sockaddr_in from = {};
        socklen_t from_len = sizeof(from);
        const int got = recvfrom(s_udp, query, sizeof(query) - 1, 0,
                                 reinterpret_cast<struct sockaddr *>(&from), &from_len);
        if (got <= 0) return;
        query[got] = 0;
        // 只认同网段来源，避免跨网段误应答。
        if (!info->netmask.addr ||
            ((from.sin_addr.s_addr ^ info->ip.addr) & info->netmask.addr) != 0) {
            continue;
        }
        const char *nonce = discovery_nonce(query, static_cast<size_t>(got));
        if (!nonce) {
            ESP_LOGW(kTag, "bad discovery request");
            continue;
        }
        char answer[256];
        const bool ready = !s_paired;
        const int len = snprintf(answer, sizeof(answer),
                                 "{\"protocol\":2,\"pairing\":\"auto-unpaired-v1\","
                                 "\"nonce\":\"%s\",\"id\":\"%s\",\"ready\":%s,\"paired\":%s}",
                                 nonce, s_board_id, ready ? "true" : "false",
                                 s_paired ? "true" : "false");
        if (len > 0 && static_cast<size_t>(len) < sizeof(answer)) {
            sendto(s_udp, answer, static_cast<size_t>(len), 0,
                   reinterpret_cast<struct sockaddr *>(&from), from_len);
        }
        char source[16] = {};
        inet_ntop(AF_INET, &from.sin_addr, source, sizeof(source));
        ESP_LOGI(kTag, "discovery from %s nonce=%.8s id=%s ready=%d paired=%d", source, nonce,
                 s_board_id, (int)ready, (int)s_paired);
    }
}

void service_step()
{
    if (!wifi_radio_on_load()) {
        tear_down("radio off");
        return;
    }
    esp_netif_t *sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    esp_netif_ip_info_t info = {};
    if (sta) esp_netif_get_ip_info(sta, &info);
    if (!info.ip.addr) return;  // 还没拿到 IP，等下一轮

    handle_discovery(&info);

    struct sockaddr_in peer = {};
    socklen_t peer_len = sizeof(peer);
    const int fd = accept(s_tcp, reinterpret_cast<struct sockaddr *>(&peer), &peer_len);
    if (fd < 0) return;
    if (!info.netmask.addr ||
        ((peer.sin_addr.s_addr ^ info.ip.addr) & info.netmask.addr) != 0 ||
        fcntl(fd, F_SETFL, O_NONBLOCK) != 0) {
        close(fd);
        return;
    }
    char source[16] = {};
    inet_ntop(AF_INET, &peer.sin_addr, source, sizeof(source));
    ESP_LOGI(kTag, "tcp peer %s", source);
    bool handed_off = false;
    handle_peer(fd, &handed_off);
    // mode 13 握手成功后 fd 已交给 lan_rtc 任务，这里不能再 close。
    if (!handed_off) close(fd);
}

bool prepare_identity()
{
    s_rx = static_cast<uint8_t *>(
        heap_caps_malloc(kMaxBody + kTagSize + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!s_rx) s_rx = static_cast<uint8_t *>(heap_caps_malloc(kMaxBody + kTagSize + 1, MALLOC_CAP_8BIT));
    s_plain = static_cast<uint8_t *>(
        heap_caps_malloc(kMaxBody + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!s_plain) s_plain = static_cast<uint8_t *>(heap_caps_malloc(kMaxBody + 1, MALLOC_CAP_8BIT));
    if (!s_rx || !s_plain) {
        ESP_LOGE(kTag, "buffer allocation failed");
        return false;
    }
    uint8_t mac[6] = {};
    if (esp_read_mac(mac, ESP_MAC_BASE) != ESP_OK) {
        ESP_LOGE(kTag, "mac read failed");
        return false;
    }
    // board id 固定 15 字符：p4- + 12 位小写 hex（PC 端强校验）。
    snprintf(s_board_id, sizeof(s_board_id), "p4-%02x%02x%02x%02x%02x%02x", mac[0], mac[1], mac[2],
             mac[3], mac[4], mac[5]);
    // bootId 每次上电随机一次，16 位小写 hex；服务重启不改。
    uint32_t first = 0;
    uint32_t second = 0;
    esp_fill_random(&first, sizeof(first));
    esp_fill_random(&second, sizeof(second));
    snprintf(s_boot_id, sizeof(s_boot_id), "%08x%08x", static_cast<unsigned>(first),
             static_cast<unsigned>(second));
    return true;
}

void lan_task(void *arg)
{
    (void)arg;
    s_ready.store(prepare_identity());
    if (!s_ready.load()) ESP_LOGE(kTag, "identity init failed, service stays idle");
    for (;;) {
        if (!s_enabled.load() || !s_ready.load()) {
            if (s_running.load()) tear_down("disabled");
            vTaskDelay(pdMS_TO_TICKS(kIdleDelayMs));
            continue;
        }
        if (!s_running.load()) {
            if (!bring_up()) vTaskDelay(pdMS_TO_TICKS(kRetryDelayMs));
            continue;
        }
        service_step();
        vTaskDelay(pdMS_TO_TICKS(kStepDelayMs));
    }
}

}  // namespace

void lan_board_server_set_enabled(bool enabled)
{
    if (s_enabled.load() == enabled) return;
    s_enabled.store(enabled);
    ESP_LOGI(kTag, "enable=%d", (int)enabled);
    if (!enabled) return;  // 停服务由任务自己收尾，调用方不等
    if (!s_start_lock) s_start_lock = xSemaphoreCreateMutex();
    if (s_start_lock && xSemaphoreTake(s_start_lock, pdMS_TO_TICKS(200)) == pdTRUE) {
        if (!s_task &&
            xTaskCreate(lan_task, "lan_board", kTaskStack, nullptr, tskIDLE_PRIORITY + 1,
                        &s_task) != pdPASS) {
            s_task = nullptr;
            ESP_LOGE(kTag, "task create failed");
        }
        xSemaphoreGive(s_start_lock);
    }
}

bool lan_board_server_enabled()
{
    return s_enabled.load();
}

bool lan_board_server_running()
{
    return s_running.load();
}

bool lan_board_server_reset_pairing()
{
    // 返回值取自重置前的状态：页面据此决定是否要重画一次状态行。
    const bool was_paired = s_paired;
    // store_key(nullptr) 就是「擦掉这一条」：NVS 里本来没有 key 时按成功处理，
    // 所以这里天然幂等。
    if (!store_key(nullptr)) ESP_LOGW(kTag, "pairing reset: nvs erase failed");
    mbedtls_platform_zeroize(s_key, sizeof(s_key));
    s_paired = false;
    ESP_LOGI(kTag, "pairing reset, paired=0");
    return was_paired;
}
