#include "ui_status_bar.h"

#include "app_display_config.h"
#include "engine_api.h"         // pad_state
#include "local_sensor_state.h" // get_local_sensor_snapshot
#include "ui_canvas_primitives.h"
#include "wifi_portal_state.h"  // wifi_station_ip_snapshot

#include "assets/fusion_pixel_12_font.h"
#include "assets/menu_icons.h"

#include <cstdio>
#include <cstring>

namespace {

constexpr int W = kDisplayWidth;
constexpr int H = kDisplayHeight;
constexpr int STATUS_H = kStatusBarHeight;

// 右侧五个状态槽（温度/湿度/Wi-Fi/蓝牙/电量）的中心坐标，
// 与 tests/mainmenu_preview.py 的版式一致，五个页面统一用它。
constexpr int ICON_CX[5] = {170, 225, 300, 322, 365};

// 左上「时间 + 日期」整块。日期从 cursor+8 起，右界 126 才盖得住日期末字。
constexpr int CLOCK_X0 = 2, CLOCK_X1 = 126;
constexpr int CLOCK_Y0 = 0, CLOCK_Y1 = STATUS_H - 2;

// 各字段的局刷范围。只擦自己那一小块，避免整条状态栏闪。
constexpr int FIELD_Y0 = 5;
constexpr int ENV_X1 = ICON_CX[0] - 24, ENV_X2 = ICON_CX[1] + 28;
constexpr int WIFI_X1 = ICON_CX[2] - 12, WIFI_X2 = ICON_CX[2] + 12;
constexpr int PAD_X1 = ICON_CX[3] - 12, PAD_X2 = ICON_CX[3] + 12;
constexpr int BATT_X1 = ICON_CX[4] - 30, BATT_X2 = W - 2;
constexpr int BATT_Y0 = 8;

// ---------- 画点原语（直接写 canvas 帧缓冲） ----------
void put(lv_color_t *buf, int x, int y, bool ink = true)
{
    if (!buf || x < 0 || x >= W || y < 0 || y >= H) return;
    buf[y * W + x] = ink ? lv_color_black() : lv_color_white();
}

void fill(lv_color_t *buf, int x0, int y0, int x1, int y1, bool ink = true)
{
    for (int y = y0; y <= y1; ++y)
        for (int x = x0; x <= x1; ++x) put(buf, x, y, ink);
}

void rect_frame(lv_color_t *buf, int x0, int y0, int x1, int y1, bool ink = true)
{
    for (int x = x0; x <= x1; ++x) { put(buf, x, y0, ink); put(buf, x, y1, ink); }
    for (int y = y0; y <= y1; ++y) { put(buf, x0, y, ink); put(buf, x1, y, ink); }
}

// ---------- 文字（12px 内置子集，够画数字与 °C/%） ----------
const fusion_pixel_12_glyph_t *find_glyph(uint32_t cp)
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
    for (int i = 1; i < n; ++i) cp = (cp << 6) | (s[i] & 0x3F);
    *p = reinterpret_cast<const char *>(s + n);
    return cp;
}

// top 是英文大写顶部，ascent=9 换算成基线再定位字形。
// 横向必须铺满 scale 列，只填 1px 会在源列之间留白缝。
void blit_text(lv_color_t *buf, int x, int top, const char *s,
               int scale = 1, int extra = 0)
{
    constexpr int ascent = 9;
    const char *p = s;
    int cx = x;
    while (*p) {
        const uint32_t cp = utf8_next(&p);
        const fusion_pixel_12_glyph_t *g = find_glyph(cp);
        if (!g) {
            cx += 6 * scale + extra;
            continue;
        }
        if (g->row_bytes == 0) {
            cx += g->dw * scale + extra;
            continue;
        }
        const int glyph_top = (top + ascent * scale) - (g->yoff + g->h) * scale;
        for (int r = 0; r < g->h; ++r) {
            for (int col = 0; col < g->w; ++col) {
                const uint8_t byte =
                    fusion_pixel_12_bits[g->off + r * g->row_bytes + col / 8];
                if (!(byte & (1 << (7 - (col % 8))))) continue;
                const int px = cx + (g->xoff + col) * scale;
                const int py = glyph_top + r * scale;
                fill(buf, px, py, px + scale - 1, py + scale - 1);
            }
        }
        cx += g->dw * scale + extra;
    }
}

