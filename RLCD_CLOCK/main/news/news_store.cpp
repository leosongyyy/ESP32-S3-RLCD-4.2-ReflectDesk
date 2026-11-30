// 新闻数据层实现。
//
// 数据源一：rebang.today（Next.js SSR 页面，数据内嵌 HTML）：
//   综合 https://rebang.today/   科技 /tech   新闻 /news   财经 /fin
// 每页约 1.1MB，按标记解析前 10 条：
//   标题锚点  data-item-title-link="true" href="..." ...>标题</a>
//   元信息    data-testid="item-layout-1001-meta"
//             ...</span>（图标 span 收口）来源</span><span ...>NN万热度</span>
// 解析算法先用 Python 对真实样本（综合/科技两页，各 20 条）逐字验证过，
// 实测单条从标题标记到热度收口 ≤1.6KB，条目间距 ~4.7KB。
//
// 数据源二：慢慢买 cu.manmanbuy.com 数码好价（ASP.NET 页面，gb2312 编码）：
//   https://cu.manmanbuy.com/cx_0_0_shuma_jx_New_{1,2}.aspx?action=Pull-downLoad
// 必须带 action=Pull-downLoad 参数，否则主列表 search-mainlist 是空的。
// 每页 20 条，抓 2 页凑 40 条；页码在 URL 末尾 _N.aspx。页面约 145KB，
// 按 <li class="item"> 卡片解析，每条（字段全是 gb2312 字节，需逐字段转 UTF-8）：
//   标题    <a class="itemTitle" ... title="标题">标题</a>
//   价格    <a class="itemSubTitle highlight" ...>1615.85元</a>
//   渠道    <span class="mall">京东自营 / 天猫商城 / 天猫超市…</span>
// Python 对真实样本验证：两页 40 条全部唯一，标题/价格/渠道 40/40 命中。
// 渠道写入 source 字段、价格写入 heat 字段（heat_value 存价格数值），
// UI 列表第 2 行即显示「京东自营 · 1615.85元」。购物条目无摘要，intro_len 恒为 0。
//
// 拉取两条路径：
//   1. PSRAM 充裕（常态）：HttpTextSession 拉整页进 2MB PSRAM 缓冲，
//      直接内存解析。
//   2. PSRAM 不足（兜底）：esp_http_client 流式下载原始 HTML 落 TF 卡
//      /sdcard/news/_raw.html，再低内存解析——先 32KB 分块扫描出条目标记
//      的文件偏移，再逐条 fseek 后读 8KB 窗口解析。峰值内存
//      只有 32KB + 8KB + 8KB。
//
// 缓存：/sdcard/news/news_{all,tech,news,fin,deals}.txt，首行 #HH:MM 同步
// 时间，之后每行 标题\t摘要\t来源(渠道)\t热度(价格)。离线或拉取失败时回读缓存。
//
// 线程模型：进入新闻页的输入任务调 news_store_prepare()，它按需拉起一个
// 一次性 FreeRTOS 任务顺序拉 5 个分类；每完成一个分类就在互斥锁保护下
// 写入共享数据、递增版本并 notify UI 任务局刷。UI 侧只通过
// news_category_snapshot() 拿整份快照，不直接摸共享数据。
#include "news_store.h"

#include "music/music_meta.h"   // gbk_to_utf8：慢慢买页面是 gb2312 编码
#include "network/network_http_client.h"
#include "network/network_http_transaction_lock.h"
#include "network/network_task_guards.h"
#include "network/wifi_radio_services.h"
#include "ui_task_notify.h"

#include <esp_crt_bundle.h>
#include <esp_heap_caps.h>
#include <esp_http_client.h>
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <sys/stat.h>

