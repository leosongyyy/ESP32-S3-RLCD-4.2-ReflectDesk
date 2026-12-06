// 主菜单主页实现。像素级复刻 tests/mainmenu_preview.py 的版式：
// 文字用 Fusion Pixel 取模字库，图标用 Lucide SVG 栅格化的点阵，
// 全部写进一张 400x300 的 LVGL canvas（等价 1bit，只有黑白）。
#include "ui_main_menu.h"

#include "ai/ai_status_store.h"
#include "app_display_config.h"
#include "book/book_font.h"
#include "book/book_store.h"     // 卡上全量中文字库，音乐卡歌名兜底
#include "engine_api.h"         // 引擎层唯一 API 面（含手柄状态）
#include "local_sensor_state.h" // get_local_sensor_snapshot 温湿度
#include "music/music_player.h" // 音乐卡显示后台播放状态
#include "news/news_store.h"    // 新闻卡显示同步状态
#include "wifi_portal_state.h"  // wifi_station_ip_snapshot WiFi 连接状态
#include "ui_canvas_primitives.h"
#include "ui_page_state.h"
#include "ui_status_bar.h"

#include "assets/fusion_pixel_12_font.h"
#include "assets/fusion_pixel_8_font.h"
#include "assets/menu_icons.h"
#include "calendar_lunar.h"      // 当天节气，天气卡片状态行
#include "pomodoro/pomodoro_classic.h"

#include <esp_log.h>
#include <esp_timer.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <ctime>

namespace {

constexpr int W = kDisplayWidth;
constexpr int H = kDisplayHeight;
constexpr char TAG[] = "ui_main_menu";

lv_obj_t *s_root = nullptr;
lv_obj_t *s_canvas = nullptr;
lv_color_t *s_buf = nullptr;
int s_selection = 0;
std::atomic<bool> s_shown{false};

// 数据结构与 Python pixel_font.py 的 GLYPHS 完全对应。
struct Glyph12 {
    uint16_t cp;
    uint16_t off;
    uint8_t w, h, xoff, yoff, dw, row_bytes;
};

const fusion_pixel_12_glyph_t *find_glyph(uint32_t cp)
{
    // 索引按码点升序，二分查找。
    int lo = 0, hi = FUSION_PIXEL_12_INDEX_COUNT - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        uint32_t cur = fusion_pixel_12_index[mid].cp;
        if (cur == cp) return &fusion_pixel_12_index[mid];
        if (cur < cp) lo = mid + 1;
        else hi = mid - 1;
    }
    return nullptr;
}

const fusion_pixel_8_glyph_t *find_glyph_small(uint32_t cp)
{
    int lo = 0, hi = FUSION_PIXEL_8_INDEX_COUNT - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        uint32_t cur = fusion_pixel_8_index[mid].cp;
        if (cur == cp) return &fusion_pixel_8_index[mid];
        if (cur < cp) lo = mid + 1;
        else hi = mid - 1;
    }
    return nullptr;
}

// UTF-8 取一个码点，返回消耗字节数。
uint32_t utf8_next(const char **p)
{
    const unsigned char *s = reinterpret_cast<const unsigned char *>(*p);
    uint32_t cp = s[0];
    int n = 1;
    if (s[0] < 0x80) {
        n = 1;
    } else if ((s[0] & 0xE0) == 0xC0) {
        cp = s[0] & 0x1F; n = 2;
    } else if ((s[0] & 0xF0) == 0xE0) {
        cp = s[0] & 0x0F; n = 3;
    } else if ((s[0] & 0xF8) == 0xF0) {
        cp = s[0] & 0x07; n = 4;
    }
    for (int i = 1; i < n; ++i) {
        cp = (cp << 6) | (s[i] & 0x3F);
    }
    *p = reinterpret_cast<const char *>(s + n);
    return cp;
}

// ---------- 画点原语（写 LVGL canvas，黑=墨） ----------
// 直接写 canvas 帧缓冲，不走 lv_canvas_set_px。
// lv_canvas_set_px 内部每画一个点都会 lv_obj_invalidate 整个 canvas，
// 全屏白底重画会把脏区撑到整屏 400px，超过局刷阈值触发电子纸全刷（闪烁）。
// 这里只改像素，标脏交给各局部重画函数用 invalidate_rect 精确控制。
inline void put(int x, int y, bool ink)
{
    if (!s_buf || x < 0 || x >= W || y < 0 || y >= H) return;
    s_buf[y * W + x] = ink ? lv_color_black() : lv_color_white();
}

// 精确标脏一个矩形（canvas 挂在 0,0，canvas 坐标即屏幕坐标）。
void invalidate_rect(int x1, int y1, int x2, int y2)
{
    invalidate_canvas_rect(s_canvas, x1, y1, x2, y2);
}

