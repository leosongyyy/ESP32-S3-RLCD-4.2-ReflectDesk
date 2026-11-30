// 音乐页（静态展示）实现，逐点复刻 tests/music_preview.png 的版式。
// 写进一张 400x300 的 LVGL canvas（等价 1bit，只有黑白），
// 直接写帧缓冲 + 精确 invalidate_rect 局刷，避免电子纸整屏闪烁。
//
// 本页接真实播放功能。中英混排字体逻辑复制自 ui_time_calendar.cpp：
// 中文走 /sdcard/font 全量字库（补内置子集缺的字），ASCII 走固件内置点阵。
// 曲目信息来自 music_store/music_player，从 TF 卡 /sdcard/music 扫描。
#include "ui_music.h"

#include "app_display_config.h"
#include "book/book_font.h"
#include "music/music_lrc.h"
#include "music/music_player.h"
#include "music/music_store.h"
#include "engine_api.h"         // pad_state() 状态栏蓝牙图标
#include "local_sensor_state.h" // get_local_sensor_snapshot 温湿度
#include "wifi_portal_state.h"  // wifi_station_ip_snapshot WiFi 状态
#include "ui_canvas_primitives.h"
#include "ui_status_bar.h"
#include "ui_page_state.h"

#include "assets/fusion_pixel_12_font.h"
#include "assets/menu_icons.h"
#include "assets/music_icons.h"

#include <esp_heap_caps.h>
#include <esp_log.h>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>