int text_width(const char *s, int scale = 1, int extra = 0)
{
    const char *p = s;
    int adv = 0;
    while (*p) {
        const uint32_t cp = utf8_next(&p);
        const fusion_pixel_12_glyph_t *g = find_glyph(cp);
        adv += (g ? g->dw : 6) * scale + extra;
    }
    return adv;
}

// ---------- 图标（menu_icons 点阵，18px 状态小图标） ----------
const menu_icon_t *find_icon(const char *name)
{
    for (int i = 0; i < MENU_ICON_COUNT; ++i) {
        if (std::strcmp(kMenuIcons[i].name, name) == 0) return &kMenuIcons[i];
    }
    return nullptr;
}

void draw_icon(lv_color_t *buf, const char *name, int x, int y)
{
    const menu_icon_t *ic = find_icon(name);
    if (!ic) return;
    for (int row = 0; row < ic->h; ++row) {
        for (int b = 0; b < ic->stride; ++b) {
            const uint8_t byte = ic->bits[row * ic->stride + b];
            if (!byte) continue;
            for (int bit = 0; bit < 8; ++bit) {
                if (byte & (1 << (7 - bit))) put(buf, x + b * 8 + bit, y + row);
            }
        }
    }
}

// ---------- 各字段 ----------
void draw_clock(lv_color_t *buf, const struct tm *local)
{
    char text[32];
    const int hh = local ? local->tm_hour : 9;
    const int mm = local ? local->tm_min : 41;
    const int year = local ? local->tm_year + 1900 : 2026;
    const int mon = local ? local->tm_mon + 1 : 11;
    const int day = local ? local->tm_mday : 24;
    std::snprintf(text, sizeof(text), "%02d:%02d", hh, mm);
    const int cursor = text_width(text, 2) + 6;
    blit_text(buf, 6, 6, text, 2);
    std::snprintf(text, sizeof(text), "%04d-%02d-%02d", year, mon, day);
    blit_text(buf, cursor + 8, 10, text, 1, -1);
}

// 画「18px 图标 + 文字」组，整组按墨宽居中到槽中心 cx。
void draw_icon_text_group(lv_color_t *buf, const char *icon, const char *text,
                          int cx)
{
    const int group_w = 18 + 2 + text_width(text);
    const int sx = cx - group_w / 2;
    draw_icon(buf, icon, sx, 7);
    blit_text(buf, sx + 20, 11, text);
}

void draw_env(lv_color_t *buf, bool sensor_ok, float temperature, float humidity)
{
    char tbuf[16], hbuf[16];
    if (sensor_ok) {
        std::snprintf(tbuf, sizeof(tbuf), "%.0f°C", temperature);
        std::snprintf(hbuf, sizeof(hbuf), "%.0f%%", humidity);
    } else {
        std::snprintf(tbuf, sizeof(tbuf), "--°C");
        std::snprintf(hbuf, sizeof(hbuf), "--%%");
    }
    draw_icon_text_group(buf, "thermometer_sun_18", tbuf, ICON_CX[0]);
    draw_icon_text_group(buf, "droplets_18", hbuf, ICON_CX[1]);
}

void draw_wifi(lv_color_t *buf, bool connected)
{
    draw_icon(buf, connected ? "wifi_18" : "wifi_off_18", ICON_CX[2] - 9, 7);
}

void draw_pad(lv_color_t *buf, bool ready)
{
    draw_icon(buf, ready ? "bluetooth_18" : "bluetooth_off_18",
              ICON_CX[3] - 9, 7);
}