void fill_rect(int x0, int y0, int x1, int y1, bool ink = true)
{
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

// 圆角实心矩形（按键帽），半径很小，1bit 下只切四个角。
void rounded_fill(int x0, int y0, int x1, int y1, int r, bool ink = true)
{
    fill_rect(x0 + r, y0, x1 - r, y1, ink);
    fill_rect(x0, y0 + r, x1, y1 - r, ink);
    for (int dy = 0; dy < r; ++dy) {
        int span = r - 1 - dy;
        fill_rect(x0 + r - span, y0 + dy, x1 - r + span, y0 + dy, ink);
        fill_rect(x0 + r - span, y1 - dy, x1 - r + span, y1 - dy, ink);
    }
}

// ---------- 文字 ----------
// 对齐 pixel_font._draw：top = baseline - (yoff + h)，
// 调用处给的 top 是「英文顶部」，baseline = top + ascent。
template <typename G>
void blit_glyph(const G *g, const uint8_t *bits,
                int x, int glyph_top, int scale, bool ink)
{
    if (!g || g->row_bytes == 0) return;  // 空格等零行字形
    for (int r = 0; r < g->h; ++r) {
        for (int col = 0; col < g->w; ++col) {
            int byte = bits[g->off + r * g->row_bytes + col / 8];
            if (byte & (1 << (7 - (col % 8)))) {
                for (int sy = 0; sy < scale; ++sy)
                    for (int sx = 0; sx < scale; ++sx)
                        put(x + (g->xoff + col) * scale + sx,
                            glyph_top + r * scale + sy, ink);
            }
        }
    }
}

// 统一的内置 / TF 卡字形视图。内置字库的 yoff 相对基线，卡上 FPX1 的
// ytop 相对行顶，两套换算方式不同，用 line_top 区分。
struct Glyph12Ref {
    int w, h, xoff, yoff, dw, row_bytes;
    const uint8_t *bits;
    bool line_top;
};

Glyph12Ref s_glyph_view = {};

// 先内置子集、缺字再落卡上全库。
// 顺序刻意与音乐页相反：主菜单现有文案（模块名、星期、节气）全在内置子集里，
// 走内置分支能保证这次改动不动任何一个已有字形；卡上字库只用来补歌名里的生僻字。
// 走的是 UI 固定字库实例（fusion_pixel_12.bin），不随阅读正文换字体。
const Glyph12Ref *find_glyph12(uint32_t cp)
{
    const fusion_pixel_12_glyph_t *b = find_glyph(cp);
    if (b) {
        s_glyph_view = {b->w, b->h, b->xoff, b->yoff, b->dw,
                        b->row_bytes, fusion_pixel_12_bits + b->off, false};
        return &s_glyph_view;
    }
    if (cp >= 0x4E00 && cp <= 0x9FFF && book_font_ui_ready()) {
        const BookGlyph *g = book_font_ui_glyph(cp);
        if (g) {
            s_glyph_view = {g->w, g->h, g->xoff, g->ytop, g->dw,
                            g->row_bytes, g->bits, true};
            return &s_glyph_view;
        }
    }
    return nullptr;
}

// top 是英文大写顶部，即行顶 + ascent。
int glyph_top12(const Glyph12Ref &g, int top, int scale)
{
    constexpr int ascent = 9;
    return g.line_top ? top + g.yoff * scale
                      : (top + ascent * scale) - (g.yoff + g.h) * scale;
}

void blit_glyph12(const Glyph12Ref *g, int x, int top, int scale, bool ink)
{
    if (!g || g->row_bytes == 0) return;
    const int glyph_top = glyph_top12(*g, top, scale);
    for (int r = 0; r < g->h; ++r) {
        for (int col = 0; col < g->w; ++col) {
            const uint8_t byte = g->bits[r * g->row_bytes + col / 8];
            if (byte & (1 << (7 - (col % 8)))) {
                const int px = x + (g->xoff + col) * scale;
                const int py = glyph_top + r * scale;
                // 横向也必须铺满 scale：只填 px 一列的话，缩放后源列之间
                // 会留出 1px 白缝，2 倍字看起来像被竖线划开。
                fill_rect(px, py, px + scale - 1, py + scale - 1, ink);
            }
        }
    }
}

// 主字库（12px），extra 为负字距。返回末端 x。
int text12(int x, int top, const char *s, int scale = 1, int extra = 0,
           bool ink = true)
{
    const char *p = s;
    int cx = x;
    while (*p) {
        uint32_t cp = utf8_next(&p);
        const Glyph12Ref *g = find_glyph12(cp);
        if (g) {
            blit_glyph12(g, cx, top, scale, ink);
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
        uint32_t cp = utf8_next(&p);
        const Glyph12Ref *g = find_glyph12(cp);
        adv += (g ? g->dw : 6) * scale + extra;
    }
    return adv;
}

void text12_center(int cx, int top, const char *s, int scale = 1,
                   int extra = 0, bool ink = true)
{
    text12(cx - text_width12(s, scale, extra) / 2, top, s, scale, extra, ink);
}

// 小字库（8px，仅 ASCII）。
int text8(int x, int top, const char *s, int extra = 0, bool ink = true)
{
    constexpr int ascent = 6;
    int cx = x;
    for (const char *p = s; *p; ++p) {
        const auto *g = find_glyph_small(static_cast<uint8_t>(*p));
        if (g) {
            int glyph_top = (top + ascent) - (g->yoff + g->h);
            blit_glyph(g, fusion_pixel_8_bits, cx, glyph_top, 1, ink);
            cx += g->dw + extra;
        } else {
            cx += 6 + extra;
        }
    }
    return cx;
}

int text_width8(const char *s, int extra = 0)
{
    int adv = 0;
    for (const char *p = s; *p; ++p) {
        const auto *g = find_glyph_small(static_cast<uint8_t>(*p));
        adv += (g ? g->dw : 6) + extra;
    }
    return adv;
}

void text8_center(int cx, int top, const char *s, int extra = 0, bool ink = true)
{
    text8(cx - text_width8(s, extra) / 2, top, s, extra, ink);
}

// ---------- 图标 ----------
const menu_icon_t *find_icon(const char *name)
{
    for (int i = 0; i < MENU_ICON_COUNT; ++i)
        if (std::strcmp(kMenuIcons[i].name, name) == 0) return &kMenuIcons[i];
    return nullptr;
}

void draw_icon(const char *name, int x, int y)
{
    const auto *ic = find_icon(name);
    if (!ic) return;
    for (int row = 0; row < ic->h; ++row) {
        for (int b = 0; b < ic->stride; ++b) {
            uint8_t byte = ic->bits[row * ic->stride + b];
            for (int bit = 0; bit < 8; ++bit) {
                if (byte & (1 << (7 - bit))) put(x + b * 8 + bit, y + row, true);
            }
        }
    }
}

// ---------- 版式常量（与预览一致） ----------
constexpr int STATUS_H = kStatusBarHeight;
// 右侧五个状态图标（温度/湿度/WiFi/蓝牙/电量）的显式中心坐标，与预览 mainmenu_preview.py 一致。
// 日期时间占左侧 0..118；温度 170 / 湿度 225；WiFi 300 / 蓝牙 322 紧挨并贴近电池（电框左边缘 340）；电量 365。
constexpr int ICON_CX[5] = {170, 225, 300, 322, 365};
constexpr int icon_cx(int i) { return ICON_CX[i]; }
constexpr int TITLE_Y = STATUS_H + 1;
constexpr int CARD_W = 90, CARD_H = 104;
constexpr int GAP_X = 9, GAP_V = 5;
constexpr int BAR_Y = 282;
constexpr int X0 = (W - (CARD_W * 4 + GAP_X * 3)) / 2;
constexpr int ROW1_TOP = BAR_Y - GAP_V - CARD_H;
constexpr int ROW0_TOP = ROW1_TOP - GAP_V - CARD_H;
constexpr int ICON_SIZE = 34;

struct Card {
    const char *en, *zh, *icon;
    MainMenuAction action;
};

constexpr Card kCards[8] = {
    {"WEATHER",      "天气时钟", "weather_cloud_sun_34", MainMenuAction::kWeatherClock},
    {"POMODORO",     "番茄钟",   "pomodoro_clock_34",    MainMenuAction::kPomodoro},
    {"GAMES",        "游戏",     "games_gamepad_34",     MainMenuAction::kGameBoy},
    {"READING",      "阅读",     "reading_book_34",      MainMenuAction::kBookshelf},
    {"MUSIC",        "音乐",     "music_note_34",        MainMenuAction::kMusic},
    {"NEWS",         "新闻",     "news_file_34",         MainMenuAction::kNews},
    {"AI ASSISTANT", "AI助手",   "ai_robot_34",          MainMenuAction::kAiAssistant},
    {"SETTINGS",     "设置",     "settings_gear_34",     MainMenuAction::kSettings},
};


void draw_title_bar()
{
    text12(6, TITLE_Y + 5, "MAIN MENU", 2);
    int x = 6 + text_width12("MAIN MENU", 2) + 8;
    text12(x, TITLE_Y + 5, "主菜单", 2);
    const char *ver = "YUAN'S SYS V1.8";
    text12(W - 6 - text_width12(ver), TITLE_Y + 8, ver);
}

// 最近一次有效的本地时间，供局部重画使用。
// 主菜单的局部重画（跨天、选中态切换、番茄卡片联动）都拿不到时间参数，
// 而画星期必须有它，所以由 update_main_menu 每帧写入，draw_card 兜底取用。
struct tm g_last_local = {};
bool g_last_local_valid = false;

// 天气卡片状态行文本：星期几，逢节气追加「 节气」。
// draw_card 与 update_main_menu 共用，保证「判脏」和「实际绘制」永远一致。
void weather_status_text(const struct tm *local, char *out, size_t cap)
{
    static constexpr const char *kWeekdays[7] = {
        "周日", "周一", "周二", "周三", "周四", "周五", "周六"};
    int wday = local ? local->tm_wday : 3;
    if (wday < 0 || wday > 6) wday = 3;
    const char *term = nullptr;
    if (local) {
        term = calendar_solar_term_text(local->tm_year + 1900,
                                        local->tm_mon + 1, local->tm_mday);
    }
    if (term && term[0]) {
        snprintf(out, cap, "%s %s", kWeekdays[wday], term);
    } else {
        snprintf(out, cap, "%s", kWeekdays[wday]);
    }
}

// 12px 文字按像素宽截断（按 UTF-8 码点切，不会切出半个汉字）。
void fit_text12(char *dst, size_t cap, const char *src, int max_w)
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

// 音乐卡状态区：后台播放时显示 NOW PLAYING 和当前歌名。
// 分隔线 y+78 与卡片底框 y+104 之间只有 26px：8px 小字放标签、
// 12px 主字库放歌名，两行墨迹刚好不重叠。
void draw_music_status(int y, int cx)
{
    // 歌名可能含内置子集没有的字。第一次画这张卡时挂 UI 固定字库
    // （fusion_pixel_12.bin，12px），之后直接返回，不再重复 fopen。
    static bool font_tried = false;
    if (!font_tried) {
        font_tried = true;
        (void)book_font_ui_ready();
    }

    const MusicPlayerStatus st = music_player_status();
    const char *label = st.state == MUSIC_PLAYING ? "NOW PLAYING"
                        : st.state == MUSIC_PAUSED ? "PAUSED" : "MUSIC";
    text8_center(cx, y + 80, label, -1);

    char line[64];
    if (st.state == MUSIC_STOPPED) {
        // 没有会话就没有「正在播放」，退回歌单信息，别再挂着 NOW PLAYING。
        // 还没扫过卡时 count=0，显示「未播放」而不是「无歌曲」，
        // 免得没进过音乐页就误报卡里没歌。
        if (st.count > 0) std::snprintf(line, sizeof(line), "共 %d 首", st.count);
        else std::snprintf(line, sizeof(line), "未播放");
    } else {
        fit_text12(line, sizeof(line), st.title[0] ? st.title : "未知曲目",
                   CARD_W - 10);
    }
    // 每张卡只在状态真的变了才重画，这条日志量很小，排查「后台还在放但卡片
    // 不更新」时最直接。
    ESP_LOGI(TAG, "music card: state=%d track=%d '%s'",
             static_cast<int>(st.state), st.current, line);
    text12_center(cx, y + 90, line);
}

// 新闻卡状态行：同步中显示「连接WiFi中/正在同步」，空闲显示最近同步
// 时间（HH:MM 更新），还没进过新闻页（store 未初始化或无缓存）显示未同步。
// store 只在进新闻页时 prepare，这里只读状态、绝不拉起 WiFi，保持「默认无网」。
// draw_card 与 update_main_menu 共用，保证「判脏」和「实际绘制」永远一致。
void news_status_text(char *out, size_t cap)
{
    // 时间「HH:MM」最长 6 字节，同步文案最长 14 字节，16 够放且让编译器
    // 能证明「%s 更新」不会截断 24 字节的输出缓冲。
    char raw[16];
    news_sync_status_text(raw, sizeof(raw));
    if (raw[0] == '\0' || std::strcmp(raw, "--") == 0) {
        std::snprintf(out, cap, "未同步");
    } else if (std::strchr(raw, ':') != nullptr) {
        std::snprintf(out, cap, "%s 更新", raw);
    } else {
        std::snprintf(out, cap, "%s", raw);
    }
}

// AI 卡状态行：同步中显示「同步中」，成功后显示百分比，未连上显示「未连接」。
// 只读数据层状态，不在这里拉 WiFi。draw_card 与 update_main_menu 共用，
// 保证判脏文案和实际上屏文案完全一致。
void ai_status_text(char *out, size_t cap)
{
    if (ai_status_sync_in_progress()) {
        std::snprintf(out, cap, "同步中");
    } else if (ai_status_connected()) {
        std::snprintf(out, cap, "%d%% 已同步",
                      ai_status_snapshot().pct);
    } else {
        std::snprintf(out, cap, "未连接");
    }
}

// 今日阅读秒数：NVS 读一次缓存 5 秒，避免每秒一次 NVS 访问。
uint32_t reading_today_seconds()
{
    static uint32_t cached = 0;
    static int64_t next_us = 0;
    const int64_t now = esp_timer_get_time();
    if (now >= next_us) {
        cached = book_store_today_reading_seconds();
        next_us = now + 5000000;
    }
    return cached;
}

void draw_card(int i, const struct tm *local, bool selected)
{
    // 局部重画没有时间上下文，用主循环写入的最近一份有效时间兜底。
    if (local) {
        g_last_local = *local;
        g_last_local_valid = true;
    } else if (g_last_local_valid) {
        local = &g_last_local;
    }

    int col = i % 4, row = i / 4;
    int x = X0 + col * (CARD_W + GAP_X);
    int y = row == 0 ? ROW0_TOP : ROW1_TOP;
    const Card &card = kCards[i];

    rect_frame(x, y, x + CARD_W, y + CARD_H);
    if (selected) {
        // 内框加粗到 2px（两条相邻线），让选中态更明显
        rect_frame(x + 3, y + 3, x + CARD_W - 3, y + CARD_H - 3);
        rect_frame(x + 4, y + 4, x + CARD_W - 4, y + CARD_H - 4);
    }

    int cx = x + CARD_W / 2;
    draw_icon(card.icon, cx - ICON_SIZE / 2, y + 10);

    int extra = static_cast<int>(std::strlen(card.en)) > 11 ? -1 : 0;
    text8_center(cx, y + 49, card.en, extra);
    text12_center(cx, y + 62, card.zh);
    hline(x + 6, x + CARD_W - 6, y + 78);

    // 状态行（沿用预览的静态占位数据）
    if (i == 0) {  // weather：当天星期几，逢节气追加「 节气」
        char status[24];
        weather_status_text(local, status, sizeof(status));
        text12_center(cx, y + 83, status);
    } else if (i == 1) {  // pomodoro
        // 模式时长（25:00 专注 / 05:00 短休 / 15:00 长休）与今日完成数
        // 都取自经典番茄核心，和番茄钟页保持同步。
        ClassicSnapshot snap = {};
        classic_get_snapshot(&snap);
        char mode_time[12];
        int mm = static_cast<int>(snap.phase_duration_sec / 60);
        int ss = static_cast<int>(snap.phase_duration_sec % 60);
        snprintf(mode_time, sizeof(mode_time), "%02d:%02d", mm, ss);
        text12(x + 10, y + 83, mode_time);
        int done = snap.today_count > 4 ? 4 : snap.today_count;
        for (int k = 0; k < 4; ++k) {
            int bx = x + 48 + k * 9;
            if (k < done) fill_rect(bx, y + 84, bx + 6, y + 90);
            else rect_frame(bx, y + 84, bx + 6, y + 90);
        }
    } else if (i == 2) {  // games：今日游玩时长
        // 卡片内宽只有 88px。「今日游玩20min」按 12px 量出来 81px，左右只剩
        // 3px，贴着边框；换成三字的「已游玩」正好和阅读卡「已阅读25min」
        // 同宽（69px），两张卡的状态行看起来是一对。
        const int minutes =
            static_cast<int>(game_history_today_seconds() / 60);
        char line[32];
        snprintf(line, sizeof(line), "已游玩%dmin", minutes);
        text12_center(cx, y + 83, line);
    } else if (i == 3) {  // reading：今日阅读时长，单行「已阅读25min」
        const int minutes = static_cast<int>(reading_today_seconds() / 60);
        char line[32];
        snprintf(line, sizeof(line), "已阅读%dmin", minutes);
        text12_center(cx, y + 83, line);
    } else if (i == 4) {  // music
        draw_music_status(y, cx);
    } else if (i == 5) {  // news：同步状态行（见 news_status_text）
        char line[24];
        news_status_text(line, sizeof(line));
        text12_center(cx, y + 83, line);
    } else if (i == 6) {  // ai：PC 连接 / 同步状态
        char line[24];
        ai_status_text(line, sizeof(line));
        text12_center(cx, y + 83, line);
    } else {  // settings
        text12(x + 8, y + 83, "EN");
        text12(x + 26, y + 82, "/中");
        text12(x + 56, y + 82, "双语");
    }
}

void draw_bottom_bar()
{
    hline(0, W - 1, BAR_Y);
    // 图标与按键框下移 1px，使墨迹中心与文字中线 y=292 对齐。
    draw_icon("dpad_12", 8, BAR_Y + 4);
    int x = 30;
    x = text12(x, BAR_Y + 6, "MOVE", 1, -1);   // scale=1, extra=-1
    text12(x + 4, BAR_Y + 6, "移动");
    vline(88, BAR_Y + 3, H - 3);

    rounded_fill(94, BAR_Y + 4, 108, BAR_Y + 15, 2);
    text12(99, BAR_Y + 6, "A", 1, 0, false);
    x = text12(113, BAR_Y + 5, "SELECT");
    text12(x + 4, BAR_Y + 6, "确认");
    vline(196, BAR_Y + 3, H - 3);

    rounded_fill(202, BAR_Y + 4, 216, BAR_Y + 15, 2);
    text12(207, BAR_Y + 6, "B", 1, 0, false);
    x = text12(221, BAR_Y + 5, "BACK");
    text12(x + 4, BAR_Y + 6, "返回");

    for (int k = 0; k < 4; ++k) {
        int bx = W - 40 + k * 9;
        if (k < 3) fill_rect(bx, BAR_Y + 5, bx + 6, BAR_Y + 13);
        else rect_frame(bx, BAR_Y + 5, bx + 6, BAR_Y + 13);
    }
}

// 卡片外框范围（含外框本身，局刷标脏用）。
void card_bounds(int i, int *x1, int *y1, int *x2, int *y2)
{
    int col = i % 4, row = i / 4;
    *x1 = X0 + col * (CARD_W + GAP_X);
    *y1 = row == 0 ? ROW0_TOP : ROW1_TOP;
    *x2 = *x1 + CARD_W;
    *y2 = *y1 + CARD_H;
}

// 只重画一张卡片：擦掉该卡矩形 → 按指定选中态重画 → 精确标脏这一块。
// 单卡宽 90px，远低于 280px 局刷阈值，切换选中不再全屏闪。
void redraw_card(int i, bool selected)
{
    if (!s_canvas) return;
    int x1, y1, x2, y2;
    card_bounds(i, &x1, &y1, &x2, &y2);
    fill_rect(x1, y1, x2, y2, false);
    draw_card(i, nullptr, selected);
    invalidate_rect(x1, y1, x2, y2);
}

// WiFi 是否已连上 AP。拿到 station IP 即认为连接成功（跨任务安全快照）。
bool wifi_connected()
{
    char ip[kWifiStationIpTextLen] = {};
    return wifi_station_ip_snapshot(ip, sizeof(ip));
}

// 全量重画（首次构建用）：画完后标脏整屏，让首帧建立正确底色。
void redraw(const struct tm *local, int battery_percent)
{
    if (!s_canvas) return;
    float temperature = 0.0f, humidity = 0.0f;
    const bool sensor_ok = get_local_sensor_snapshot(&temperature, &humidity,
                                                     nullptr, nullptr);
    const bool pad_ready = pad_state() == PAD_STATE_READY;
    fill_rect(0, 0, W - 1, H - 1, false);  // 全局白底
    StatusBarData sb;
    sb.local = local;
    sb.battery_percent = battery_percent;
    sb.sensor_ok = sensor_ok;
    sb.temperature = temperature;
    sb.humidity = humidity;
    sb.wifi_on = wifi_connected();
    sb.pad_ready = pad_ready;
    status_bar_draw(s_canvas, s_buf, sb);
    draw_title_bar();
    for (int i = 0; i < 8; ++i) draw_card(i, local, i == s_selection);
    draw_bottom_bar();
    invalidate_rect(0, 0, W - 1, H - 1);
}

} // namespace

void build_main_menu_ui()
{
    if (s_root) return;
    // 主菜单要显示今日番茄数，这里首次构建时确保经典核心已加载 NVS。
    // classic_init 幂等，进入番茄钟页再调也不会重复初始化。
    // 此时 NVS 与时区已在 app_main 就绪，可安全做跨天清零与统计读取。
    classic_init();
    s_root = create_page_root();
    if (!s_root) {
        ESP_LOGW(TAG, "create page root failed");
        return;
    }
    // 必须用 lv_canvas_create：lv_canvas_set_buffer/lv_canvas_set_px 会把对象
    // 强转为 lv_canvas_t* 写 img 扩展区，用 lv_obj_create 会越界踩坏相邻对象。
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
    set_auxiliary_page_root(AuxiliaryPage::kMainMenu, s_root);
    redraw(nullptr, -1);
}

lv_obj_t *main_menu_root()
{
    return auxiliary_page_root(AuxiliaryPage::kMainMenu);
}

bool main_menu_shown()
{
    return s_shown.load(std::memory_order_acquire);
}

void main_menu_show()
{
    build_main_menu_ui();
    s_shown.store(true, std::memory_order_release);
}

void main_menu_hide()
{
    s_shown.store(false, std::memory_order_release);
}

int main_menu_selection()
{
    return s_selection;
}

// 物理 BOOT 的循环步进。8 个卡片按行优先索引 0..7 排列，
// +1 从 3 走到 4（第一排末尾进第二排），从 7 回到 0；
// -1 反向，从 0 回到 7。
void main_menu_step(int delta)
{
    if (delta == 0) return;
    int next = (s_selection + delta) % 8;
    if (next < 0) next += 8;
    main_menu_set_selection(next);
}

void main_menu_set_selection(int index)
{
    if (index < 0 || index >= 8) return;
    if (index == s_selection) return;
    const int old = s_selection;
    s_selection = index;
    // 只重画旧卡（去双框）和新卡（加双框），两块各自标脏，走局刷。
    redraw_card(old, false);
    redraw_card(index, true);
}

void main_menu_move(int dx, int dy)
{
    int col = s_selection % 4;
    int row = s_selection / 4;
    if (dx < 0 && col > 0) --col;
    else if (dx > 0 && col < 3) ++col;
    else if (dy < 0 && row > 0) --row;
    else if (dy > 0 && row < 1) ++row;
    else return;
    main_menu_set_selection(row * 4 + col);
}

MainMenuAction main_menu_current_action()
{
    return kCards[s_selection].action;
}

// 状态栏局部刷新：时间 / 温湿度 / 蓝牙圆点 / 电量各自独立标脏，
// 每块都远低于 280px 局刷阈值，走局刷不闪。
// UI 任务在主菜单帧持 LVGL 锁调用本函数。
bool update_main_menu(const struct tm *local, int battery_percent)
{
    if (!s_canvas) return false;
    static char last_time[64] = "";
    static char last_env[24] = "";
    static int last_pct = -999;
    static int last_bt = -1;
    static int last_wifi = -1;
    static int last_pomo_key = -1;
    static char last_weather_status[24] = "";
    static char last_music_key[160] = "";
    static char last_read_key[32] = "";
    static char last_game_key[32] = "";
    static char last_news_status[24] = "";
    static char last_ai_status[24] = "";

    char time_key[64];
    snprintf(time_key, sizeof(time_key), "%04d%02d%02d%02d%02d",
             local ? local->tm_year + 1900 : 0,
             local ? local->tm_mon + 1 : 0,
             local ? local->tm_mday : 0,
             local ? local->tm_hour : 0,
             local ? local->tm_min : 0);
    const bool time_changed = std::strcmp(time_key, last_time) != 0;
    const bool pct_changed = battery_percent != last_pct;

    float temperature = 0.0f, humidity = 0.0f;
    const bool sensor_ok = get_local_sensor_snapshot(&temperature, &humidity,
                                                     nullptr, nullptr);
    char env_key[24];
    snprintf(env_key, sizeof(env_key), "%d|%.0f|%.0f",
             sensor_ok ? 1 : 0, temperature, humidity);
    const bool env_changed = std::strcmp(env_key, last_env) != 0;

    const int pad_ready = pad_state() == PAD_STATE_READY ? 1 : 0;
    const bool bt_changed = pad_ready != last_bt;
    const int wifi_on = wifi_connected() ? 1 : 0;
    const bool wifi_changed = wifi_on != last_wifi;

    // 番茄钟卡片：模式时长或今日完成数变化时局刷该卡（单卡 90px，局刷不闪）。
    ClassicSnapshot snap = {};
    classic_get_snapshot(&snap);
    const int done = snap.today_count > 4 ? 4 : snap.today_count;
    const int pomo_key = static_cast<int>(snap.phase) * 100 + done;
    const bool pomo_changed = pomo_key != last_pomo_key;

    // 音乐卡：后台播放的歌名/播放状态一变就局刷这张卡。
    // 比的是实际要显示的字段，而不是播放器 version —— version 每秒都在涨
    // （进度用），拿它判脏会让这张卡每秒重画一次。
    const MusicPlayerStatus music = music_player_status();
    char music_key[160];
    snprintf(music_key, sizeof(music_key), "%d|%d|%d|%s",
             static_cast<int>(music.state), music.current, music.count,
             music.title);
    const bool music_changed = std::strcmp(music_key, last_music_key) != 0;

    // 阅读卡：书库本数不变，今日分钟只在离开阅读器时变，按这两个值判脏。
    char read_key[32];
    snprintf(read_key, sizeof(read_key), "%d",
             static_cast<int>(reading_today_seconds() / 60));
    const bool read_changed = std::strcmp(read_key, last_read_key) != 0;

    // 游戏卡：今日游玩分钟只在退出游戏时变，按分钟判脏。
    char game_key[32];
    snprintf(game_key, sizeof(game_key), "%d",
             static_cast<int>(game_history_today_seconds() / 60));
    const bool game_changed = std::strcmp(game_key, last_game_key) != 0;

    // 新闻卡：比实际显示的同步状态文本（同步中/HH:MM 更新/未同步），
    // 进新闻页同步完、回到主菜单时这张卡会自动局刷成新状态。
    char news_status[24];
    news_status_text(news_status, sizeof(news_status));
    const bool news_changed = std::strcmp(news_status, last_news_status) != 0;

    // AI 卡：只比实际显示的连接/同步文案，同步完成后回主页自动局刷。
    char ai_status[24];
    ai_status_text(ai_status, sizeof(ai_status));
    const bool ai_changed = std::strcmp(ai_status, last_ai_status) != 0;

    // 天气卡片状态行（星期几 / 节气）按天变化，跨天重画卡片 0。
    // 这里直接比「实际要显示的文本」，而不是比日期数字：绘制函数在拿不到
    // 本地时间时画的是占位「周三」，只有比文本才能保证判定与画面一致。
    // 同时把本帧时间写进模块级快照，供 redraw_card 那条无参路径兜底。
    if (local) {
        g_last_local = *local;
        g_last_local_valid = true;
    }
    char weather_status[24];
    weather_status_text(local, weather_status, sizeof(weather_status));
    const bool date_changed =
        std::strcmp(weather_status, last_weather_status) != 0;

    if (!time_changed && !pct_changed && !env_changed && !bt_changed &&
        !wifi_changed && !pomo_changed && !date_changed && !music_changed &&
        !read_changed && !game_changed && !news_changed && !ai_changed)
        return false;

    if (time_changed) {
        std::strncpy(last_time, time_key, sizeof(last_time) - 1);
        status_bar_refresh_clock(s_canvas, s_buf, local);
    }
    if (env_changed) {
        std::strncpy(last_env, env_key, sizeof(last_env) - 1);
        status_bar_refresh_env(s_canvas, s_buf, sensor_ok,
                               temperature, humidity);
    }
    if (bt_changed) {
        last_bt = pad_ready;
        status_bar_refresh_pad(s_canvas, s_buf, pad_ready != 0);
    }
    if (wifi_changed) {
        last_wifi = wifi_on;
        status_bar_refresh_wifi(s_canvas, s_buf, wifi_on != 0);
    }
    if (pct_changed) {
        last_pct = battery_percent;
        status_bar_refresh_battery(s_canvas, s_buf, battery_percent);
    }
    if (pomo_changed) {
        last_pomo_key = pomo_key;
        redraw_card(1, s_selection == 1);
    }
    if (music_changed) {
        std::strncpy(last_music_key, music_key, sizeof(last_music_key) - 1);
        redraw_card(4, s_selection == 4);
    }
    if (read_changed) {
        std::strncpy(last_read_key, read_key, sizeof(last_read_key) - 1);
        redraw_card(3, s_selection == 3);
    }
    if (game_changed) {
        std::strncpy(last_game_key, game_key, sizeof(last_game_key) - 1);
        redraw_card(2, s_selection == 2);
    }
    if (news_changed) {
        std::strncpy(last_news_status, news_status,
                     sizeof(last_news_status) - 1);
        redraw_card(5, s_selection == 5);
    }
    if (ai_changed) {
        std::strncpy(last_ai_status, ai_status, sizeof(last_ai_status) - 1);
        redraw_card(6, s_selection == 6);
    }
    if (date_changed) {
        std::strncpy(last_weather_status, weather_status,
                     sizeof(last_weather_status) - 1);
        // 一天最多打一条：确认系统时间算出的是哪个星期，排查时最直接。
        ESP_LOGI(TAG, "weather card: '%s' (date %04d-%02d-%02d, wday=%d, valid=%d)",
                 weather_status,
                 local ? local->tm_year + 1900 : 0,
                 local ? local->tm_mon + 1 : 0,
                 local ? local->tm_mday : 0,
                 local ? local->tm_wday : -1,
                 local ? 1 : 0);
        redraw_card(0, s_selection == 0);
    }
    return true;
}