namespace {

constexpr int W = kDisplayWidth;
constexpr int H = kDisplayHeight;
constexpr char TAG[] = "ui_music";

lv_obj_t *s_root = nullptr;
lv_obj_t *s_canvas = nullptr;
lv_color_t *s_buf = nullptr;
std::atomic<bool> s_shown{false};

// ---------- 版式常量（与 tests/music_preview.py 一致） ----------
constexpr int STATUS_H = 32;
constexpr int TITLE_TOP = 40;
constexpr int TITLE_RULE_Y = 56;
constexpr int BAR_Y = 282;
constexpr int kIconCx[5] = {170, 225, 300, 322, 365};

// LRC 歌词区（方案 C：按钮提示文字上移、按钮压缩、歌词居中）。
// 坐标与 tests/music_preview_lrc.py 的 C 版逐像素一致：
//   时间文字墨迹 165..173 / 提示文字 176..186 / 按钮框 189..221 /
//   上一句 225..235（居中）/ 反白条 239..259（白字 244..254 居中）/
//   260..265 留白 / NEXT UP 上探 266、主体 267 起。
constexpr int CTRL_LABEL_Y = 177;        // 按钮提示文字 top
constexpr int BTN_Y0 = 189;              // 按钮方框（压缩为 32px）
constexpr int BTN_Y1 = 221;
constexpr int LYRIC_PREV_Y = 226;        // 上一句 top（整屏水平居中）
constexpr int LYRIC_BAR_Y0 = 239;        // 当前句反白条
constexpr int LYRIC_BAR_Y1 = 259;
constexpr int LYRIC_CUR_Y = 245;         // 反白条内白色文字 top

// ---------- 画点原语（直接写 canvas 帧缓冲） ----------
inline void put(int x, int y, bool ink = true)
{
    if (!s_buf || x < 0 || x >= W || y < 0 || y >= H) return;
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
                // 横向铺满 scale 个像素，再叠加 bold 的 1px 加粗。
                // 只填 1px 的话源列之间会留白缝，2 倍及以上字号看着像被竖线划开。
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

void draw_music_icon(MusicIconIndex idx, int x, int y, bool ink = true)
{
    if (idx < 0 || idx >= kMusicIconCount) return;
    const auto &ic = kMusicIcons[idx];
    for (int row = 0; row < ic.h; ++row) {
        for (int b = 0; b < ic.stride; ++b) {
            const uint8_t byte = ic.bits[row * ic.stride + b];
            for (int bit = 0; bit < 8; ++bit) {
                if (byte & (1 << (7 - bit))) put(x + b * 8 + bit, y + row, ink);
            }
        }
    }
}

// 把毫秒格式化成 m:ss
void format_time(char *buf, size_t cap, uint32_t ms)
{
    const uint32_t sec = ms / 1000;
    std::snprintf(buf, cap, "%u:%02u", (unsigned)(sec / 60), (unsigned)(sec % 60));
}

// ---------- 播放器标题 ----------
void draw_title()
{
    text12(10, TITLE_TOP, "MUSIC 音乐");
    char right[48];
    std::snprintf(right, sizeof(right), "PLAYLIST 歌单 %d 首", music_store_count());
    text12(392 - text_width12(right), TITLE_TOP, right);
    fill_rect(0, TITLE_RULE_Y, W - 1, TITLE_RULE_Y);
}

// ---------- 专辑封面：纯线条同心方框 + 对角线（无网点） ----------
void draw_cover()
{
    constexpr int x0 = 14, y0 = 64, x1 = 90, y1 = 140;
    rect_frame(x0, y0, x1, y1);
    rect_frame(x0 + 7, y0 + 7, x1 - 7, y1 - 7);
    rect_frame(x0 + 14, y0 + 14, x1 - 14, y1 - 14);
    rect_frame(x0 + 21, y0 + 21, x1 - 21, y1 - 21);
    fill_rect(x0 + 27, y0 + 27, x1 - 27, y1 - 27);
    // 对角线（Bresenham，与预览的两条像素线一致）
    int ax = x0, ay = y1, bx = x1, by = y0;
    int dx = std::abs(bx - ax), sx = ax < bx ? 1 : -1;
    int dy = -std::abs(by - ay), sy = ay < by ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        put(ax, ay); put(ax + 1, ay);
        if (ax == bx && ay == by) break;
        const int e2 = 2 * err;
        if (e2 >= dy) { err += dy; ax += sx; }
        if (e2 <= dx) { err += dx; ay += sy; }
    }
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

// ---------- 曲目信息 ----------
void draw_track_info()
{
    const MusicPlayerStatus st = music_player_status();
    char title[96];
    fit_text(title, sizeof(title), st.title[0] ? st.title : "未在播放", 250);
    text12(100, 66, title, 2, 0, true, true);

    const int info_x = 100;
    const int artist_end = text12(info_x, 92, "ARTIST", 1, 0, true, true);
    const int album_end = text12(info_x, 110, "ALBUM", 1, 0, true, true);
    const int zh_x = (artist_end > album_end ? artist_end : album_end) + 8;
    char field[96];
    fit_text(field, sizeof(field), st.artist[0] ? st.artist : "未知歌手", 240 - (zh_x - 100));
    text12(zh_x, 94, field);
    fit_text(field, sizeof(field), st.album[0] ? st.album : "未知专辑", 240 - (zh_x - 100));
    text12(zh_x, 112, field);

    char cur[16], total[16];
    format_time(cur, sizeof(cur), st.position_ms);
    format_time(total, sizeof(total), st.duration_ms);
    char line[40];
    if (st.duration_ms) std::snprintf(line, sizeof(line), "%s / %s", cur, total);
    else std::snprintf(line, sizeof(line), "%s", cur);
    text12(100, 128, line);
}

// ---------- 右侧音量竖栏 ----------
void draw_volume()
{
    vline(376, 64, 145);
    constexpr int vy = 64;  // 与封面方框上沿对齐
    const MusicPlayerStatus st = music_player_status();
    const int vol = st.volume < 0 ? 0 : (st.volume > 10 ? 10 : st.volume);
    // 自下而上填充：黑块数量 = 当前音量，上方空心方块表示剩余音量（与预览稿一致）
    for (int i = 0; i < 10; ++i) {
        const int y0 = vy + i * 6;
        if (i >= 10 - vol) fill_rect(382, y0, 390, y0 + 4);
        else rect_frame(382, y0, 390, y0 + 4);
    }
    draw_music_icon(kMusicIcon_volume_18, 379, 131);
}

// ---------- 进度条 ----------
void draw_progress()
{
    const MusicPlayerStatus st = music_player_status();
    rect_frame(14, 150, 366, 162);
    int fill_end = 240;
    if (st.duration_ms) {
        const uint64_t ratio = (uint64_t)st.position_ms * 350 / st.duration_ms;
        fill_end = 15 + (int)(ratio > 350 ? 350 : ratio);
    } else {
        fill_end = 15;
    }
    if (fill_end >= 15) fill_rect(15, 151, fill_end, 161);

    char cur[16], total[16];
    format_time(cur, sizeof(cur), st.position_ms);
    format_time(total, sizeof(total), st.duration_ms);
    text12(14, 165, cur);
    text12(366 - text_width12(total), 165, total);
}

// ---------- 播放控制（提示文字在按钮上方，按钮压缩为 32px） ----------
void draw_controls()
{
    constexpr int bx[5] = {14, 88, 162, 236, 310};
    constexpr int bw = 68, by0 = BTN_Y0, by1 = BTN_Y1;
    constexpr int cy = (by0 + by1) / 2;
    constexpr int icon_px = 24;
    for (int i = 0; i < 5; ++i) rect_frame(bx[i], by0, bx[i] + bw, by1);

    const MusicPlayerStatus st = music_player_status();
    const MusicIconIndex icons[5] = {
        kMusicIcon_prev_24,
        (st.state == MUSIC_PLAYING) ? kMusicIcon_pause_24 : kMusicIcon_play_24,
        kMusicIcon_next_24,
        kMusicIcon_repeat_24,
        kMusicIcon_shuffle_24,
    };
    for (int i = 0; i < 5; ++i) {
        // 开关状态由下方文字表示（LOOP 关 / SHUFFLE 开），图标始终实心绘制。
        // 早先按状态把图标画成白色，等于在 1bit 屏上直接擦掉，看着就是"图标没显示"。
        draw_music_icon(icons[i], bx[i] + (bw - icon_px) / 2, cy - icon_px / 2);
    }

    // 提示文字移到按钮上方（腾出歌词区），x 偏移沿用原版
    text12(bx[0] + 16, CTRL_LABEL_Y, "上一曲");
    text12(bx[1] + 24, CTRL_LABEL_Y, st.state == MUSIC_PLAYING ? "暂停" : "播放");
    text12(bx[2] + 16, CTRL_LABEL_Y, "下一曲");
    const char *loop_text = st.loop == MUSIC_LOOP_OFF ? "LOOP 关"
                            : st.loop == MUSIC_LOOP_ALL ? "LOOP 列表" : "LOOP 单曲";
    text12(bx[3] + 6, CTRL_LABEL_Y, loop_text);
    text12(bx[4] + 2, CTRL_LABEL_Y, st.shuffle ? "SHUFFLE 开" : "SHUFFLE 关");
}

// ---------- LRC 歌词区（下一句居中 + 当前句满宽反白条居中高亮） ----------
// 有同名 .lrc 且播放位置已进入第一句才绘制；其余情况整块留白。
// 布局：当前句在反白条内（白色粗体，视觉主体），下一句在其上方普通墨色。
void draw_lyrics()
{
    if (!music_lrc_ready()) return;
    const MusicPlayerStatus st = music_player_status();
    const int cur = music_lrc_index_at(st.position_ms);
    if (cur < 0) return;
    char line[192];

    // 下一句：整屏水平居中，普通墨色
    if (cur + 1 < music_lrc_count()) {
        fit_text(line, sizeof(line), music_lrc_line(cur + 1), 378);
        if (line[0]) {
            const int w = text_width12(line);
            text12((W - w) / 2, LYRIC_PREV_Y, line);
        }
    }

    // 当前句：满宽反白条，白色粗体水平居中（高亮）
    fit_text(line, sizeof(line), music_lrc_line(cur), 378);
    if (!line[0]) return;
    fill_rect(10, LYRIC_BAR_Y0, 390, LYRIC_BAR_Y1);
    const int w = text_width12(line);
    text12((W - w) / 2, LYRIC_CUR_Y, line, 1, 0, false, true);
}

// ---------- NEXT UP（贴操作栏上方，无额外横线） ----------
void draw_next_up()
{
    const MusicPlayerStatus st = music_player_status();
    char line[192];
    if (st.count <= 1) {
        std::snprintf(line, sizeof(line), "NEXT UP 下一首 · 歌单仅 %d 首", st.count);
    } else {
        const int nxt = st.current + 1 >= st.count ? 0 : st.current + 1;
        const MusicTrack *t = music_store_track(nxt);
        char name[64];
        fit_text(name, sizeof(name), t ? t->title : "未知", 150);
        std::snprintf(line, sizeof(line), "NEXT UP 下一首 · %s", name);
    }
    text12(10, 267, line);
}

// ---------- 底部操作栏 ----------
void draw_bottom_bar()
{
    hline(0, W - 1, BAR_Y);
    const int top = BAR_Y + 4;
    // ◀▶ 方向键 + TRACK 切歌
    for (int k = 0; k < 3; ++k) {
        hline(26 - k, 26 - k, BAR_Y + 5 + k, true);
        hline(26 - k, 26 - k, BAR_Y + 13 - k, true);
        hline(34 + k, 34 + k, BAR_Y + 5 + k, true);
        hline(34 + k, 34 + k, BAR_Y + 13 - k, true);
    }
    put(18, BAR_Y + 9); put(42, BAR_Y + 9);
    int x = text12(48, top, "TRACK");
    text12(x + 4, top + 2, "切歌");
    vline(124, BAR_Y + 3, H - 3);

    // A / PLAY
    fill_rect(130, BAR_Y + 4, 144, BAR_Y + 15);
    text12(135, BAR_Y + 6, "A", 1, 0, false);
    x = text12(150, top, "PLAY");
    text12(x + 4, top + 2, "播放");
    vline(224, BAR_Y + 3, H - 3);

    // B / BACK
    fill_rect(230, BAR_Y + 4, 244, BAR_Y + 15);
    text12(235, BAR_Y + 6, "B", 1, 0, false);
    x = text12(250, top, "BACK");
    text12(x + 4, top + 2, "返回");

    // 手柄指示 4 格
    for (int k = 0; k < 4; ++k) {
        const int gx = W - 40 + k * 9;
        if (k < 3) fill_rect(gx, BAR_Y + 5, gx + 6, BAR_Y + 13);
        else rect_frame(gx, BAR_Y + 5, gx + 6, BAR_Y + 13);
    }
}

void draw_all(const struct tm *local, int battery_percent)
{
    fill_rect(0, 0, W - 1, H - 1, false);
    status_bar_draw(s_canvas, s_buf, status_bar_system_data(local, battery_percent));
    draw_title();
    draw_cover();
    draw_track_info();
    draw_volume();
    draw_progress();
    draw_controls();
    draw_lyrics();
    draw_next_up();
    draw_bottom_bar();
}

} // namespace

void build_music_ui()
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
    set_auxiliary_page_root(AuxiliaryPage::kMusic, s_root);
}

