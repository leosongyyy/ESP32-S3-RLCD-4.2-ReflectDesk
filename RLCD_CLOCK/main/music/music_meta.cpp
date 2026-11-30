// 音频元数据解析实现。详见 music_meta.h 的说明。
#include "music_meta.h"

#include "gbk_table.h"

#include <cstdlib>
#include <cstring>

namespace {

void *(*s_alloc)(size_t) = nullptr;
void (*s_release)(void *) = nullptr;

void *meta_alloc(size_t n)
{
    return s_alloc ? s_alloc(n) : std::malloc(n);
}

void meta_free(void *p)
{
    if (!p) return;
    if (s_release) s_release(p);
    else std::free(p);
}

uint32_t be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

uint64_t be64(const uint8_t *p)
{
    return ((uint64_t)be32(p) << 32) | (uint64_t)be32(p + 4);
}

// WAV/RIFF 是小端
uint32_t le32(const uint8_t *p)
{
    return ((uint32_t)p[3] << 24) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[1] << 8) | (uint32_t)p[0];
}

// ID3v2 的 size 字段是 7 位一字节，最高位不用
uint32_t synchsafe32(const uint8_t *p)
{
    return ((uint32_t)(p[0] & 0x7F) << 21) | ((uint32_t)(p[1] & 0x7F) << 14) |
           ((uint32_t)(p[2] & 0x7F) << 7) | (uint32_t)(p[3] & 0x7F);
}

// ---------- UTF-8 输出 ----------
struct Utf8Out {
    char *dst;
    size_t cap;
    size_t len;

