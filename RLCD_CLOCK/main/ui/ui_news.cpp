// 新闻页实现，逐点复刻 tests/news_preview.png（无图标、5 行信息最大化版）。
// 写进一张 400x300 的 LVGL canvas（等价 1bit，只有黑白），直接写帧缓冲 +
// 精确 invalidate_rect 局刷，避免电子纸整屏闪烁。
//
// 中英混排字体逻辑复制自 ui_music.cpp：中文走 /sdcard/font 全量字库
// （book_font_ui 实例），ASCII 走固件内置点阵。数据来自 news_store。
//
// 页面布局（与 tests/news_preview.py 逐像素一致）：
//   状态栏 0..34 / 标题条 40..56 / 页签行 58..74 / 列表区 75..265（x<298）/
//   右侧 TOP 10 栏 299..399 / 状态行 266..278 / 操作栏 282..299
//   购物页签（kNewsDealsEnabled=false 时已禁用）不显示右侧栏，列表占满到 x≈390。
#include "ui_news.h"

#include "app_display_config.h"
#include "book/book_font.h"
#include "news/news_store.h"
#include "ui_canvas_primitives.h"
#include "ui_status_bar.h"
#include "ui_page_state.h"

#include "assets/fusion_pixel_12_font.h"

#include <esp_log.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <ctime>