namespace {

constexpr char TAG[] = "news_store";

struct CategorySpec {
    const char *key;    // 缓存文件名 & 日志用
    const char *url;    // 完整 URL（各源自带 host）
    bool deals;         // true = smzdm 购物解析器，false = rebang 解析器
};

// 数组按槽位容量保留 5 项；kNewsDealsEnabled=false 时同步循环/UI 只碰
// 前 4 项，第 5 项（deals）暂时禁用、解析代码保留，改回 true 即恢复。
constexpr CategorySpec kSpecs[kNewsCategorySlotCount] = {
    {"all",   "https://rebang.today/",                    false},
    {"tech",  "https://rebang.today/tech",                false},
    {"news",  "https://rebang.today/news",                false},
    {"fin",   "https://rebang.today/fin",                 false},
    // 慢慢买数码好价，必须带 action=Pull-downLoad 才有主列表数据。
    // 只取第一页前 15 条，不翻页。
    // 【暂时禁用】kNewsDealsEnabled=false 时同步循环不会到这里，保留待恢复。
    {"deals", "https://cu.manmanbuy.com/cx_0_0_shuma_jx_New_1.aspx?action=Pull-downLoad", true},
};

constexpr const char *kNewsDir = "/sdcard/news";
constexpr const char *kRawPath = "/sdcard/news/_raw.html";
// 单页实测 1.1~1.15MB。http_response_is_truncated 会拒绝 content_length
// 超出缓冲的响应，这里留足余量；PSRAM 8MB，2MB 不心疼。
constexpr size_t kFetchBufLen = 2u * 1024u * 1024u;

// smzdm 对非浏览器 UA 返回腾讯验证码挑战页，购物分类请求必须伪装浏览器，
// 实测浏览器 UA 能拿到完整 SSR 页面（约 365KB）。
constexpr const char *kBrowserUserAgent =
    "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 "
    "(KHTML, like Gecko) Chrome/120.0.0.0 Safari/537.36";

// 流式兜底的分块参数。标题标记 28 字节，扫描重叠区取 64 字节足够；
// 单条解析窗口 8KB（实测单条标记→热度收口 ≤1.6KB，5 倍余量）。
constexpr size_t kScanChunk = 32768;
constexpr size_t kScanOverlap = 64;
constexpr size_t kItemWindow = 8192;

constexpr const char *kTitleMark = "data-item-title-link=\"true\"";
constexpr const char *kMetaMark = "data-testid=\"item-layout-1001-meta\"";

// 慢慢买数码好价条目标记（gb2312 页面，Python 对真实样本验证 20/20 命中）
constexpr const char *kDealCardMark = "<li class=\"item\">";
constexpr const char *kDealTitleMark = "class=\"itemTitle\"";
constexpr const char *kDealPriceMark = "class=\"itemSubTitle";
constexpr const char *kDealMallMark = "class=\"mall\"";
constexpr int kMmbItemLimit = 15;   // 只取前 15 条，不翻页

// 摘要池：每分类一个 PSRAM 块（10 条 ×512B = 5KB，共 25KB），在
// news_store_prepare 时懒分配。摘要不进快照结构，弹窗按需单条取。
// 池按 rebang 的 10 条规模分配即可，购物条目摘要恒为空（intro_len=0）。
char *s_intro_pool[kNewsCategoryCount] = {};

// 同步任务的解析工作区：快照部分较大（40 条容量 ~9KB），摘要集中在独立的
// 二维数组里（40×512B，购物条目摘要为空串），整体放 PSRAM BSS，不占任务栈。
struct NewsStaging {
    NewsCategory cat;
    char intro[kNewsDealsItems][kNewsIntroMax];
};
EXT_RAM_BSS_ATTR NewsStaging s_staging = {};

bool ensure_intro_pool()
{
    for (int i = 0; i < kNewsCategoryCount; ++i) {
        if (s_intro_pool[i]) continue;
        s_intro_pool[i] = (char *)heap_caps_malloc(
            kNewsItemsPerCategory * kNewsIntroMax, MALLOC_CAP_SPIRAM);
        if (s_intro_pool[i]) {
            std::memset(s_intro_pool[i], 0,
                        kNewsItemsPerCategory * kNewsIntroMax);
        }
    }
    return s_intro_pool[0] != nullptr;
}

NewsCategory s_cats[kNewsCategoryCount];
SemaphoreHandle_t s_mutex = nullptr;
std::atomic<uint32_t> s_version{0};
std::atomic<bool> s_syncing{false};
// 同步阶段：0=空闲 1=正在拉起/连接 WiFi 2=正在拉取分类
std::atomic<int> s_sync_phase{0};
std::atomic<bool> s_synced_this_boot{false};
std::atomic<bool> s_cache_loaded{false};
std::atomic<bool> s_abort_sync{false};
TaskHandle_t s_sync_task = nullptr;

// 等待 WiFi 连接的超时。设备默认无网（射频闲置即关），手动刷新/首次进页
// 要先把射频拉起来再等连接；wait_for_wifi_connected 内部带主备凭据切换，
// 20 秒覆盖两次连接尝试。
constexpr uint32_t kNewsWifiConnectTimeoutMs = 20000;

// ---------- 文本工具 ----------

// 在 [start, end) 里找 needle，返回命中指针，找不到返回 end。
const char *find_from(const char *start, const char *end, const char *needle)
{
    const size_t nlen = std::strlen(needle);
    for (const char *p = start; p + nlen <= end; ++p) {
        if (*p == needle[0] && std::memcmp(p, needle, nlen) == 0) return p;
    }
    return end;
}

// 把 [begin, end) 的 UTF-8 文本截断拷入 dst（预留 NUL），随后原地解码 HTML
// 实体、掐掉可能混入的标签并去除首尾空白。
void copy_segment(char *dst, size_t cap, const char *begin, const char *end)
{
    if (!dst || cap == 0) return;
    size_t n = (begin && end && end > begin) ? (size_t)(end - begin) : 0;
    if (n >= cap) n = cap - 1;
    if (n) std::memcpy(dst, begin, n);
    dst[n] = '\0';

    // 剥 HTML 注释 <!--...-->（smzdm 的 Vue SSR 文本里混着 <!--[-->/<!--]-->
    // 这类模板注释标记；rebang 文本没有注释，剥了也无害，统一在这里处理）
    char *cr = dst;
    char *cw = dst;
    while (*cr) {
        if (cr[0] == '<' && cr[1] == '!' && cr[2] == '-' && cr[3] == '-') {
            const char *close = std::strstr(cr + 4, "-->");
            if (close) { cr = const_cast<char *>(close) + 3; continue; }
        }
        *cw++ = *cr++;
    }
    *cw = '\0';

    // 解码实体：读指针扫原文，写指针原地收。
    char *r = dst;
    char *w = dst;
    while (*r) {
        if (*r != '&') { *w++ = *r++; continue; }
        const char *semi = r + 1;
        int span = 0;
        while (semi[span] && semi[span] != ';' && span < 10) ++span;
        if (semi[span] != ';') { *w++ = *r++; continue; }
        const char *body = r + 1;
        const int body_len = span;
        if (body_len == 4 && std::memcmp(body, "amp;", 4) == 0) { *w++ = '&'; r += 6; }
        else if (body_len == 3 && std::memcmp(body, "lt;", 3) == 0) { *w++ = '<'; r += 5; }
        else if (body_len == 3 && std::memcmp(body, "gt;", 3) == 0) { *w++ = '>'; r += 5; }
        else if (body_len == 4 && std::memcmp(body, "quot;", 4) == 0) { *w++ = '"'; r += 6; }
        else if (body_len == 4 && std::memcmp(body, "apos;", 4) == 0) { *w++ = '\''; r += 6; }
        else if (body_len == 5 && std::memcmp(body, "nbsp;", 5) == 0) { *w++ = ' '; r += 7; }
        else if (body_len >= 3 && body[0] == '#') {
            long code = -1;
            if (body[1] == 'x' || body[1] == 'X') {
                code = std::strtol(body + 2, nullptr, 16);
            } else {
                code = std::strtol(body + 1, nullptr, 10);
            }
            if (code > 0 && code < 0x110000) {
                if (code < 0x80) { *w++ = (char)code; }
                else if (code < 0x800) {
                    *w++ = (char)(0xC0 | (code >> 6));
                    *w++ = (char)(0x80 | (code & 0x3F));
                } else if (code < 0x10000) {
                    *w++ = (char)(0xE0 | (code >> 12));
                    *w++ = (char)(0x80 | ((code >> 6) & 0x3F));
                    *w++ = (char)(0x80 | (code & 0x3F));
                } else {
                    *w++ = (char)(0xF0 | (code >> 18));
                    *w++ = (char)(0x80 | ((code >> 12) & 0x3F));
                    *w++ = (char)(0x80 | ((code >> 6) & 0x3F));
                    *w++ = (char)(0x80 | (code & 0x3F));
                }
            }
            r += body_len + 2;   // '&' + body + ';' 之后
        } else {
            *w++ = *r++;         // 不认识的实体按字面保留 '&'
        }
    }
    *w = '\0';

    // 掐掉误入的标签（标题里不应有 '<'，防御性处理）
    for (char *c = dst; *c; ++c) {
        if (*c == '<') { *c = '\0'; break; }
    }
    // 去首尾空白
    char *start = dst;
    while (*start == ' ' || *start == '\t' || *start == '\r' || *start == '\n') ++start;
    char *endp = dst + std::strlen(dst);
    while (endp > start && (endp[-1] == ' ' || endp[-1] == '\t' ||
                            endp[-1] == '\r' || endp[-1] == '\n')) --endp;
    *endp = '\0';
    if (start != dst) std::memmove(dst, start, (size_t)(endp - start) + 1);
}

// 把 gb2312 字节片段 [begin,end) 转成 UTF-8 文本写入 dst。
// 慢慢买页面是 gb2312，字段先按字节取出、去首尾空白，再逐字段转码。
void copy_gb2312_segment(char *dst, size_t cap, const char *begin, const char *end)
{
    if (!dst || cap == 0) { if (dst) dst[0] = '\0'; return; }
    char raw[256];
    size_t n = (begin && end && end > begin) ? (size_t)(end - begin) : 0;
    if (n >= sizeof(raw)) n = sizeof(raw) - 1;
    if (n) std::memcpy(raw, begin, n);
    raw[n] = '\0';
    // 去首尾空白（ASCII，gb2312 下安全）
    char *s = raw;
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') ++s;
    char *e = raw + std::strlen(raw);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n')) --e;
    *e = '\0';
    gbk_to_utf8(reinterpret_cast<const uint8_t *>(s), (size_t)(e - s), dst, cap);
}

// 「65.6万热度」→ 65.6；无前导数字 → 0
float parse_heat_value(const char *heat)
{
    char *end = nullptr;
    const float v = std::strtof(heat, &end);
    return (end && end != heat) ? v : 0.0f;
}

void now_hhmm(char *out, size_t cap)
{
    time_t t = time(nullptr);
    struct tm lt = {};
    if (localtime_r(&t, &lt)) {
        std::snprintf(out, cap, "%02d:%02d", lt.tm_hour, lt.tm_min);
    } else {
        out[0] = '\0';
    }
}

// ---------- 单条解析 ----------
// 输入窗口起点 = 标题标记位置。按实锤结构依次定位 href、标题、meta、
// 来源、热度。任一环节找不到（窗口不够 / 结构变化）返回 false。
// 摘要写入 intro_dst（kNewsIntroMax 容量），不进 NewsItem。
bool parse_item_window(const char *win, size_t len, NewsItem *out,
                       char *intro_dst)
{
    const char *start = win;
    const char *end = win + len;

    const char *t = find_from(start, end, kTitleMark);
    if (t == end) return false;
    const char *h = find_from(t, end, "href=\"");
    if (h == end) return false;
    h += 6;
    const char *he = find_from(h, end, "\"");
    if (he == end) return false;
    const char *gt = find_from(he, end, "\">");    // 标题文本起点
    if (gt == end) return false;
    gt += 2;
    const char *te = find_from(gt, end, "</a>");
    if (te == end) return false;
    copy_segment(out->title, sizeof(out->title), gt, te);

    // 简介：标题收口与 meta 标记之间如有 data-item-primary-link 锚点，
    // 其文本即摘要（实测约七成条目有；缺失时留空，UI 弹窗做兜底文案）。
    // 该窗口内若出现多个 primary-link（如配图锚点），取第一个（紧邻标题）。
    out->intro_len = 0;
    intro_dst[0] = '\0';
    const char *m = find_from(te, end, kMetaMark);
    if (m == end) return false;
    const char *pi = find_from(te, m, "data-item-primary-link=\"true\"");
    if (pi != m) {
        const char *igt = find_from(pi, m, "\">");
        if (igt != m) {
            igt += 2;
            const char *ite = find_from(igt, m, "</a>");
            if (ite != m) {
                copy_segment(intro_dst, kNewsIntroMax, igt, ite);
                out->intro_len = (uint16_t)std::strlen(intro_dst);
            }
        }
    }

    // meta 从标题收口之后找，保证与该条目一一对齐
    const char *s1 = find_from(m, end, "</span>");       // 图标 span 收口
    if (s1 == end) return false;
    const char *s2 = find_from(s1 + 7, end, "</span>");  // 来源文本收口
    if (s2 == end) return false;
    copy_segment(out->source, sizeof(out->source), s1 + 7, s2);

    const char *sp = find_from(s2, end, "<span");        // 热度 span
    if (sp == end) return false;
    const char *spg = find_from(sp, end, ">");
    if (spg == end) return false;
    const char *spe = find_from(spg, end, "</span>");
    if (spe == end) return false;
    copy_segment(out->heat, sizeof(out->heat), spg + 1, spe);
    out->heat_value = parse_heat_value(out->heat);
    return true;
}

// 内存整页解析（PSRAM 路径）。buf 以 NUL 结尾。
bool parse_items(const char *buf, NewsStaging *staging)
{
    staging->cat.count = 0;
    const char *end = buf + std::strlen(buf);
    const char *pos = buf;
    while (staging->cat.count < kNewsItemsPerCategory) {
        const char *t = find_from(pos, end, kTitleMark);
        if (t == end) break;
        NewsItem &item = staging->cat.items[staging->cat.count];
        if (!parse_item_window(t, (size_t)(end - t), &item,
                               staging->intro[staging->cat.count])) {
            break;
        }
        pos = t + 1;
        ++staging->cat.count;
    }
    return staging->cat.count > 0;
}

// ---------- smzdm 数码精选单条解析 ----------

// 从 s 起找第一个 ASCII 数字，strtof 解析价格（¥ 前缀跳过；无数字返回 0）
float parse_price_value(const char *s)
{
    if (!s) return 0.0f;
    while (*s && (*s < '0' || *s > '9') && *s != '.') ++s;
    if (!*s) return 0.0f;
    return std::strtof(s, nullptr);
}

// 输入窗口起点 = <li class="item"> 卡片标记。依次定位 标题(itemTitle 的
// title 属性) / 价格(itemSubTitle 标签文本) / 渠道(mall 标签文本) 三段。
// 三段全是 gb2312 字节，逐字段转 UTF-8。任一缺失返回 false。购物条目无摘要。
bool parse_deal_window(const char *win, size_t len, NewsItem *out)
{
    const char *end = win + len;

    // 标题：<a class="itemTitle" ... title="标题">。从 itemTitle 往后找
    // title=" 属性，取到下一个引号（gb2312 字节，随后转码）。
    const char *t = find_from(win, end, kDealTitleMark);
    if (t == end) return false;
    const char *ta = find_from(t, end, "title=\"");
    if (ta == end) return false;
    const char *ts = ta + 7;
    const char *te = std::strchr(ts, '"');
    if (!te || te >= end) return false;
    copy_gb2312_segment(out->title, sizeof(out->title), ts, te);
    // 标题为空（窗口截断 / 结构变化）视为解析失败，避免空记录污染缓存。
    if (out->title[0] == '\0') return false;

    // 渠道：<span class="mall">京东自营 / 天猫商城…</span>，写入 source。
    const char *mc = find_from(t, end, kDealMallMark);
    if (mc == end) return false;
    const char *mgt = std::strchr(mc, '>');
    if (!mgt || mgt >= end) return false;
    const char *me = find_from(mgt + 1, end, "</span>");
    if (me == end) return false;
    copy_gb2312_segment(out->source, sizeof(out->source), mgt + 1, me);

    // 价格：<a class="itemSubTitle highlight" ...>1615.85元</a>，写入 heat。
    const char *pi = find_from(t, end, kDealPriceMark);
    if (pi == end) return false;
    const char *pgt = std::strchr(pi, '>');
    if (!pgt || pgt >= end) return false;
    const char *pe = find_from(pgt + 1, end, "</a>");
    if (pe == end) return false;
    copy_gb2312_segment(out->heat, sizeof(out->heat), pgt + 1, pe);
    out->heat_value = parse_price_value(out->heat);

    out->intro_len = 0;   // 购物条目无摘要
    return true;
}

// 内存整页解析（PSRAM 路径）。buf 以 NUL 结尾，取前 kMmbItemLimit 条。
bool parse_deals(const char *buf, NewsStaging *staging)
{
    staging->cat.count = 0;
    const char *end = buf + std::strlen(buf);
    const char *pos = buf;
    while (staging->cat.count < kMmbItemLimit) {
        const char *card = find_from(pos, end, kDealCardMark);
        if (card == end) break;
        NewsItem &item = staging->cat.items[staging->cat.count];
        if (!parse_deal_window(card, (size_t)(end - card), &item)) break;
        pos = card + 1;
        ++staging->cat.count;
    }
    return staging->cat.count > 0;
}

// ---------- TF 卡流式兜底：低内存解析 ----------

// 第一阶段：32KB 分块 + 重叠扫描，记录前 max_items 条 mark 标记的偏移。
// 重叠区取 64 字节（rebang 标题标记 28B、smzdm 卡片标记 56B，都覆盖）。
int scan_title_offsets(FILE *f, const char *mark, long *out_offsets,
                       int max_items)
{
    char *buf = (char *)std::malloc(kScanChunk + kScanOverlap);
    if (!buf) return 0;
    const size_t mark_len = std::strlen(mark);
    size_t carry = 0;          // 上一块末尾带入的重叠字节数
    long chunk_start = 0;      // buf[0] 对应的文件偏移
    int found = 0;
    while (found < max_items) {
        const size_t n = std::fread(buf + carry, 1, kScanChunk, f);
        const size_t len = carry + n;
        if (len < mark_len) break;
        const char *p = buf;
        const char *buf_end = buf + len;
        for (;;) {
            const char *hit = find_from(p, buf_end, mark);
            if (hit == buf_end || hit + mark_len > buf_end) break;
            out_offsets[found++] = chunk_start + (long)(hit - buf);
            if (found >= max_items) break;
            p = hit + 1;
        }
        if (n < kScanChunk) break;   // EOF
        // 携带末尾 mark_len-1 字节进入下一块（可能跨块界的不完整标记）
        carry = mark_len - 1 < len ? mark_len - 1 : len;
        std::memmove(buf, buf + len - carry, carry);
        chunk_start += (long)(len - carry);
    }
    std::free(buf);
    return found;
}

// 第二阶段：逐条 fseek 后读 8KB 窗口解析，按数据源选解析器。
bool parse_items_from_file(const char *path, NewsStaging *staging, bool deals)
{
    FILE *f = std::fopen(path, "r");
    if (!f) return false;

    const char *mark = deals ? kDealCardMark : kTitleMark;
    long offsets[kNewsDealsItems] = {};
    const int max_items = deals ? kMmbItemLimit : kNewsItemsPerCategory;
    const int found = scan_title_offsets(f, mark, offsets, max_items);

    char *win = (char *)std::malloc(kItemWindow);
    bool ok = false;
    if (win && found > 0) {
        staging->cat.count = 0;
        for (int i = 0; i < found; ++i) {
            if (std::fseek(f, offsets[i], SEEK_SET) != 0) break;
            const size_t n = std::fread(win, 1, kItemWindow, f);
            if (n < 512) break;   // 窗口异常小，结构必然不对
            NewsItem &item = staging->cat.items[staging->cat.count];
            const bool ok_item = deals
                ? parse_deal_window(win, n, &item)
                : parse_item_window(win, n, &item,
                                    staging->intro[staging->cat.count]);
            if (!ok_item) break;
            ++staging->cat.count;
        }
        ok = staging->cat.count > 0;
    }
    if (win) std::free(win);
    std::fclose(f);
    return ok;
}

// PSRAM 不足时的兜底下载：原始 HTML 流式写入 TF 卡。
bool download_to_file(const char *url, const char *path,
                      const char *user_agent = nullptr)
{
    if (!acquire_network_http_transaction_lock(pdMS_TO_TICKS(15000))) {
        ESP_LOGW(TAG, "transaction lock busy, skip %s", url);
        return false;
    }
    bool ok = false;
    esp_http_client_config_t config = {};
    config.url = url;
    config.crt_bundle_attach = esp_crt_bundle_attach;
    config.timeout_ms = 20000;
    config.max_redirection_count = 3;   // smzdm 非规范路径会 301，跟随重定向
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) {
        release_network_http_transaction_lock();
        ESP_LOGW(TAG, "client init failed %s", url);
        return false;
    }
    esp_http_client_set_header(client, "Accept", "application/json,text/plain,*/*");
    esp_http_client_set_header(client, "Accept-Encoding", "identity");
    if (user_agent && user_agent[0]) {
        esp_http_client_set_header(client, "User-Agent", user_agent);
    }

