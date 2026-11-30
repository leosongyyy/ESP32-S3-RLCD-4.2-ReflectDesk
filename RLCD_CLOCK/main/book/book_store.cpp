// 阅读数据层实现：TF 卡扫描、编码识别、TXT 排版分页、进度落盘。
//
// 排版口径（必须与 ui_reading.cpp 的绘制保持一致）：
//   正文统一用 zh_font_16 渲染，ASCII 半角 8px、其余全角 16px；
//   内容宽 320px（20 个全角字），行距 17px，段距 8px；
//   每页最多 9 行、累计高度不超过 168px。
#include "book_store.h"

#include "book_font.h"
#include "gb2312_table.h"
#include "book_sample.h"
#include "book_epub.h"

#include "engine_api.h"   // 门面：ROM 模块同时提供 SD 挂载

#include <ctype.h>
#include <dirent.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include <esp_heap_caps.h>
#include <esp_timer.h>
#include <esp_log.h>
#include <nvs.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/semphr.h>

namespace {

constexpr const char *kTag = "BookStore";
constexpr const char *kBookDir = "/sdcard/book";
constexpr const char *kFontDir = "/sdcard/font";
constexpr const char *kNvsNamespace = "reading";

constexpr size_t kMaxEpubText = 4 * 1024 * 1024;   // epub 纯文字上限
constexpr int kPageMaxLines = 9;
constexpr int kPageMaxHeight = 168;
constexpr int kLinePitch = 17;
constexpr int kGapPitch = 8;
constexpr int kContentWidth = 320;

// 分页口径随「全屏」切换。普通模式正文在 8..344 的框里，全屏时左右各留 12px。
constexpr int kFullContentWidth = 376;
constexpr int kFullPageMaxHeight = 278;
bool s_full = false;
int s_content_w = kContentWidth;
int s_page_max_h = kPageMaxHeight;

BookMeta s_books[BOOK_STORE_MAX];
int s_count = 0;
char s_diag[96] = "未扫描";
// 全局阅读序号：每翻看一次 +1，写出到 NVS，重启后接着用。
// 比时间戳稳，设备没对时也不会因为 RTC 归零把顺序打乱。
uint32_t s_read_seq = 0;
// 当前打开的书文件名，重排序时用来把打开下标搬过去。
char s_cur_file[128] = {};

SemaphoreHandle_t s_lock = nullptr;

// ---------- 章节窗口流式模型 ----------
// 书不再整本进 PSRAM。打开时先做一次「章节扫描」：流式解码整个文件、
// 找出所有章节标题行（第X章/序章/Chapter N…），只记每章的字节区间和标题。
// 阅读时按章载入窗口（超大章再按 kRawChunk 切片），窗口内断行分页渲染。
// 单本 TXT 不再有 2MB 上限，5MB 的书也能开，内存峰值 = 窗口 + 行表/页表 +
// 两个字库实例。epub 例外：解出的纯文字（≤4MB）常驻，段直接指向它。
constexpr size_t kWinBytes = 192 * 1024;   // 窗口解码缓冲上限（UTF-8 字节）
constexpr size_t kRawChunk = 128 * 1024;   // TXT 每段读入的原始字节预算
constexpr int kMaxChapters = 600;

// 当前打开的书。
struct Line {
    uint32_t off;   // 在窗口 s_win 里的字节偏移
    uint16_t len;   // 字节长度，不含换行
    uint16_t gap;   // 该行之后是否留段距
};

// 窗口：一段已解码成 UTF-8 的正文。epub 时 s_win 直接指向 s_epub 内部，
// 不拥有内存；TXT 时指向解码缓冲。
uint8_t *s_win = nullptr;
size_t s_win_len = 0;
bool s_win_owned = false;
uint8_t *s_raw = nullptr;          // TXT 原始字节读缓冲（与窗口同生命周期）
size_t s_raw_cap = 0;
// 段（segment）= 一章，或超大章的一个切片。
uint32_t s_seg_off = 0;            // 段起始的全局字节偏移
uint32_t s_seg_end = 0;            // 段结束的全局字节偏移
int s_seg_chap = -1;               // 段所属章节下标
int s_seg_index = 0;               // 段在章节内的切片序号
Line *s_lines = nullptr;
int s_line_count = 0;
int s_line_cap = 0;
uint32_t *s_page_first = nullptr;  // 每页首行的行号（行数可超 65535，用 32 位）
int s_page_count = 0;
int s_page_cap = 0;
int s_open_index = -1;
int s_page = 0;                    // 页号，段内 0 起

// epub 解出的纯文字，开书期间常驻。
uint8_t *s_epub = nullptr;
size_t s_epub_len = 0;

// 章节表：打开书时扫描生成。
struct Chapter {
    uint32_t off;          // 全局起始字节（TXT 文件偏移 / epub 解码偏移）
    uint32_t end;          // 全局结束字节（= 下一章起始）
    char title[48];        // 标题（UTF-8，截断在字符边界）
};
Chapter *s_chaps = nullptr;
int s_chap_count = 0;
int s_chap_cap = 0;
uint32_t s_book_size = 0;  // 全书字节数（TXT 文件大小 / epub 解码后长度）
bool s_is_epub = false;
char s_book_path[512] = {};

// 书签：字节锚点 + 建书签时那页的首行摘录（显示用）。
struct Bookmark {
    uint32_t anchor;       // 该页首行的全局字节偏移
    char text[56];         // 首行摘录，NUL 结尾
};
constexpr int kMaxBookmarks = 8;
constexpr uint32_t kNoBookmark = 0xFFFFFFFFu;
Bookmark s_bookmarks[kMaxBookmarks] = {};
int s_bookmark_count = 0;

void set_diag(const char *text)
{
    std::snprintf(s_diag, sizeof(s_diag), "%s", text);
}

// ---------- epub 设备端适配 ----------
// ESP32-S3 ROM 导出的 raw deflate 解压，链接期由 esp32s3.rom.ld 解析到固定地址。
// 只声明这一个符号，不引入整份 miniz.h（其宏会和工程冲突）。
extern "C" size_t tinfl_decompress_mem_to_mem(void *pOut, size_t out_len,
                                               const void *pIn, size_t in_len,
                                               int flags);
constexpr int kTinflNonWrapping = 4;  // 输出缓冲足够大，raw deflate（无 zlib 头）

void *epub_alloc(size_t n)
{
    return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}
void epub_free(void *p) { heap_caps_free(p); }
size_t epub_inflate(void *out, size_t out_cap, const void *in, size_t in_len, void *)
{
    const size_t n = tinfl_decompress_mem_to_mem(out, out_cap, in, in_len, kTinflNonWrapping);
    return n == static_cast<size_t>(-1) ? 0 : n;  // ROM 用 -1 表示失败
}

// epub 解压链路（ROM tinfl）实测要 ~11KB 栈，button_task(5120) 与自检任务都装不下。
// 用一个临时的大栈任务跑提取，调用方阻塞等待；大栈只在开书瞬间存在，用完即释放，
// 不给常驻任务 permanent 加栈、不挤占内部 RAM。
constexpr uint32_t kEpubTaskStack = 20 * 1024;
struct EpubTaskCtx {
    const char *path;
    const book_epub::Alloc *alloc;
    char diag[96];
    book_epub::ExtractResult res;
    bool ok = false;
    SemaphoreHandle_t done = nullptr;
};

void epub_extract_worker(void *arg)
{
    auto *c = static_cast<EpubTaskCtx *>(arg);
    c->ok = book_epub::extract(c->path, *c->alloc, &c->res, c->diag, sizeof(c->diag));
    xSemaphoreGive(c->done);
    vTaskDelete(nullptr);
}

bool epub_extract_big_stack(const char *path, const book_epub::Alloc &alloc,
                            book_epub::ExtractResult *out, char *diag, size_t diag_cap)
{
    EpubTaskCtx c;
    c.path = path;
    c.alloc = &alloc;
    c.diag[0] = '\0';
    c.done = xSemaphoreCreateBinary();
    if (!c.done) {
        std::snprintf(diag, diag_cap, "%s", "内存不足，无法开书");
        return false;
    }
    if (xTaskCreate(epub_extract_worker, "epub_ext", kEpubTaskStack, &c, 3, nullptr) != pdPASS) {
        vSemaphoreDelete(c.done);
        std::snprintf(diag, diag_cap, "%s", "无法启动 epub 解析");
        return false;
    }
    // 解压一本大书约 3 秒，给足 30 秒上限，避免异常时永久卡住按键任务。
    xSemaphoreTake(c.done, pdMS_TO_TICKS(30000));
    vSemaphoreDelete(c.done);
    *out = c.res;
    std::snprintf(diag, diag_cap, "%s", c.diag);
    return c.ok;
}

class StoreLock {
public:
    StoreLock()
    {
        if (!s_lock) s_lock = xSemaphoreCreateMutex();
        held = s_lock && xSemaphoreTake(s_lock, pdMS_TO_TICKS(3000)) == pdTRUE;
    }
    ~StoreLock()
    {
        if (held) xSemaphoreGive(s_lock);
    }
    bool held = false;
};

// ---------- 编码 ----------
inline uint32_t decode_utf8(const uint8_t *p, size_t remain, int *used)
{
    const uint8_t c = p[0];
    if (c < 0x80) { *used = 1; return c; }
    if ((c & 0xE0) == 0xC0 && remain >= 2) {
        *used = 2;
        return ((c & 0x1Fu) << 6) | (p[1] & 0x3Fu);
    }
    if ((c & 0xF0) == 0xE0 && remain >= 3) {
        *used = 3;
        return ((c & 0x0Fu) << 12) | ((p[1] & 0x3Fu) << 6) | (p[2] & 0x3Fu);
    }
    if ((c & 0xF8) == 0xF0 && remain >= 4) {
        *used = 4;
        return ((c & 0x07u) << 18) | ((p[1] & 0x3Fu) << 12) |
               ((p[2] & 0x3Fu) << 6) | (p[3] & 0x3Fu);
    }
    *used = 1;
    return 0xFFFD;
}

// 少量坏字节不算错（书里常混进个别截断字符），超过 1% 就判定不是 UTF-8。
bool looks_utf8(const uint8_t *s, size_t n)
{
    size_t i = 0, bad = 0;
    while (i < n) {
        const uint8_t c = s[i];
        if (c < 0x80) { ++i; continue; }
        int need;
        if ((c & 0xE0) == 0xC0) need = 1;
        else if ((c & 0xF0) == 0xE0) need = 2;
        else if ((c & 0xF8) == 0xF0) need = 3;
        else { ++bad; ++i; continue; }
        if (i + need >= n) break;
        bool ok = true;
        for (int k = 1; k <= need; ++k)
            if ((s[i + k] & 0xC0) != 0x80) { ok = false; break; }
        if (!ok) { ++bad; ++i; continue; }
        i += need + 1;
    }
    return bad * 100 <= n;
}

size_t encode_utf8(uint8_t *dst, uint32_t cp)
{
    if (cp < 0x80) { dst[0] = static_cast<uint8_t>(cp); return 1; }
    if (cp < 0x800) {
        dst[0] = static_cast<uint8_t>(0xC0 | (cp >> 6));
        dst[1] = static_cast<uint8_t>(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        dst[0] = static_cast<uint8_t>(0xE0 | (cp >> 12));
        dst[1] = static_cast<uint8_t>(0x80 | ((cp >> 6) & 0x3F));
        dst[2] = static_cast<uint8_t>(0x80 | (cp & 0x3F));
        return 3;
    }
    dst[0] = static_cast<uint8_t>(0xF0 | (cp >> 18));
    dst[1] = static_cast<uint8_t>(0x80 | ((cp >> 12) & 0x3F));
    dst[2] = static_cast<uint8_t>(0x80 | ((cp >> 6) & 0x3F));
    dst[3] = static_cast<uint8_t>(0x80 | (cp & 0x3F));
    return 4;
}

uint32_t gb2312_to_cp(uint8_t b1, uint8_t b2)
{
    if (b1 < GB2312_TABLE_FIRST || b1 > GB2312_TABLE_LAST) return 0xFFFD;
    if (b2 < 0xA1 || b2 > 0xFE) return 0xFFFD;
    const uint16_t v = kGb2312Table[(b1 - GB2312_TABLE_FIRST) * GB2312_TABLE_COLS +
                                     (b2 - 0xA1)];
    return v ? v : 0xFFFD;
}

// ---------- 流式解码 + 章节窗口 ----------
// （is_chapter_head / chapter_prefix_skip / ws_bytes 定义在下方排版与目录区）
bool is_chapter_head(const uint8_t *p, int n, bool gap);
int chapter_prefix_skip(const uint8_t *p, int n);
int ws_bytes(const uint8_t *p, int pos, int n);
// 逐码点迭代器：TXT 后端从文件流式读（UTF-8 / UTF-16 / GBK 自动识别），
// epub 后端直接迭代内存里的 UTF-8 纯文字。每个码点都带全局字节偏移
// （TXT = 文件偏移，epub = 解码缓冲偏移），章节扫描和窗口解码共用，
// 段边界永远对齐在完整字符上，绝不劈开半个字符。
enum class SrcEnc { kUtf8, kUtf16le, kUtf16be, kGbk };

constexpr size_t kStreamRaw = 32 * 1024;

// 只看首块判编码：BOM 优先，其次按 UTF-8 合法性嗅探，兜底 GBK。
SrcEnc detect_enc(const uint8_t *head, size_t n, size_t *skip)
{
    *skip = 0;
    if (n >= 3 && head[0] == 0xEF && head[1] == 0xBB && head[2] == 0xBF) {
        *skip = 3;
        return SrcEnc::kUtf8;
    }
    if (n >= 2 && head[0] == 0xFF && head[1] == 0xFE) {
        *skip = 2;
        return SrcEnc::kUtf16le;
    }
    if (n >= 2 && head[0] == 0xFE && head[1] == 0xFF) {
        *skip = 2;
        return SrcEnc::kUtf16be;
    }
    return looks_utf8(head, n) ? SrcEnc::kUtf8 : SrcEnc::kGbk;
}

// 从原始字节流解出一个码点。返回消耗字节数；*produced=false 表示本次
// 无输出（UTF-16 高代理已暂存）；返回 0 且 *produced=false 表示数据不足。
// force=true 时不再等更多数据，尾部残缺字符按替代符吞掉。
int decode_stream_one(const uint8_t *p, size_t avail, SrcEnc enc, int *hi,
                      uint32_t *cp, bool *produced, bool force)
{
    *produced = false;
    if (avail == 0) return 0;
    if (enc == SrcEnc::kGbk) {
        const uint8_t c = p[0];
        if (c < 0x80) { *cp = c; *produced = true; return 1; }
        if (avail < 2) {
            if (!force) return 0;
            *cp = 0xFFFD; *produced = true; return 1;
        }
        *cp = gb2312_to_cp(c, p[1]);
        *produced = true;
        return 2;
    }
    if (enc == SrcEnc::kUtf16le || enc == SrcEnc::kUtf16be) {
        const auto pair = [enc](const uint8_t *q) -> uint32_t {
            return enc == SrcEnc::kUtf16le
                       ? (static_cast<uint32_t>(q[0]) |
                          (static_cast<uint32_t>(q[1]) << 8))
                       : ((static_cast<uint32_t>(q[0]) << 8) |
                          static_cast<uint32_t>(q[1]));
        };
        if (*hi >= 0) {
            // 上一轮暂存了高代理，这一对应是低代理。
            if (avail < 2) {
                if (!force) return 0;
                *cp = 0xFFFD; *produced = true; *hi = -1; return avail;
            }
            const uint32_t lo = pair(p);
            const int h = *hi;
            *hi = -1;
            if (lo >= 0xDC00 && lo <= 0xDFFF) {
                *cp = 0x10000u + (static_cast<uint32_t>(h - 0xD800) << 10) +
                      (lo - 0xDC00);
                *produced = true;
                return 2;
            }
            // 孤立高代理：吐替代符，当前 pair 不消耗，下一轮正常处理。
            *cp = 0xFFFD; *produced = true;
            return 0;
        }
        if (avail < 2) {
            if (!force) return 0;
            *cp = 0xFFFD; *produced = true; return avail;
        }
        const uint32_t u = pair(p);
        if (u >= 0xD800 && u <= 0xDBFF) {
            *hi = static_cast<int>(u);
            return 2;   // 暂存，无输出
        }
        *cp = (u >= 0xDC00 && u <= 0xDFFF) ? 0xFFFD : u;   // 孤立低代理
        *produced = true;
        return 2;
    }
    // UTF-8
    const uint8_t c = p[0];
    if (c < 0x80) { *cp = c; *produced = true; return 1; }
    int n = 1;
    if ((c & 0xE0) == 0xC0) n = 2;
    else if ((c & 0xF0) == 0xE0) n = 3;
    else if ((c & 0xF8) == 0xF0) n = 4;
    if (n == 1) { *cp = 0xFFFD; *produced = true; return 1; }   // 非法首字节
    for (int i = 1; i < n; ++i) {
        if (static_cast<size_t>(i) >= avail) {
            if (!force) return 0;   // 尾部不完整，等更多数据
            *cp = 0xFFFD; *produced = true; return avail;
        }
        if ((p[i] & 0xC0) != 0x80) { *cp = 0xFFFD; *produced = true; return 1; }
    }
    uint32_t v = c & (n == 2 ? 0x1Fu : n == 3 ? 0x0Fu : 0x07u);
    for (int i = 1; i < n; ++i) v = (v << 6) | (p[i] & 0x3Fu);
    *cp = v;
    *produced = true;
    return n;
}

struct StreamIt {
    // TXT 后端
    FILE *f = nullptr;
    // 内存后端（epub 已解码文本）
    const uint8_t *mem = nullptr;
    size_t mem_len = 0;
    // 滑动缓冲（TXT 用；mem 后端直接指向内存，不拷贝）
    uint8_t *buf = nullptr;
    size_t buf_cap = 0;
    size_t ip = 0, end_ = 0;
    uint32_t buf_base = 0;      // buf[0] 对应的全局偏移
    // 解码状态
    SrcEnc enc = SrcEnc::kUtf8;
    bool enc_known = false;
    const char *enc_name = "UTF-8";
    int hi = -1;
    uint32_t src = 0;           // 下一个码点的全局偏移
};

// 补充数据。返回是否拿到了新数据（mem 后端恒 false）。
bool it_refill(StreamIt &it)
{
    if (it.mem) return false;
    if (it.ip > 0) {
        const size_t tail = it.end_ - it.ip;
        if (tail) std::memmove(it.buf, it.buf + it.ip, tail);
        it.buf_base += it.ip;
        it.end_ = tail;
        it.ip = 0;
    }
    if (it.end_ >= it.buf_cap) return true;   // 缓冲还满着，不用读
    const size_t got = std::fread(it.buf + it.end_, 1, it.buf_cap - it.end_, it.f);
    it.end_ += got;
    return got > 0;
}

// 迭代下一个码点。EOF 返回 false；尾部残缺字符按替代符吐出。
bool it_next(StreamIt &it, uint32_t *out_cp)
{
    for (;;) {
        if (!it.enc_known) {
            // 嗅探编码：BOM 最长 3 字节，凑 4 字节再判。
            while ((it.end_ - it.ip) < 4 && it_refill(it)) {}
            if (it.end_ == it.ip) return false;
            size_t skip = 0;
            it.enc = detect_enc(it.buf + it.ip, it.end_ - it.ip, &skip);
            it.ip += skip;
            it.enc_known = true;
            it.enc_name = it.enc == SrcEnc::kUtf8
                              ? (skip ? "UTF-8 BOM" : "UTF-8")
                              : it.enc == SrcEnc::kUtf16le ? "UTF-16LE"
                              : it.enc == SrcEnc::kUtf16be ? "UTF-16BE"
                                                           : "GB2312/GBK";
        }
        if (it.ip >= it.end_ && !it_refill(it)) return false;   // 流结束

        uint32_t cp = 0;
        bool produced = false;
        int used = decode_stream_one(it.buf + it.ip, it.end_ - it.ip, it.enc,
                                     &it.hi, &cp, &produced, false);
        if (used == 0 && !produced) {
            // 数据不足：补充后再试；已到 EOF 就强吐替代符吞掉残余。
            if (it_refill(it)) continue;
            if (it.ip >= it.end_) return false;
            used = decode_stream_one(it.buf + it.ip, it.end_ - it.ip, it.enc,
                                     &it.hi, &cp, &produced, true);
            if (used <= 0) { it.ip = it.end_; continue; }
        }
        const uint32_t off = it.buf_base + it.ip;
        it.ip += used;
        if (produced) {
            it.src = off;
            *out_cp = cp;
            return true;
        }
        // 高代理暂存，无输出，继续。
    }
}

// 用迭代器扫描章节标题，填充 s_chaps。扫完调用方负责关文件/收尾。
void scan_chapters_run(StreamIt &it)
{
    s_chap_count = 0;
    const auto ensure_cap = [](int need) {
        if (need <= s_chap_cap) return true;
        int cap = s_chap_cap ? s_chap_cap : 64;
        while (cap < need) cap *= 2;
        if (cap > kMaxChapters) cap = kMaxChapters;
        auto *p = static_cast<Chapter *>(heap_caps_realloc(
            s_chaps, sizeof(Chapter) * static_cast<size_t>(cap),
            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (!p) return false;
        s_chaps = p;
        s_chap_cap = cap;
        return true;
    };
    if (!ensure_cap(64)) { set_diag("章节表内存不足"); return; }

    // 两个标题是否同一章（忽略空白差异）：书前目录页列出的标题会和正文
    // 真标题重复，后出现的（页码靠后）覆盖前面的，与旧版 build_toc 一致。
    const auto same_title = [](const char *a, const uint8_t *b, int blen) {
        int ia = 0, ib = 0;
        const int alen = static_cast<int>(std::strlen(a));
        for (;;) {
            while (ia < alen && (a[ia] == ' ' || a[ia] == '\t')) ++ia;
            int w = ws_bytes(b, ib, blen);
            while (w) { ib += w; w = ws_bytes(b, ib, blen); }
            if (ia >= alen || ib >= blen) return ia >= alen && ib >= blen;
            if (static_cast<uint8_t>(a[ia]) != b[ib]) return false;
            ++ia; ++ib;
        }
    };

    uint32_t line_start = 0;
    uint8_t line[256];
    int ll = 0;
    uint32_t cp;
    while (it_next(it, &cp)) {
        if (cp == '\r') continue;
        if (cp == '\n') {
            if (ll > 0 && is_chapter_head(line, ll, true)) {
                // 去掉行首装饰符（§ ※ ★…），目录标题显示「第一章 …」。
                const int skip = chapter_prefix_skip(line, ll);
                const uint8_t *t = line + skip;
                int tlen = ll - skip;
                if (tlen > static_cast<int>(sizeof(Chapter::title)) - 1) {
                    tlen = sizeof(Chapter::title) - 1;
                    while (tlen > 0 && (t[tlen] & 0xC0) == 0x80) --tlen;
                }
                int dup = -1;
                for (int k = 0; k < s_chap_count; ++k) {
                    if (same_title(s_chaps[k].title, t, tlen)) { dup = k; break; }
                }
                if (dup >= 0) {
                    s_chaps[dup].off = line_start;
                    std::memcpy(s_chaps[dup].title, t, static_cast<size_t>(tlen));
                    s_chaps[dup].title[tlen] = '\0';
                } else if (s_chap_count < s_chap_cap &&
                           ensure_cap(s_chap_count + 1)) {
                    Chapter &c = s_chaps[s_chap_count++];
                    c.off = line_start;
                    std::memcpy(c.title, t, static_cast<size_t>(tlen));
                    c.title[tlen] = '\0';
                    c.end = 0;
                }
            }
            ll = 0;
            line_start = it.src;   // 下一行首的全局偏移
            continue;
        }
        if (cp != '\t' && ll < static_cast<int>(sizeof(line)) - 4) {
            ll += encode_utf8(line + ll, cp);
        }
    }

    // 首章前的序言/版权页并入第 0 章；没扫到任何标题就整本一章。
    if (s_chap_count == 0 || s_chaps[0].off > 0) {
        if (ensure_cap(s_chap_count + 1) && s_chap_count < s_chap_cap) {
            for (int i = s_chap_count; i > 0; --i) s_chaps[i] = s_chaps[i - 1];
            s_chaps[0].off = 0;
            s_chaps[0].title[0] = '\0';
            ++s_chap_count;
        }
    }
    for (int i = 0; i < s_chap_count; ++i) {
        s_chaps[i].end = (i + 1 < s_chap_count) ? s_chaps[i + 1].off
                                                : it.src;
    }
    ESP_LOGI(kTag, "chapters: %d (enc=%s)", s_chap_count, it.enc_name);
}

// __NEW_STREAM_CODE__

// ---------- 排版 ----------

bool no_line_start(uint32_t cp)
{
    switch (cp) {
    case 0x3001:  // 、
    case 0x3002:  // 。
    case 0xFF0C:  // ，
    case 0xFF0E:  // ．
    case 0xFF1B:  // ；
    case 0xFF1A:  // ：
    case 0xFF1F:  // ？
    case 0xFF01:  // ！
    case 0xFF09:  // ）
    case 0x3009:
    case 0x300B:
    case 0x300D:
    case 0x300F:
    case 0x3011:
    case 0x3015:
    case 0x2026:  // …
    case 0x00B7:  // ·
    case 0x201D:
    case 0x2019:
    case 0xFF5D:  // ｝
        return true;
    default:
        return false;
    }
}

void copy_str(char *dst, size_t cap, const char *src)
{
    size_t n = std::strlen(src);
    if (n >= cap) n = cap - 1;
    std::memcpy(dst, src, n);
    dst[n] = '\0';
}

bool join_path(char *out, size_t cap, const char *dir, const char *name)
{
    const size_t d = std::strlen(dir);
    const size_t n = std::strlen(name);
    if (d + 1 + n + 1 > cap) return false;
    std::memcpy(out, dir, d);
    out[d] = '/';
    std::memcpy(out + d + 1, name, n + 1);
    return true;
}

bool ensure_line_cap(int need)
{
    if (need <= s_line_cap) return true;
    int cap = s_line_cap ? s_line_cap : 256;
    while (cap < need) cap *= 2;
    auto *p = static_cast<Line *>(heap_caps_realloc(
        s_lines, sizeof(Line) * cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!p) {
        const size_t want = sizeof(Line) * static_cast<size_t>(cap);
        ESP_LOGW(kTag, "line table alloc failed: cap=%d want=%uKB psram_free=%uKB",
                 cap, static_cast<unsigned>(want / 1024),
                 static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
        set_diag("行表内存不足");
        return false;
    }
    s_lines = p;
    s_line_cap = cap;
    return true;
}

void push_line(uint32_t off, uint32_t len, bool gap)
{
    if (len == 0) return;
    if (s_line_count >= s_line_cap && !ensure_line_cap(s_line_count + 1)) return;
    s_lines[s_line_count++] = Line{off, static_cast<uint16_t>(len),
                                   static_cast<uint16_t>(gap ? 1 : 0)};
}

// 每页行数上限：按可用高度直接算。12px 行距 13 时普通模式 168px 放 12 行，
// 16px 回退行距 17 放 9 行，换更大字号的字库后行数自动跟着变。
int layout_max_lines()
{
    const int pitch = book_font_line_pitch();
    const int n = s_page_max_h / pitch;
    return n < 1 ? 1 : n;
}

bool layout_text()
{
    s_line_count = 0;
    // 320px 宽、12px 字，一行约 26 个全角字（78 字节），按 len/48 估上界；
    // 短行多时 push_line 会按需翻倍。
    if (!ensure_line_cap(static_cast<int>(s_win_len / 48) + 512)) return false;
    const uint8_t *text = s_win;
    const uint8_t *end = text + s_win_len;
    const uint8_t *p = text;
    const uint8_t *line_start = text;
    const uint8_t *last_space = nullptr;
    int w = 0;
    // 宽度度量提到循环外：ASCII 走 DRAM 里的 128 项快查表，
    // 全角是常量，避免每个字都跨文件调函数 + 线性扫 flash 索引表。
    const uint8_t *ascii_w = book_font_ascii_table();
    const int full_w = book_font_full_w();

    while (p < end) {
        const uint8_t c = *p;
        if (c == '\r') { ++p; continue; }
        if (c == '\n') {
            push_line(static_cast<uint32_t>(line_start - text),
                      static_cast<uint32_t>(p - line_start), true);
            ++p;
            // 连续空行合并成一个段距
            while (p < end && (*p == '\r' || *p == '\n' || *p == ' ' || *p == '\t')) ++p;
            line_start = p;
            last_space = nullptr;
            w = 0;
            continue;
        }

        int used = 1;
        int cw = full_w;
        uint32_t cp = 0;
        if (c < 0x80) {
            cp = c;
            used = 1;
            cw = ascii_w ? ascii_w[c] : 8;
        } else if (c >= 0xE0 && c < 0xF0) {
            // 三字节区（汉字、全角标点）：宽度固定，码点只在断行判禁则时才解，
            // 大多数行不会走到断行，这样能省掉绝大多数解码。
            used = 3;
        } else {
            cp = decode_utf8(p, static_cast<size_t>(end - p), &used);
        }
        if (p + used > end) used = static_cast<int>(end - p);
        if (used <= 0) break;

        if (w + cw > s_content_w) {
            if (cp == 0) cp = decode_utf8(p, static_cast<size_t>(end - p), &used);
            // 行首禁则：标点挤进当前行，最多超一个全角宽
            if (no_line_start(cp) && w + cw <= s_content_w + 16) {
                w += cw;
                p += used;
                continue;
            }
            // 优先在最近一个空格处断，避免把英文单词劈开
            if (last_space && last_space > line_start) {
                push_line(static_cast<uint32_t>(line_start - text),
                          static_cast<uint32_t>(last_space - line_start), false);
                const uint8_t *q = last_space;
                while (q < p && *q == ' ') ++q;
                line_start = q;
                p = q;
            } else {
                push_line(static_cast<uint32_t>(line_start - text),
                          static_cast<uint32_t>(p - line_start), false);
                line_start = p;
            }
            last_space = nullptr;
            w = 0;
            continue;
        }

        if (cp == ' ') last_space = p;
        w += cw;
        p += used;
    }
    if (line_start < end) {
        push_line(static_cast<uint32_t>(line_start - text),
                  static_cast<uint32_t>(end - line_start), false);
    }

    if (s_line_count == 0) {
        set_diag("这本书是空的");
        return false;
    }

    // 分页容量：一页最少能放几行由行高决定——大字号时一行 21~31px，
    // 168px 普通页只装得下 6 行甚至 5 行，老的「行数/8」上界会低估页数，
    // 页表越界写直接砸坏堆（20px 字体开书必崩的根因），这里按实际行高算。
    const int pg_pitch = book_font_line_pitch();
    const int pg_gap = book_font_gap_pitch();
    int min_page_lines = s_page_max_h / (pg_pitch + pg_gap);
    if (min_page_lines < 1) min_page_lines = 1;
    const int need = s_line_count / min_page_lines + 4;
    if (need > s_page_cap) {
        auto *p2 = static_cast<uint32_t *>(heap_caps_realloc(
            s_page_first, sizeof(uint32_t) * static_cast<size_t>(need),
            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (!p2) {
            set_diag("页表内存不足");
            return false;
        }
        s_page_first = p2;
        s_page_cap = need;
    }
    s_page_count = 0;
    s_page_first[s_page_count++] = 0;
    const int pitch = book_font_line_pitch();
    const int gap = book_font_gap_pitch();
    const int max_lines = layout_max_lines();
    int h = 0, lines = 0;
    for (int i = 0; i < s_line_count; ++i) {
        const int add = pitch + (s_lines[i].gap ? gap : 0);
        if (lines > 0 && (lines >= max_lines || h + add > s_page_max_h)) {
            s_page_first[s_page_count++] = static_cast<uint32_t>(i);
            h = 0;
            lines = 0;
        }
        h += add;
        ++lines;
    }
    return true;
}

int page_line_count(int page)
{
    if (page < 0 || page >= s_page_count) return 0;
    const int start = s_page_first[page];
    const int end = (page + 1 < s_page_count) ? s_page_first[page + 1] : s_line_count;
    int n = end - start;
    const int max_lines = layout_max_lines();
    if (n > max_lines) n = max_lines;
    return n < 0 ? 0 : n;
}

// ---------- 目录扫描 ----------
// 中文字面量的字节长度（UTF-8），避免手写 3/6/9。
constexpr int lit_len(const char *s)
{
    int n = 0;
    while (s[n]) ++n;
    return n;
}

bool bytes_starts_with(const uint8_t *p, int n, const char *lit)
{
    const int l = lit_len(lit);
    return n >= l && std::memcmp(p, lit, static_cast<size_t>(l)) == 0;
}

bool bytes_ends_with(const uint8_t *p, int n, const char *lit)
{
    const int l = lit_len(lit);
    return n >= l && std::memcmp(p + n - l, lit, static_cast<size_t>(l)) == 0;
}

bool bytes_contains(const uint8_t *p, int n, const char *lit)
{
    const int l = lit_len(lit);
    if (l <= 0 || n < l) return false;
    for (int i = 0; i + l <= n; ++i)
        if (std::memcmp(p + i, lit, static_cast<size_t>(l)) == 0) return true;
    return false;
}

// 跳过行首缩进空白和 epub 常见的章节装饰符（§ ※ ◆ ★ ☆）。
// 部分网络 epub（如 SoBooKs 版《三体》）标题写成「§§第一章 ……」，
// 不跳过这些前缀就匹配不到「第X章」，目录会全空。
// 返回要跳过的字节数，build_toc 也据此把装饰符从目录标题里去掉。
int chapter_prefix_skip(const uint8_t *p, int n)
{
    int k = 0;
    for (;;) {
        if (n - k > 0 && (p[k] == ' ' || p[k] == '\t')) { ++k; continue; }
        if (n - k >= 3 && std::memcmp(p + k, "\xE3\x80\x80", 3) == 0) { k += 3; continue; } // 全角空格
        if (n - k >= 2 && std::memcmp(p + k, "\xC2\xA7", 2) == 0) { k += 2; continue; }      // §
        if (n - k >= 3 && std::memcmp(p + k, "\xE2\x80\xBB", 3) == 0) { k += 3; continue; }  // ※
        if (n - k >= 3 && std::memcmp(p + k, "\xE2\x97\x86", 3) == 0) { k += 3; continue; }  // ◆
        if (n - k >= 3 && std::memcmp(p + k, "\xE2\x98\x85", 3) == 0) { k += 3; continue; }  // ★
        if (n - k >= 3 && std::memcmp(p + k, "\xE2\x98\x86", 3) == 0) { k += 3; continue; }  // ☆
        break;
    }
    return k;
}

// 章节标题判定。宁可漏判也不要把正文段当标题，所以三条硬条件同时满足才算：
//   1) 整行以换行结束（gap），说明它本身就是独立的一行，不是折行产物；
//   2) 不超过 120 字节（40 个汉字），标题一般不会更长；
//   3) 不以句读标点收尾，正文句子常带。
bool is_chapter_head(const uint8_t *p, int n, bool gap)
{
    if (!gap || n <= 0 || n > 120) return false;
    static const char *const kEnds[] = {"。", "？", "！", "，", "、", "；", "：", "…"};
    for (const char *e : kEnds)
        if (bytes_ends_with(p, n, e)) return false;
    const int skip = chapter_prefix_skip(p, n);
    p += skip;
    n -= skip;
    if (n <= 0) return false;

    static const char *const kPrefix[] = {"序章", "序言", "序",   "楔子", "引子",
                                          "前言", "尾声", "后记", "终章", "番外",
                                          "外传", "附录", "后序", "缘起"};
    for (const char *s : kPrefix)
        if (bytes_starts_with(p, n, s)) return true;

    // 「第 X 章/节/回/卷/篇/集/幕」，在行首 24 字节内找关键字（「第一百二十三章」
    // 这种长序号要去到第 18 字节），避免正文里的「第三章讲到……」被算进来。
    if (bytes_starts_with(p, n, "第")) {
        const int lim = n < 24 ? n : 24;
        static const char *const kUnit[] = {"章", "节", "回", "卷", "篇", "集", "幕", "部"};
        for (const char *u : kUnit)
            if (bytes_contains(p + 3, lim - 3, u)) return true;
    }

    // 「卷一 风起」这类：卷 + 序号，排除「卷起袖子」这种动词开头。
    if (bytes_starts_with(p, n, "卷") && n > 3) {
        static const char *const kNum[] = {"一", "二", "三", "四", "五", "六",
                                           "七", "八", "九", "十", "零", "第",
                                           "壹", "贰", "叁", "肆", "伍", "陆"};
        for (const char *u : kNum)
            if (bytes_starts_with(p + 3, n - 3, u)) return true;
        if (p[3] >= '0' && p[3] <= '9') return true;
    }

    // 英文常见写法：Chapter 1 / CHAPTER IV / Part Two / Section 3
    if (bytes_starts_with(p, n, "Chapter") || bytes_starts_with(p, n, "CHAPTER") ||
        bytes_starts_with(p, n, "Part ") || bytes_starts_with(p, n, "PART ") ||
        bytes_starts_with(p, n, "Section") || bytes_starts_with(p, n, "SECTION")) {
        return true;
    }
    return false;
}

int page_of_line(int line)
{
    int lo = 0, hi = s_page_count - 1, ans = 0;
    while (lo <= hi) {
        const int mid = (lo + hi) / 2;
        if (s_page_first[mid] <= line) { ans = mid; lo = mid + 1; }
        else hi = mid - 1;
    }
    return ans;
}

// 字节偏移 → 行号（取偏移不超过 off 的最后一行）。行首偏移升序，可二分。
int line_at_or_before(uint32_t off)
{
    if (!s_lines || s_line_count <= 0) return 0;
    int lo = 0, hi = s_line_count - 1, ans = 0;
    while (lo <= hi) {
        const int mid = (lo + hi) / 2;
        if (s_lines[mid].off <= off) { ans = mid; lo = mid + 1; }
        else hi = mid - 1;
    }
    return ans;
}

// pos 处是空白字符就返回其字节数，否则 0。忽略半角/全角空格差异用于目录去重。
int ws_bytes(const uint8_t *p, int pos, int n)
{
    if (pos >= n) return 0;
    const uint8_t c = p[pos];
    if (c == ' ' || c == '\t' || c == '\r' || c == '\n') return 1;
    if (c == 0xE3 && pos + 2 < n && p[pos + 1] == 0x80 && p[pos + 2] == 0x80) return 3;
    return 0;
}

// 章节表（s_chaps）在打开书时由 scan_chapters_run 生成，目录页码改为
// 字节百分比展示，跳转走 book_store_goto_chapter()。

// ---------- NVS 进度 ----------
uint32_t fnv1a(const char *s)
{
    uint32_t h = 2166136261u;
    while (*s) {
        h ^= static_cast<uint8_t>(*s++);
        h *= 16777619u;
    }
    return h;
}

void progress_key(const char *file, char *out, size_t cap)
{
    std::snprintf(out, cap, "p%08x", static_cast<unsigned>(fnv1a(file)));
}

uint16_t load_progress(const char *file)
{
    char key[16];
    progress_key(file, key, sizeof(key));
    nvs_handle_t h;
    if (nvs_open(kNvsNamespace, NVS_READONLY, &h) != ESP_OK) return 0;
    uint32_t v = 0;
    const esp_err_t err = nvs_get_u32(h, key, &v);
    nvs_close(h);
    return (err == ESP_OK && v < 0xFFFF) ? static_cast<uint16_t>(v) : 0;
}

void save_progress(const char *file, uint16_t page)
{
    char key[16];
    progress_key(file, key, sizeof(key));
    nvs_handle_t h;
    if (nvs_open(kNvsNamespace, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u32(h, key, page);
    nvs_commit(h);
    nvs_close(h);
}

// 页号只在同一套排版口径下有效（普通/全屏页数差一倍），所以另存一份
// 「本页首行的字节偏移」当锚点，换模式或换字库后也能回到原处。
constexpr uint32_t kNoOffset = 0xFFFFFFFFu;

uint32_t load_progress_offset(const char *file)
{
    char key[16];
    std::snprintf(key, sizeof(key), "o%08x", static_cast<unsigned>(fnv1a(file)));
    nvs_handle_t h;
    if (nvs_open(kNvsNamespace, NVS_READONLY, &h) != ESP_OK) return kNoOffset;
    uint32_t v = kNoOffset;
    const esp_err_t err = nvs_get_u32(h, key, &v);
    nvs_close(h);
    return err == ESP_OK ? v : kNoOffset;
}

void save_progress_offset(const char *file, uint32_t off)
{
    char key[16];
    std::snprintf(key, sizeof(key), "o%08x", static_cast<unsigned>(fnv1a(file)));
    nvs_handle_t h;
    if (nvs_open(kNvsNamespace, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u32(h, key, off);
    nvs_commit(h);
    nvs_close(h);
}

// 当前页首行的字节偏移，没有内容时返回 0。
// 当前页首行的全局字节偏移（TXT = 文件偏移，epub = 解码偏移）。
// 这个锚点跨章节窗口、换字号、换全屏都有效，是进度与书签的唯一坐标。
uint32_t current_page_offset()
{
    if (s_page_count <= 0 || !s_lines || !s_page_first) return 0;
    const int line = s_page_first[s_page];
    if (line < 0 || line >= s_line_count) return 0;
    return s_seg_off + s_lines[line].off;
}

// 累计阅读时长的 key 与页进度共用文件名 hash，前缀换一个字母区分。
uint32_t load_seconds(const char *file)
{
    char key[16];
    std::snprintf(key, sizeof(key), "t%08x", static_cast<unsigned>(fnv1a(file)));
    nvs_handle_t h;
    if (nvs_open(kNvsNamespace, NVS_READONLY, &h) != ESP_OK) return 0;
    uint32_t v = 0;
    const esp_err_t err = nvs_get_u32(h, key, &v);
    nvs_close(h);
    return err == ESP_OK ? v : 0;
}

void save_seconds(const char *file, uint32_t sec)
{
    char key[16];
    std::snprintf(key, sizeof(key), "t%08x", static_cast<unsigned>(fnv1a(file)));
    nvs_handle_t h;
    if (nvs_open(kNvsNamespace, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u32(h, key, sec);
    nvs_commit(h);
    nvs_close(h);
}

// ---------- 今日阅读累计（跨天归零） ----------
// 只在「离开阅读器」结算时长时累加，所以一分钟以内的浮点误差不会滚成雪球。
// 跨天判断用本地日期；RTC 还没对上（年份 < 2024）时不做归零，避免时钟没同步
// 就把当天数据清空。
uint32_t today_date_key()
{
    const time_t now = time(nullptr);
    struct tm t = {};
    localtime_r(&now, &t);
    if (t.tm_year + 1900 < 2024) return 0;
    return static_cast<uint32_t>((t.tm_year + 1900) * 10000 +
                                 (t.tm_mon + 1) * 100 + t.tm_mday);
}

void add_today_seconds(uint32_t sec)
{
    if (sec == 0) return;
    const uint32_t day = today_date_key();
    nvs_handle_t h;
    if (nvs_open(kNvsNamespace, NVS_READWRITE, &h) != ESP_OK) return;
    uint32_t stored_day = 0, total = 0;
    if (nvs_get_u32(h, "rd_day", &stored_day) != ESP_OK) stored_day = 0;
    if (nvs_get_u32(h, "rd_sec", &total) != ESP_OK) total = 0;
    if (day != 0 && stored_day != day) {
        total = 0;
        stored_day = day;
    }
    total += sec;
    nvs_set_u32(h, "rd_day", stored_day);
    nvs_set_u32(h, "rd_sec", total);
    nvs_commit(h);
    nvs_close(h);
}

// ---------- NVS 阅读序号（书架排序用） ----------
uint32_t load_read_seq()
{
    nvs_handle_t h;
    if (nvs_open(kNvsNamespace, NVS_READONLY, &h) != ESP_OK) return 0;
    uint32_t v = 0;
    const esp_err_t err = nvs_get_u32(h, "seq", &v);
    nvs_close(h);
    return err == ESP_OK ? v : 0;
}

void save_read_seq(uint32_t v)
{
    nvs_handle_t h;
    if (nvs_open(kNvsNamespace, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u32(h, "seq", v);
    nvs_commit(h);
    nvs_close(h);
}

uint32_t load_book_seq(const char *file)
{
    char key[16];
    std::snprintf(key, sizeof(key), "r%08x", static_cast<unsigned>(fnv1a(file)));
    nvs_handle_t h;
    if (nvs_open(kNvsNamespace, NVS_READONLY, &h) != ESP_OK) return 0;
    uint32_t v = 0;
    const esp_err_t err = nvs_get_u32(h, key, &v);
    nvs_close(h);
    return err == ESP_OK ? v : 0;
}

void save_book_seq(const char *file, uint32_t v)
{
    char key[16];
    std::snprintf(key, sizeof(key), "r%08x", static_cast<unsigned>(fnv1a(file)));
    nvs_handle_t h;
    if (nvs_open(kNvsNamespace, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u32(h, key, v);
    nvs_commit(h);
    nvs_close(h);
}

// ---------- NVS 书签 ----------
// 书签：8 个条目打包成 blob（锚点 4B + 摘录 56B），key 前缀 B。
// 按字节锚点记录，跨章节窗口、换字号、换全屏都有效；旧的按页号存的
// 书签（key 前缀 b）在新格式里自然失效。
void bookmark_key(const char *file, char *out, size_t cap)
{
    std::snprintf(out, cap, "B%08x", static_cast<unsigned>(fnv1a(file)));
}

void load_bookmarks(const char *file)
{
    s_bookmark_count = 0;
    for (int i = 0; i < kMaxBookmarks; ++i) {
        s_bookmarks[i].anchor = kNoBookmark;
        s_bookmarks[i].text[0] = '\0';
    }
    if (!file || !*file) return;
    char key[16];
    bookmark_key(file, key, sizeof(key));
    nvs_handle_t h;
    if (nvs_open(kNvsNamespace, NVS_READONLY, &h) != ESP_OK) return;
    Bookmark raw[kMaxBookmarks] = {};
    size_t len = sizeof(raw);
    const esp_err_t err = nvs_get_blob(h, key, raw, &len);
    nvs_close(h);
    if (err != ESP_OK || len != sizeof(raw)) return;
    for (int i = 0; i < kMaxBookmarks; ++i) {
        if (raw[i].anchor == kNoBookmark || raw[i].anchor == 0) continue;
        s_bookmarks[s_bookmark_count++] = raw[i];
    }
    // 按锚点升序
    for (int i = 1; i < s_bookmark_count; ++i) {
        const Bookmark t = s_bookmarks[i];
        int j = i - 1;
        while (j >= 0 && s_bookmarks[j].anchor > t.anchor) {
            s_bookmarks[j + 1] = s_bookmarks[j];
            --j;
        }
        s_bookmarks[j + 1] = t;
    }
    ESP_LOGI(kTag, "bookmarks: %d loaded", s_bookmark_count);
}

void save_bookmarks(const char *file)
{
    if (!file || !*file) return;
    char key[16];
    bookmark_key(file, key, sizeof(key));
    nvs_handle_t h;
    if (nvs_open(kNvsNamespace, NVS_READWRITE, &h) != ESP_OK) return;
    Bookmark raw[kMaxBookmarks];
    for (int i = 0; i < kMaxBookmarks; ++i) {
        if (i < s_bookmark_count) raw[i] = s_bookmarks[i];
        else { raw[i].anchor = kNoBookmark; raw[i].text[0] = '\0'; }
    }
    nvs_set_blob(h, key, raw, sizeof(raw));
    nvs_commit(h);
    nvs_close(h);
}

// ---------- 目录 ----------
bool has_book_ext(const char *name)
{
    const size_t n = std::strlen(name);
    if (n < 5) return false;
    const char *dot = std::strrchr(name, '.');
    if (!dot) return false;
    char ext[8];
    std::snprintf(ext, sizeof(ext), "%s", dot);
    for (char *q = ext; *q; ++q) *q = static_cast<char>(tolower(*q));
    return std::strcmp(ext, ".txt") == 0 || std::strcmp(ext, ".epub") == 0;
}

bool contains_cjk(const char *s)
{
    const auto *p = reinterpret_cast<const unsigned char *>(s);
    while (*p) {
        if (*p >= 0xE0) return true;
        ++p;
    }
    return false;
}

// 文件名 "书名 - 作者.txt" / "书名_作者.txt" 都能拆。
void parse_names(const char *file, BookMeta *m)
{
    char stem[128];
    copy_str(stem, sizeof(stem), file);
    char *dot = std::strrchr(stem, '.');
    if (dot) *dot = '\0';

    char *sep = std::strstr(stem, " - ");
    if (!sep) sep = std::strchr(stem, '_');
    char *author = nullptr;
    if (sep) {
        *sep = '\0';
        author = sep + (sep[1] == ' ' ? 3 : 1);
    }
    while (*stem == ' ') std::memmove(stem, stem + 1, std::strlen(stem));
    if (author) {
        while (*author == ' ' || *author == '-' || *author == '_') ++author;
        copy_str(m->author, sizeof(m->author), author);
    }
    if (contains_cjk(stem)) {
        copy_str(m->title_zh, sizeof(m->title_zh), stem);
    } else {
        copy_str(m->title_en, sizeof(m->title_en), stem);
    }
}

bool ensure_dir(const char *path)
{
    struct stat st = {};
    if (stat(path, &st) == 0) return S_ISDIR(st.st_mode) != 0;
    if (mkdir(path, 0755) != 0) {
        ESP_LOGW(kTag, "mkdir %s failed", path);
        return false;
    }
    return true;
}

void seed_sample_if_missing()
{
    DIR *d = opendir(kBookDir);
    if (d) {
        bool has = false;
        while (auto *e = readdir(d)) {
            if (e->d_name[0] == '.') continue;
            if (has_book_ext(e->d_name)) { has = true; break; }
        }
        closedir(d);
        if (has) return;
    } else if (!ensure_dir(kBookDir)) {
        set_diag("无法创建 /sdcard/book 目录");
        return;
    }

    char path[160];
    if (!join_path(path, sizeof(path), kBookDir, kSampleBookName)) {
        set_diag("样例书路径过长");
        return;
    }
    FILE *f = std::fopen(path, "wb");
    if (!f) {
        ESP_LOGW(kTag, "seed sample failed: cannot open %s", path);
        set_diag("书库为空，且写入样例书失败");
        return;
    }
    const size_t len = std::strlen(kSampleBookText);
    const size_t wrote = std::fwrite(kSampleBookText, 1, len, f);
    std::fclose(f);
    ESP_LOGI(kTag, "seeded sample book %s (%u/%u bytes)", path,
             static_cast<unsigned>(wrote), static_cast<unsigned>(len));
}

void log_font_dir()
{
    DIR *d = opendir(kFontDir);
    if (!d) {
        ESP_LOGI(kTag, "font dir %s not found", kFontDir);
        return;
    }
    int bin = 0, ttf = 0, other = 0;
    while (auto *e = readdir(d)) {
        if (e->d_name[0] == '.') continue;
        const char *dot = std::strrchr(e->d_name, '.');
        if (!dot) { ++other; continue; }
        if (strcasecmp(dot, ".bin") == 0) ++bin;
        else if (strcasecmp(dot, ".ttf") == 0) ++ttf;
        else ++other;
    }
    closedir(d);
    ESP_LOGI(kTag, "font dir: %d bin, %d ttf, %d other (not loaded yet)", bin, ttf, other);
}

// 最近读过的排前面；都没读过（序号 0）时按文件名，保证顺序稳定。
int cmp_book(const void *a, const void *b)
{
    const auto *x = static_cast<const BookMeta *>(a);
    const auto *y = static_cast<const BookMeta *>(b);
    if (x->last_seq != y->last_seq) return x->last_seq < y->last_seq ? 1 : -1;
    return std::strcmp(x->file, y->file);
}

int index_of_file(const char *file)
{
    if (!file || !*file) return -1;
    for (int i = 0; i < s_count; ++i)
        if (std::strcmp(s_books[i].file, file) == 0) return i;
    return -1;
}

void free_open_state()
{
    if (s_win && s_win_owned) { heap_caps_free(s_win); }
    s_win = nullptr;
    s_win_len = 0;
    s_win_owned = false;
    if (s_raw) { heap_caps_free(s_raw); s_raw = nullptr; }
    s_raw_cap = 0;
    if (s_epub) { heap_caps_free(s_epub); s_epub = nullptr; }
    s_epub_len = 0;
    if (s_lines) { heap_caps_free(s_lines); s_lines = nullptr; }
    if (s_page_first) { heap_caps_free(s_page_first); s_page_first = nullptr; }
    s_line_count = 0;
    s_line_cap = 0;
    s_page_count = 0;
    s_page_cap = 0;
    s_page = 0;
    s_seg_off = 0;
    s_seg_end = 0;
    s_seg_chap = -1;
    s_seg_index = 0;
    s_bookmark_count = 0;
    for (int i = 0; i < kMaxBookmarks; ++i) {
        s_bookmarks[i].anchor = kNoBookmark;
        s_bookmarks[i].text[0] = '\0';
    }
    s_open_index = -1;
    s_book_size = 0;
    s_is_epub = false;
    s_book_path[0] = '\0';
}

// ---------- 段（章节窗口）载入 ----------

// 每段覆盖的原始字节预算。TXT 是文件字节，epub 是解码字节。
uint32_t seg_budget(void)
{
    return static_cast<uint32_t>(kRawChunk);
}

int seg_count_of(int chap)
{
    if (chap < 0 || chap >= s_chap_count) return 0;
    const uint32_t span = s_chaps[chap].end - s_chaps[chap].off;
    return static_cast<int>((span + seg_budget() - 1) / seg_budget());
}

int chapter_of_offset(uint32_t off)
{
    int lo = 0, hi = s_chap_count - 1, ans = 0;
    while (lo <= hi) {
        const int mid = (lo + hi) / 2;
        if (s_chaps[mid].off <= off) { ans = mid; lo = mid + 1; }
        else hi = mid - 1;
    }
    return ans;
}

int seg_index_of(int chap, uint32_t off)
{
    if (chap < 0 || chap >= s_chap_count) return 0;
    uint32_t rel = off - s_chaps[chap].off;
    const uint32_t budget = seg_budget();
    const uint32_t span = s_chaps[chap].end - s_chaps[chap].off;
    if (rel >= span) rel = span ? span - 1 : 0;
    return static_cast<int>(rel / budget);
}

bool ensure_win_buffers(void)
{
    if (!s_win) {
        s_win = static_cast<uint8_t *>(heap_caps_malloc(
            kWinBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (!s_win) {
            set_diag("内存不足，开不了这本书");
            return false;
        }
        s_win_owned = true;
    }
    if (!s_raw) {
        s_raw = static_cast<uint8_t *>(heap_caps_malloc(
            kStreamRaw, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (!s_raw) {
            set_diag("内存不足，开不了这本书");
            return false;
        }
        s_raw_cap = kStreamRaw;
    }
    return true;
}

// 载入一个段的文本到 s_win（不排版）。成功返回 true。
bool load_segment_text(int chap, int seg)
{
    if (chap < 0 || chap >= s_chap_count) return false;
    const Chapter &c = s_chaps[chap];
    const uint32_t budget = seg_budget();
    const uint32_t seg_off = c.off + static_cast<uint32_t>(seg) * budget;
    if (seg_off >= c.end) return false;
    const uint32_t seg_end =
        (c.end < seg_off + budget) ? c.end : seg_off + budget;

    if (s_win && s_win_owned) { heap_caps_free(s_win); s_win = nullptr; }
    s_win_owned = false;
    s_win_len = 0;
    s_seg_off = seg_off;
    s_seg_end = seg_off;
    s_seg_chap = chap;
    s_seg_index = seg;

    if (s_is_epub) {
        // epub 纯文字已整体在内存里，窗口直接指向它。
        s_win = s_epub + seg_off;
        s_win_len = seg_end - seg_off;
        s_seg_end = seg_end;
        return s_win_len > 0;
    }

    if (!ensure_win_buffers()) return false;
    FILE *f = std::fopen(s_book_path, "rb");
    if (!f) {
        set_diag("打开文件失败");
        return false;
    }
    if (std::fseek(f, static_cast<long>(seg_off), SEEK_SET) != 0) {
        std::fclose(f);
        set_diag("读取文件失败");
        return false;
    }
    StreamIt it;
    it.f = f;
    it.buf = s_raw;
    it.buf_cap = s_raw_cap;
    it.buf_base = seg_off;
    it.ip = 0;
    it.end_ = 0;
    it.src = seg_off;
    size_t o = 0;
    uint32_t cp;
    while (o + 4 <= kWinBytes && it_next(it, &cp) && it.src < seg_end) {
        o += encode_utf8(s_win + o, cp);
    }
    std::fclose(f);
    if (o == 0) {
        set_diag("读取文件失败");
        return false;
    }
    s_win_len = o;
    // 段终点 = 最后一个完整字符之后（it.src），保证跨段不丢字、不重字。
    s_seg_end = it.src > seg_off ? it.src : seg_off;
    return true;
}

// 载入段并排版分页。
bool load_segment(int chap, int seg)
{
    if (!load_segment_text(chap, seg)) return false;
    if (!layout_text()) return false;
    return true;
}

// 段内翻页/跳章之后统一落盘进度。
void save_current_progress(void)
{
    if (s_open_index < 0 || s_open_index >= s_count) return;
    const BookMeta &m = s_books[s_open_index];
    save_progress(m.file, static_cast<uint16_t>(s_page));
    save_progress_offset(m.file, current_page_offset());
    s_books[s_open_index].progress = static_cast<uint16_t>(s_page);
}

}  // namespace

// ---------------- 公共接口 ----------------

int book_store_refresh(void)
{
    StoreLock lock;
    if (!lock.held) {
        set_diag("书库忙，稍后再试");
        return 0;
    }
    s_count = 0;
    s_read_seq = load_read_seq();
    // 首次进阅读模块时 RomStore 可能还在异步挂卡，这里给最多约 1 秒的重试，
    // 否则会先扫出 0 本、显示空书库，用户以为卡没插好。
    bool mounted = rom_store_mount();
    for (int i = 0; i < 10 && !mounted; ++i) {
        vTaskDelay(pdMS_TO_TICKS(100));
        mounted = rom_store_mount();
    }
    if (!mounted) {
        set_diag("未检测到 TF 卡");
        return 0;
    }
    if (!ensure_dir(kBookDir)) {
        set_diag("无法创建 /sdcard/book 目录");
        return 0;
    }
    seed_sample_if_missing();
    log_font_dir();

    DIR *d = opendir(kBookDir);
    if (!d) {
        set_diag("无法打开 /sdcard/book 目录");
        return 0;
    }
    while (auto *e = readdir(d)) {
        if (e->d_name[0] == '.') continue;
        if (!has_book_ext(e->d_name)) continue;
        if (s_count >= BOOK_STORE_MAX) break;

        char path[512];
        if (!join_path(path, sizeof(path), kBookDir, e->d_name)) continue;
        struct stat st = {};
        if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) continue;

        BookMeta &m = s_books[s_count];
        std::memset(&m, 0, sizeof(m));
        copy_str(m.file, sizeof(m.file), e->d_name);
        m.size = static_cast<uint32_t>(st.st_size);
        const char *dot = std::strrchr(e->d_name, '.');
        m.type = (dot && strcasecmp(dot, ".epub") == 0) ? BOOK_TYPE_EPUB : BOOK_TYPE_TXT;
        parse_names(e->d_name, &m);
        m.pages = 0;
        m.progress = load_progress(m.file);
        m.seconds = load_seconds(m.file);
        m.last_seq = load_book_seq(m.file);
        ++s_count;
    }
    closedir(d);

    if (s_count > 1) qsort(s_books, s_count, sizeof(BookMeta), cmp_book);
    // 扫描前若还有书开着（正常流程不会），把打开下标挪到新位置，
    // 否则后面保存进度会写错书。
    if (s_open_index >= 0) s_open_index = index_of_file(s_cur_file);

    if (s_count == 0) {
        set_diag("书库为空，拷 .txt 到 /sdcard/book");
        return 0;
    }
    set_diag("ok");
    ESP_LOGI(kTag, "scanned %d books in %s", s_count, kBookDir);
    for (int i = 0; i < s_count; ++i) {
        ESP_LOGI(kTag, "  [%d] %s  %u bytes  type=%d  progress=%u", i,
                 s_books[i].file, static_cast<unsigned>(s_books[i].size),
                 static_cast<int>(s_books[i].type),
                 static_cast<unsigned>(s_books[i].progress));
    }
    return s_count;
}

int book_store_count(void)
{
    return s_count;
}

const BookMeta *book_store_meta(int index)
{
    if (index < 0 || index >= s_count) return nullptr;
    return &s_books[index];
}

bool book_store_open(int index)
{
    StoreLock lock;
    if (!lock.held) {
        set_diag("书库忙，稍后再试");
        return false;
    }
    if (index < 0 || index >= s_count) {
        set_diag("书目越界");
        return false;
    }
    book_font_load();
    BookMeta &m = s_books[index];
    if (m.size == 0) {
        set_diag("文件是空的");
        return false;
    }

    char path[512];
    if (!join_path(path, sizeof(path), kBookDir, m.file)) {
        set_diag("文件路径过长");
        return false;
    }
    const int64_t t_open_us = esp_timer_get_time();

    // 先释放上一本书占的 PSRAM，再分配新书，避免峰值叠加。
    free_open_state();
    s_is_epub = (m.type == BOOK_TYPE_EPUB);
    std::snprintf(s_book_path, sizeof(s_book_path), "%s", path);

    if (s_is_epub) {
        // epub：解出纯文字（UTF-8）常驻（≤4MB），章节与排版都在它上面做。
        char diag[96] = {};
        book_epub::Alloc ea;
        ea.malloc_fn = epub_alloc;
        ea.free_fn = epub_free;
        ea.inflate = epub_inflate;
        ea.inflate_ctx = nullptr;
        ea.max_text = kMaxEpubText;
        book_epub::ExtractResult er;
        if (!epub_extract_big_stack(path, ea, &er, diag, sizeof(diag))) {
            set_diag(diag[0] ? diag : "epub 打开失败");
            return false;
        }
        if (er.len == 0) {
            ea.free_fn(er.text);
            set_diag("这本书是空的");
            return false;
        }
        s_epub = reinterpret_cast<uint8_t *>(er.text);
        s_epub_len = er.len;
        s_book_size = er.len;
        // epub 文本已在内存，直接迭代扫章节。
        StreamIt it;
        it.mem = s_epub;
        it.mem_len = s_epub_len;
        it.buf = s_epub;
        it.ip = 0;
        it.end_ = s_epub_len;
        it.buf_base = 0;
        scan_chapters_run(it);
        if (s_chap_count <= 0) {
            set_diag("章节扫描失败");
            return false;
        }
    } else {
        // TXT：不再整本载入，也不再限制 2MB。先流式扫一遍章节目录
        //（只记每章的字节区间，5MB 的书约 1~2 秒），阅读时按章载入。
        set_diag("正在扫描章节…");
        FILE *f = std::fopen(path, "rb");
        if (!f) {
            set_diag("打开文件失败");
            return false;
        }
        StreamIt it;
        it.f = f;
        it.buf = static_cast<uint8_t *>(heap_caps_malloc(
            kStreamRaw, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        it.buf_cap = kStreamRaw;
        if (!it.buf) {
            std::fclose(f);
            set_diag("内存不足，扫不了章节");
            return false;
        }
        scan_chapters_run(it);
        heap_caps_free(it.buf);
        std::fclose(f);
        s_book_size = m.size;
        if (s_chap_count <= 0) {
            set_diag("章节扫描失败");
            return false;
        }
    }
    // 末章终点统一压到全书末尾（扫描循环里 it.src 停在最后一个完整字符，
    // 与文件末尾可能有出入；epub 则是解码长度，天然精确）。
    if (s_chap_count > 0) s_chaps[s_chap_count - 1].end = s_book_size;

    // 按字节锚点恢复进度：锚点定位到章 → 段 → 段内页，跨字号/全屏都有效。
    int page = 0;
    const uint32_t anchor = load_progress_offset(m.file);
    bool restored = false;
    if (anchor != kNoOffset && anchor < s_book_size) {
        const int chap = chapter_of_offset(anchor);
        const int seg = seg_index_of(chap, anchor);
        if (load_segment(chap, seg)) {
            const int line = line_at_or_before(anchor - s_seg_off);
            page = page_of_line(line);
            restored = true;
        }
    }
    if (!restored && !load_segment(0, 0)) {
        free_open_state();
        return false;
    }
    if (page >= s_page_count) page = s_page_count - 1;
    if (page < 0) page = 0;
    s_page = page;

    s_open_index = index;
    copy_str(s_cur_file, sizeof(s_cur_file), m.file);
    // 记一次「最近阅读」：全局序号 +1 并落到这本书上，书架据此排序。
    if (s_read_seq == 0) s_read_seq = load_read_seq();
    ++s_read_seq;
    save_read_seq(s_read_seq);
    save_book_seq(m.file, s_read_seq);
    s_books[index].last_seq = s_read_seq;

    const int saved = m.progress;
    m.pages = static_cast<uint16_t>(s_page_count);
    (void)saved;

    const int64_t t_layout_us = esp_timer_get_time();
    load_bookmarks(m.file);
    save_current_progress();
    ESP_LOGI(kTag, "opened [%d] %s enc=%s size=%uKB chaps=%d seg=(%d,%d) "
             "seg_bytes=%u lines=%d pages=%d at page %d psram_free=%uKB, %lldms",
             index, m.file, s_is_epub ? "epub" : "txt",
             static_cast<unsigned>(s_book_size / 1024), s_chap_count,
             s_seg_chap, s_seg_index,
             static_cast<unsigned>(s_seg_end - s_seg_off), s_line_count,
             s_page_count, s_page,
             static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024),
             static_cast<long long>((t_layout_us - t_open_us) / 1000));
    set_diag("ok");
    return true;
}

void book_store_close(void)
{
    StoreLock lock;
    if (!lock.held) return;
    if (s_open_index >= 0 && s_open_index < s_count) {
        save_current_progress();
    }
    free_open_state();
    s_open_index = -1;
    s_cur_file[0] = '\0';
    // 正文实例的字库只在读书时才需要，回书架就释放（大的字号库 1.5MB），
    // 下次打开书时 book_store_open 会自动重新加载。
    book_font_unload();
}

int book_store_resort_recent(void)
{
    if (s_count <= 0) return -1;
    StoreLock lock;
    if (!lock.held) return -1;
    if (s_count > 1) qsort(s_books, s_count, sizeof(BookMeta), cmp_book);
    if (s_open_index >= 0) s_open_index = index_of_file(s_cur_file);
    return s_open_index;
}

bool book_store_is_open(void)
{
    return s_open_index >= 0;
}

int book_store_open_index(void)
{
    return s_open_index;
}

int book_store_page_count(void)
{
    return s_page_count;
}

int book_store_current_page(void)
{
    return s_page;
}

bool book_store_goto_page(int page)
{
    if (s_page_count <= 0) return false;
    if (page < 0) page = 0;
    if (page >= s_page_count) page = s_page_count - 1;
    if (page == s_page) return false;
    s_page = page;
    save_current_progress();
    return true;
}

bool book_store_set_fullscreen(bool on)
{
    if (s_full == on) return true;
    s_full = on;
    s_content_w = on ? kFullContentWidth : kContentWidth;
    s_page_max_h = on ? kFullPageMaxHeight : kPageMaxHeight;
    if (s_open_index < 0) return true;   // 没开书，下次打开按新口径分页
    StoreLock lock;
    if (!lock.held) return false;

    const uint32_t anchor = current_page_offset();
    if (!layout_text()) return false;
    s_page = page_of_line(line_at_or_before(anchor - s_seg_off));
    ESP_LOGI(kTag, "fullscreen=%d seg=(%d,%d) pages=%d page=%d", on ? 1 : 0,
             s_seg_chap, s_seg_index, s_page_count, s_page);
    return true;
}

bool book_store_fullscreen(void)
{
    return s_full;
}

// ---------- 字库 ----------

namespace {
struct FontEntry {
    char name[56];
    int px;
};
constexpr int kMaxFonts = 12;
FontEntry s_fonts[kMaxFonts];
int s_font_count = 0;

int cmp_font(const void *a, const void *b)
{
    return std::strcmp(static_cast<const FontEntry *>(a)->name,
                       static_cast<const FontEntry *>(b)->name);
}
} // namespace

void book_store_refresh_fonts(void)
{
    s_font_count = 0;
    DIR *d = opendir(kFontDir);
    if (!d) return;
    while (auto *e = readdir(d)) {
        if (s_font_count >= kMaxFonts) break;
        if (e->d_name[0] == '.') continue;
        const char *dot = std::strrchr(e->d_name, '.');
        if (!dot || std::strcmp(dot, ".bin") != 0) continue;
        char path[160];
        if (!join_path(path, sizeof(path), kFontDir, e->d_name)) continue;
        FILE *f = std::fopen(path, "rb");
        if (!f) continue;
        uint8_t head[8] = {};
        const size_t got = std::fread(head, 1, sizeof(head), f);
        std::fclose(f);
        // 只认 FPX1 且字号合理的文件，坏文件不进列表。
        if (got != sizeof(head) || std::memcmp(head, "FPX1", 4) != 0) continue;
        const int px = head[6] | (head[7] << 8);
        if (px <= 0 || px > 64) continue;
        FontEntry &fe = s_fonts[s_font_count++];
        size_t nlen = std::strlen(e->d_name);
        if (nlen >= sizeof(fe.name)) nlen = sizeof(fe.name) - 1;
        std::memcpy(fe.name, e->d_name, nlen);
        fe.name[nlen] = '\0';
        fe.px = px;
    }
    closedir(d);
    if (s_font_count > 1) {
        qsort(s_fonts, s_font_count, sizeof(FontEntry), cmp_font);
    }
    ESP_LOGI(kTag, "font scan: %d usable in %s", s_font_count, kFontDir);
}

int book_store_font_count(void)
{
    return s_font_count;
}

const char *book_store_font_name(int i)
{
    if (i < 0 || i >= s_font_count) return nullptr;
    return s_fonts[i].name;
}

int book_store_font_px(int i)
{
    if (i < 0 || i >= s_font_count) return 0;
    return s_fonts[i].px;
}

int book_store_active_font_index(void)
{
    char cur[64];
    if (!book_font_active_name(cur, sizeof(cur))) return -1;
    for (int i = 0; i < s_font_count; ++i) {
        if (std::strcmp(s_fonts[i].name, cur) == 0) return i;
    }
    return -1;
}

bool book_store_select_font(int i)
{
    if (i < 0 || i >= s_font_count) return false;
    StoreLock lock;
    if (!lock.held) {
        set_diag("书库忙，稍后再试");
        return false;
    }
    if (s_open_index < 0 || s_open_index >= s_count) {
        set_diag("先打开一本书再换字体");
        return false;
    }
    const uint32_t anchor = current_page_offset();
    char prev[64];
    book_font_active_name(prev, sizeof(prev));
    if (!book_font_set_active(s_fonts[i].name)) {
        set_diag("字体切换失败");
        return false;
    }
    if (!book_font_load_named(s_fonts[i].name)) {
        // 新字库载入失败（文件损坏等），回滚到之前的字库。
        book_font_load_named(prev);
        set_diag("字库载入失败，已还原");
        return false;
    }
    if (!layout_text()) return false;
    s_page = page_of_line(line_at_or_before(anchor - s_seg_off));
    if (s_page < 0) s_page = 0;
    if (s_page >= s_page_count) s_page = s_page_count - 1;
    save_current_progress();
    ESP_LOGI(kTag, "font -> %s px=%d seg=(%d,%d) pages=%d page=%d", s_fonts[i].name,
             s_fonts[i].px, s_seg_chap, s_seg_index, s_page_count, s_page);
    return true;
}

int book_store_page_lines(int page)
{
    return page_line_count(page);
}

const char *book_store_line(int page, int nth, int *out_len, bool *out_gap)
{
    const int count = page_line_count(page);
    if (nth < 0 || nth >= count) return nullptr;
    const Line &ln = s_lines[s_page_first[page] + nth];
    if (out_len) *out_len = ln.len;
    if (out_gap) *out_gap = ln.gap != 0;
    return reinterpret_cast<const char *>(s_win + ln.off);
}

int book_store_copy_line(int page, int nth, char *buf, int cap, bool *out_gap)
{
    if (!buf || cap <= 0) return 0;
    int len = 0;
    const char *src = book_store_line(page, nth, &len, out_gap);
    if (!src) {
        buf[0] = '\0';
        return 0;
    }
    if (len > cap - 1) len = cap - 1;
    std::memcpy(buf, src, static_cast<size_t>(len));
    buf[len] = '\0';
    return len;
}

int book_store_progress_of(int index)
{
    if (index < 0 || index >= s_count) return 0;
    return s_books[index].progress;
}

int book_store_open_progress(void)
{
    return s_page;
}

// ---------- 目录（章节表） ----------
int book_store_toc_count(void)
{
    return s_chap_count;
}

// 第 i 章在全书中的位置（字节百分比 0~100），目录行右侧展示用。
int book_store_toc_percent(int i)
{
    if (i < 0 || i >= s_chap_count || s_book_size <= 0) return 0;
    int pct = static_cast<int>(static_cast<uint64_t>(s_chaps[i].off) * 100 / s_book_size);
    return pct > 100 ? 100 : pct;
}

int book_store_toc_title(int i, char *buf, int cap)
{
    if (!buf || cap <= 0) return 0;
    buf[0] = '\0';
    if (i < 0 || i >= s_chap_count) return 0;
    int len = static_cast<int>(std::strlen(s_chaps[i].title));
    if (len > cap - 1) len = cap - 1;
    std::memcpy(buf, s_chaps[i].title, static_cast<size_t>(len));
    buf[len] = '\0';
    return len;
}

// 当前阅读位置落在第几章（按段所属章节算）。
int book_store_current_chapter(void)
{
    return s_seg_chap;
}

// 全书阅读进度（按当前页首行锚点算字节百分比）。
int book_store_percent(void)
{
    if (s_book_size <= 0) return 0;
    const uint32_t anchor = current_page_offset();
    int pct = static_cast<int>(static_cast<uint64_t>(anchor) * 100 / s_book_size);
    return pct > 100 ? 100 : pct;
}

// 跳到第 i 章开头（i 为目录下标）。段按锚点算不需要。
bool book_store_goto_chapter(int i)
{
    if (s_open_index < 0 || i < 0 || i >= s_chap_count) return false;
    StoreLock lock;
    if (!lock.held) {
        set_diag("书库忙，稍后再试");
        return false;
    }
    if (!load_segment(i, 0)) return false;
    s_page = 0;
    save_current_progress();
    ESP_LOGI(kTag, "goto chapter %d seg_bytes=%u", i,
             static_cast<unsigned>(s_seg_end - s_seg_off));
    return true;
}

// 翻页（自动跨段/跨章）。delta>0 后翻，<0 前翻，到全书边界返回 false。
bool book_store_advance_page(int delta)
{
    if (s_open_index < 0 || s_chap_count <= 0 || delta == 0) return false;
    StoreLock lock;
    if (!lock.held) {
        set_diag("书库忙，稍后再试");
        return false;
    }
    bool ok = false;
    if (delta > 0) {
        if (s_page + 1 < s_page_count) {
            s_page = s_page + 1;
            ok = true;
        } else if (s_seg_index + 1 < seg_count_of(s_seg_chap)) {
            if (load_segment(s_seg_chap, s_seg_index + 1)) { s_page = 0; ok = true; }
        } else if (s_seg_chap + 1 < s_chap_count) {
            if (load_segment(s_seg_chap + 1, 0)) { s_page = 0; ok = true; }
        }
    } else {
        if (s_page > 0) {
            s_page = s_page - 1;
            ok = true;
        } else if (s_seg_index > 0) {
            if (load_segment(s_seg_chap, s_seg_index - 1)) {
                s_page = s_page_count > 0 ? s_page_count - 1 : 0;
                ok = true;
            }
        } else if (s_seg_chap > 0) {
            const int prev = s_seg_chap - 1;
            const int segs = seg_count_of(prev);
            if (load_segment(prev, segs - 1)) {
                s_page = s_page_count > 0 ? s_page_count - 1 : 0;
                ok = true;
            }
        }
    }
    if (ok) save_current_progress();
    return ok;
}

// ---------- 书签（字节锚点版） ----------
bool book_store_is_bookmarked_here(void)
{
    const uint32_t anchor = current_page_offset();
    for (int i = 0; i < s_bookmark_count; ++i)
        if (s_bookmarks[i].anchor == anchor) return true;
    return false;
}

int book_store_bookmark_count(void)
{
    return s_bookmark_count;
}

// 第 i 个书签的摘录文案（建书签时那页的首行）。
int book_store_bookmark_label(int i, char *buf, int cap)
{
    if (!buf || cap <= 0) return 0;
    buf[0] = '\0';
    if (i < 0 || i >= s_bookmark_count) return 0;
    std::snprintf(buf, static_cast<size_t>(cap), "%s", s_bookmarks[i].text);
    return static_cast<int>(std::strlen(buf));
}

// 跳到第 i 个书签：按锚点定位章节、段和段内页。
bool book_store_bookmark_goto(int i)
{
    if (s_open_index < 0 || i < 0 || i >= s_bookmark_count) return false;
    StoreLock lock;
    if (!lock.held) {
        set_diag("书库忙，稍后再试");
        return false;
    }
    const uint32_t anchor = s_bookmarks[i].anchor;
    if (anchor == kNoBookmark || anchor >= s_book_size) return false;
    const int chap = chapter_of_offset(anchor);
    if (!load_segment(chap, seg_index_of(chap, anchor))) return false;
    s_page = page_of_line(line_at_or_before(anchor - s_seg_off));
    if (s_page >= s_page_count) s_page = s_page_count - 1;
    if (s_page < 0) s_page = 0;
    save_current_progress();
    return true;
}

// 删除第 i 个书签（不动阅读位置）。返回 true 表示删掉了。
bool book_store_bookmark_remove(int i)
{
    if (s_open_index < 0 || i < 0 || i >= s_bookmark_count) return false;
    StoreLock lock;
    if (!lock.held) return false;
    const uint32_t anchor = s_bookmarks[i].anchor;
    for (int k = i; k + 1 < s_bookmark_count; ++k) {
        s_bookmarks[k] = s_bookmarks[k + 1];
    }
    --s_bookmark_count;
    s_bookmarks[s_bookmark_count].anchor = kNoBookmark;
    s_bookmarks[s_bookmark_count].text[0] = '\0';
    save_bookmarks(s_books[s_open_index].file);
    ESP_LOGI(kTag, "bookmark removed @%u, %d left", static_cast<unsigned>(anchor),
             s_bookmark_count);
    return true;
}

// 在当前页加/删书签。返回 1 新增、0 移除、-1 已满。page 参数保留仅为兼容。
int book_store_toggle_bookmark(int page)
{
    (void)page;
    if (s_open_index < 0 || s_page_count <= 0) return -1;
    StoreLock lock;
    if (!lock.held) return -1;

    const uint32_t anchor = current_page_offset();
    for (int i = 0; i < s_bookmark_count; ++i) {
        if (s_bookmarks[i].anchor != anchor) continue;
        for (int k = i; k + 1 < s_bookmark_count; ++k) {
            s_bookmarks[k] = s_bookmarks[k + 1];
        }
        --s_bookmark_count;
        s_bookmarks[s_bookmark_count].anchor = kNoBookmark;
        s_bookmarks[s_bookmark_count].text[0] = '\0';
        save_bookmarks(s_books[s_open_index].file);
        ESP_LOGI(kTag, "bookmark removed @%u, %d left", static_cast<unsigned>(anchor),
                 s_bookmark_count);
        return 0;
    }
    if (s_bookmark_count >= kMaxBookmarks) {
        ESP_LOGW(kTag, "bookmark full (%d)", kMaxBookmarks);
        return -1;
    }
    Bookmark ne = {};
    ne.anchor = anchor;
    char snippet[80];
    book_store_copy_line(s_page, 0, snippet, sizeof(snippet), nullptr);
    int n = static_cast<int>(std::strlen(snippet));
    if (n > static_cast<int>(sizeof(ne.text)) - 1) {
        n = sizeof(ne.text) - 1;
        while (n > 0 && (static_cast<unsigned char>(snippet[n]) & 0xC0) == 0x80) --n;
    }
    std::memcpy(ne.text, snippet, static_cast<size_t>(n));
    ne.text[n] = '\0';
    if (!ne.text[0]) std::snprintf(ne.text, sizeof(ne.text), "书签");
    // 按锚点升序插入
    int pos = s_bookmark_count;
    while (pos > 0 && s_bookmarks[pos - 1].anchor > anchor) {
        s_bookmarks[pos] = s_bookmarks[pos - 1];
        --pos;
    }
    s_bookmarks[pos] = ne;
    ++s_bookmark_count;
    save_bookmarks(s_books[s_open_index].file);
    ESP_LOGI(kTag, "bookmark added @%u, %d total", static_cast<unsigned>(anchor),
             s_bookmark_count);
    return 1;
}

uint32_t book_store_reading_seconds(int index)
{
    if (index < 0 || index >= s_count) return 0;
    return s_books[index].seconds;
}

void book_store_add_reading_seconds(int index, int seconds)
{
    if (index < 0 || index >= s_count || seconds <= 0) return;
    StoreLock lock;
    if (!lock.held) return;
    uint32_t total = s_books[index].seconds + static_cast<uint32_t>(seconds);
    s_books[index].seconds = total;
    save_seconds(s_books[index].file, total);
    add_today_seconds(static_cast<uint32_t>(seconds));
}

uint32_t book_store_today_reading_seconds(void)
{
    nvs_handle_t h;
    if (nvs_open(kNvsNamespace, NVS_READONLY, &h) != ESP_OK) return 0;
    uint32_t stored_day = 0, total = 0;
    if (nvs_get_u32(h, "rd_day", &stored_day) != ESP_OK) stored_day = 0;
    if (nvs_get_u32(h, "rd_sec", &total) != ESP_OK) total = 0;
    nvs_close(h);
    const uint32_t day = today_date_key();
    if (day != 0 && stored_day != day) return 0;
    return total;
}

const char *book_store_diagnostic(void)
{
    return s_diag;
}

bool book_store_mounted(void)
{
    return rom_store_mounted();
}

void book_store_startup_selfcheck(void)
{
    static bool started = false;
    if (started) return;
    started = true;
    xTaskCreate(
        [](void *) {
            vTaskDelay(pdMS_TO_TICKS(10000));
            const int n = book_store_refresh();
            ESP_LOGI(kTag, "selfcheck: %d books, diag=%s", n, book_store_diagnostic());
            if (n <= 0) { vTaskDelete(nullptr); return; }
            for (int i = 0; i < n; ++i) {
                const BookMeta *m = book_store_meta(i);
                if (m) ESP_LOGI(kTag, "  [%d] %s pages=%u progress=%u", i, m->file,
                               static_cast<unsigned>(m->pages),
                               static_cast<unsigned>(m->progress));
            }
            // 只是扫目录，不打开书：开书会写「最近阅读」序号，把用户的书架顺序
            // 改成自检挑中的那本。要现场验证排版时把这里改成 true 再烧一次。
            constexpr bool kOpenOneBook = false;
            if constexpr (kOpenOneBook) {
                int target = -1;
                for (int i = 0; i < n; ++i) {
                    const BookMeta *m = book_store_meta(i);
                    if (m && m->type == BOOK_TYPE_TXT) { target = i; break; }
                }
                if (target >= 0) {
                    const int64_t t0 = esp_timer_get_time();
                    if (book_store_open(target)) {
                        const int64_t ms = (esp_timer_get_time() - t0) / 1000;
                        ESP_LOGI(kTag, "selfcheck: opened [%d] %s, %d pages, %lld ms",
                                 target, book_store_meta(target)->file,
                                 book_store_page_count(), static_cast<long long>(ms));
                        char line[128];
                        const int lines = book_store_page_lines(0);
                        for (int i = 0; i < lines; ++i) {
                            book_store_copy_line(0, i, line, sizeof(line), nullptr);
                            ESP_LOGI(kTag, "  | %s", line);
                        }
                        book_store_close();
                    } else {
                        ESP_LOGW(kTag, "selfcheck: open failed: %s",
                                 book_store_diagnostic());
                    }
                }
            }
            // epub 干跑自检：直接提取纯文字，打印字数与前几行，验证解压链路。
            // 不经过 book_store_open，因此不写「最近阅读」序号、不改书架顺序。
            for (int i = 0; i < n; ++i) {
                const BookMeta *m = book_store_meta(i);
                if (!m || m->type != BOOK_TYPE_EPUB) continue;
                char path[512];
                if (!join_path(path, sizeof(path), kBookDir, m->file)) continue;
                char ediag[96] = {};
                book_epub::Alloc ea;
                ea.malloc_fn = epub_alloc;
                ea.free_fn = epub_free;
                ea.inflate = epub_inflate;
                ea.inflate_ctx = nullptr;
                ea.max_text = kMaxEpubText;
                book_epub::ExtractResult er;
                const int64_t t0 = esp_timer_get_time();
                bool ex_ok = epub_extract_big_stack(path, ea, &er, ediag, sizeof(ediag));
                if (ex_ok && er.text) {
                    const int64_t ms = (esp_timer_get_time() - t0) / 1000;
                    ESP_LOGI(kTag, "selfcheck epub [%d] %s: %u bytes, %lld ms, diag=%s",
                             i, m->file, static_cast<unsigned>(er.len),
                             static_cast<long long>(ms), ediag);
                    // 打印前 3 行（按 \n 截）
                    const char *p = er.text;
                    for (int ln = 0; ln < 3 && *p; ++ln) {
                        const char *nl = std::strchr(p, '\n');
                        const int len = nl ? static_cast<int>(nl - p) : static_cast<int>(std::strlen(p));
                        ESP_LOGI(kTag, "  | %.*s", len, p);
                        if (!nl) break;
                        p = nl + 1;
                    }
                    ea.free_fn(er.text);
                } else {
                    ESP_LOGW(kTag, "selfcheck epub [%d] %s FAILED: %s", i, m->file, ediag);
                }
                break;   // 只干跑第一本 epub，避免开机做太多解压
            }
            vTaskDelete(nullptr);
        },
        "book_check", 6144, nullptr, 3, nullptr);
}
