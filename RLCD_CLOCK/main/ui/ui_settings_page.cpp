// 设置页：左标签列（网络/声音/系统）+ 右分组卡片，整页 1bit canvas 直绘。
//
// 版式与 tests/settings_preview.py 一一对应（400x300）：
//   状态栏 0..33 → 题头 40 → 内容区 56..266 → 操作栏 282..299
//   左标签列 8..130（3 个 70 高标签，选中反白）
//   右卡片列 136..392（当前组完整卡 + 下一组露头）
//
// 线程模型与游戏页一致：本文件的 LVGL 操作只发生在 ui_task 内，
// 按键任务只改导航状态与设置值，绘制统一走 update_settings_page() 的脏判定。
#include "ui_settings_page.h"

#include "app_display_config.h"
#include "app_metadata.h"
#include "engine_api.h"
#include "battery_runtime_state.h"
#include "ui_canvas_primitives.h"
#include "ui_page_state.h"
#include "ui_pixel_text.h"
#include "ui_settings_content.h"
#include "ui_settings_feedback.h"
#include "ui_settings_layout.h"
#include "ui_settings_navigation.h"
#include "ui_status_bar.h"
#include "ui_widgets.h"

#include "assets/menu_icons.h"

#include <esp_log.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

namespace {
namespace L = ui_settings_layout;

constexpr int W = kDisplayWidth;
constexpr int H = kDisplayHeight;

// 左标签列的三组图标，与 contract 里的组编号一一对应。
constexpr const char *kTabIcons[kSettingsPrimaryCount] = {
    "settings_tab_network_26", "settings_tab_sound_26", "settings_tab_system_26"};

// 行内图标，顺序与各组 item 编号一致。
constexpr const char *kNetworkIcons[kSettingsItemCountMax] = {
    "wifi_18", "settings_sync_18", "settings_weather_18", "settings_city_18",
    ""};
constexpr const char *kSoundIcons[kSettingsItemCountMax] = {
    "settings_volume_18", "settings_music_18", "settings_tone_18",
    "settings_chime_18", ""};
constexpr const char *kSystemIcons[kSettingsItemCountMax] = {
    "settings_files_18", "bluetooth_18", "wifi_off_18", "settings_diag_18",
    "settings_info_18"};

constexpr const char *kHeaderEn = "SETTINGS";
constexpr const char *kHeaderZh = "设置";
constexpr const char *kHeaderIcon = "settings_gear_18";
constexpr const char *kChevronIcon = "chevron_right_12";

lv_obj_t *s_root = nullptr;
lv_obj_t *s_canvas = nullptr;
lv_color_t *s_buf = nullptr;

uint32_t s_content_hash = 0;
bool s_hash_valid = false;

struct StatusCache {
    bool valid = false;
    int minute_key = -1;
    int battery = -1;
    bool wifi = false;
    bool pad = false;
    int temp10 = 0;
    int hum10 = 0;
};
StatusCache s_status;

// ---------------- 画点原语 ----------------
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
    if (r <= 0) {
        fill_rect(x0, y0, x1, y1, ink);
        return;
    }
    fill_rect(x0 + r, y0, x1 - r, y1, ink);
    fill_rect(x0, y0 + r, x1, y1 - r, ink);
    for (int dy = 0; dy < r; ++dy) {
        const int span = r - 1 - dy;
        fill_rect(x0 + r - span, y0 + dy, x1 - r + span, y0 + dy, ink);
        fill_rect(x0 + r - span, y1 - dy, x1 - r + span, y1 - dy, ink);
    }
}

void rounded_frame(int x0, int y0, int x1, int y1, int r)
{
    rounded_fill(x0, y0, x1, y1, r);
    rounded_fill(x0 + 1, y0 + 1, x1 - 1, y1 - 1, r > 0 ? r - 1 : 0, false);
}

void invalidate(int x0, int y0, int x1, int y1)
{
    invalidate_canvas_rect(s_canvas, x0, y0, x1, y1);
}