lv_obj_t *music_root()
{
    return auxiliary_page_root(AuxiliaryPage::kMusic);
}

bool music_shown()
{
    return s_shown.load(std::memory_order_acquire);
}

void music_show()
{
    build_music_ui();
    s_shown.store(true, std::memory_order_release);
}

void music_hide()
{
    s_shown.store(false, std::memory_order_release);
}

void music_redraw_all(const struct tm *local, int battery_percent)
{
    if (!s_canvas || !s_buf) return;
    if (!book_font_ui_ready()) (void)book_font_ui_ready();
    draw_all(local, battery_percent);
    invalidate_rect(0, 0, W - 1, H - 1);
}

void music_refresh_status_bar(const struct tm *local, int battery_percent)
{
    if (!s_canvas || !s_buf) return;
    constexpr int sx1 = 0, sy1 = 0, sx2 = W - 1, sy2 = STATUS_H + 2;
    fill_rect(sx1, sy1, sx2, sy2, false);
    status_bar_draw(s_canvas, s_buf, status_bar_system_data(local, battery_percent));
    invalidate_rect(sx1, sy1, sx2, sy2);
}

// 上次绘制时的播放器状态，用来判断这次到底哪一块变了。
// 电子纸上整段重画会闪，按区域擦重画能把刷新面积压到最小。
struct LastPlayerState {
    bool valid;
    int current;
    MusicPlayState state;
    MusicLoopMode loop;
    bool shuffle;
    int volume;
    uint32_t position_s;
    uint32_t duration_ms;
    char title[96];
    char artist[64];
    char album[64];
    int lrc_index;   // 上次绘制时的歌词行号，-1 表示无（位置早于第一句或没歌词）
};
LastPlayerState s_last = {};