void draw_battery(lv_color_t *buf, int battery_percent)
{
    char pctbuf[12];
    const int pct = battery_percent < 0 ? 75 : battery_percent;
    std::snprintf(pctbuf, sizeof(pctbuf), "%d%%", pct);
    // 整组 = 电框含电极 28px + 间隔 3px + 百分比文字宽，居中到第 5 槽。
    const int group_w = 28 + 3 + text_width(pctbuf);
    const int bx = ICON_CX[4] - group_w / 2;
    rect_frame(buf, bx, 10, bx + 24, 22);
    fill(buf, bx + 25, 14, bx + 27, 18);
    const int filled = (pct >= 75) ? 4 : (pct >= 50) ? 3
                     : (pct >= 25) ? 2 : (pct > 0) ? 1 : 0;
    for (int k = 0; k < 4; ++k) {
        const int qx = bx + 2 + k * 5;
        if (k < filled) fill(buf, qx, 12, qx + 3, 20);
        else rect_frame(buf, qx, 12, qx + 3, 20);
    }
    blit_text(buf, bx + 31, 12, pctbuf);
}

void clear_and_invalidate(lv_obj_t *canvas, lv_color_t *buf,
                          int x0, int y0, int x1, int y1)
{
    fill(buf, x0, y0, x1, y1, false);
    invalidate_canvas_rect(canvas, x0, y0, x1, y1);
}

}  // namespace

StatusBarData status_bar_system_data(const struct tm *local, int battery_percent)
{
    StatusBarData data;
    data.local = local;
    data.battery_percent = battery_percent;
    data.sensor_ok = get_local_sensor_snapshot(&data.temperature, &data.humidity,
                                               nullptr, nullptr);
    if (!data.sensor_ok) {
        data.temperature = 0.0f;
        data.humidity = 0.0f;
    }
    char ip[kWifiStationIpTextLen] = {};
    data.wifi_on = wifi_station_ip_snapshot(ip, sizeof(ip));
    data.pad_ready = pad_state() == PAD_STATE_READY;
    return data;
}

void status_bar_draw(lv_obj_t *canvas, lv_color_t *buf, const StatusBarData &data)
{
    if (!canvas || !buf) return;
    draw_clock(buf, data.local);
    draw_env(buf, data.sensor_ok, data.temperature, data.humidity);
    draw_wifi(buf, data.wifi_on);
    draw_pad(buf, data.pad_ready);
    draw_battery(buf, data.battery_percent);
    fill(buf, 0, STATUS_H, W - 1, STATUS_H + 2);  // 3px 分隔线
}

void status_bar_refresh_clock(lv_obj_t *canvas, lv_color_t *buf,
                              const struct tm *local)
{
    if (!canvas || !buf) return;
    fill(buf, CLOCK_X0, CLOCK_Y0, CLOCK_X1, CLOCK_Y1, false);
    draw_clock(buf, local);
    invalidate_canvas_rect(canvas, CLOCK_X0, CLOCK_Y0, CLOCK_X1, CLOCK_Y1);
}

void status_bar_refresh_env(lv_obj_t *canvas, lv_color_t *buf, bool sensor_ok,
                            float temperature, float humidity)
{
    if (!canvas || !buf) return;
    clear_and_invalidate(canvas, buf, ENV_X1, FIELD_Y0, ENV_X2, STATUS_H - 2);
    draw_env(buf, sensor_ok, temperature, humidity);
}

void status_bar_refresh_wifi(lv_obj_t *canvas, lv_color_t *buf, bool connected)
{
    if (!canvas || !buf) return;
    clear_and_invalidate(canvas, buf, WIFI_X1, FIELD_Y0, WIFI_X2, STATUS_H - 2);
    draw_wifi(buf, connected);
}

void status_bar_refresh_pad(lv_obj_t *canvas, lv_color_t *buf, bool ready)
{
    if (!canvas || !buf) return;
    clear_and_invalidate(canvas, buf, PAD_X1, FIELD_Y0, PAD_X2, STATUS_H - 2);
    draw_pad(buf, ready);
}

void status_bar_refresh_battery(lv_obj_t *canvas, lv_color_t *buf,
                                int battery_percent)
{
    if (!canvas || !buf) return;
    clear_and_invalidate(canvas, buf, BATT_X1, BATT_Y0, BATT_X2, STATUS_H - 2);
    draw_battery(buf, battery_percent);
}