    void put(uint32_t cp)
    {
        if (cap == 0) return;
        if (cp == 0 || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return;
        char tmp[4];
        int n;
        if (cp < 0x80) {
            tmp[0] = (char)cp;
            n = 1;
        } else if (cp < 0x800) {
            tmp[0] = (char)(0xC0 | (cp >> 6));
            tmp[1] = (char)(0x80 | (cp & 0x3F));
            n = 2;
        } else if (cp < 0x10000) {
            tmp[0] = (char)(0xE0 | (cp >> 12));
            tmp[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
            tmp[2] = (char)(0x80 | (cp & 0x3F));
            n = 3;
        } else {
            tmp[0] = (char)(0xF0 | (cp >> 18));
            tmp[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
            tmp[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
            tmp[3] = (char)(0x80 | (cp & 0x3F));
            n = 4;
        }
        if (len + (size_t)n + 1 > cap) return;
        std::memcpy(dst + len, tmp, (size_t)n);
        len += (size_t)n;
    }

    void finish()
    {
        if (cap) dst[len] = '\0';
    }
};

bool utf8_valid(const uint8_t *p, size_t n)
{
    size_t i = 0;
    while (i < n) {
        const uint8_t c = p[i];
        int extra;
        if (c < 0x80) { ++i; continue; }
        else if ((c & 0xE0) == 0xC0) extra = 1;
        else if ((c & 0xF0) == 0xE0) extra = 2;
        else if ((c & 0xF8) == 0xF0) extra = 3;
        else return false;
        if (i + (size_t)extra >= n) return false;
        for (int k = 1; k <= extra; ++k)
            if ((p[i + (size_t)k] & 0xC0) != 0x80) return false;
        i += (size_t)extra + 1;
    }
    return true;
}

// 去掉结尾的 0 和空白
size_t trim_tail(const uint8_t *p, size_t n)
{
    while (n > 0 && (p[n - 1] == 0 || p[n - 1] == ' ' || p[n - 1] == '\r' || p[n - 1] == '\n'))
        --n;
    return n;
}

}  // namespace

size_t gbk_to_utf8(const uint8_t *src, size_t len, char *dst, size_t cap)
{
    Utf8Out out{dst, cap, 0};
    if (cap) dst[0] = '\0';
    size_t i = 0;
    while (i < len) {
        const uint8_t c = src[i];
        if (c < 0x80) {
            if (c == 0) break;
            out.put(c);
            ++i;
            continue;
        }
        if (i + 1 >= len) break;
        const uint8_t c2 = src[i + 1];
        if (c >= 0xA1 && c <= 0xF7 && c2 >= 0xA1 && c2 <= 0xFE) {
            const int idx = (c - 0xA1) * kGbkTableCols + (c2 - 0xA1);
            const uint16_t uni = kGbkToUnicode[idx];
            if (uni) out.put(uni);
            i += 2;
            continue;
        }
        // 无法映射的字节直接跳过，避免把乱码写进界面
        i += (c >= 0x81 && c <= 0xFE && c2 >= 0x40 && c2 <= 0xFE) ? 2 : 1;
    }
    out.finish();
    return out.len;
}

namespace {

// 8 位文本：优先当 UTF-8，不合法再按 GBK 转
void decode_8bit(const uint8_t *p, size_t n, char *dst, size_t cap)
{
    if (cap == 0) return;
    n = trim_tail(p, n);
    if (n == 0) {
        dst[0] = '\0';
        return;
    }
    if (utf8_valid(p, n)) {
        if (n >= cap) n = cap - 1;
        std::memcpy(dst, p, n);
        dst[n] = '\0';
        return;
    }
    gbk_to_utf8(p, n, dst, cap);
}

// UTF-16 文本：带 BOM 用 BOM，否则按默认字节序
void decode_utf16(const uint8_t *p, size_t n, char *dst, size_t cap, bool default_le)
{
    if (cap == 0) return;
    bool le = default_le;
    size_t i = 0;
    if (n >= 2) {
        if (p[0] == 0xFF && p[1] == 0xFE) { le = true; i = 2; }
        else if (p[0] == 0xFE && p[1] == 0xFF) { le = false; i = 2; }
    }
    Utf8Out out{dst, cap, 0};
    dst[0] = '\0';
    while (i + 1 < n) {
        const uint32_t u = le ? ((uint32_t)p[i] | ((uint32_t)p[i + 1] << 8))
                              : (((uint32_t)p[i] << 8) | (uint32_t)p[i + 1]);
        i += 2;
        if (u == 0) break;
        if (u >= 0xD800 && u <= 0xDBFF && i + 1 < n) {
            const uint32_t v = le ? ((uint32_t)p[i] | ((uint32_t)p[i + 1] << 8))
                                  : (((uint32_t)p[i] << 8) | (uint32_t)p[i + 1]);
            if (v >= 0xDC00 && v <= 0xDFFF) {
                out.put(0x10000 + ((u - 0xD800) << 10) + (v - 0xDC00));
                i += 2;
                continue;
            }
        }
        out.put(u);
    }
    out.finish();
}

// ID3v2 文本帧：首字节是编码，后面是正文
void decode_id3_text(const uint8_t *p, size_t n, char *dst, size_t cap)
{
    if (n == 0) {
        if (cap) dst[0] = '\0';
        return;
    }
    const uint8_t enc = p[0];
    const uint8_t *t = p + 1;
    const size_t len = n - 1;
    switch (enc) {
        case 0: decode_8bit(t, len, dst, cap); break;
        case 1: decode_utf16(t, len, dst, cap, true); break;   // UTF-16 带 BOM
        case 2: decode_utf16(t, len, dst, cap, false); break;  // UTF-16BE 无 BOM
        case 3: {
            size_t m = trim_tail(t, len);
            if (cap) {
                if (m >= cap) m = cap - 1;
                std::memcpy(dst, t, m);
                dst[m] = '\0';
            }
            break;
        }
        default: if (cap) dst[0] = '\0'; break;
    }
}

// ---------- ID3v2 ----------
// 返回标签总字节数（含 10 字节头 + 可能的 footer），非 ID3v2 返回 0。
uint32_t parse_id3v2(FILE *f, long file_size, MusicMeta *out)
{
    uint8_t hdr[10] = {};
    if (fseek(f, 0, SEEK_SET) != 0) return 0;
    if (fread(hdr, 1, sizeof(hdr), f) != sizeof(hdr)) return 0;
    if (std::memcmp(hdr, "ID3", 3) != 0) return 0;

    const int ver_major = hdr[3];
    const int flags = hdr[5];
    uint32_t tag_size = synchsafe32(hdr + 6);
    uint32_t total = 10 + tag_size;
    if (ver_major >= 4 && (flags & 0x10)) total += 10;  // footer
    if (total > (uint32_t)file_size) total = (uint32_t)file_size;
    // 标签可能带专辑封面，几百 KB 正常；超过 8MB 视为异常，只跳标签不解析
    if (tag_size > 8u * 1024u * 1024u) return total;
    if (tag_size == 0) return total;

    uint8_t *buf = (uint8_t *)meta_alloc(tag_size);
    if (!buf) return total;
    if (fread(buf, 1, tag_size, f) != tag_size) {
        meta_free(buf);
        return total;
    }

    // v2.3 的整体反同步：把 FF 00 还原成 FF
    if ((flags & 0x80) && ver_major < 4) {
        size_t w = 0;
        for (size_t r = 0; r < tag_size; ++r) {
            buf[w++] = buf[r];
            if (buf[r] == 0xFF && r + 1 < tag_size && buf[r + 1] == 0x00) ++r;
        }
        tag_size = (uint32_t)w;
    }

    uint32_t pos = 0;
    // 扩展头
    if (flags & 0x40) {
        if (ver_major >= 4) {
            const uint32_t ext = synchsafe32(buf);
            pos = ext >= 6 ? ext : 6;
        } else {
            const uint32_t ext = be32(buf);
            pos = ext + 4;
        }
        if (pos >= tag_size) {
            meta_free(buf);
            return total;
        }
    }

    while (pos + 6 <= tag_size) {
        char id[5] = {};
        uint32_t fsz = 0;
        uint32_t hlen = 0;
        if (ver_major == 2) {
            std::memcpy(id, buf + pos, 3);
            fsz = ((uint32_t)buf[pos + 3] << 16) | ((uint32_t)buf[pos + 4] << 8) | buf[pos + 5];
            hlen = 6;
        } else {
            std::memcpy(id, buf + pos, 4);
            const uint8_t *sp = buf + pos + 4;
            fsz = (ver_major >= 4) ? synchsafe32(sp) : be32(sp);
            hlen = 10;
        }
        if (id[0] == '\0') break;
        if (fsz == 0 || pos + hlen > tag_size || pos + hlen + fsz > tag_size) break;

        char *target = nullptr;
        size_t cap = 0;
        if (std::strcmp(id, "TIT2") == 0 || std::strcmp(id, "TT2") == 0) {
            target = out->title;
            cap = sizeof(out->title);
        } else if (std::strcmp(id, "TPE1") == 0 || std::strcmp(id, "TP1") == 0) {
            target = out->artist;
            cap = sizeof(out->artist);
        } else if (std::strcmp(id, "TALB") == 0 || std::strcmp(id, "TAL") == 0) {
            target = out->album;
            cap = sizeof(out->album);
        }
        if (target) decode_id3_text(buf + pos + hlen, fsz, target, cap);
        pos += hlen + fsz;
    }

    meta_free(buf);
    return total;
}

// ID3v1：文件末尾 128 字节。编码基本是 GBK，交给 decode_8bit 自动判断。
bool parse_id3v1(FILE *f, long file_size, MusicMeta *out)
{
    if (file_size < 128) return false;
    if (fseek(f, file_size - 128, SEEK_SET) != 0) return false;
    uint8_t tag[128] = {};
    if (fread(tag, 1, sizeof(tag), f) != sizeof(tag)) return false;
    if (std::memcmp(tag, "TAG", 3) != 0) return false;
    decode_8bit(tag + 3, 30, out->title, sizeof(out->title));
    decode_8bit(tag + 33, 30, out->artist, sizeof(out->artist));
    decode_8bit(tag + 63, 30, out->album, sizeof(out->album));
    return true;
}

// ---------- MP3 帧头 ----------
struct Mp3Header {
    int version;      // 1=MPEG1, 2=MPEG2, 25=MPEG2.5
    int layer;        // 1/2/3
    int bitrate_kbps;
    int sample_rate;
    int samples;      // 每帧采样数
    int frame_len;
    int channels;
};

bool parse_mp3_header(const uint8_t *b, Mp3Header &h)
{
    if (b[0] != 0xFF || (b[1] & 0xE0) != 0xE0) return false;
    const int ver_bits = (b[1] >> 3) & 0x3;
    const int layer_bits = (b[1] >> 1) & 0x3;
    const int br_idx = (b[2] >> 4) & 0xF;
    const int sr_idx = (b[2] >> 2) & 0x3;
    const int pad = (b[2] >> 1) & 0x1;
    if (ver_bits == 1 || layer_bits == 0 || br_idx == 0 || br_idx == 15 || sr_idx == 3) return false;

    h.version = ver_bits == 3 ? 1 : (ver_bits == 2 ? 2 : 25);
    h.layer = 4 - layer_bits;  // 3->1( Layer I ), 2->2, 1->3

    static const uint16_t kBrMpeg1[3][16] = {
        {0, 32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448, 0},
        {0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384, 0},
        {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0},
    };
    static const uint16_t kBrMpeg2[3][16] = {
        {0, 32, 48, 56, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 256, 0},
        {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0},
        {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0},
    };
    static const uint16_t kSrMpeg1[3] = {44100, 48000, 32000};
    static const uint16_t kSrMpeg2[3] = {22050, 24000, 16000};
    static const uint16_t kSrMpeg25[3] = {11025, 12000, 8000};

    h.bitrate_kbps = (h.version == 1 ? kBrMpeg1 : kBrMpeg2)[h.layer - 1][br_idx];
    h.sample_rate = (h.version == 1 ? kSrMpeg1 : (h.version == 2 ? kSrMpeg2 : kSrMpeg25))[sr_idx];
    if (!h.bitrate_kbps || !h.sample_rate) return false;
    h.channels = ((b[3] >> 6) & 3) == 3 ? 1 : 2;

    if (h.layer == 1) {
        h.samples = 384;
        h.frame_len = (12 * h.bitrate_kbps * 1000 / h.sample_rate + pad) * 4;
    } else if (h.layer == 2) {
        h.samples = 1152;
        h.frame_len = 144 * h.bitrate_kbps * 1000 / h.sample_rate + pad;
    } else {
        h.samples = (h.version == 1) ? 1152 : 576;
        h.frame_len = (h.samples / 8) * h.bitrate_kbps * 1000 / h.sample_rate + pad;
    }
    return h.frame_len > 4;
}

// 找到第一个可信的帧头（顺带校验下一帧同步，避免误判）
long find_mp3_frame(const uint8_t *buf, long len, long base)
{
    for (long i = 0; i + 4 <= len; ++i) {
        Mp3Header h;
        if (!parse_mp3_header(buf + i, h)) continue;
        if (i + h.frame_len + 2 <= len) {
            Mp3Header h2;
            if (!parse_mp3_header(buf + i + h.frame_len, h2)) continue;
        }
        return base + i;
    }
    return -1;
}

// 用 Xing/Info/VBRI 的帧数算时长，失败返回 0
uint32_t mp3_duration_from_vbr(const uint8_t *frame, long avail, const Mp3Header &h)
{
    const int side = (h.version == 1) ? (h.channels == 1 ? 17 : 32)
                                      : (h.channels == 1 ? 9 : 17);
    const int xing_off = 4 + side;
    if (xing_off + 12 <= avail) {
        const uint8_t *p = frame + xing_off;
        if (std::memcmp(p, "Xing", 4) == 0 || std::memcmp(p, "Info", 4) == 0) {
            const uint32_t flags = be32(p + 4);
            if ((flags & 0x1) && xing_off + 12 <= avail) {
                const uint32_t frames = be32(p + 8);
                if (frames)
                    return (uint32_t)((uint64_t)frames * h.samples * 1000 / h.sample_rate);
            }
        }
    }
    if (36 + 18 <= avail && std::memcmp(frame + 36, "VBRI", 4) == 0) {
        const uint32_t frames = be32(frame + 36 + 14);
        if (frames)
            return (uint32_t)((uint64_t)frames * h.samples * 1000 / h.sample_rate);
    }
    return 0;
}

void parse_mp3(FILE *f, long file_size, uint32_t id3_total, MusicMeta *out)
{
    long end = file_size;
    if (end >= 128) {
        uint8_t tail[3] = {};
        if (fseek(f, end - 128, SEEK_SET) == 0 && fread(tail, 1, 3, f) == 3 &&
            std::memcmp(tail, "TAG", 3) == 0)
            end -= 128;
    }
    long start = (long)id3_total;
    if (start >= end) start = 0;

    const long kWindow = 24 * 1024;
    long avail = end - start;
    if (avail <= 0) return;
    if (avail > kWindow) avail = kWindow;

    uint8_t *buf = (uint8_t *)meta_alloc((size_t)avail);
    if (!buf) return;
    if (fseek(f, start, SEEK_SET) != 0 || fread(buf, 1, (size_t)avail, f) != (size_t)avail) {
        meta_free(buf);
        return;
    }

    const long off = find_mp3_frame(buf, avail, start);
    if (off < 0) {
        meta_free(buf);
        return;
    }
    const long local = off - start;
    Mp3Header h;
    if (!parse_mp3_header(buf + local, h)) {
        meta_free(buf);
        return;
    }

    uint32_t dur = mp3_duration_from_vbr(buf + local, avail - local, h);
    if (dur == 0) {
        // CBR 估算：用扣除标签后的纯音频字节数，避免把封面/标签算进时长
        const long audio_bytes = end - off;
        if (audio_bytes > 0)
            dur = (uint32_t)((uint64_t)audio_bytes * 8 / (uint32_t)h.bitrate_kbps);
    }
    out->duration_ms = dur;
    meta_free(buf);
}

// ---------- AAC (ADTS) ----------
void parse_aac(FILE *f, long file_size, uint32_t id3_total, MusicMeta *out)
{
    static const uint32_t kSr[13] = {96000, 88200, 64000, 48000, 44100, 32000, 24000,
                                     22050, 16000, 12000, 11025, 8000, 7350};
    long start = (long)id3_total;
    long end = file_size;
    if (start >= end) { start = 0; }
    const long kWindow = 32 * 1024;
    long avail = end - start;
    if (avail <= 0) return;
    if (avail > kWindow) avail = kWindow;

    uint8_t *buf = (uint8_t *)meta_alloc((size_t)avail);
    if (!buf) return;
    if (fseek(f, start, SEEK_SET) != 0 || fread(buf, 1, (size_t)avail, f) != (size_t)avail) {
        meta_free(buf);
        return;
    }

    long i = 0;
    while (i + 7 <= avail && !(buf[i] == 0xFF && (buf[i + 1] & 0xF0) == 0xF0)) ++i;
    if (i + 7 > avail) {
        meta_free(buf);
        return;
    }
    const int sr_idx = (buf[i + 2] >> 2) & 0xF;
    if (sr_idx >= 13) {
        meta_free(buf);
        return;
    }
    const int sr = kSr[sr_idx];
    // 前若干帧求平均帧长，再按总字节数外推帧数
    long p = i;
    long total_len = 0;
    int frames = 0;
    while (p + 7 <= avail && frames < 64) {
        if (!(buf[p] == 0xFF && (buf[p + 1] & 0xF0) == 0xF0)) break;
        const int flen = ((buf[p + 3] & 0x3) << 11) | ((int)buf[p + 4] << 3) |
                         ((buf[p + 5] >> 5) & 0x7);
        if (flen < 7) break;
        total_len += flen;
        ++frames;
        p += flen;
    }
    if (frames > 0 && total_len > 0 && sr > 0) {
        const double avg = (double)total_len / frames;
        const double total_frames = (double)(end - (start + i)) / avg;
        out->duration_ms = (uint32_t)(total_frames * 1024.0 * 1000.0 / sr);
    }
    meta_free(buf);
}

// ---------- M4A / MP4 ----------
constexpr int kMaxMoovBytes = 8 * 1024 * 1024;

// data atom 的 type：1=UTF-8，2=UTF-16BE，其余按内容猜
void copy_atom_text(const uint8_t *p, uint32_t n, uint32_t type, char *dst, size_t cap)
{
    if (n == 0) {
        if (cap) dst[0] = '\0';
        return;
    }
    if (type == 2) {
        decode_utf16(p, n, dst, cap, false);
    } else if (type == 1) {
        size_t m = trim_tail(p, n);
        if (cap) {
            if (m >= cap) m = cap - 1;
            std::memcpy(dst, p, m);
            dst[m] = '\0';
        }
    } else if (n >= 2 && p[0] == 0xFF && p[1] == 0xFE) {
        decode_utf16(p, n, dst, cap, true);
    } else if (n >= 2 && p[0] == 0xFE && p[1] == 0xFF) {
        decode_utf16(p, n, dst, cap, false);
    } else {
        decode_8bit(p, n, dst, cap);
    }
}

void parse_ilst_items(const uint8_t *buf, uint32_t start, uint32_t end, MusicMeta *out);

void parse_moov_children(const uint8_t *buf, uint32_t start, uint32_t end, MusicMeta *out);

void parse_ilst_items(const uint8_t *buf, uint32_t start, uint32_t end, MusicMeta *out)
{
    uint32_t i = start;
    while (i + 8 <= end) {
        const uint32_t sz = be32(buf + i);
        if (sz < 8 || i + sz > end) break;
        const uint8_t *type = buf + i + 4;
        char *target = nullptr;
        size_t cap = 0;
        if (type[0] == 0xA9 && std::memcmp(type + 1, "nam", 3) == 0) {
            target = out->title;
            cap = sizeof(out->title);
        } else if (type[0] == 0xA9 && std::memcmp(type + 1, "ART", 3) == 0) {
            target = out->artist;
            cap = sizeof(out->artist);
        } else if (type[0] == 0xA9 && std::memcmp(type + 1, "alb", 3) == 0) {
            target = out->album;
            cap = sizeof(out->album);
        }
        if (target) {
            // item 里可能有多条 data，取第一条文本型
            uint32_t d = i + 8;
            while (d + 16 <= i + sz) {
                const uint32_t dsz = be32(buf + d);
                if (dsz < 16 || d + dsz > i + sz) break;
                if (std::memcmp(buf + d + 4, "data", 4) == 0) {
                    copy_atom_text(buf + d + 16, dsz - 16, be32(buf + d + 8), target, cap);
                    break;
                }
                d += dsz;
            }
        }
        i += sz;
    }
}

void parse_moov_children(const uint8_t *buf, uint32_t start, uint32_t end, MusicMeta *out)
{
    uint32_t i = start;
    while (i + 8 <= end) {
        const uint32_t sz = be32(buf + i);
        if (sz < 8 || i + sz > end) break;
        const uint8_t *t = buf + i + 4;
        const uint32_t p = i + 8;
        if (std::memcmp(t, "mvhd", 4) == 0) {
            const uint8_t *v = buf + p;
            if (p + 20 <= end) {
                if (v[0] == 0) {
                    const uint32_t ts = be32(v + 12);
                    const uint32_t du = be32(v + 16);
                    if (ts) out->duration_ms = (uint32_t)((uint64_t)du * 1000 / ts);
                } else if (v[0] == 1 && p + 32 <= end) {
                    const uint32_t ts = be32(v + 20);
                    const uint64_t du = be64(v + 24);
                    if (ts) out->duration_ms = (uint32_t)(du * 1000 / ts);
                }
            }
        } else if (std::memcmp(t, "meta", 4) == 0) {
            parse_moov_children(buf, p + 4, i + sz, out);  // meta 有 4 字节 version/flags
        } else if (std::memcmp(t, "ilst", 4) == 0) {
            parse_ilst_items(buf, p, i + sz, out);
        } else if (std::memcmp(t, "udta", 4) == 0 || std::memcmp(t, "trak", 4) == 0 ||
                   std::memcmp(t, "mdia", 4) == 0 || std::memcmp(t, "minf", 4) == 0 ||
                   std::memcmp(t, "stbl", 4) == 0 || std::memcmp(t, "edts", 4) == 0 ||
                   std::memcmp(t, "moov", 4) == 0) {
            parse_moov_children(buf, p, i + sz, out);
        }
        i += sz;
    }
}

// 按顶层 atom 逐个 seek，找到 moov（可能在文件尾部）
bool load_moov(FILE *f, long file_size, uint8_t **out_buf, uint32_t *out_size)
{
    long pos = 0;
    while (pos + 8 <= file_size) {
        if (fseek(f, pos, SEEK_SET) != 0) return false;
        uint8_t hdr[16] = {};
        if (fread(hdr, 1, 8, f) != 8) return false;
        uint64_t size = be32(hdr);
        uint64_t hlen = 8;
        if (size == 1) {
            if (fread(hdr + 8, 1, 8, f) != 8) return false;
            size = be64(hdr + 8);
            hlen = 16;
        } else if (size == 0) {
            size = (uint64_t)(file_size - pos);
        }
        if (size < hlen) return false;
        if (std::memcmp(hdr + 4, "moov", 4) == 0) {
            const uint64_t payload = size - hlen;
            if (payload == 0 || payload > kMaxMoovBytes) return false;
            uint8_t *buf = (uint8_t *)meta_alloc((size_t)payload);
            if (!buf) return false;
            if (fread(buf, 1, (size_t)payload, f) != (size_t)payload) {
                meta_free(buf);
                return false;
            }
            *out_buf = buf;
            *out_size = (uint32_t)payload;
            return true;
        }
        pos += (long)size;
    }
    return false;
}

void parse_m4a(FILE *f, long file_size, MusicMeta *out)
{
    uint8_t *moov = nullptr;
    uint32_t moov_size = 0;
    if (!load_moov(f, file_size, &moov, &moov_size)) return;
    parse_moov_children(moov, 0, moov_size, out);
    meta_free(moov);
}

// ---------- WAV ----------
void parse_wav(FILE *f, long file_size, MusicMeta *out)
{
    uint8_t hdr[12] = {};
    if (fseek(f, 0, SEEK_SET) != 0) return;
    if (fread(hdr, 1, sizeof(hdr), f) != sizeof(hdr)) return;
    if (std::memcmp(hdr, "RIFF", 4) != 0 || std::memcmp(hdr + 8, "WAVE", 4) != 0) return;

    uint32_t byte_rate = 0;
    long pos = 12;
    while (pos + 8 <= file_size) {
        if (fseek(f, pos, SEEK_SET) != 0) break;
        uint8_t ch[8] = {};
        if (fread(ch, 1, 8, f) != 8) break;
        const uint32_t sz = le32(ch + 4);
        if (std::memcmp(ch, "fmt ", 4) == 0 && sz >= 16) {
            uint8_t fmt[16] = {};
            if (fread(fmt, 1, 16, f) == 16) byte_rate = le32(fmt + 8);
            pos += 8 + sz + (sz & 1);
        } else if (std::memcmp(ch, "data", 4) == 0) {
            long data_size = (long)sz;
            if (sz == 0xFFFFFFFFu || data_size > file_size - (pos + 8))
                data_size = file_size - (pos + 8);
            if (byte_rate && data_size > 0)
                out->duration_ms = (uint32_t)((uint64_t)data_size * 1000 / byte_rate);
            break;
        } else {
            pos += 8 + sz + (sz & 1);
        }
    }
}

}  // namespace

void music_meta_set_allocator(void *(*alloc)(size_t), void (*release)(void *))
{
    s_alloc = alloc;
    s_release = release;
}

bool music_meta_parse(FILE *f, long file_size, int fmt, MusicMeta *out)
{
    if (!f || !out || file_size <= 0) return false;
    out->title[0] = '\0';
    out->artist[0] = '\0';
    out->album[0] = '\0';
    out->duration_ms = 0;

    uint32_t id3_total = parse_id3v2(f, file_size, out);

    switch (fmt) {
        case MUSIC_META_MP3:
            if (!out->title[0] || !out->artist[0] || !out->album[0]) {
                // ID3v2 缺项时用 ID3v1 补，但不覆盖已有字段
                MusicMeta v1 = {};
                if (parse_id3v1(f, file_size, &v1)) {
                    if (!out->title[0]) std::memcpy(out->title, v1.title, sizeof(v1.title));
                    if (!out->artist[0]) std::memcpy(out->artist, v1.artist, sizeof(v1.artist));
                    if (!out->album[0]) std::memcpy(out->album, v1.album, sizeof(v1.album));
                }
            }
            parse_mp3(f, file_size, id3_total, out);
            break;
        case MUSIC_META_M4A:
            parse_m4a(f, file_size, out);
            break;
        case MUSIC_META_AAC:
            parse_aac(f, file_size, id3_total, out);
            break;
        case MUSIC_META_WAV:
            parse_wav(f, file_size, out);
            break;
        default:
            return false;
    }
    return out->title[0] || out->artist[0] || out->album[0] || out->duration_ms != 0;
}