// ---------------- 图标 ----------------
const menu_icon_t *find_icon(const char *name)
{
    for (int i = 0; i < MENU_ICON_COUNT; ++i)
        if (strcmp(kMenuIcons[i].name, name) == 0) return &kMenuIcons[i];
    return nullptr;
}

// ink=false 按纸色画，用在反白标签上：黑底上的图标必须是白的。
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

const char *item_icon(int primary, int index)
{
    if (index < 0 || index >= settings_item_count(primary)) return "";
    switch (primary) {
    case kSettingsPrimaryNetwork:
        return kNetworkIcons[index];
    case kSettingsPrimarySound:
        return kSoundIcons[index];
    case kSettingsPrimarySystem:
        return kSystemIcons[index];
    default:
        return "";
    }
}

// ---------------- 状态栏 ----------------
int minute_key_of(const struct tm &t)
{
    return (t.tm_year + 1900) * 100000 + (t.tm_mon + 1) * 10000 +
           t.tm_mday * 100 + t.tm_hour * 60 + t.tm_min;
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

// ---------------- 题头 ----------------
// 齿轮按 12px 文字的墨迹中心对齐：字墨迹在 top..top+10，中心 top+5；
// 18px 图标的墨迹在框内偏下 1px，所以框顶放在 top-4。
void draw_header(int primary)
{
    draw_icon(kHeaderIcon, L::kHeaderIconX, L::kHeaderIconY);
    int x = pixel_text_12(s_buf, L::kHeaderTextX, L::kHeaderTop, kHeaderEn);
    pixel_text_12(s_buf, x + 6, L::kHeaderTop, kHeaderZh);

    char page[24];
    snprintf(page, sizeof(page), "PAGE %d / %d", primary + 1, kSettingsPrimaryCount);
    pixel_text_8(s_buf, L::kCardX1 - pixel_text_8_width(page), L::kHeaderPageTop, page);
}

// ---------------- 左标签列 ----------------
void draw_tabs(int primary)
{
    rect_frame(L::kTabX0, L::kContentTop, L::kTabX1, L::kContentBottom);
    for (int i = 0; i < kSettingsPrimaryCount; ++i) {
        const int y0 = L::kContentTop + i * L::kTabHeight;
        const int y1 = y0 + L::kTabHeight;
        if (i) hline(L::kTabX0 + 1, L::kTabX1 - 1, y0);

        const bool selected = i == primary;
        bool ink = true;
        if (selected) {
            // 反白：400px 屏上点阵底纹会把 12px 字糊成灰块，选中态只用实心黑底。
            fill_rect(L::kTabX0 + 1, y0 + 1, L::kTabX1 - 1, y1 - 1);
            ink = false;
        }
        const int ty = y0 + (L::kTabHeight - 34) / 2;
        draw_icon(kTabIcons[i], L::kTabIconX, ty, ink);
        const int tx = L::kTabIconX + 32;
        pixel_text_12(s_buf, tx, ty + 1, settings_primary_en(i), 1, 0, ink);
        pixel_text_12(s_buf, tx, ty + 17, settings_primary_zh(i), 1, 0, ink);
    }
}

// ---------------- 行内控件 ----------------
int cells_width(int cells)
{
    const int cw = cells == 10 ? 4 : 5;
    const int gap = cells == 10 ? 1 : 2;
    return cells * cw + (cells - 1) * gap;
}

void draw_cells(int right, int top, int filled, int cells)
{
    const int cw = cells == 10 ? 4 : 5;
    const int gap = cells == 10 ? 1 : 2;
    int x = right - cells_width(cells);
    for (int k = 0; k < cells; ++k) {
        const int bx = x + k * (cw + gap);
        if (k < filled) fill_rect(bx, top, bx + cw - 1, top + 9);
        else rect_frame(bx, top, bx + cw - 1, top + 9);
    }
}

int radios_width(int count)
{
    return count * (9 + 2 + 6) + (count > 0 ? (count - 1) * 10 : 0);
}

void draw_radios(int right, int top, int count, int selected)
{
    int x = right - radios_width(count);
    for (int k = 0; k < count; ++k) {
        const int cx = x + k * (9 + 2 + 6 + 10);
        // 选中实心方块、未选中空心方块。1bit 屏上圆点的弧边会被量化成
        // 一圈不完整的像素，远看像个灰点；方块的边角像素是直的，判断更准。
        if (k == selected) {
            fill_rect(cx, top, cx + 8, top + 8);
        } else {
            rect_frame(cx, top, cx + 8, top + 8);
        }
        char num[4];
        snprintf(num, sizeof(num), "%d", k + 1);
        pixel_text_8(s_buf, cx + 11, top + 1, num);
    }
}

void draw_switch(int right, int top, bool on)
{
    const int x0 = right - 34;
    const int y1 = top + 15;
    if (on) {
        rounded_fill(x0, top, right, y1, 8);
        rounded_fill(right - 14, top + 1, right - 2, y1 - 1, 7, false);
    } else {
        rounded_frame(x0, top, right, y1, 8);
        rounded_fill(x0 + 3, top + 3, x0 + 12, y1 - 3, 5);
    }
}

// ---------------- 一行 ----------------
void draw_row(int primary, int index, int y, bool selected)
{
    char value[kSettingsValueSize] = {};
    settings_item_value(primary, index, gameboy_pad_connected(), value, sizeof(value));
    const SettingsRowSpec spec = settings_item_row_spec(primary, index);

    draw_icon(item_icon(primary, index), L::kRowIconX, y + L::kRowIconYOffset);

    const int text_top = y + L::kRowTextTopOffset;
    int x = pixel_text_12(s_buf, L::kRowTextX, text_top,
                          settings_item_en(primary, index));
    x = pixel_text_12(s_buf, x + L::kRowEnZhGap, text_top,
                      settings_item_zh(primary, index));
    (void)x;

    int value_right = L::kRowValueRight;
    switch (spec.control) {
    case SettingsRowControl::kSwitch:
        draw_switch(L::kRowControlRight, y + 4, spec.selected != 0);
        value_right = L::kRowControlRight - 40;
        break;
    case SettingsRowControl::kLevelCells:
        draw_cells(L::kRowControlRight, y + 7, spec.selected, spec.cells);
        value_right = L::kRowControlRight - cells_width(spec.cells) - 6;
        break;
    case SettingsRowControl::kRadios:
        draw_radios(L::kRowControlRight, y + 7, spec.cells, spec.selected);
        value_right = L::kRowControlRight - radios_width(spec.cells) - 4;
        break;
    case SettingsRowControl::kChevron:
    default:
        draw_icon(kChevronIcon, L::kCardX1 - 16, y + 6);
        value_right = L::kRowValueRight;
        break;
    }

    if (value[0]) {
        const int vw = pixel_text_12_width(value);
        pixel_text_12(s_buf, value_right - vw, text_top, value);
    }

    if (selected) {
        // 选中行不反白，只用左右两条细竖线框住：反白会把 12px 中文糊掉。
        vline(L::kCardX0 + 1, y, y + L::kCardRowHeight - 1);
        vline(L::kCardX1 - 1, y, y + L::kCardRowHeight - 1);
    }
}

// ---------------- 卡片 ----------------
// row_limit < 0 表示画完整卡片（含脚注）；否则只画前 row_limit 行且不封底，
// 读起来是「下面还有」。
void draw_card(int primary, int ytop, int row_limit, int selected_index,
               bool open_bottom, const char *footnote)
{
    const bool full = row_limit < 0;
    const int shown = full ? settings_item_count(primary) : row_limit;
    const int height = L::kCardTitleHeight + shown * L::kCardRowHeight +
                       (full && footnote ? L::kCardFootHeight : 0);
    if (open_bottom) {
        hline(L::kCardX0, L::kCardX1, ytop);
        vline(L::kCardX0, ytop, ytop + height);
        vline(L::kCardX1, ytop, ytop + height);
    } else {
        rect_frame(L::kCardX0, ytop, L::kCardX1, ytop + height);
    }

    const int title_top = ytop + 4;
    int x = pixel_text_12(s_buf, L::kCardX0 + 6, title_top,
                          settings_primary_en(primary));
    pixel_text_12(s_buf, x + 5, title_top, settings_primary_zh(primary));
    hline(L::kCardX0 + 1, L::kCardX1 - 1, ytop + L::kCardTitleHeight);

    for (int i = 0; i < shown; ++i) {
        draw_row(primary, i, ytop + L::kCardTitleHeight + i * L::kCardRowHeight,
                 selected_index >= 0 && i == selected_index);
    }

    if (full && footnote) {
        const int line_y = ytop + height - L::kCardFootHeight;
        hline(L::kCardX0 + 1, L::kCardX1 - 1, line_y);
        char fit[kSettingsFootnoteSize];
        pixel_text_fit(fit, sizeof(fit), footnote,
                       L::kCardX1 - L::kCardX0 - 12);
        pixel_text_12(s_buf, L::kCardX0 + 6, line_y + 3, fit);
    }
}

// ---------------- 底部操作栏 ----------------
void draw_action_bar(int primary)
{
    hline(0, W - 1, L::kBarY);
    draw_icon("dpad_12", 8, L::kBarY + 4);
    // 与主菜单/游戏页同一套坐标：MOVE 必须用 -1 字距，否则「浏览」会顶到分隔线。
    int x = pixel_text_12(s_buf, 30, L::kBarY + 6, "MOVE", 1, -1);
    pixel_text_12(s_buf, x + 4, L::kBarY + 6, "浏览");
    vline(88, L::kBarY + 3, H - 3);

    rounded_fill(94, L::kBarY + 4, 108, L::kBarY + 15, 2);
    pixel_text_12(s_buf, 99, L::kBarY + 6, "A", 1, 0, false);
    x = pixel_text_12(s_buf, 113, L::kBarY + 5, "EDIT");
    pixel_text_12(s_buf, x + 4, L::kBarY + 6, "修改");
    vline(186, L::kBarY + 3, H - 3);

    rounded_fill(192, L::kBarY + 4, 206, L::kBarY + 15, 2);
    pixel_text_12(s_buf, 197, L::kBarY + 6, "B", 1, 0, false);
    x = pixel_text_12(s_buf, 211, L::kBarY + 5, "BACK");
    pixel_text_12(s_buf, x + 4, L::kBarY + 6, "返回");

    for (int k = 0; k < 4; ++k) {
        const int bx = W - 40 + k * 9;
        if (k < primary + 1) fill_rect(bx, L::kBarY + 5, bx + 6, L::kBarY + 13);
        else rect_frame(bx, L::kBarY + 5, bx + 6, L::kBarY + 13);
    }
}

// ---------------- 内容区 ----------------
void draw_page(int primary, int selected_index, bool focus_secondary,
               const char *footnote)
{
    draw_header(primary);
    draw_tabs(primary);

    int y = L::kContentTop;
    draw_card(primary, y, -1, focus_secondary ? selected_index : -1, false, footnote);
    y += L::kCardTitleHeight + settings_item_count(primary) * L::kCardRowHeight +
         L::kCardFootHeight + 6;

    for (int i = primary + 1; i < kSettingsPrimaryCount; ++i) {
        if (y + L::kCardTitleHeight + L::kCardRowHeight > L::kContentBottom - 2) break;
        int fit = (L::kContentBottom - 2 - y - L::kCardTitleHeight) / L::kCardRowHeight;
        if (fit > L::kPeekMaxRows) fit = L::kPeekMaxRows;
        draw_card(i, y, fit, -1, true, nullptr);
        y += L::kCardTitleHeight + fit * L::kCardRowHeight + 4;
    }

    draw_action_bar(primary);
}

void redraw_all(int primary, int selected_index, bool focus_secondary,
                const char *footnote, const struct tm &local)
{
    if (!s_buf) return;
    fill_rect(0, 0, W - 1, H - 1, false);
    status_bar_draw(s_canvas, s_buf,
                    status_bar_system_data(&local, battery_percent_load()));
    s_status.valid = true;
    s_status.minute_key = minute_key_of(local);
    s_status.battery = battery_percent_load();
    const StatusBarData data = status_bar_system_data(&local, battery_percent_load());
    s_status.wifi = data.wifi_on;
    s_status.pad = data.pad_ready;
    s_status.temp10 = data.sensor_ok ? (int)(data.temperature * 10.0f) : -10000;
    s_status.hum10 = data.sensor_ok ? (int)(data.humidity * 10.0f) : -10000;
    draw_page(primary, selected_index, focus_secondary, footnote);
    invalidate(0, 0, W - 1, H - 1);
}

void redraw_content(int primary, int selected_index, bool focus_secondary,
                    const char *footnote)
{
    if (!s_buf) return;
    fill_rect(0, L::kStatusHeight, W - 1, H - 1, false);
    draw_page(primary, selected_index, focus_secondary, footnote);
    invalidate(0, L::kStatusHeight, W - 1, H - 1);
}

// 内容签名：把这次要画的东西拼成一段短文本再哈希，值一变就重画。
// 比逐字段比较省事，也不用担心漏掉某一项（音色、城市这类都是动态值）。
uint32_t content_hash(int primary, int selected_index, bool focus_secondary,
                      const char *footnote)
{
    // 13 行 ×（英文 + 值 + 控件 + 选中）最坏约 500 字节，给足余量。
    // 截断会让不同内容撞出同一个哈希，脏判定失效。
    char sig[512];
    int n = snprintf(sig, sizeof(sig), "%d|%d|%d|%s|",
                     primary, focus_secondary ? selected_index : -1,
                     kSettingsPrimaryCount, footnote ? footnote : "");
    for (int g = 0; g < kSettingsPrimaryCount; ++g) {
        const int count = settings_item_count(g);
        for (int i = 0; i < count && n > 0 &&
                        n < (int)sizeof(sig); ++i) {
            char value[kSettingsValueSize] = {};
            settings_item_value(g, i, gameboy_pad_connected(), value, sizeof(value));
            const SettingsRowSpec spec = settings_item_row_spec(g, i);
            n += snprintf(sig + n, sizeof(sig) - n, "%s:%s:%d:%d;",
                          settings_item_en(g, i), value,
                          (int)spec.control, spec.selected);
        }
    }
    uint32_t h = 2166136261u;
    for (int i = 0; sig[i] && i < (int)sizeof(sig); ++i) {
        h ^= (uint8_t)sig[i];
        h *= 16777619u;
    }
    return h;
}

// 卡片脚注的取文案顺序：操作反馈 > 光标所在行的功能简介 > 组摘要。
// 反馈优先级最高，用户按完键能立刻看到结果；没有反馈时就让光标位置
// 决定说明内容，免得脚注一直挂着一句和当前行无关的话。
void compose_footnote(int primary, int selected, bool focus_secondary,
                      char *out, size_t bytes)
{
    if (!out || bytes == 0) {
        return;
    }
    out[0] = '\0';
    SettingsFeedbackSnapshot feedback;
    if (settings_feedback_snapshot_load(xTaskGetTickCount(), &feedback) &&
        feedback.active) {
        snprintf(out, bytes, "%s", feedback.text);
        return;
    }
    if (focus_secondary) {
        settings_item_hint(primary, selected, out, bytes);
    }
    if (!out[0]) {
        settings_group_footnote(primary, out, bytes);
    }
}

void now_local(struct tm *out)
{
    memset(out, 0, sizeof(*out));
    const time_t now = time(nullptr);
    localtime_r(&now, out);
    if (out->tm_year < 124) {
        // RTC 还没对上时给一个固定时间，别把 1970 画上去。
        memset(out, 0, sizeof(*out));
        out->tm_year = 126;
        out->tm_mon = 10;
        out->tm_mday = 29;
        out->tm_hour = 9;
        out->tm_min = 41;
    }
}
} // namespace