    char *chunk = (char *)std::malloc(8192);
    if (!chunk) {
        esp_http_client_cleanup(client);
        release_network_http_transaction_lock();
        return false;
    }

    do {
        if (esp_http_client_open(client, 0) != ESP_OK) break;
        esp_http_client_fetch_headers(client);
        if (esp_http_client_get_status_code(client) != 200) {
            ESP_LOGW(TAG, "download %s status %d", url,
                     esp_http_client_get_status_code(client));
            esp_http_client_close(client);
            break;
        }
        FILE *f = std::fopen(path, "w");
        if (!f) {
            esp_http_client_close(client);
            break;
        }
        ok = true;
        int read_len;
        while (ok && (read_len = esp_http_client_read(client, chunk, 8192)) > 0) {
            if (std::fwrite(chunk, 1, (size_t)read_len, f) != (size_t)read_len) {
                ok = false;
            }
        }
        if (read_len < 0) ok = false;
        std::fclose(f);
        esp_http_client_close(client);
    } while (false);

    std::free(chunk);
    esp_http_client_cleanup(client);
    release_network_http_transaction_lock();
    return ok;
}

// ---------- TF 卡缓存 ----------

void cache_path(int index, char *out, size_t cap)
{
    std::snprintf(out, cap, "%s/news_%s.txt", kNewsDir, kSpecs[index].key);
}

