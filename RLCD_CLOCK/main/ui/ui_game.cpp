// 游戏工作页：idle 态是「封面位 + ROM 列表 + 上次游玩」，运行态把整屏交给模拟器任务。
//
// 版式与 tests/game_preview.py 一一对应（400x300 1bit）：
//   状态栏 0..34（status_bar 共享模块）→ 题头 40 → 左右两栏 58..246
//   → 底栏 256..272 → 操作栏 282..299
// 题头字号与阅读页「BOOKS 书库」一致，整行不加粗。
//
// 线程模型：
//   - 本文件里的 LVGL 操作全部发生在 ui_task 内（build/update 由 ui_views 调用）。
//   - game_page_next_rom()/game_page_start_selected() 只改状态，供按键任务调用。
#include "ui_game.h"

#include "app_display_config.h"
#include "app_metadata.h"
#include "battery_runtime_state.h"
#include "engine_api.h"   // 引擎层唯一 API 面
#include "music/music_player.h"
#include "news/news_store.h"
#include "ota_runtime_state.h"
#include "ui_battery.h"
#include "ui_canvas_primitives.h"
#include "ui_fonts.h"
#include "ui_game_bind.h"
#include "ui_page_state.h"
#include "ui_pixel_text.h"
#include "ui_status_bar.h"
#include "ui_widgets.h"
#include "wifi_portal_state.h"
#include "work_page_ids.h"

#include "assets/menu_icons.h"

#include <esp_log.h>
#include <esp_timer.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include <atomic>