void build_settings_page()
{
    if (auxiliary_page_root(AuxiliaryPage::kSettings)) {
        return;
    }
    lv_mem_monitor_t memory;
    lv_mem_monitor(&memory);
    if (memory.free_biggest_size < 32 * 1024) {
        ESP_LOGW(TAG, "settings creation deferred: LVGL free=%u largest=%u",
                 (unsigned)memory.free_size, (unsigned)memory.free_biggest_size);
        return;
    }
    s_root = create_page_root();
    if (!s_root) {
        return;
    }
    set_auxiliary_page_root(AuxiliaryPage::kSettings, s_root);

    s_canvas = lv_canvas_create(s_root);
    if (!s_canvas) {
        ESP_LOGW(TAG, "settings canvas create failed");
        return;
    }
    lv_obj_clear_flag(s_canvas, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(s_canvas, 0, 0);
    lv_obj_set_size(s_canvas, W, H);
    lv_obj_set_style_pad_all(s_canvas, 0, 0);
    lv_obj_set_style_border_width(s_canvas, 0, 0);

    s_buf = alloc_canvas_buffer(W, H);
    if (!s_buf) {
        ESP_LOGW(TAG, "settings canvas buffer alloc failed");
        return;
    }
    lv_canvas_set_buffer(s_canvas, s_buf, W, H, LV_IMG_CF_TRUE_COLOR);

    lv_obj_add_flag(s_root, LV_OBJ_FLAG_HIDDEN);

    s_hash_valid = false;
    s_status = StatusCache{};
    // 中文一律取 TF 卡上的全字库（12px），内置子集只兜底 ASCII 与没插卡的情况。
    // 设置页新加的「配网 / 蓝牙手柄 / 提醒时段」这些字不在内置子集里，
    // 不挂载就会画成空白。
    pixel_text_ensure_font();

    struct tm local;
    now_local(&local);
    const SettingsNavigationSnapshot navigation = settings_navigation_snapshot();
    const int primary = clamp_settings_primary(navigation.primary_selection);
    const int selected = clamp_settings_secondary(primary, navigation.selection);
    char foot[kSettingsFootnoteSize] = {};
    compose_footnote(primary, selected, navigation.focus_secondary,
                     foot, sizeof(foot));
    redraw_all(primary, selected, navigation.focus_secondary, foot, local);
    s_content_hash = content_hash(primary, selected, navigation.focus_secondary, foot);
    s_hash_valid = true;
}

bool update_settings_page()
{
    if (!s_buf) {
        return false;
    }
    pixel_text_ensure_font();
    struct tm local;
    now_local(&local);
    refresh_status_bar(local);

    const SettingsNavigationSnapshot navigation = settings_navigation_snapshot();
    const int primary = clamp_settings_primary(navigation.primary_selection);
    const int selected = clamp_settings_secondary(primary, navigation.selection);

    // 反馈活着时脚注让位给反馈文案，用户按完键能立刻看到结果。
    char foot[kSettingsFootnoteSize] = {};
    compose_footnote(primary, selected, navigation.focus_secondary,
                     foot, sizeof(foot));

    const uint32_t hash =
        content_hash(primary, selected, navigation.focus_secondary, foot);
    if (s_hash_valid && hash == s_content_hash) {
        return false;
    }
    s_content_hash = hash;
    s_hash_valid = true;
    redraw_content(primary, selected, navigation.focus_secondary, foot);
    return true;
}

void clear_settings_page_object_refs()
{
    s_root = nullptr;
    s_canvas = nullptr;
    s_buf = nullptr;
    s_hash_valid = false;
    s_status = StatusCache{};
}