void save_cache(int index, const NewsStaging &staging)
{
    char path[64];
    cache_path(index, path, sizeof(path));
    mkdir(kNewsDir, 0755);   // 已存在则 EEXIST，忽略
    FILE *f = std::fopen(path, "w");
    if (!f) {
        ESP_LOGW(TAG, "cache save open failed %s errno=%d", path, errno);
        return;
    }
    const NewsCategory &cat = staging.cat;
    std::fprintf(f, "#%s\n", cat.sync_time);
    for (int i = 0; i < cat.count; ++i) {
        std::fprintf(f, "%s\t%s\t%s\t%s\n",
                     cat.items[i].title, staging.intro[i],
                     cat.items[i].source, cat.items[i].heat);
    }
    std::fclose(f);
}

// 把解析/加载结果里的一条摘要写入该分类的 PSRAM 摘要池。
void store_intro(int index, int slot, const char *intro, size_t len)
{
    if (index < 0 || index >= kNewsCategoryCount || slot < 0 ||
        slot >= kNewsItemsPerCategory || !s_intro_pool[index]) {
        return;
    }
    char *dst = s_intro_pool[index] + (size_t)slot * kNewsIntroMax;
    const size_t n = len < kNewsIntroMax - 1 ? len : kNewsIntroMax - 1;
    if (n) std::memcpy(dst, intro, n);
    dst[n] = '\0';
}