namespace {

constexpr int W = kDisplayWidth;
constexpr int H = kDisplayHeight;
constexpr char TAG[] = "ui_news";

lv_obj_t *s_root = nullptr;
lv_obj_t *s_canvas = nullptr;
lv_color_t *s_buf = nullptr;
std::atomic<bool> s_shown{false};

// ---------- 版式常量（与 tests/news_preview.py 一致） ----------
constexpr int STATUS_H = 32;
constexpr int TITLE_TOP = 40;
constexpr int TITLE_RULE_Y = 56;
constexpr int TAB_Y0 = 58;
constexpr int TAB_Y1 = 73;
constexpr int TAB_RULE_Y = 74;
constexpr int LIST_TOP = 75;
constexpr int ROW_H = 38;
constexpr int LIST_ROWS = 5;              // 75/113/151/189/227，列表底 265
constexpr int LIST_X1 = 297;
constexpr int LIST_X1_DEALS = 390;        // 购物页签无右栏，列表占满全宽
constexpr int SIDE_X = 298;               // 右栏分隔竖线
constexpr int STATUS_LINE_Y = 266;
constexpr int BAR_Y = 282;
// 内容区整体重画范围（状态栏 3px 粗横线 32..34 之下，操作栏横线 282 之上）
constexpr int CONTENT_Y0 = 35;
constexpr int CONTENT_Y1 = 280;

struct TabSpec {
    const char *en;
    const char *zh;
};
// 页签表按槽位容量保留 5 项；kNewsDealsEnabled=false 时只绘制前 4 个，
// 第 5 个（DEALS/购物）暂时禁用，改回 true 即恢复。
constexpr TabSpec kTabs[kNewsCategorySlotCount] = {
    {"ALL", "综合"}, {"TECH", "科技"}, {"NEWS", "新闻"}, {"FIN", "财经"},
    // 【暂时禁用】购物页签，数据源 manmanbuy.com。
    {"DEALS", "购物"},
};

// 购物页签下标：禁用时置 -1，deals_tab() 恒为 false，所有 deals 特判失效。
constexpr int kDealsTab =
    kNewsDealsEnabled ? kNewsCategoryCount - 1 : -1;

// 页面交互状态。只被输入任务（news_switch_tab 等）和 UI 任务读写，
// 都发生在 notify 边界上，这里用普通变量 + 原子脏标记就够。
int s_tab = 0;
int s_sel = 0;      // 当前页签内选中条目 0..count-1（rebang 9 / 购物 39）
int s_scroll = 0;   // 列表滚动窗口起点
std::atomic<bool> s_nav_dirty{false};

// 当前页签列表右边界：购物占满全宽，rebang 四栏给右栏留位。
inline int list_x1() { return s_tab == kDealsTab ? LIST_X1_DEALS : LIST_X1; }
inline bool deals_tab() { return s_tab == kDealsTab; }

// 简介弹窗与走马灯。
// s_popup_open 由输入任务翻转，UI 任务在下一帧按它绘制/恢复；
// 走马灯偏移只由 UI 任务推进（news_marquee_tick），局部刷新标题带。
bool s_popup_open = false;
int s_marquee_px = 0;              // 走马灯当前偏移（像素）
constexpr int kMarqueeStepPx = 8;  // 每个步进滚动 8px（约 26px/s，e-ink 可读）
constexpr int kMarqueeGapPx = 24;  // 首尾循环间隔

// 数据快照缓冲。NewsCategory（40 条容量）约 9KB，放栈上会吃掉 8KB 的 UI
// 任务栈大半、挤爆余量，所以放 PSRAM BSS。
// UI 任务侧所有绘制/走马灯共用 s_ui_snap（UI 任务内顺序执行，无竞争）；
// news_move_selection 跑在输入任务，单独用 s_input_snap 避免同写冲突。
EXT_RAM_BSS_ATTR NewsCategory s_ui_snap = {};
EXT_RAM_BSS_ATTR NewsCategory s_input_snap = {};

// 内容局刷用的上次状态
bool s_content_valid = false;
uint32_t s_last_data_version = 0;
int s_last_tab = -1;
int s_last_sel = -1;
int s_last_scroll = -1;
bool s_last_popup = false;
// 日期显示（标题右侧），由 redraw_all / 状态栏局刷时存入
bool s_local_valid = false;
int s_last_mon = 0;
int s_last_mday = 0;

// ---------- 画点原语（直接写 canvas 帧缓冲） ----------
// 裁剪窗口：走马灯滚动时限制墨迹只落在标题带内，防止滚出区域污染邻行。
// 默认全屏，只在走马灯绘制期间收紧，画完立刻恢复。
int s_clip_x0 = 0, s_clip_y0 = 0, s_clip_x1 = 399, s_clip_y1 = 299;

inline void set_clip(int x0, int y0, int x1, int y1)
{
    s_clip_x0 = x0; s_clip_y0 = y0; s_clip_x1 = x1; s_clip_y1 = y1;
}

inline void clear_clip()
{
    s_clip_x0 = 0; s_clip_y0 = 0; s_clip_x1 = W - 1; s_clip_y1 = H - 1;
}

inline void put(int x, int y, bool ink = true)
{
    if (!s_buf || x < 0 || x >= W || y < 0 || y >= H) return;
    if (x < s_clip_x0 || x > s_clip_x1 || y < s_clip_y0 || y > s_clip_y1) return;
    s_buf[y * W + x] = ink ? lv_color_black() : lv_color_white();
}

void fill_rect(int x0, int y0, int x1, int y1, bool ink = true)
{
    if (x0 > x1) { int t = x0; x0 = x1; x1 = t; }
    if (y0 > y1) { int t = y0; y0 = y1; y1 = t; }
    for (int y = y0; y <= y1; ++y)
        for (int x = x0; x <= x1; ++x) put(x, y, ink);
}

void rect_frame(int x0, int y0, int x1, int y1, bool ink = true)
{
    for (int x = x0; x <= x1; ++x) { put(x, y0, ink); put(x, y1, ink); }
    for (int y = y0; y <= y1; ++y) { put(x0, y, ink); put(x1, y, ink); }
}

void hline(int x0, int x1, int y, bool ink = true)
{
    for (int x = x0; x <= x1; ++x) put(x, y, ink);
}

void vline(int x, int y0, int y1, bool ink = true)
{
    for (int y = y0; y <= y1; ++y) put(x, y, ink);
}

// 实心三角形（顶点围成的包围盒内做边函数测试）
void tri(int ax, int ay, int bx, int by, int cx, int cy, bool ink = true)
{
    const int minx = ax < bx ? (ax < cx ? ax : cx) : (bx < cx ? bx : cx);
    const int maxx = ax > bx ? (ax > cx ? ax : cx) : (bx > cx ? bx : cx);
    const int miny = ay < by ? (ay < cy ? ay : cy) : (by < cy ? by : cy);
    const int maxy = ay > by ? (ay > cy ? ay : cy) : (by > cy ? by : cy);
    auto edge = [](int x0, int y0, int x1, int y1, int px, int py) {
        return (long long)(x1 - x0) * (py - y0) -
               (long long)(y1 - y0) * (px - x0);
    };
    // 顶点按输入顺序可能顺时针也可能逆时针，统一取绝对值判内
    const long long e0 = edge(ax, ay, bx, by, cx, cy);
    const bool flip = e0 < 0;
    for (int y = miny; y <= maxy; ++y) {
        for (int x = minx; x <= maxx; ++x) {
            const auto inside = [&](int px, int py) {
                long long d1 = edge(ax, ay, bx, by, px, py);
                long long d2 = edge(bx, by, cx, cy, px, py);
                long long d3 = edge(cx, cy, ax, ay, px, py);
                if (flip) { d1 = -d1; d2 = -d2; d3 = -d3; }
                return d1 >= 0 && d2 >= 0 && d3 >= 0;
            };
            if (inside(x, y)) put(x, y, ink);
        }
    }
}

void invalidate_rect(int x1, int y1, int x2, int y2)
{
    invalidate_canvas_rect(s_canvas, x1, y1, x2, y2);
}

// ---------- 12px 像素字（中文走 sdcard 全量字库，ASCII 走内置） ----------
const fusion_pixel_12_glyph_t *find_builtin_glyph(uint32_t cp)
{
    int lo = 0, hi = FUSION_PIXEL_12_INDEX_COUNT - 1;
    while (lo <= hi) {
        const int mid = (lo + hi) / 2;
        const uint32_t cur = fusion_pixel_12_index[mid].cp;
        if (cur == cp) return &fusion_pixel_12_index[mid];
        if (cur < cp) lo = mid + 1;
        else hi = mid - 1;
    }
    return nullptr;
}

struct Glyph12Ref {
    int w, h, xoff, yoff, dw, row_bytes;
    const uint8_t *bits;
    bool line_top;
};

Glyph12Ref s_glyph_view = {};

const Glyph12Ref *find_glyph12(uint32_t cp)
{
    // 走 UI 固定字库实例（fusion_pixel_12.bin），不随阅读正文换字体。
    if (cp >= 0x4E00 && cp <= 0x9FFF && book_font_ui_ready()) {
        const BookGlyph *g = book_font_ui_glyph(cp);
        if (g) {
            s_glyph_view = {g->w, g->h, g->xoff, g->ytop, g->dw,
                            g->row_bytes, g->bits, true};
            return &s_glyph_view;
        }
    }
    const fusion_pixel_12_glyph_t *g = find_builtin_glyph(cp);
    if (!g) return nullptr;
    s_glyph_view = {g->w, g->h, g->xoff, g->yoff, g->dw,
                    g->row_bytes, fusion_pixel_12_bits + g->off, false};
    return &s_glyph_view;
}

int glyph_top12(const Glyph12Ref &g, int top, int scale)
{
    constexpr int ascent = 9;
    return g.line_top ? top + g.yoff * scale
                      : (top + ascent * scale) - (g.yoff + g.h) * scale;
}

uint32_t utf8_next(const char **p)
{
    const auto *s = reinterpret_cast<const unsigned char *>(*p);
    uint32_t cp = s[0];
    int n = 1;
    if (s[0] < 0x80) { n = 1; }
    else if ((s[0] & 0xE0) == 0xC0) { cp = s[0] & 0x1F; n = 2; }
    else if ((s[0] & 0xF0) == 0xE0) { cp = s[0] & 0x0F; n = 3; }
    else if ((s[0] & 0xF8) == 0xF0) { cp = s[0] & 0x07; n = 4; }
    for (int i = 1; i < n; ++i) cp = (cp << 6) | (s[i] & 0x3F);
    *p = reinterpret_cast<const char *>(s + n);
    return cp;
}

void blit_glyph(const Glyph12Ref *g, int x, int top,
                int scale, bool ink, bool bold = false)
{
    if (!g || g->row_bytes == 0) return;
    const int glyph_top = glyph_top12(*g, top, scale);
    for (int r = 0; r < g->h; ++r) {
        for (int col = 0; col < g->w; ++col) {
            const uint8_t byte = g->bits[r * g->row_bytes + col / 8];
            if (byte & (1 << (7 - (col % 8)))) {
                const int px = x + (g->xoff + col) * scale;
                fill_rect(px, glyph_top + r * scale,
                          px + scale - 1 + (bold ? 1 : 0),
                          glyph_top + r * scale + scale - 1,
                          ink);
            }
        }
    }
}

// 返回末端 x。
int text12(int x, int top, const char *s, int scale = 1, int extra = 0,
           bool ink = true, bool bold = false)
{
    const char *p = s;
    int cx = x;
    while (*p) {
        const uint32_t cp = utf8_next(&p);
        const Glyph12Ref *g = find_glyph12(cp);
        if (g) {
            blit_glyph(g, cx, top, scale, ink, bold);
            cx += g->dw * scale + extra;
        } else {
            cx += 6 * scale + extra;
        }
    }
    return cx;
}

int text_width12(const char *s, int scale = 1, int extra = 0)
{
    const char *p = s;
    int adv = 0;
    while (*p) {
        const uint32_t cp = utf8_next(&p);
        const Glyph12Ref *g = find_glyph12(cp);
        adv += (g ? g->dw : 6) * scale + extra;
    }
    return adv;
}

// 按最大像素宽截断字符串（按 UTF-8 码点），保证不越界
void fit_text(char *dst, size_t cap, const char *src, int max_w)
{
    const char *p = src;
    int w = 0;
    size_t out = 0;
    while (*p && out + 4 < cap) {
        const char *start = p;
        const uint32_t cp = utf8_next(&p);
        const Glyph12Ref *g = find_glyph12(cp);
        const int adv = g ? g->dw : 6;
        if (w + adv > max_w) break;
        w += adv;
        const size_t n = (size_t)(p - start);
        std::memcpy(dst + out, start, n);
        out += n;
    }
    dst[out] = '\0';
}

// ---------- 标题条 ----------
void draw_title()
{
    int x = text12(10, TITLE_TOP, "NEWS", 1, 0, true, true);
    text12(x + 4, TITLE_TOP, "新闻");

    char right[48];
    NewsCategory &cat = s_ui_snap;
    if (news_category_snapshot(s_tab, &cat) && cat.count > 0) {
        if (s_local_valid) {
            std::snprintf(right, sizeof(right), "%d 条 · 今天 %02d-%02d",
                          cat.count, s_last_mon, s_last_mday);
        } else {
            std::snprintf(right, sizeof(right), "%d 条", cat.count);
        }
    } else {
        std::snprintf(right, sizeof(right), "暂无数据");
    }
    text12(W - 6 - text_width12(right), TITLE_TOP, right);
    fill_rect(0, TITLE_RULE_Y, W - 1, TITLE_RULE_Y);
}

// ---------- 分类页签行（选中反白 + 分隔竖线，右侧同步时间） ----------
// 4 个页签（购物页签暂时禁用），右侧 SYNC 文本共挤一行。
void draw_tabs()
{
    int tx = 4;
    for (int i = 0; i < kNewsCategoryCount; ++i) {
        // bold 只加粗不改变步进，宽度用普通步进计算即可
        const int w = text_width12(kTabs[i].en) + 4 + text_width12(kTabs[i].zh) + 12;
        if (i == s_tab) {
            fill_rect(tx, TAB_Y0, tx + w - 1, TAB_Y1);
            int x = text12(tx + 8, 61, kTabs[i].en, 1, 0, false, true);
            text12(x + 4, 61, kTabs[i].zh, 1, 0, false);
        } else {
            int x = text12(tx + 8, 61, kTabs[i].en, 1, 0, true, true);
            text12(x + 4, 61, kTabs[i].zh, 1, 0, true);
        }
        tx += w;
        if (i < kNewsCategoryCount - 1) {
            vline(tx, TAB_Y0, TAB_Y1);
            tx += 1;
        }
    }
    // 页签栏不再显示 SYNC 状态（状态行 y=STATUS_LINE_Y 仍有完整同步信息）
    fill_rect(0, TAB_RULE_Y, W - 1, TAB_RULE_Y);
}

// ---------- 左侧新闻列表（5 行窗口，选中行反白 + ▶） ----------
// 第 2 行 meta = source · heat。rebang 显示「来源 · 热度」，购物条目的
// source=渠道、heat=价格，显示自然变成「渠道 · 价格」，无需特判。
void draw_list()
{
    NewsCategory &cat = s_ui_snap;
    if (!news_category_snapshot(s_tab, &cat)) return;
    if (cat.count == 0) {
        text12(10, LIST_TOP + 12, "暂无数据 · 按 A 刷新");
        return;
    }
    const int lx1 = list_x1();
    for (int row = 0; row < LIST_ROWS; ++row) {
        const int idx = s_scroll + row;
        if (idx >= cat.count) break;
        const int y = LIST_TOP + row * ROW_H;
        const bool selected = idx == s_sel;
        char title[128];
        char meta[80];
        if (selected) {
            fill_rect(0, y, lx1, y + ROW_H - 1);
            tri(12, y + 19, 3, y + 13, 3, y + 25, false);
            fit_text(title, sizeof(title), cat.items[idx].title,
                     lx1 - 17 - 6);
            text12(17, y + 3, title, 1, 0, false, true);
            std::snprintf(meta, sizeof(meta), "%s · %s",
                          cat.items[idx].source,
                          cat.items[idx].heat[0] ? cat.items[idx].heat :
                          (deals_tab() ? "价格详见原文" : "今日热榜"));
            text12(17, y + 20, meta, 1, 0, false);
        } else {
            fit_text(title, sizeof(title), cat.items[idx].title,
                     lx1 - 8 - 6);
            text12(8, y + 3, title, 1, 0, true, true);
            std::snprintf(meta, sizeof(meta), "%s · %s",
                          cat.items[idx].source,
                          cat.items[idx].heat[0] ? cat.items[idx].heat :
                          (deals_tab() ? "价格详见原文" : "今日热榜"));
            text12(8, y + 20, meta, 1, 0, true);
            if (row < LIST_ROWS - 1 && idx + 1 < cat.count &&
                idx + 1 != s_sel) {
                hline(8, lx1 - 8, y + ROW_H - 1);
            }
        }
    }
}

// ---------- 右侧 TOP 10 热度榜（前三名带热度条，其余紧凑排列） ----------
void draw_sidebar()
{
    vline(SIDE_X, LIST_TOP, LIST_TOP + LIST_ROWS * ROW_H - 1);
    int x = text12(306, 82, "TOP 10", 1, 0, true, true);
    text12(x + 3, 82, "热度榜");

    NewsCategory &cat = s_ui_snap;
    if (!news_category_snapshot(s_tab, &cat) || cat.count == 0) return;

    // 按热度降序排（气泡排序，原始顺序做并列稳定序）；数组按购物栏 40 条
    // 容量兜底（购物页签不画右栏，实际只会排 rebang 的 10 条）
    int order[kNewsDealsItems];
    for (int i = 0; i < cat.count; ++i) order[i] = i;
    for (int i = 0; i < cat.count; ++i) {
        for (int j = i + 1; j < cat.count; ++j) {
            if (cat.items[order[j]].heat_value > cat.items[order[i]].heat_value) {
                const int t = order[i]; order[i] = order[j]; order[j] = t;
            }
        }
    }

    char kw[64];
    for (int i = 0; i < cat.count; ++i) {
        const NewsItem &item = cat.items[order[i]];
        const int top = i < 3 ? 100 + i * 20 : 162 + (i - 3) * 15;
        char rank[8];
        std::snprintf(rank, sizeof(rank), "%02d", i + 1);
        const int rend = text12(306, top, rank, 1, 0, true, true);
        fit_text(kw, sizeof(kw), item.title, 390 - (rend + 3) - 2);
        text12(rend + 3, top, kw);
    }
}

// ---------- 状态行（同步状态 + 数据源） ----------
void draw_status_line()
{
    char sync[24];
    news_sync_status_text(sync, sizeof(sync));
    const char *src = deals_tab() ? "manmanbuy.com" : "rebang.today";
    int x = text12(10, STATUS_LINE_Y, "SYNC", 1, 0, true, true);
    char rest[80];
    if (news_sync_in_progress()) {
        std::snprintf(rest, sizeof(rest), "%s · 数据源 %s", sync, src);
    } else if (deals_tab()) {
        // 购物无详情弹窗，提示去掉 A 简介
        std::snprintf(rest, sizeof(rest), "%s · %s", sync, src);
    } else {
        std::snprintf(rest, sizeof(rest), "%s · %s · A 简介", sync, src);
    }
    text12(x + 4, STATUS_LINE_Y, rest);
}

// ---------- 简介弹窗（A 键开合） ----------
// 按像素宽把文本折成多行（UTF-8 码点切分，不会切出半个汉字）。返回行数。
int wrap_lines(const char *s, int max_w, char (*lines)[128], int max_lines)
{
    int count = 0;
    const char *p = s;
    while (*p && count < max_lines) {
        char *out = lines[count];
        size_t out_n = 0;
        int w = 0;
        const char *line_start = p;
        while (*p && out_n + 4 < 128) {
            const char *start = p;
            const uint32_t cp = utf8_next(&p);
            const Glyph12Ref *g = find_glyph12(cp);
            const int adv = g ? g->dw : 6;
            if (w + adv > max_w) {
                p = start;   // 本行放不下，回退到这个码点之前
                break;
            }
            w += adv;
            const size_t n = (size_t)(p - start);
            std::memcpy(out + out_n, start, n);
            out_n += n;
        }
        out[out_n] = '\0';
        if (p == line_start) break;   // 单字符都放不下，防死循环
        ++count;
        if (!*p) break;
    }
    return count;
}

// 弹窗摘要缓冲：按需从数据层 PSRAM 摘要池取当前一条，不随快照走
EXT_RAM_BSS_ATTR char s_popup_intro[kNewsIntroMax] = {};

void draw_popup()
{
    NewsCategory &cat = s_ui_snap;
    if (!news_category_snapshot(s_tab, &cat) || s_sel >= cat.count) return;
    const NewsItem &item = cat.items[s_sel];

    // 双线边框，盖住整个内容区
    fill_rect(0, CONTENT_Y0, W - 1, CONTENT_Y1, false);
    rect_frame(10, 42, 390, 274);
    rect_frame(13, 45, 387, 271);

    char lines[12][128];
    // 标题：粗体，最多 2 行
    const int title_lines = wrap_lines(item.title, 344, lines, 2);
    for (int i = 0; i < title_lines; ++i) {
        text12(26, 54 + i * 14, lines[i], 1, 0, true, true);
    }
    // 来源与热度
    char meta[64];
    if (item.source[0] && item.heat[0]) {
        std::snprintf(meta, sizeof(meta), "%s · %s", item.source, item.heat);
    } else if (item.source[0]) {
        std::snprintf(meta, sizeof(meta), "%s", item.source);
    } else if (item.heat[0]) {
        std::snprintf(meta, sizeof(meta), "%s", item.heat);
    } else {
        std::snprintf(meta, sizeof(meta), "今日热榜");
    }
    text12(26, 86, meta);
    fill_rect(26, 102, 374, 102);

    // 简介：按需单条取（互斥保护），最多 10 行；没有简介给兜底文案。
    // 购物条目没有摘要，正文区改显示 渠道/价格/数据来源。
    if (deals_tab()) {
        text12(26, 112, "渠道");
        text12(80, 112, item.source[0] ? item.source : "见原文");
        text12(26, 128, "价格");
        text12(80, 128, item.heat[0] ? item.heat : "见原文");
        text12(26, 150, "数据来源 什么值得买 数码精选");
    } else if (news_item_intro(s_tab, s_sel, s_popup_intro,
                               sizeof(s_popup_intro))) {
        const int n = wrap_lines(s_popup_intro, 344, lines, 10);
        for (int i = 0; i < n; ++i) {
            text12(26, 112 + i * 14, lines[i]);
        }
    } else {
        text12(26, 140, "该条新闻没有摘要");
    }

    // 底部提示
    text12(26, 254, "A 关闭");
}

// ---------- 底部操作栏（◀▶页签 ▲▼浏览 / A 简介 / B 返回） ----------
void draw_bottom_bar()
{
    hline(0, W - 1, BAR_Y);
    const int cy = BAR_Y + 9;
    // ◀▶（页签）
    tri(20, cy, 26, cy - 6, 26, cy + 6);
    tri(32, cy, 26, cy - 6, 26, cy + 6);
    int x = text12(38, BAR_Y + 7, "页签");
    // ▲▼（浏览）
    tri(72, BAR_Y + 1, 65, BAR_Y + 8, 79, BAR_Y + 8);
    tri(72, BAR_Y + 17, 65, BAR_Y + 10, 79, BAR_Y + 10);
    text12(x + 10, BAR_Y + 7, "浏览");
    vline(124, BAR_Y + 3, H - 3);

    // A / INFO 简介
    fill_rect(130, BAR_Y + 4, 144, BAR_Y + 15);
    text12(135, BAR_Y + 6, "A", 1, 0, false);
    x = text12(150, BAR_Y + 5, "INFO");
    text12(x + 4, BAR_Y + 7, "简介");
    vline(224, BAR_Y + 3, H - 3);

    // B / BACK
    fill_rect(230, BAR_Y + 4, 244, BAR_Y + 15);
    text12(235, BAR_Y + 6, "B", 1, 0, false);
    x = text12(250, BAR_Y + 5, "BACK");
    text12(x + 4, BAR_Y + 7, "返回");

    // 手柄指示 4 格
    for (int k = 0; k < 4; ++k) {
        const int gx = W - 40 + k * 9;
        if (k < 3) fill_rect(gx, BAR_Y + 5, gx + 6, BAR_Y + 13);
        else rect_frame(gx, BAR_Y + 5, gx + 6, BAR_Y + 13);
    }
}

void draw_content()
{
    fill_rect(0, CONTENT_Y0, W - 1, CONTENT_Y1, false);
    draw_title();
    draw_tabs();
    draw_list();
    if (!deals_tab()) draw_sidebar();   // 购物页签无右侧栏
    draw_status_line();
}

void draw_all(const struct tm *local, int battery_percent)
{
    fill_rect(0, 0, W - 1, H - 1, false);
    status_bar_draw(s_canvas, s_buf, status_bar_system_data(local, battery_percent));
    if (local) {
        s_local_valid = true;
        s_last_mon = local->tm_mon + 1;
        s_last_mday = local->tm_mday;
    }
    draw_content();
    draw_bottom_bar();
}

} // namespace