namespace {
constexpr const char *kGameLogTag = "GamePage";
// 进游戏前同步等后台音乐归还音频资源的上限（与 game_audio.cpp 的
// kBackgroundYieldTimeoutMs 一致）：此时必须等 music 的 codec/I2S DMA
// 真正释放，随后 gameboy_runtime_start() 才能拿到 16KB 连续内部 RAM。
constexpr uint32_t kGameEntryAudioYieldMs = 800;
// UI 数据流诊断日志用的 tag。和 RomStore（rom_store 模块）、GamePage（本文件
// 原有日志）分开，方便按 tag grep 定位是哪一层出的数据。
constexpr const char *kGameUiLogTag = "GameUI";

constexpr int W = kDisplayWidth;
constexpr int H = kDisplayHeight;

// ---------------- 版式常量（与预览脚本同一套数字） ----------------
constexpr int kHeaderTop = 40;             // 题头行顶，与阅读页 SHELF_HEADER_TOP+2 对齐
constexpr int kContentTop = 58;
constexpr int kContentBottom = 246;
constexpr int kLeftX0 = 8, kLeftX1 = 191;  // 封面位，与阅读书库格同宽 184
constexpr int kRightX0 = 208, kRightX1 = 391;
constexpr int kLeftCenterX = (kLeftX0 + kLeftX1) / 2;
constexpr int kListHeaderTop = 62;
constexpr int kRowCount = 6;
constexpr int kRowTop = 82;
constexpr int kRowPitch = 25;
constexpr int kRowTextX = kRightX0 + 20;
constexpr int kRowTextMaxW = kRightX1 - 6 - kRowTextX;
constexpr int kCountLineY = 224;
constexpr int kCountTextTop = 228;
constexpr int kFooterLineY = 256;
constexpr int kFooterTop = 260;
constexpr int kBarY = 282;
constexpr int kBarTextTop = 288;

// 封面位：标题最多两行 2 倍字、插画 63px（21x17 墨迹 ×3 整数放大，线条不抖）、
// 底部一行体积与扩展名。
constexpr int kTitleMaxW = kLeftX1 - kLeftX0 - 16;
constexpr int kTitleTopTwoLines = 70;
constexpr int kTitleTopOneLine = 76;
constexpr int kTitlePitch = 27;
constexpr int kArtSize = 63;
constexpr int kArtTopTwoLines = 140;
constexpr int kArtTopOneLine = 146;
constexpr int kCoverDividerY = 208;
constexpr int kCoverMetaTop = 215;

// 底栏音量组（右端 5 格 + VOL 标签）。音量被聚焦时整组反白，
// 这样「键盘左右调音量」在单色屏上也能看出落点。
constexpr int kVolCells = 5;
constexpr int kVolCellW = 6;
constexpr int kVolCellH = 10;
constexpr int kVolCellGap = 2;
constexpr int kVolCellsW = kVolCells * kVolCellW + (kVolCells - 1) * kVolCellGap;
constexpr int kVolCellsX = kRightX1 - kVolCellsW;
constexpr int kVolLabelX = kVolCellsX - 24;
constexpr int kVolGroupX0 = kVolLabelX - 4;
constexpr int kVolGroupY0 = 258;
constexpr int kVolGroupY1 = 277;
constexpr int kFooterTextMaxW = kVolGroupX0 - 20;

// 空状态文案沿用旧版。这些字都在内置字库里：TF 卡不在时卡上全字库根本载不进来，
// 换一批新词就会画成空白。
constexpr const char *kEmptyTitleText = "请插入 TF 卡";
constexpr const char *kEmptyHintText = "把 .gb / .gbc 文件拷进 TF 卡";
constexpr const char *kEmptyHintSecondText = "根目录下的 rom/gb 文件夹";

lv_obj_t *s_root = nullptr;
lv_obj_t *s_canvas = nullptr;
lv_color_t *s_buf = nullptr;

// 焦点是否落在底栏音量组上。和旧版一样由 game_page_focus_* 与音量快捷键维护。
bool s_volume_focused = false;

// 按键任务写入的一次性提示（启动失败原因等），UI 任务读取后显示在底栏。
portMUX_TYPE s_notice_mux = portMUX_INITIALIZER_UNLOCKED;
char s_notice[64] = "";

// ---------------- 画点原语（直接写 canvas 帧缓冲） ----------------
void put(int x, int y, bool ink = true)
{
    if (!s_buf || x < 0 || x >= W || y < 0 || y >= H) return;
    s_buf[y * W + x] = ink ? lv_color_black() : lv_color_white();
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

void rounded_fill(int x0, int y0, int x1, int y1, int r, bool ink = true)
{
    fill_rect(x0 + r, y0, x1 - r, y1, ink);
    fill_rect(x0, y0 + r, x1, y1 - r, ink);
    for (int dy = 0; dy < r; ++dy) {
        const int span = r - 1 - dy;
        fill_rect(x0 + r - span, y0 + dy, x1 - r + span, y0 + dy, ink);
        fill_rect(x0 + r - span, y1 - dy, x1 - r + span, y1 - dy, ink);
    }
}

void invalidate(int x0, int y0, int x1, int y1)
{
    invalidate_canvas_rect(s_canvas, x0, y0, x1, y1);
}

// ---------------- 图标（menu_icons 点阵） ----------------
const menu_icon_t *find_icon(const char *name)
{
    for (int i = 0; i < MENU_ICON_COUNT; ++i)
        if (strcmp(kMenuIcons[i].name, name) == 0) return &kMenuIcons[i];
    return nullptr;
}

void draw_icon(const char *name, int x, int y, bool ink = true)
{
    const menu_icon_t *ic = find_icon(name);
    if (!ic) return;
    for (int row = 0; row < ic->h; ++row) {
        for (int b = 0; b < ic->stride; ++b) {
            const uint8_t byte = ic->bits[row * ic->stride + b];
            if (!byte) continue;
            for (int bit = 0; bit < 8; ++bit) {
                if (byte & (1 << (7 - bit))) put(x + b * 8 + bit, y + row, ink);
            }
        }
    }
}

// ---------------- 文本辅助 ----------------
// 去掉扩展名：列表和封面位都只显示名字，扩展名单独放封面位右下角。
void strip_extension(const char *in, char *out, size_t cap)
{
    if (!out || cap == 0) return;
    if (!in) {
        out[0] = '\0';
        return;
    }
    const char *dot = strrchr(in, '.');
    const size_t n = (dot && dot != in) ? static_cast<size_t>(dot - in) : strlen(in);
    const size_t keep = n < cap - 1 ? n : cap - 1;
    memcpy(out, in, keep);
    out[keep] = '\0';
}

void extension_of(const char *in, char *out, size_t cap)
{
    if (!out || cap == 0) return;
    out[0] = '\0';
    if (!in) return;
    const char *dot = strrchr(in, '.');
    if (!dot || dot == in) return;
    snprintf(out, cap, "%s", dot);
    for (char *p = out; *p; ++p) {
        if (*p >= 'a' && *p <= 'z') *p = static_cast<char>(*p - 'a' + 'A');
    }
}

void format_size(size_t bytes, char *out, size_t cap)
{
    if (bytes >= 1024U * 1024U) {
        snprintf(out, cap, "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    } else if (bytes >= 1024U) {
        snprintf(out, cap, "%u KB", static_cast<unsigned>((bytes + 1023U) / 1024U));
    } else {
        snprintf(out, cap, "%u B", static_cast<unsigned>(bytes));
    }
}

// 标题最多两行：第一行按宽度贪心塞满，剩下的整段进第二行（超宽再截断）。
int wrap_title(const char *src, char line0[96], char line1[96])
{
    line0[0] = '\0';
    line1[0] = '\0';
    if (!src || !*src) return 0;

    constexpr int kScale = 2;
    int w = 0;
    size_t used = 0;
    const char *p = src;
    while (*p) {
        const char *start = p;
        (void)pixel_text_next_cp(&p);
        const size_t n = static_cast<size_t>(p - start);
        if (n >= 8) break;                       // 非法 UTF-8，收手
        char one[8] = {};
        memcpy(one, start, n);
        const int cw = pixel_text_12_width(one, kScale);
        if (w + cw > kTitleMaxW) break;
        if (used + n + 1 >= 96) break;
        memcpy(line0 + used, start, n);
        used += n;
        line0[used] = '\0';
        w += cw;
    }
    if (!*p) return 1;
    if (pixel_text_12_width(p, kScale) <= kTitleMaxW) {
        snprintf(line1, 96, "%s", p);
    } else {
        pixel_text_fit(line1, 96, p, kTitleMaxW, kScale);
    }
    return 2;
}

void format_last_played(const struct tm &now, int64_t epoch, char *out, size_t cap)
{
    // 2024-01-01 之前的时间戳一律当成"没对上表"：RTC 没同步时 time() 给的是
    // 1970 或构建时间，直接显示会被用户当成真记录。
    constexpr int64_t kTrustedEpoch = 1704067200;
    if (epoch < kTrustedEpoch) {
        snprintf(out, cap, "--");
        return;
    }
    const time_t t = static_cast<time_t>(epoch);
    struct tm local = {};
    localtime_r(&t, &local);
    if (local.tm_year == now.tm_year && local.tm_yday == now.tm_yday) {
        snprintf(out, cap, "今天 %02d:%02d", local.tm_hour, local.tm_min);
    } else {
        snprintf(out, cap, "%02d-%02d %02d:%02d", local.tm_mon + 1, local.tm_mday,
                 local.tm_hour, local.tm_min);
    }
}

void format_total(uint32_t seconds, char *out, size_t cap)
{
    const unsigned hours = seconds / 3600U;
    const unsigned mins = (seconds % 3600U) / 60U;
    if (hours > 0) {
        snprintf(out, cap, "%uh %02um", hours, mins);
    } else {
        snprintf(out, cap, "%umin", mins);
    }
}

// ---------------- 页面数据 ----------------
struct PageData {
    int count = 0;
    int selected = 0;
    int scroll = 0;
    int volume_step = 0;
    bool volume_focused = false;
    bool mounted = false;
    char notice[64] = {};
    GameHistorySnapshot history = {};
};

// 上一帧画过什么。整块重画和「只刷音量组」两条路径都靠它判脏。
struct DrawnState {
    bool valid = false;
    int count = -1;
    int selected = -1;
    int scroll = -1;
    int volume_step = -1;
    bool volume_focused = false;
    char notice[64] = {};
    int64_t last_epoch = -1;
    uint32_t total_seconds = 0;
};
DrawnState s_drawn;

void ensure_scroll_window(int count, int selected, int *scroll)
{
    if (count <= kRowCount) {
        *scroll = 0;
        return;
    }
    if (selected < *scroll) *scroll = selected;
    if (selected >= *scroll + kRowCount) *scroll = selected - kRowCount + 1;
    const int max_offset = count - kRowCount;
    if (*scroll > max_offset) *scroll = max_offset;
    if (*scroll < 0) *scroll = 0;
}

// ---------------- 各区块 ----------------
void draw_header()
{
    int x = pixel_text_12(s_buf, 10, kHeaderTop, "GAMES");
    pixel_text_12(s_buf, x + 6, kHeaderTop, "游戏");

    const char *en = "LIBRARY";
    const char *zh = "游戏库";
    const int rw = pixel_text_12_width(en) + 6 + pixel_text_12_width(zh);
    const int rx = kRightX1 - rw;
    pixel_text_12(s_buf, rx, kHeaderTop, en);
    pixel_text_12(s_buf, rx + pixel_text_12_width(en) + 6, kHeaderTop, zh);
}

void draw_cover_panel(const PageData &d)
{
    rect_frame(kLeftX0, kContentTop, kLeftX1, kContentBottom);

    const char *raw = rom_store_name(d.selected);
    char title[96] = {};
    strip_extension(raw, title, sizeof(title));

    char line0[96] = {};
    char line1[96] = {};
    const int lines = wrap_title(title, line0, line1);
    const int top = (lines >= 2) ? kTitleTopTwoLines : kTitleTopOneLine;
    if (lines >= 1) pixel_text_12_center(s_buf, kLeftCenterX, top, line0, 2);
    if (lines >= 2) pixel_text_12_center(s_buf, kLeftCenterX, top + kTitlePitch, line1, 2);

    // 没有封面图时这里就是「标题卡」：大名字 + 手柄插画占位。
    // 后续若要支持 TF 卡封面位图（例如 /sdcard/rom/gb/covers/<name>.bpk），
    // 只在这一块换成位图 blit 即可，其余版式不用动。
    const int art_top = (lines >= 2) ? kArtTopTwoLines : kArtTopOneLine;
    draw_icon("games_gamepad_63", kLeftCenterX - kArtSize / 2, art_top);

    hline(kLeftX0 + 6, kLeftX1 - 6, kCoverDividerY);

    char size_text[16] = {};
    format_size(rom_store_size(d.selected), size_text, sizeof(size_text));
    pixel_text_8(s_buf, kLeftX0 + 6, kCoverMetaTop, size_text);

    char ext[8] = {};
    extension_of(raw, ext, sizeof(ext));
    pixel_text_8(s_buf, kLeftX1 - 6 - pixel_text_8_width(ext), kCoverMetaTop, ext);
}

void draw_list_panel(const PageData &d)
{
    rect_frame(kRightX0, kContentTop, kRightX1, kContentBottom);

    int x = pixel_text_12(s_buf, kRightX0 + 6, kListHeaderTop, "SELECT");
    pixel_text_12(s_buf, x + 6, kListHeaderTop, "选择游戏");

    for (int row = 0; row < kRowCount; ++row) {
        const int index = d.scroll + row;
        if (index >= d.count) break;
        const int y = kRowTop + row * kRowPitch;
        const bool selected = (index == d.selected) && !d.volume_focused;

        if (selected) {
            // 右向实心三角：左边缘垂直、右边收到中点，9 行高 5 列宽。
            for (int k = 0; k < 9; ++k) {
                const int w = 5 - (k > 4 ? k - 4 : 4 - k);
                hline(kRightX0 + 8, kRightX0 + 8 + w - 1, y + 2 + k);
            }
        }

        char name[96] = {};
        strip_extension(rom_store_name(index), name, sizeof(name));
        char text[128] = {};
        pixel_text_fit(text, sizeof(text), name, kRowTextMaxW);
        pixel_text_12(s_buf, kRowTextX, y, text);
    }

    hline(kRightX0 + 1, kRightX1 - 1, kCountLineY);

    char label[64] = {};
    snprintf(label, sizeof(label), "%d GAMES  ·  共 %d 个", d.count, d.count);
    pixel_text_12(s_buf, kRightX0 + 6, kCountTextTop, label);

    // 超过一屏时把「第几页/共几页」贴在计数条右端，代替列表里的滚动箭头，
    // 免得箭头压到长游戏名的尾巴上。
    if (d.count > kRowCount) {
        const int pages = (d.count + kRowCount - 1) / kRowCount;
        const int page = d.scroll / kRowCount + 1;
        char page_text[32] = {};
        snprintf(page_text, sizeof(page_text), "%d/%d", page, pages);
        pixel_text_12(s_buf, kRightX1 - 6 - pixel_text_12_width(page_text),
                      kCountTextTop, page_text);
    }
}

void draw_volume_group(const PageData &d, bool ink)
{
    for (int k = 0; k < kVolCells; ++k) {
        const int bx = kVolCellsX + k * (kVolCellW + kVolCellGap);
        if (k < d.volume_step) {
            fill_rect(bx, kVolGroupY0 + 2, bx + kVolCellW - 1,
                      kVolGroupY0 + 2 + kVolCellH - 1, ink);
        } else {
            rect_frame(bx, kVolGroupY0 + 2, bx + kVolCellW - 1,
                       kVolGroupY0 + 2 + kVolCellH - 1, ink);
        }
    }
    pixel_text_8(s_buf, kVolLabelX, kFooterTop + 3, "VOL", 0, ink);
}

void draw_volume_block(const PageData &d)
{
    // 反白底 + 白字，或白底 + 黑字。先铺底再画标记，两条路径共用这一段。
    fill_rect(kVolGroupX0, kVolGroupY0, kRightX1, kVolGroupY1, d.volume_focused);
    draw_volume_group(d, !d.volume_focused);
}

void draw_footer(const PageData &d, const struct tm &local)
{
    hline(0, W - 1, kFooterLineY);

    char line[128] = {};
    if (d.notice[0]) {
        snprintf(line, sizeof(line), "%s", d.notice);
    } else if (!d.history.valid) {
        snprintf(line, sizeof(line), "还没有记录");
    } else {
        char last[32] = {};
        char total[24] = {};
        format_last_played(local, d.history.last_epoch, last, sizeof(last));
        format_total(d.history.total_seconds, total, sizeof(total));
        snprintf(line, sizeof(line), "LAST PLAYED  上次游玩 %s  ·  累计 %s",
                 last, total);
    }
    char clipped[160] = {};
    pixel_text_fit(clipped, sizeof(clipped), line, kFooterTextMaxW);
    pixel_text_12(s_buf, 10, kFooterTop, clipped);

    draw_volume_block(d);
}

void draw_action_bar(const PageData &d)
{
    hline(0, W - 1, kBarY);

    draw_icon("dpad_12", 8, kBarY + 4);
    int x = pixel_text_12(s_buf, 30, kBarTextTop, "MOVE", 1, -1);
    pixel_text_12(s_buf, x + 4, kBarTextTop, "选择");
    vline(88, kBarY + 3, H - 3);

    rounded_fill(94, kBarY + 4, 108, kBarY + 15, 2);
    pixel_text_12(s_buf, 99, kBarY + 6, "A", 1, 0, false);
    x = pixel_text_12(s_buf, 113, kBarY + 5, "START");
    pixel_text_12(s_buf, x + 4, kBarTextTop, "开始");
    vline(186, kBarY + 3, H - 3);

    rounded_fill(192, kBarY + 4, 206, kBarY + 15, 2);
    pixel_text_12(s_buf, 197, kBarY + 6, "B", 1, 0, false);
    x = pixel_text_12(s_buf, 211, kBarY + 5, "BACK");
    pixel_text_12(s_buf, x + 4, kBarTextTop, "返回");

    // 右下角页格：与主菜单底栏一致的 4 格排版，填充数 = 当前页。
    const int page = (d.count > 0) ? d.scroll / kRowCount + 1 : 1;
    for (int k = 0; k < 4; ++k) {
        const int bx = W - 40 + k * 9;
        if (k < page) fill_rect(bx, kBarY + 5, bx + 6, kBarY + 13);
        else rect_frame(bx, kBarY + 5, bx + 6, kBarY + 13);
    }
}

void draw_empty_state(const PageData &d)
{
    rect_frame(kLeftX0, kContentTop, kRightX1, kContentBottom);
    const int cx = W / 2;
    pixel_text_12_center(s_buf, cx, 100, kEmptyTitleText);
    pixel_text_12_center(s_buf, cx, 132, kEmptyHintText);
    pixel_text_12_center(s_buf, cx, 152, kEmptyHintSecondText);

    // 第三行给具体原因：插卡与否、目录能不能读、目录是不是空的。
    // 上面三行写「该做什么」，这一行写「为什么现在不行」。
    const char *diag = d.mounted ? "rom/gb 里没有 ROM" : rom_store_diagnostic();
    if (diag && diag[0]) {
        char clipped[128] = {};
        pixel_text_fit(clipped, sizeof(clipped), diag, W - 40);
        pixel_text_12_center(s_buf, cx, 190, clipped);
    }
}

void draw_page(const PageData &d, const struct tm &local)
{
    draw_header();
    if (d.count <= 0) {
        draw_empty_state(d);
    } else {
        draw_cover_panel(d);
        draw_list_panel(d);
    }
    draw_footer(d, local);
    draw_action_bar(d);
}

// 状态栏以上不动，只重画题头以下。所有内容变化都走这里。
void redraw_content(const PageData &d, const struct tm &local)
{
    if (!s_buf) return;
    fill_rect(0, kStatusBarHeight + 3, W - 1, H - 1, false);
    draw_page(d, local);
    invalidate(0, kStatusBarHeight + 3, W - 1, H - 1);
}

void redraw_all(const PageData &d, const struct tm &local)
{
    if (!s_buf) return;
    fill_rect(0, 0, W - 1, H - 1, false);
    status_bar_draw(s_canvas, s_buf,
                    status_bar_system_data(&local, battery_percent_load()));
    draw_page(d, local);
    invalidate(0, 0, W - 1, H - 1);
}

// ---------------- 提示 ----------------
void set_notice(const char *text)
{
    portENTER_CRITICAL(&s_notice_mux);
    snprintf(s_notice, sizeof(s_notice), "%s", text ? text : "");
    portEXIT_CRITICAL(&s_notice_mux);
}

void copy_notice(char *out, size_t out_bytes)
{
    if (!out || out_bytes == 0) return;
    portENTER_CRITICAL(&s_notice_mux);
    snprintf(out, out_bytes, "%s", s_notice);
    portEXIT_CRITICAL(&s_notice_mux);
}

// 一局开始时由按键任务记下候选 ROM，UI 线程观察到「已开始运行」才落 NVS，
// 避免在按键任务里做 flash 擦写（一次 commit 几十毫秒，按键轮询周期只有 20ms）。
std::atomic<bool> s_session_armed{false};
char s_session_rom[game_config::kMaxRomFileNameBytes] = {};
int64_t s_session_start_us = 0;
bool s_was_running = false;
bool s_bind_was_active = false;
bool s_force_redraw = true;

// 逃生守卫的退出理由横幅：画在 lv_layer_top() 上而不是页面里。
// 低电量模式会把工作页强切到天气钟、OTA 会切到设置/进度页，
// 画在页面里的提示用户根本看不到。
constexpr uint32_t kExitToastVisibleMs = 4000;
constexpr int kExitToastX = 16;
constexpr int kExitToastY = 130;
constexpr int kExitToastBorder = 2;
constexpr int kExitToastWidth = kDisplayWidth - 2 * kExitToastX;
constexpr int kExitToastHeight = 36;
constexpr const char *kExitToastCreateWarning = "exit toast create failed";
constexpr const char *kExitToastLabelWarning = "exit toast label create failed";

lv_obj_t *s_exit_toast = nullptr;
lv_obj_t *s_exit_toast_label = nullptr;
int64_t s_exit_toast_hide_us = 0;

// 守卫在 ui_task 拿锁之前就停了游戏，此时不能碰 LVGL。
// 理由先落在这里，等下一次拿到锁再画。
portMUX_TYPE s_exit_reason_mux = portMUX_INITIALIZER_UNLOCKED;
char s_exit_reason[64] = "";
bool s_exit_reason_pending = false;

void post_exit_reason(const char *reason)
{
    portENTER_CRITICAL(&s_exit_reason_mux);
    snprintf(s_exit_reason, sizeof(s_exit_reason), "%s", reason ? reason : "");
    s_exit_reason_pending = true;
    portEXIT_CRITICAL(&s_exit_reason_mux);
}

bool take_exit_reason(char *out, size_t out_bytes)
{
    if (!out || out_bytes == 0) return false;
    out[0] = '\0';
    bool pending = false;
    portENTER_CRITICAL(&s_exit_reason_mux);
    if (s_exit_reason_pending) {
        snprintf(out, out_bytes, "%s", s_exit_reason);
        s_exit_reason_pending = false;
        pending = true;
    }
    portEXIT_CRITICAL(&s_exit_reason_mux);
    return pending;
}

void show_exit_toast(const char *text)
{
    if (!text || text[0] == '\0') return;
    if (!s_exit_toast) {
        s_exit_toast = lv_obj_create(lv_layer_top());
        if (!s_exit_toast) {
            ESP_LOGW(kGameLogTag, "%s", kExitToastCreateWarning);
            return;
        }
        lv_obj_clear_flag(s_exit_toast, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_size(s_exit_toast, kExitToastWidth, kExitToastHeight);
        lv_obj_set_pos(s_exit_toast, kExitToastX, kExitToastY);
        lv_obj_set_style_radius(s_exit_toast, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_all(s_exit_toast, 0, LV_PART_MAIN);
        // 面板是 1bit 黑白屏：必须不透明，否则会叠在半屏旧画面上糊成一团。
        lv_obj_set_style_bg_color(s_exit_toast, lv_color_black(), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(s_exit_toast, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_border_color(s_exit_toast, lv_color_white(), LV_PART_MAIN);
        lv_obj_set_style_border_width(s_exit_toast, kExitToastBorder, LV_PART_MAIN);
        s_exit_toast_label = make_centered_label_with_font(s_exit_toast,
                                                          0,
                                                          0,
                                                          kExitToastWidth,
                                                          kExitToastHeight,
                                                          "",
                                                          &zh_font_16,
                                                          kExitToastLabelWarning);
        if (!s_exit_toast_label) {
            lv_obj_del(s_exit_toast);
            s_exit_toast = nullptr;
            return;
        }
        lv_obj_set_style_text_color(s_exit_toast_label, lv_color_white(), LV_PART_MAIN);
    }
    (void)set_label_text_if_changed(s_exit_toast_label, text);
    lv_obj_clear_flag(s_exit_toast, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_exit_toast);
    s_exit_toast_hide_us = esp_timer_get_time() + (int64_t)kExitToastVisibleMs * 1000;
    lv_obj_invalidate(lv_layer_top());
}

bool hide_exit_toast_if_expired()
{
    if (!s_exit_toast || s_exit_toast_hide_us == 0) return false;
    if (esp_timer_get_time() < s_exit_toast_hide_us) return false;
    s_exit_toast_hide_us = 0;
    lv_obj_add_flag(s_exit_toast, LV_OBJ_FLAG_HIDDEN);
    lv_obj_invalidate(lv_layer_top());
    return true;
}

// 收集本帧要画的全部数据（都是无锁只读快照）。
void collect_page_data(PageData &d, const char *notice)
{
    d.count = rom_store_count();
    d.selected = rom_store_selected();
    if (d.selected < 0) d.selected = 0;
    if (d.count > 0 && d.selected >= d.count) d.selected = d.count - 1;
    ensure_scroll_window(d.count, d.selected, &d.scroll);
    d.volume_step = game_audio_volume_step();
    d.volume_focused = s_volume_focused;
    d.mounted = rom_store_mounted();
    snprintf(d.notice, sizeof(d.notice), "%s", notice ? notice : "");
    game_history_load(&d.history);
}

// 内容是否有变化。返回 true 表示需要整块重画题头以下。
bool content_changed(const PageData &d)
{
    if (!s_drawn.valid) return true;
    if (d.count != s_drawn.count || d.selected != s_drawn.selected ||
        d.scroll != s_drawn.scroll) {
        return true;
    }
    if (strcmp(d.notice, s_drawn.notice) != 0) return true;
    if (d.history.last_epoch != s_drawn.last_epoch ||
        d.history.total_seconds != s_drawn.total_seconds) {
        return true;
    }
    return false;
}

void remember_drawn(const PageData &d)
{
    s_drawn.valid = true;
    s_drawn.count = d.count;
    s_drawn.selected = d.selected;
    s_drawn.scroll = d.scroll;
    s_drawn.volume_step = d.volume_step;
    s_drawn.volume_focused = d.volume_focused;
    snprintf(s_drawn.notice, sizeof(s_drawn.notice), "%s", d.notice);
    s_drawn.last_epoch = d.history.last_epoch;
    s_drawn.total_seconds = d.history.total_seconds;
}

// 状态栏各字段的上一次取值：只有真变了才局刷，避免整条闪。
struct StatusCache {
    bool valid = false;
    int minute_key = -1;
    int battery = -1000;
    bool wifi = false;
    bool pad = false;
    int temp10 = -10000;
    int hum10 = -10000;
};
StatusCache s_status;

int minute_key_of(const struct tm &local)
{
    return (local.tm_year * 366 + local.tm_yday) * 1440 +
           local.tm_hour * 60 + local.tm_min;
}

void refresh_status_bar(const struct tm &local)
{
    const int battery = battery_percent_load();
    const StatusBarData data = status_bar_system_data(&local, battery);

    if (!s_status.valid) {
        status_bar_draw(s_canvas, s_buf, data);
        s_status.valid = true;
    } else {
        if (minute_key_of(local) != s_status.minute_key) {
            status_bar_refresh_clock(s_canvas, s_buf, &local);
        }
        if (battery != s_status.battery) {
            status_bar_refresh_battery(s_canvas, s_buf, battery);
        }
        if (data.wifi_on != s_status.wifi) {
            status_bar_refresh_wifi(s_canvas, s_buf, data.wifi_on);
        }
        if (data.pad_ready != s_status.pad) {
            status_bar_refresh_pad(s_canvas, s_buf, data.pad_ready);
        }
        const int temp10 = data.sensor_ok ? (int)(data.temperature * 10.0f) : -10000;
        const int hum10 = data.sensor_ok ? (int)(data.humidity * 10.0f) : -10000;
        if (temp10 != s_status.temp10 || hum10 != s_status.hum10) {
            status_bar_refresh_env(s_canvas, s_buf, data.sensor_ok,
                                   data.temperature, data.humidity);
        }
    }

    s_status.minute_key = minute_key_of(local);
    s_status.battery = battery;
    s_status.wifi = data.wifi_on;
    s_status.pad = data.pad_ready;
    s_status.temp10 = data.sensor_ok ? (int)(data.temperature * 10.0f) : -10000;
    s_status.hum10 = data.sensor_ok ? (int)(data.humidity * 10.0f) : -10000;
}

bool update_page_impl(const struct tm &local)
{
    const bool bind_active = game_bind_page_active();
    lv_obj_t *const bind_root = work_page_root(kWorkPageGameBoy);

    // 绑定页是游戏页的一个子模式，整块不透明地盖在 canvas 之上，
    // 这边不用画任何东西；但契约里没有 hide 入口，仍要调一次 build()
    // 让它把自己收回去。
    if (!bind_active && bind_root) game_bind_page_build(bind_root);
    if (bind_active) {
        s_bind_was_active = true;
        if (bind_root) {
            game_bind_page_build(bind_root);
            return game_bind_page_update();
        }
        return false;
    }

    const bool running = gameboy_runtime_running();
    bool changed = false;

    // ---- 会话开始：把「上次游玩」落盘（NVS 只在这时候写一次）----
    if (running && !s_was_running) {
        if (s_session_armed.exchange(false)) {
            game_history_note_start(s_session_rom, (int64_t)time(nullptr));
            s_session_start_us = esp_timer_get_time();
            s_force_redraw = true;
            changed = true;
        }
    }
    // ---- 会话结束：累计时长落盘 + 整屏重绘清掉 GB 残留 ----
    if (!running && s_was_running) {
        if (s_session_start_us > 0) {
            const uint32_t sec =
                (uint32_t)((esp_timer_get_time() - s_session_start_us) / 1000000);
            game_history_note_stop(sec);
            s_session_start_us = 0;
        }
        lv_obj_invalidate(lv_scr_act());
        s_force_redraw = true;
        changed = true;
    }
    s_was_running = running;

    if (running) {
        // 运行中不画任何东西：render 会被门闸丢弃，白白跟模拟器抢 core 1。
        return changed;
    }

    if (s_bind_was_active) {
        s_bind_was_active = false;
        s_force_redraw = true;
    }

    char notice[64] = {};
    copy_notice(notice, sizeof(notice));
    if (notice[0] == '\0' && !rom_store_mounted() && rom_store_count() == 0) {
        snprintf(notice, sizeof(notice), "%s", rom_store_diagnostic());
    }

    PageData data;
    collect_page_data(data, notice);

    if (!s_buf) return changed;

    pixel_text_ensure_font();

    if (s_force_redraw) {
        s_force_redraw = false;
        redraw_all(data, local);
        remember_drawn(data);
        s_status.valid = false;      // 整页重画已经画过状态栏，缓存要重置
        refresh_status_bar(local);
        return true;
    }

    refresh_status_bar(local);

    if (content_changed(data)) {
        redraw_content(data, local);
        remember_drawn(data);
        // 诊断日志：与旧版口径一致，只在列表/选中/提示变化时打一条。
        char row0[96] = {}, row1[96] = {}, row2[96] = {};
        if (data.count > 0) {
            strip_extension(rom_store_name(data.scroll), row0, sizeof(row0));
            if (data.scroll + 1 < data.count)
                strip_extension(rom_store_name(data.scroll + 1), row1, sizeof(row1));
            if (data.scroll + 2 < data.count)
                strip_extension(rom_store_name(data.scroll + 2), row2, sizeof(row2));
        }
        ESP_LOGI(kGameUiLogTag,
                 "refresh: mounted=%d count=%d selected=%d rows=[%s | %s | %s] notice=%s",
                 data.mounted ? 1 : 0, data.count, data.selected, row0, row1, row2,
                 data.notice);
        return true;
    }

    if (data.volume_step != s_drawn.volume_step ||
        data.volume_focused != s_drawn.volume_focused) {
        draw_volume_block(data);
        invalidate(kVolGroupX0, kVolGroupY0, kRightX1, kVolGroupY1);
        s_drawn.volume_step = data.volume_step;
        s_drawn.volume_focused = data.volume_focused;
        return true;
    }

    return changed;
}

}  // namespace

void build_game_page()
{
    if (s_root) return;
    s_root = create_page_root();
    if (!s_root) {
        ESP_LOGW(kGameLogTag, "create page root failed");
        return;
    }
    set_work_page_root(kWorkPageGameBoy, s_root);

    s_canvas = lv_canvas_create(s_root);
    if (!s_canvas) {
        ESP_LOGW(kGameLogTag, "canvas create failed");
        return;
    }
    lv_obj_clear_flag(s_canvas, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(s_canvas, 0, 0);
    lv_obj_set_size(s_canvas, W, H);
    lv_obj_set_style_pad_all(s_canvas, 0, 0);
    lv_obj_set_style_border_width(s_canvas, 0, 0);

    s_buf = alloc_canvas_buffer(W, H);
    if (!s_buf) {
        ESP_LOGW(kGameLogTag, "canvas buffer alloc failed");
        return;
    }
    lv_canvas_set_buffer(s_canvas, s_buf, W, H, LV_IMG_CF_TRUE_COLOR);

    lv_obj_add_flag(s_root, LV_OBJ_FLAG_HIDDEN);
    s_drawn = DrawnState{};
    s_status = StatusCache{};
    s_force_redraw = true;
    s_was_running = gameboy_runtime_running();
    s_bind_was_active = false;
    s_volume_focused = false;

    // 首帧先画一遍：页面切走再切回来时 canvas 里已经有内容，不用等下一轮。
    // RTC 还没对上（年份 < 2024）时给一个固定时间，别把 1970 画上去。
    struct tm local = {};
    const time_t now = time(nullptr);
    localtime_r(&now, &local);
    if (local.tm_year < 124) {
        local = {};
        local.tm_year = 126;
        local.tm_mon = 10;
        local.tm_mday = 24;
        local.tm_hour = 9;
        local.tm_min = 41;
    }

    PageData data;
    char notice[64] = {};
    copy_notice(notice, sizeof(notice));
    collect_page_data(data, notice);
    redraw_all(data, local);
    remember_drawn(data);
    refresh_status_bar(local);
    s_force_redraw = false;   // 首帧已经画完，别再让下一次 update 重画一遍
}

// 游戏运行中必须主动退出的三个场景。三条都不是"体验问题"：
//   1. 低电量：模拟器把 CPU 钉在 240MHz 满负荷，会把"还能撑 20 分钟"变成"5 分钟关机"，
//      用户只会归因成"这机器电池不行"；
//   2. OTA：ui_display_flush.cpp 的 OTA 分支在门闸**之后**，游戏运行中进度页根本
//      画不出来，用户会以为升级卡死然后拔电 —— 那可能直接变砖；
//   3. 配网页：WiFi AP + BLE + 模拟器三路重负载叠加，最容易出玄学问题。
// 返回非空字符串 = 该退出，字符串就是给用户看的原因。
static const char *game_stop_reason()
{
    if (battery_low_mode_load()) {
        return "电量过低，已退出游戏";
    }
    const OtaRuntimeFlagsSnapshot ota = ota_runtime_flags_load();
    if (ota.state == kOtaUpdating) {
        return "正在升级固件，已退出游戏";
    }
    if (ota.reboot_pending) {
        return "等待重启，已退出游戏";
    }
    if (setup_portal_active_load()) {
        return "配网页已开启，已退出游戏";
    }
    return nullptr;
}

void game_page_guard_runtime_stop()
{
    if (!gameboy_runtime_running()) return;
    const char *reason = game_stop_reason();
    if (!reason) return;
    // 先落文案再停：stop() 会关掉显示门闸，之后画面归 LVGL，
    // 顺序反了就会出现「已经停了但没有任何解释」的黑屏窗口。
    post_exit_reason(reason);
    ESP_LOGW(kGameLogTag, "auto stop game: %s", reason);
    gameboy_runtime_stop();
}

bool game_page_guard_tick_ui()
{
    bool changed = false;
    char reason[64] = {};
    if (take_exit_reason(reason, sizeof(reason))) {
        // 两条路都走：游戏页若还在前台，提示写进底栏；否则靠顶层横幅
        // 越过天气钟 / OTA 进度页 / 配网面板。提示变化会让下一帧重画底栏。
        set_notice(reason);
        show_exit_toast(reason);
        changed = true;
    }
    if (hide_exit_toast_if_expired()) {
        changed = true;
    }
    return changed;
}

bool update_game_page(const struct tm &local)
{
    // 手柄服务：进入本页拉起 BLE 扫描，离开本页 1.5s 后自动停扫省电。
    // 必须放在 running 的提前 return 之前 —— 游戏运行期间本页不再重绘，
    // 但手柄输入正是这时候要活着。
    pad_service_ensure();
    pad_service_notify_visible();

    return update_page_impl(local);
}

bool game_page_next_rom()
{
    if (gameboy_runtime_running()) return false;
    (void)rom_store_mount();
    const int count = rom_store_count();
    if (count <= 0) return false;
    int next = rom_store_selected() + 1;
    if (next >= count) next = 0;
    return rom_store_select(next);
}

// 手柄十字键「上」用：与 next 对称地回绕，手柄导航要是只能单向循环会很别扭。
bool game_page_prev_rom()
{
    if (gameboy_runtime_running()) return false;
    (void)rom_store_mount();
    const int count = rom_store_count();
    if (count <= 0) return false;
    int prev = rom_store_selected() - 1;
    if (prev < 0) prev = count - 1;
    return rom_store_select(prev);
}

bool game_page_start_selected()
{
    if (gameboy_runtime_running()) return true;

    // 进游戏：中止新闻/购物后台同步，并同步等后台音乐把音频资源真正归还。
    // 关键：必须在这里（gameboy_runtime_start() 分配 16KB 任务栈之前）等，
    // 不能只发异步 STOP 再指望 game_audio_start() 里的 yield——后者现在是在
    // 16KB 任务创建之后才跑，来不及。也不能预发 MUSIC_CMD_STOP：它会把状态
    // 先置 MUSIC_STOPPED，令 music_player_yield_audio() 首行的
    // `if state==MUSIC_STOPPED return true` 提前返回，等不到播放门归还。
    // music_player_yield_audio() 自己会发 STOP 并盯住播放门，直到 codec /
    // 电源锁 / I2S DMA 全部释放才返回，正是这里的同步屏障。
    news_request_abort();
    (void)music_player_yield_audio(kGameEntryAudioYieldMs);
    ESP_LOGI(kGameLogTag, "enter game: news sync aborted, music yielded");

    // 先记下候选 ROM：真正落到 NVS 要等 UI 线程看到 running，见 s_session_armed。
    const int index = rom_store_selected();
    const char *name = rom_store_name(index);
    snprintf(s_session_rom, sizeof(s_session_rom), "%s", name ? name : "");
    s_session_armed.store(true);

    if (!gameboy_runtime_start()) {
        s_session_armed.store(false);
        set_notice(gameboy_runtime_last_error());
        ESP_LOGW(kGameLogTag, "game start failed: %s", gameboy_runtime_last_error());
        return false;
    }
    set_notice("");
    return true;
}

int game_page_rom_count()
{
    return rom_store_count();
}

int game_page_selected_index()
{
    return rom_store_selected();
}

bool game_page_volume_focused()
{
    return s_volume_focused;
}

// BOOT 短按 / 手柄下：ROM 之间循环，走到最后一个 ROM 之后进音量组，
// 再走一次回到第一个 ROM。count == 0（没插 TF 卡）时没有音量组，直接返回 false。
bool game_page_focus_next()
{
    if (gameboy_runtime_running()) return false;
    (void)rom_store_mount();
    const int count = rom_store_count();
    if (count <= 0) return false;
    if (s_volume_focused) {
        // 焦点离开音量组本身就是可见变化：即使选择没变也要返回 true，
        // 否则底栏的反白不会消失（调用方只在 acted 时才 notify）。
        s_volume_focused = false;
        (void)rom_store_select(0);
        return true;
    }
    const int selected = rom_store_selected();
    if (selected >= count - 1) {
        s_volume_focused = true;
        return true;
    }
    return rom_store_select(selected + 1);
}

// 手柄上：与 focus_next 严格对称（第一个 ROM 再往前进音量组）。
bool game_page_focus_prev()
{
    if (gameboy_runtime_running()) return false;
    (void)rom_store_mount();
    const int count = rom_store_count();
    if (count <= 0) return false;
    if (s_volume_focused) {
        s_volume_focused = false;
        (void)rom_store_select(count - 1);
        return true;
    }
    const int selected = rom_store_selected();
    if (selected <= 0) {
        s_volume_focused = true;
        return true;
    }
    return rom_store_select(selected - 1);
}

// 调音量前必须先把焦点拉到音量组：手柄左/右是全局快捷键，用户按的时候焦点
// 可能还在某个 ROM 上，不拉过去的话档位悄悄变了而屏幕上看不出是哪一块在变。
bool game_page_volume_step_up()
{
    s_volume_focused = true;
    return game_audio_volume_step_up();
}

bool game_page_volume_step_down()
{
    s_volume_focused = true;
    return game_audio_volume_step_down();
}