void load_cache(int index, NewsCategory &cat)
{
    char path[64];
    cache_path(index, path, sizeof(path));
    FILE *f = std::fopen(path, "r");
    if (!f) return;
    // 行 = title \t intro \t source \t heat；兼容旧缓存（无 intro 字段）
    char line[1280];
    if (!std::fgets(line, sizeof(line), f)) { std::fclose(f); return; }
    if (line[0] == '#' && line[1] != '\0') {
        char *nl = std::strchr(line, '\n');
        if (nl) *nl = '\0';
        std::snprintf(cat.sync_time, sizeof(cat.sync_time), "%.7s", line + 1);
    }
    while (cat.count < kNewsDealsItems &&
           std::fgets(line, sizeof(line), f)) {
        char *nl = std::strchr(line, '\n');
        if (nl) *nl = '\0';
        char *f1 = std::strchr(line, '\t');
        if (!f1) continue;
        *f1 = '\0';
        char *f2 = std::strchr(f1 + 1, '\t');
        if (!f2) continue;
        *f2 = '\0';
        char *f3 = std::strchr(f2 + 1, '\t');
        NewsItem &item = cat.items[cat.count];
        const char *intro = "";
        std::snprintf(item.title, sizeof(item.title), "%.159s", line);
        // 跳过标题为空的残缺缓存行（旧版抓空壳页写入的污染数据），避免
        // 购物页显示一整屏空条目。
        if (item.title[0] == '\0') continue;
        if (f3) {
            // 新格式：intro / source / heat
            *f3 = '\0';
            intro = f1 + 1;
            std::snprintf(item.source, sizeof(item.source), "%.31s", f2 + 1);
            std::snprintf(item.heat, sizeof(item.heat), "%.23s", f3 + 1);
        } else {
            // 旧格式：source / heat
            std::snprintf(item.source, sizeof(item.source), "%.31s", f1 + 1);
            std::snprintf(item.heat, sizeof(item.heat), "%.23s", f2 + 1);
        }
        item.intro_len = (uint16_t)std::strlen(intro);
        store_intro(index, cat.count, intro, item.intro_len);
        item.heat_value = parse_heat_value(item.heat);
        ++cat.count;
    }
    std::fclose(f);
    if (cat.count > 0) {
        ESP_LOGI(TAG, "cache loaded %s: %d items, sync %s",
                 kSpecs[index].key, cat.count, cat.sync_time);
        // 诊断：dump 前 3 条字段，确认 TF 卡缓存里标题/渠道/价格是否为空。
        const int dump_n = cat.count < 3 ? cat.count : 3;
        for (int i = 0; i < dump_n; ++i) {
            ESP_LOGI(TAG, "cache[%s][%d] title=%.32s src=%.20s heat=%.20s",
                     kSpecs[index].key, i,
                     cat.items[i].title, cat.items[i].source,
                     cat.items[i].heat);
        }
    }
}