void build_news_ui()
{
    if (s_root) return;
    s_root = create_page_root();
    if (!s_root) {
        ESP_LOGW(TAG, "create page root failed");
        return;
    }
    s_canvas = lv_canvas_create(s_root);
    lv_obj_clear_flag(s_canvas, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(s_canvas, 0, 0);
    lv_obj_set_size(s_canvas, W, H);
    lv_obj_set_style_pad_all(s_canvas, 0, 0);
    lv_obj_set_style_border_width(s_canvas, 0, 0);

    s_buf = alloc_canvas_buffer(W, H);
    if (!s_buf) {
        ESP_LOGW(TAG, "canvas buffer alloc failed");
        return;
    }
    lv_canvas_set_buffer(s_canvas, s_buf, W, H, LV_IMG_CF_TRUE_COLOR);
    set_auxiliary_page_root(AuxiliaryPage::kNews, s_root);
}

lv_obj_t *news_root()
{
    return auxiliary_page_root(AuxiliaryPage::kNews);
}

bool news_shown()
{
    return s_shown.load(std::memory_order_acquire);
}

void news_show()
{
    build_news_ui();
    s_shown.store(true, std::memory_order_release);
}

void news_hide()
{
    s_shown.store(false, std::memory_order_release);
}

void news_redraw_all(const struct tm *local, int battery_percent)
{
    if (!s_canvas || !s_buf) return;
    if (!book_font_ui_ready()) (void)book_font_ui_ready();
    draw_all(local, battery_percent);
    invalidate_rect(0, 0, W - 1, H - 1);
    s_content_valid = false;   // 内容局刷基线作废，等 refresh_content 重建
}

void news_refresh_status_bar(const struct tm *local, int battery_percent)
{
    if (!s_canvas || !s_buf) return;
    constexpr int sx1 = 0, sy1 = 0, sx2 = W - 1, sy2 = STATUS_H + 2;
    fill_rect(sx1, sy1, sx2, sy2, false);
    status_bar_draw(s_canvas, s_buf, status_bar_system_data(local, battery_percent));
    invalidate_rect(sx1, sy1, sx2, sy2);
    if (local) {
        s_local_valid = true;
        s_last_mon = local->tm_mon + 1;
        s_last_mday = local->tm_mday;
    }
}

bool news_refresh_content(uint32_t *last_version)
{
    const uint32_t version = news_store_version();
    if (!s_canvas || !s_buf) {
        if (last_version) *last_version = version;
        return false;
    }
    const bool data_changed = !s_content_valid || version != s_last_data_version;
    const bool popup_changed = s_popup_open != s_last_popup;
    const bool nav_changed = s_nav_dirty.exchange(false, std::memory_order_acq_rel) ||
                             s_tab != s_last_tab || s_sel != s_last_sel ||
                             s_scroll != s_last_scroll;
    if (!data_changed && !nav_changed && !popup_changed) {
        if (last_version) *last_version = version;
        return false;
    }

    if (s_popup_open) {
        // 弹窗打开：整个内容区画弹窗（标题/来源/简介/提示）
        draw_popup();
        invalidate_rect(0, CONTENT_Y0, W - 1, CONTENT_Y1);
        s_content_valid = false;   // 关闭弹窗时强制恢复整段内容
    } else if (data_changed || popup_changed) {
        // 数据变化 / 弹窗刚关闭：内容区整段擦重画
        draw_content();
        invalidate_rect(0, CONTENT_Y0, W - 1, CONTENT_Y1);
        s_marquee_px = 0;
    } else {
        // 只是翻页/换页签：页签行、列表、热度榜、状态行四块局刷。
        // 标题右侧条数也随页签变，一起带上。
        fill_rect(0, TITLE_TOP - 2, W - 1, CONTENT_Y1, false);
        draw_title();
        draw_tabs();
        draw_list();
        if (!deals_tab()) draw_sidebar();
        draw_status_line();
        invalidate_rect(0, TITLE_TOP - 2, W - 1, CONTENT_Y1);
        s_marquee_px = 0;
    }
    s_content_valid = !s_popup_open;
    s_last_data_version = version;
    s_last_tab = s_tab;
    s_last_sel = s_sel;
    s_last_scroll = s_scroll;
    s_last_popup = s_popup_open;
    if (last_version) *last_version = version;
    return true;
}

// 弹窗打开时，方向导航先关弹窗（下次 UI 帧恢复内容区）。
void close_popup_if_open()
{
    if (s_popup_open) {
        s_popup_open = false;
        s_content_valid = false;
    }
}

void news_switch_tab(int delta)
{
    int tab = s_tab + delta;
    if (tab < 0) tab = kNewsCategoryCount - 1;
    if (tab >= kNewsCategoryCount) tab = 0;
    close_popup_if_open();
    s_marquee_px = 0;
    if (tab == s_tab) return;
    s_tab = tab;
    s_sel = 0;
    s_scroll = 0;
    s_nav_dirty.store(true, std::memory_order_release);
}

void news_move_selection(int delta)
{
    NewsCategory &cat = s_input_snap;   // 输入任务侧独立快照，勿与 UI 共用
    if (!news_category_snapshot(s_tab, &cat) || cat.count == 0) return;
    close_popup_if_open();
    int sel = s_sel + delta;
    if (sel < 0) sel = 0;
    if (sel >= cat.count) sel = cat.count - 1;
    if (sel == s_sel) {
        s_nav_dirty.store(true, std::memory_order_release);   // 只关了弹窗
        return;
    }
    s_sel = sel;
    s_marquee_px = 0;
    // 滚动窗口跟随选中（列表只有 5 行，条目有 10 条）
    if (s_sel < s_scroll) s_scroll = s_sel;
    if (s_sel >= s_scroll + LIST_ROWS) s_scroll = s_sel - LIST_ROWS + 1;
    s_nav_dirty.store(true, std::memory_order_release);
}

void news_toggle_popup()
{
    // 购物页签不需要详情弹窗（用户要求），A/BOOT 单击不触发。
    if (deals_tab()) return;
    s_popup_open = !s_popup_open;
    s_marquee_px = 0;
    if (!s_popup_open) s_content_valid = false;   // 关闭时强制恢复内容区
}

bool news_popup_open()
{
    return s_popup_open;
}

bool news_marquee_tick()
{
    if (!s_canvas || !s_buf || !news_shown() || s_popup_open) return false;
    NewsCategory &cat = s_ui_snap;
    if (!news_category_snapshot(s_tab, &cat) || cat.count == 0 ||
        s_sel >= cat.count || s_sel < s_scroll || s_sel >= s_scroll + LIST_ROWS) {
        return false;
    }
    const char *title = cat.items[s_sel].title;
    const int full_w = text_width12(title);
    const int avail = list_x1() - 17 - 6;
    if (full_w <= avail) return false;   // 没超宽，不走马灯

    s_marquee_px += kMarqueeStepPx;
    if (s_marquee_px > full_w + kMarqueeGapPx) s_marquee_px = 0;

    // 选中行标题带局部刷新：擦回黑底 → 裁剪窗口内画白色滚动标题（首尾接续）
    const int y = LIST_TOP + (s_sel - s_scroll) * ROW_H;
    set_clip(17, y + 1, list_x1(), y + 16);
    fill_rect(17, y + 1, list_x1(), y + 16, true);
    const int x = 17 - s_marquee_px;
    text12(x, y + 3, title, 1, 0, false, true);
    text12(x + full_w + kMarqueeGapPx, y + 3, title, 1, 0, false, true);
    clear_clip();
    invalidate_rect(17, y + 1, list_x1(), y + 16);
    return true;
}

bool news_marquee_active()
{
    if (!s_canvas || !s_buf || !news_shown() || s_popup_open) return false;
    NewsCategory &cat = s_ui_snap;
    if (!news_category_snapshot(s_tab, &cat) || cat.count == 0 ||
        s_sel >= cat.count) {
        return false;
    }
    return text_width12(cat.items[s_sel].title) > list_x1() - 17 - 6;
}