// 载入当前曲目同名 .lrc（track 无效时清空歌词）。
void reload_lrc_for_track(int track_index)
{
    const MusicTrack *t = music_store_track(track_index);
    music_lrc_load_for_track(t ? t->path : nullptr);
}

void remember_state(const MusicPlayerStatus &st)
{
    s_last.valid = true;
    s_last.current = st.current;
    s_last.state = st.state;
    s_last.loop = st.loop;
    s_last.shuffle = st.shuffle;
    s_last.volume = st.volume;
    s_last.position_s = st.position_ms / 1000;
    s_last.duration_ms = st.duration_ms;
    std::snprintf(s_last.title, sizeof(s_last.title), "%s", st.title);
    std::snprintf(s_last.artist, sizeof(s_last.artist), "%s", st.artist);
    std::snprintf(s_last.album, sizeof(s_last.album), "%s", st.album);
}

// 单个区域的「擦白 + 重画 + 只提交这块」
void redraw_region(int x0, int y0, int x1, int y1, void (*draw)())
{
    fill_rect(x0, y0, x1, y1, false);
    draw();
    invalidate_rect(x0, y0, x1, y1);
}

uint32_t music_refresh_player(uint32_t last_version)
{
    const MusicPlayerStatus st = music_player_status();
    if (!s_canvas || !s_buf) return st.version;
    if (st.version == last_version) return st.version;

    if (last_version == 0xFFFFFFFFu || !s_last.valid) {
        // 首帧或重新进入：动态区整段画一次
        constexpr int y1 = TITLE_TOP - 2;
        constexpr int y2 = BAR_Y - 2;
        fill_rect(0, y1, W - 1, y2, false);
        reload_lrc_for_track(st.current);
        draw_title();
        draw_cover();
        draw_track_info();
        draw_volume();
        draw_progress();
        draw_controls();
        draw_lyrics();
        draw_next_up();
        invalidate_rect(0, y1, W - 1, y2);
        remember_state(st);
        s_last.lrc_index = music_lrc_ready() ? music_lrc_index_at(st.position_ms) : -1;
        return st.version;
    }

    const bool track_changed =
        st.current != s_last.current ||
        st.duration_ms != s_last.duration_ms ||
        std::strcmp(st.title, s_last.title) != 0 ||
        std::strcmp(st.artist, s_last.artist) != 0 ||
        std::strcmp(st.album, s_last.album) != 0;
    const bool controls_changed =
        st.state != s_last.state || st.loop != s_last.loop || st.shuffle != s_last.shuffle;
    const bool volume_changed = st.volume != s_last.volume;
    const bool progress_changed =
        st.position_ms / 1000 != s_last.position_s || st.duration_ms != s_last.duration_ms;

    // 右侧音量竖栏：x 376 起，含竖线、10 个方块和喇叭，独立成块
    if (volume_changed)
        redraw_region(375, 62, 392, 150, draw_volume);
    // 曲目信息（标题/歌手/专辑/时间）
    if (track_changed)
        redraw_region(96, 62, 374, 142, draw_track_info);
    // 进度条 + 两端时间（墨迹最低 173；收到 175 避免擦掉按钮提示文字第一行墨迹 176）
    if (progress_changed)
        redraw_region(10, 146, 374, 175, draw_progress);
    // 播放控制（提示文字 176..186 + 按钮框 189..221）
    if (controls_changed)
        redraw_region(0, 174, W - 1, BTN_Y1, draw_controls);
    // 换歌时重载同名 .lrc
    if (track_changed)
        reload_lrc_for_track(st.current);
    // 歌词区（下一句 225..235 + 反白条 239..259）：换歌或行号变化时局刷
    const int lrc_cur = music_lrc_ready() ? music_lrc_index_at(st.position_ms) : -1;
    if (track_changed || lrc_cur != s_last.lrc_index)
        redraw_region(0, 222, W - 1, LYRIC_BAR_Y1, draw_lyrics);
    // 下一首提示（反白条底 259 之下，避免擦掉歌词区）
    if (track_changed)
        redraw_region(0, LYRIC_BAR_Y1 + 1, W - 1, 278, draw_next_up);

    remember_state(st);
    s_last.lrc_index = lrc_cur;
    return st.version;
}

int music_prepare_playlist()
{
    // 后台播放中不要重扫歌单：music_store_scan() 会先把 s_count 清零、
    // 再原地覆盖曲目表，正在播的会话会读到错误元数据，甚至因为歌单瞬间
    // 变空而提前结束。只有确认没在放（停止或已被自动回收）才重扫。
    if (!music_player_session_active()) {
        music_store_scan();
    }
    music_player_init();
    return music_store_count();
}