// ---------- 后台同步任务 ----------

// 发布一个分类：快照进 s_cats，摘要进 PSRAM 池，均在互斥锁内完成。
void publish_category(int index, const NewsStaging &staging)
{
    if (!s_mutex) return;
    if (xSemaphoreTake(s_mutex, pdMS_TO_TICKS(500)) != pdTRUE) return;
    s_cats[index] = staging.cat;
    if (s_intro_pool[index]) {
        for (int i = 0; i < staging.cat.count; ++i) {
            store_intro(index, i, staging.intro[i],
                        staging.cat.items[i].intro_len);
        }
    }
    xSemaphoreGive(s_mutex);
    s_version.fetch_add(1, std::memory_order_release);
    notify_ui_task();   // 每完成一个分类就唤醒 UI 局刷
}

// 拉取并解析一个分类到全局 staging。buf 为空时走 TF 卡流式兜底。
bool fetch_and_parse(int index, char *buf)
{
    const bool deals = kSpecs[index].deals;
    std::memset(&s_staging, 0, sizeof(s_staging));
    if (buf) {
        HttpTextSessionPolicy policy = {};
        if (deals) policy.user_agent = kBrowserUserAgent;
        HttpTextSession session(true, policy);
        const esp_err_t err = session.get(kSpecs[index].url, buf, kFetchBufLen);
        if (err != ESP_OK || buf[0] == '\0') {
            ESP_LOGW(TAG, "fetch %s failed err=%s", kSpecs[index].key,
                     esp_err_to_name(err));
            return false;
        }
        return deals ? parse_deals(buf, &s_staging)
                     : parse_items(buf, &s_staging);
    }
    // 兜底：流式落 TF 卡再低内存解析
    if (!download_to_file(kSpecs[index].url, kRawPath,
                          deals ? kBrowserUserAgent : nullptr)) return false;
    const bool ok = parse_items_from_file(kRawPath, &s_staging, deals);
    std::remove(kRawPath);
    if (!ok) ESP_LOGW(TAG, "file parse %s failed", kSpecs[index].key);
    return ok;
}

// 同步会话：设备默认无网（空闲即关射频），这里自管射频生命周期——
// 拉起射频、等连接，结束时发空闲停机请求交给网络任务收尾，不直接
// esp_wifi_stop（避免打断并发的同步窗口 / 文件服务）。
// 析构顺序符合要求：函数体（发停机请求）先跑，成员（唤醒锁）后释放。
class NewsRadioSession {
public:
    bool begin()
    {
        if (!awake_lock_.locked()) {
            ESP_LOGW(TAG, "network awake lock unavailable");
            return false;
        }
        if (!start_wifi_radio(false)) {
            ESP_LOGW(TAG, "wifi radio start failed (offline mode or driver)");
            return false;
        }
        s_sync_phase.store(1, std::memory_order_release);
        if (!wait_for_wifi_connected(kNewsWifiConnectTimeoutMs)) {
            ESP_LOGW(TAG, "wifi connect timeout after %ums",
                     kNewsWifiConnectTimeoutMs);
            return false;
        }
        s_sync_phase.store(2, std::memory_order_release);
        return true;
    }

    ~NewsRadioSession()
    {
        request_wifi_radio_stop_when_idle();
    }

private:
    NetworkAwakeLockGuard awake_lock_;
};

void sync_task(void *)
{
    NewsRadioSession radio;
    if (radio.begin()) {
        // PSRAM 拿不满 2MB 就整个同步过程走 TF 卡流式路径（峰值内存 ~48KB）
        char *buf = (char *)heap_caps_malloc(kFetchBufLen, MALLOC_CAP_SPIRAM);
        if (!buf) {
            ESP_LOGW(TAG, "psram fetch buffer unavailable, using tfcard streaming");
        }
        // 【暂时禁用购物】恢复时把 kNewsDealsEnabled 改回 true，并把顺序
        // 换回 {4, 0, 1, 2, 3}（deals 优先抓，避免被 rebang/天气同步挤超时）。
        constexpr int kSyncOrder[kNewsCategoryCount] = {0, 1, 2, 3};
        for (int n = 0; n < kNewsCategoryCount; ++n) {
            if (s_abort_sync.load(std::memory_order_acquire)) break;
            const int i = kSyncOrder[n];
            ESP_LOGI(TAG, "start fetch %s", kSpecs[i].key);
            if (!fetch_and_parse(i, buf)) continue;
            now_hhmm(s_staging.cat.sync_time, sizeof(s_staging.cat.sync_time));
            save_cache(i, s_staging);
            publish_category(i, s_staging);
            ESP_LOGI(TAG, "%s: %d items synced (%s)", kSpecs[i].key,
                     s_staging.cat.count, buf ? "psram" : "tfcard");
        }
        if (buf) heap_caps_free(buf);
    }

    s_sync_phase.store(0, std::memory_order_release);
    s_syncing.store(false, std::memory_order_release);
    s_sync_task = nullptr;
    notify_ui_task();
    vTaskDelete(nullptr);
}

bool try_start_sync()
{
    bool expected = false;
    if (!s_syncing.compare_exchange_strong(expected, true)) return false;
    // 不预检在线状态：设备默认无网（射频闲置即关），连接由同步任务里的
    // NewsRadioSession 负责。离线模式 / 没配凭据会在任务里快速失败。
    s_sync_phase.store(1, std::memory_order_release);
    s_abort_sync.store(false, std::memory_order_release);
    if (xTaskCreate(sync_task, "news_sync", 12288, nullptr, 3, &s_sync_task) !=
        pdPASS) {
        s_sync_phase.store(0, std::memory_order_release);
        s_syncing.store(false, std::memory_order_release);
        s_sync_task = nullptr;
        ESP_LOGW(TAG, "sync task create failed: internal_free=%u internal_largest=%u psram_free=%u",
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
        return false;
    }
    s_synced_this_boot.store(true, std::memory_order_release);
    return true;
}

} // namespace

void news_store_prepare()
{
    if (!s_mutex) s_mutex = xSemaphoreCreateMutex();
    if (!s_cache_loaded.exchange(true, std::memory_order_acq_rel)) {
        ensure_intro_pool();
        for (int i = 0; i < kNewsCategoryCount; ++i) load_cache(i, s_cats[i]);
        s_version.fetch_add(1, std::memory_order_release);
    }
    if (!s_synced_this_boot.load(std::memory_order_acquire)) {
        try_start_sync();
    }
}

bool news_request_refresh()
{
    if (!s_mutex) return false;
    return try_start_sync();
}

void news_request_abort()
{
    s_abort_sync.store(true, std::memory_order_release);
}

bool news_sync_in_progress()
{
    return s_syncing.load(std::memory_order_acquire);
}

uint32_t news_store_version()
{
    return s_version.load(std::memory_order_acquire);
}

bool news_category_snapshot(int index, NewsCategory *out)
{
    if (index < 0 || index >= kNewsCategoryCount || !out || !s_mutex) return false;
    if (xSemaphoreTake(s_mutex, pdMS_TO_TICKS(200)) != pdTRUE) return false;
    *out = s_cats[index];
    xSemaphoreGive(s_mutex);
    return true;
}

bool news_item_intro(int category, int index, char *out, size_t cap)
{
    if (!out || cap == 0 || index < 0 || index >= kNewsDealsItems ||
        category < 0 || category >= kNewsCategoryCount || !s_mutex) {
        return false;
    }
    if (xSemaphoreTake(s_mutex, pdMS_TO_TICKS(200)) != pdTRUE) return false;
    const bool ok = s_intro_pool[category] &&
                    index < s_cats[category].count &&
                    s_cats[category].items[index].intro_len > 0;
    if (ok) {
        const char *src = s_intro_pool[category] +
                          (size_t)index * kNewsIntroMax;
        const size_t len = std::strlen(src);
        const size_t n = len < cap - 1 ? len : cap - 1;
        std::memcpy(out, src, n);
        out[n] = '\0';
        if (n == 0) return false;   // 池里是空的（理论不该发生），按无摘要处理
    }
    xSemaphoreGive(s_mutex);
    return ok;
}

void news_sync_status_text(char *out, size_t cap)
{
    if (s_syncing.load(std::memory_order_acquire)) {
        if (s_sync_phase.load(std::memory_order_acquire) == 1) {
            std::snprintf(out, cap, "连接WiFi中");
        } else {
            std::snprintf(out, cap, "正在同步");
        }
        return;
    }
    if (!s_mutex) { out[0] = '\0'; return; }
    char latest[8] = "";
    if (xSemaphoreTake(s_mutex, pdMS_TO_TICKS(200)) == pdTRUE) {
        for (int i = 0; i < kNewsCategoryCount; ++i) {
            if (s_cats[i].sync_time[0]) {
                std::snprintf(latest, sizeof(latest), "%s", s_cats[i].sync_time);
            }
        }
        xSemaphoreGive(s_mutex);
    }
    if (latest[0]) std::snprintf(out, cap, "%s", latest);
    else std::snprintf(out, cap, "--");
}
