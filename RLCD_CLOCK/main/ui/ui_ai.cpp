// AI 状态页实现。版式复刻 tests/ai_preview_a.py 的 A 版（400x300 1bit），
// 直接写 LVGL canvas 帧缓冲 + 精确 invalidate_rect 局刷，不引入 LVGL 标签。
// 字体逻辑复制 ui_news.cpp / ui_main_menu.cpp：中文缺字走 book_font_ui
// （sdcard fusion_pixel_12.bin），ASCII 用固件内置 Fusion Pixel 8/12 点阵。
#include "ui_ai.h"

#include "ai/ai_status_store.h"
#include "app_display_config.h"
#include "audio_services.h"
#include "book/book_font.h"
#include "lan_board_message.h"
#include "lan_board_server.h"
#include "lan_rtc.h"
#include "ui_canvas_primitives.h"
#include "ui_page_state.h"
#include "ui_status_bar.h"

#include "assets/fusion_pixel_12_font.h"
#include "assets/fusion_pixel_8_font.h"
#include "assets/menu_icons.h"

#include <esp_log.h>
#include <esp_timer.h>

#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <ctime>

namespace {

constexpr int W = kDisplayWidth;
constexpr int H = kDisplayHeight;
constexpr char TAG[] = "ui_ai";

lv_obj_t *s_root = nullptr;
lv_obj_t *s_canvas = nullptr;
lv_color_t *s_buf = nullptr;
std::atomic<bool> s_shown{false};

// 版式常量（与 A 版预览一致）。
constexpr int TITLE_TOP = 40;
constexpr int TITLE_RULE_Y = 56;
constexpr int CONTENT_Y0 = 35;
constexpr int CONTENT_Y1 = 280;
constexpr int BAR_Y = 282;

bool s_content_valid = false;
uint32_t s_last_version = 0;
// LAN 快照（mode 2）单独的判脏版本号：它和 PC 状态同步互不影响。
uint32_t s_last_lan_version = 0;

// ---------- 视图选择（LAN 消息视图 / PC 状态视图） ----------
// kAuto 为默认：有 LAN 快照就画 LAN 视图，没有就画原来的 PC 状态版式。
// 用户按 AI 页 KEY 单击后切到 kLan / kPc，此后新到的快照不再改变视图。
// 输入任务写、UI 任务读，用原子变量；s_view_gen 每次切换 +1，UI 任务拿它
// 参与判脏，避免跨任务直接写 s_content_valid。
enum : uint8_t { kViewAuto = 0, kViewLan = 1, kViewPc = 2 };
std::atomic<uint8_t> s_view_mode{kViewAuto};
std::atomic<uint32_t> s_view_gen{0};
// 仅在 UI 任务侧读写：上一次重画时用过的视图代数。
uint32_t s_last_view_gen = 0;

// 上一帧生效的 LAN state（仅 UI 任务侧读写），用于「active -> done」单次提示音。
char s_last_lan_state[32] = {};
bool s_last_lan_state_valid = false;

// ---------- 画点原语 ----------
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

void invalidate_rect(int x1, int y1, int x2, int y2)
{
    invalidate_canvas_rect(s_canvas, x1, y1, x2, y2);
}

// ---------- 图标（复用主菜单点阵） ----------
const menu_icon_t *find_icon(const char *name)
{
    for (int i = 0; i < MENU_ICON_COUNT; ++i) {
        if (std::strcmp(kMenuIcons[i].name, name) == 0) return &kMenuIcons[i];
    }
    return nullptr;
}

void draw_icon(const char *name, int x, int y)
{
    const menu_icon_t *ic = find_icon(name);
    if (!ic) return;
    for (int row = 0; row < ic->h; ++row) {
        for (int b = 0; b < ic->stride; ++b) {
            const uint8_t byte = ic->bits[row * ic->stride + b];
            for (int bit = 0; bit < 8; ++bit) {
                if (byte & (1 << (7 - bit))) put(x + b * 8 + bit, y + row);
            }
        }
    }
}

// ---------- 12px 字（中文缺字走 book_font_ui） ----------
const fusion_pixel_12_glyph_t *find_builtin_glyph12(uint32_t cp)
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

Glyph12Ref s_glyph_view12 = {};

const Glyph12Ref *find_glyph12(uint32_t cp)
{
    if (cp >= 0x4E00 && cp <= 0x9FFF && book_font_ui_ready()) {
        const BookGlyph *g = book_font_ui_glyph(cp);
        if (g) {
            s_glyph_view12 = {g->w, g->h, g->xoff, g->ytop, g->dw,
                              g->row_bytes, g->bits, true};
            return &s_glyph_view12;
        }
    }
    const fusion_pixel_12_glyph_t *g = find_builtin_glyph12(cp);
    if (!g) return nullptr;
    s_glyph_view12 = {g->w, g->h, g->xoff, g->yoff, g->dw,
                      g->row_bytes, fusion_pixel_12_bits + g->off, false};
    return &s_glyph_view12;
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

int glyph_top12(const Glyph12Ref &g, int top, int scale)
{
    constexpr int ascent = 9;
    return g.line_top ? top + g.yoff * scale
                      : (top + ascent * scale) - (g.yoff + g.h) * scale;
}

void blit_glyph12(const Glyph12Ref *g, int x, int top, int scale,
                  bool ink, bool bold)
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
                          glyph_top + r * scale + scale - 1, ink);
            }
        }
    }
}

// 返回末端 x。scale=3 时 put() 已有越界裁剪保护。
int text12(int x, int top, const char *s, int scale = 1, int extra = 0,
           bool ink = true, bool bold = false)
{
    const char *p = s;
    int cx = x;
    while (*p) {
        const uint32_t cp = utf8_next(&p);
        const Glyph12Ref *g = find_glyph12(cp);
        if (g) {
            blit_glyph12(g, cx, top, scale, ink, bold);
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

// 按最大像素宽截断（UTF-8 码点切，不切出半个汉字）。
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
        const size_t n = static_cast<size_t>(p - start);
        std::memcpy(dst + out, start, n);
        out += n;
    }
    dst[out] = '\0';
}

// ---------- 8px 字（ASCII，支持 scale / 伪粗体） ----------
const fusion_pixel_8_glyph_t *find_glyph8(uint16_t cp)
{
    int lo = 0, hi = FUSION_PIXEL_8_INDEX_COUNT - 1;
    while (lo <= hi) {
        const int mid = (lo + hi) / 2;
        const uint16_t cur = fusion_pixel_8_index[mid].cp;
        if (cur == cp) return &fusion_pixel_8_index[mid];
        if (cur < cp) lo = mid + 1;
        else hi = mid - 1;
    }
    return nullptr;
}

int text_width8(const char *s, int scale = 1, int extra = 0)
{
    int adv = 0;
    for (const char *p = s; *p; ++p) {
        const fusion_pixel_8_glyph_t *g =
            find_glyph8(static_cast<uint8_t>(*p));
        adv += (g ? g->dw : 6) * scale + extra;
    }
    return adv;
}

void blit_glyph8(const fusion_pixel_8_glyph_t *g, int x, int glyph_top,
                 int scale, bool ink, bool bold)
{
    if (!g || g->row_bytes == 0) return;
    for (int r = 0; r < g->h; ++r) {
        for (int col = 0; col < g->w; ++col) {
            const uint8_t byte = fusion_pixel_8_bits[g->off +
                                  r * g->row_bytes + col / 8];
            if (byte & (1 << (7 - (col % 8)))) {
                const int px = x + (g->xoff + col) * scale;
                fill_rect(px, glyph_top + r * scale,
                          px + scale - 1 + (bold ? 1 : 0),
                          glyph_top + r * scale + scale - 1, ink);
            }
        }
    }
}

int text8(int x, int top, const char *s, int scale = 1, int extra = 0,
          bool ink = true, bool bold = false)
{
    constexpr int ascent = 6;
    int cx = x;
    for (const char *p = s; *p; ++p) {
        const fusion_pixel_8_glyph_t *g =
            find_glyph8(static_cast<uint8_t>(*p));
        if (g) {
            const int glyph_top = (top + ascent * scale) -
                                  (g->yoff + g->h) * scale;
            blit_glyph8(g, cx, glyph_top, scale, ink, bold);
            cx += g->dw * scale + extra;
        } else {
            cx += 6 * scale + extra;
        }
    }
    return cx;
}

// ---------- 各区块 ----------
void draw_title()
{
    const int x = text8(10, TITLE_TOP, "AI", 1, 0, true, true);
    text12(x + 4, TITLE_TOP, "状态");
    constexpr char right[] = "AGENT STATUS";
    text8(W - 6 - text_width8(right), TITLE_TOP, right);
    hline(0, W - 1, TITLE_RULE_Y);
}

void draw_identity(const AiStatusSnapshot &snap)
{
    draw_icon("ai_robot_34", 14, 68);
    char agent[32];
    fit_text12(agent, sizeof(agent),
               snap.source[0] ? snap.source : "WorkBuddy", 300);
    text12(66, 68, agent, 2, 0, true, true);
    text12(66, 94, "AGENT 当前跟随");
    hline(14, 386, 116);
}

void draw_work_state(const AiStatusSnapshot &snap)
{
    char state_up[sizeof(snap.state)] = {};
    for (size_t i = 0; i < sizeof(snap.state); ++i) {
        state_up[i] = static_cast<char>(
            std::toupper(static_cast<unsigned char>(snap.state[i])));
    }
    char header[96];
    std::snprintf(header, sizeof(header), "STATE 状态 · %s",
                  state_up[0] ? state_up : "WORKING");
    text12(14, 120, header);

    const char *big_src = snap.state_text[0] ? snap.state_text : "待机";
    char big[sizeof(snap.state_text)] = {};
    // scale=3 时先量总宽；超宽就按单倍宽 265/3 截断，避免盖住右侧百分比。
    if (text_width12(big_src, 3) <= 265) {
        std::snprintf(big, sizeof(big), "%s", big_src);
    } else {
        fit_text12(big, sizeof(big), big_src, 265 / 3);
    }
    text12(14, 136, big, 3);

    char pct[16];
    std::snprintf(pct, sizeof(pct), "%d %%", snap.pct);
    text8(300, 138, pct, 2, 0, true, true);
    text12(300, 162, "上下文");

    rect_frame(14, 176, 386, 184);
    int filled = (371 * snap.pct) / 100;
    if (filled > 371) filled = 371;
    if (snap.pct > 0 && filled < 1) filled = 1;
    if (filled > 0) fill_rect(15, 177, 15 + filled, 183);
    hline(14, 386, 190);
}

void draw_session(const AiStatusSnapshot &snap, uint32_t rtt_ms)
{
    text12(14, 196, "TASK 会话");
    char title[80];
    fit_text12(title, sizeof(title),
               snap.session_title[0] ? snap.session_title : "（无会话）", 372);
    text12(14, 212, title, 1, 0, true, true);

    rect_frame(14, 230, 386, 264);
    fill_rect(18, 235, 20, 246);
    char detail[64];
    fit_text12(detail, sizeof(detail),
               snap.detail[0] ? snap.detail : "等待状态更新", 352);
    text12(26, 234, detail);

    char line[80];
    std::snprintf(line, sizeof(line), "同步 %s · 响应 %ums",
                  snap.updated_at[0] ? snap.updated_at : "--",
                  static_cast<unsigned int>(rtt_ms));
    char fitted[80];
    fit_text12(fitted, sizeof(fitted), line, 352);
    text12(26, 249, fitted);
}

void draw_connection(bool connected, uint32_t rtt_ms,
                     const char *updated_at)
{
    char line[96];
    if (connected) {
        std::snprintf(line, sizeof(line), "PC 已连接 · 响应 %ums · 同步 %s",
                      static_cast<unsigned int>(rtt_ms),
                      updated_at[0] ? updated_at : "--");
    } else {
        std::snprintf(line, sizeof(line), "%s", "未连接 · 按 BOOT 同步");
    }
    char fitted[96];
    fit_text12(fitted, sizeof(fitted), line, 386);
    text12(14, 268, fitted);
}

void draw_bottom_bar()
{
    hline(0, W - 1, BAR_Y);

    // 第一格：手柄 A = 切视图（键帽沿用原来那个黑底圆角块）。
    rounded_fill(8, BAR_Y + 4, 22, BAR_Y + 15, 2);
    text12(13, BAR_Y + 6, "A", 1, 0, false);
    int x = text12(28, BAR_Y + 5, "VIEW");
    x = text12(x + 4, BAR_Y + 6, "视图");
    vline(x + 14, BAR_Y + 3, H - 3);

    // 第二格：手柄 B = 返回。
    rounded_fill(x + 22, BAR_Y + 4, x + 36, BAR_Y + 15, 2);
    text12(x + 27, BAR_Y + 6, "B", 1, 0, false);
    x = text12(x + 42, BAR_Y + 5, "BACK");
    x = text12(x + 4, BAR_Y + 6, "返回");

    // 第三格：板侧 BOOT 物理键 = 同步。它不在手柄上，只给纯文字，不画键帽。
    const int sy = text_width12("SYNC") + 4 + text_width12("同步");
    int sx = 348 - sy;      // 给右下角那 4 个装饰方块留位置
    if (sx < x + 24) sx = x + 24;
    vline(sx - 10, BAR_Y + 3, H - 3);
    x = text12(sx, BAR_Y + 5, "SYNC");
    text12(x + 4, BAR_Y + 6, "同步");

    for (int k = 0; k < 4; ++k) {
        const int gx = W - 40 + k * 9;
        if (k < 3) fill_rect(gx, BAR_Y + 5, gx + 6, BAR_Y + 13);
        else rect_frame(gx, BAR_Y + 5, gx + 6, BAR_Y + 13);
    }
}

// ---------- LAN 消息（mode 2 快照） ----------
// 按像素宽折行：src 按码点切，行间写 '\n'；达到 max_lines 还有剩余就补 "..."
// 表示截断。返回写入的行数。dst 始终以 '\0' 结尾。
int wrap_text12(char *dst, size_t cap, const char *src, int max_w, int max_lines)
{
    if (!dst || cap < 2) return 0;
    dst[0] = '\0';
    size_t out = 0;
    int line_w = 0;
    int lines = 1;
    const char *p = src;
    while (*p) {
        const char *start = p;
        const uint32_t cp = utf8_next(&p);
        const Glyph12Ref *g = find_glyph12(cp);
        const int adv = g ? g->dw : 6;
        const size_t n = static_cast<size_t>(p - start);
        if (line_w + adv > max_w) {
            if (lines >= max_lines) {
                if (out + 3 < cap) {
                    std::memcpy(dst + out, "...", 3);
                    out += 3;
                    dst[out] = '\0';
                }
                return lines;
            }
            if (out + 1 >= cap) break;
            dst[out++] = '\n';
            dst[out] = '\0';
            lines += 1;
            line_w = 0;
        }
        if (out + n >= cap) break;
        std::memcpy(dst + out, start, n);
        out += n;
        dst[out] = '\0';
        line_w += adv;
    }
    return lines;
}

// 画 '\n' 分隔的多行文本，返回下一行的 y。
int draw_wrapped(const char *wrapped, int x, int y, int step, int scale = 1, bool bold = false)
{
    const char *line = wrapped;
    while (line && *line) {
        const char *end = std::strchr(line, '\n');
        char one[256];
        const size_t n = end ? static_cast<size_t>(end - line) : std::strlen(line);
        const size_t copy = n < sizeof(one) - 1 ? n : sizeof(one) - 1;
        std::memcpy(one, line, copy);
        one[copy] = '\0';
        text12(x, y, one, scale, 0, true, bold);
        y += step;
        if (!end) break;
        line = end + 1;
    }
    return y;
}

// ---------- 详细视图（预览方案 B，去掉右栏 QUICK） ----------
// 版式基准：tests/ai_preview_b.py。右栏那 100px 让给内容区后横向拉伸到
// x=10..386，纵向 y 全部照预览：标题条 40..56、状态行 60..74、气泡区
// 76..246、MIC 条 250..276，底栏仍由 draw_bottom_bar() 画（282..）。
// 标题条单独实现，不复用 draw_title()：PC 状态视图还在用那一个。
constexpr int kDetailLeft = 10;
constexpr int kDetailRight = 386;
constexpr int kBubbleLeft = 12;
constexpr int kBubbleRight = 382;
constexpr int kDetailBottom = 246;
constexpr int kBodyStep = 14;

void uppercase_copy(char *dst, size_t cap, const char *src)
{
    size_t i = 0;
    for (; src && src[i] && i + 1 < cap; ++i) {
        dst[i] = static_cast<char>(std::toupper(static_cast<unsigned char>(src[i])));
    }
    dst[i] = '\0';
}

void lower_copy(char *dst, size_t cap, const char *src)
{
    size_t i = 0;
    for (; src && src[i] && i + 1 < cap; ++i) {
        dst[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(src[i])));
    }
    dst[i] = '\0';
}

bool ascii_only(const char *s)
{
    for (const char *p = s; p && *p; ++p) {
        if (static_cast<unsigned char>(*p) >= 0x80) return false;
    }
    return true;
}

// active 状态的 THINKING 第二行文案；非 active 返回 nullptr（不画该气泡）。
const char *thinking_hint_for(const char *state)
{
    char lower[32];
    lower_copy(lower, sizeof(lower), state);
    if (std::strcmp(lower, "working") == 0) return "已收到 · 正在处理，请稍候";
    if (std::strcmp(lower, "thinking") == 0) return "思考中 · 正在整理答案";
    if (std::strcmp(lower, "tool_running") == 0) return "调用工具中 · 请稍候";
    if (std::strcmp(lower, "speaking") == 0) return "正在朗读 · 可说停止";
    if (std::strcmp(lower, "waiting_user") == 0) return "等待你确认";
    return nullptr;
}

// '\n' 分隔多行文本里最宽一行的像素宽度（气泡按它定宽）。
int wrapped_max_width(const char *wrapped)
{
    int max_w = 0;
    const char *line = wrapped;
    while (line && *line) {
        const char *end = std::strchr(line, '\n');
        char one[256];
        const size_t n = end ? static_cast<size_t>(end - line) : std::strlen(line);
        const size_t copy = n < sizeof(one) - 1 ? n : sizeof(one) - 1;
        std::memcpy(one, line, copy);
        one[copy] = '\0';
        const int w = text_width12(one);
        if (w > max_w) max_w = w;
        if (!end) break;
        line = end + 1;
    }
    return max_w;
}

// 气泡小尾巴：3 条递减的 hline（5px / 3px / 1px）拼成像素阶梯，不用斜线。
void bubble_tail_right(int x1, int y)
{
    hline(x1, x1 + 4, y);
    hline(x1, x1 + 2, y + 2);
    hline(x1, x1, y + 4);
}

void bubble_tail_left(int x0, int y)
{
    hline(x0 - 4, x0, y);
    hline(x0 - 2, x0, y + 2);
    hline(x0, x0, y + 4);
}

// 标题条：AI ASSISTANT + 右侧 MODEL <source 大写> · ONLINE/离线。
// 现有图标集里没有 16px 机器人，按要求不新造，直接省掉图标。
void draw_detail_title(const LanBoardMessage &msg)
{
    int x = text8(kDetailLeft, 41, "AI ASSISTANT", 1, 0, true, true);
    x = text12(x + 4, 42, "AI 助手");
    char source[48];
    uppercase_copy(source, sizeof(source), msg.source[0] ? msg.source : "AGENT");
    char line[128];
    std::snprintf(line, sizeof(line), "MODEL %s · %s", source,
                  ai_status_connected() ? "ONLINE 在线" : "OFFLINE 离线");
    int max_w = kDetailRight - x - 16;
    if (max_w < 40) max_w = 40;
    char fitted[128];
    fit_text12(fitted, sizeof(fitted), line, max_w);
    text12(kDetailRight - text_width12(fitted), 42, fitted);
    hline(0, W - 1, 56);
}

// 状态行：左 = 项目标题原文（无前缀，空则退回 STATE 大写做兜底），
// 右 = <STATE 大写> · 响应 x.xs（rtt 为 0 时只留 state）。分隔线仍在 74。
void draw_detail_status(const LanBoardMessage &msg)
{
    char state[32];
    uppercase_copy(state, sizeof(state), msg.state[0] ? msg.state : "IDLE");

    char left[sizeof(msg.session_title) + 4];
    std::snprintf(left, sizeof(left), "%s",
                  msg.session_title[0] ? msg.session_title : state);

    char right[64];
    const uint32_t rtt = ai_status_rtt_ms();
    if (rtt > 0) {
        std::snprintf(right, sizeof(right), "%s · 响应 %u.%us", state,
                      static_cast<unsigned>(rtt / 1000),
                      static_cast<unsigned>((rtt % 1000) / 100));
    } else {
        std::snprintf(right, sizeof(right), "%s", state);
    }
    const int right_w = text_width12(right);
    int max_w = kDetailRight - kDetailLeft - right_w - 10;
    if (max_w < 40) max_w = 40;
    char fitted[sizeof(msg.session_title) + 4];
    fit_text12(fitted, sizeof(fitted), left, max_w);
    text12(kDetailLeft, 60, fitted);
    text12(kDetailRight - right_w, 60, right);
    hline(0, W - 1, 74);
}

// MIC 条：语音通道还没做，文字只能是「待启用」，电平柱是静态的 6 根。
void draw_detail_mic()
{
    rect_frame(kDetailLeft, 250, kDetailRight, 276);
    rect_frame(19, 255, 27, 265);      // 麦克风柱体
    put(19, 255, false);
    put(27, 255, false);
    put(19, 265, false);
    put(27, 265, false);
    vline(23, 266, 271);               // 支架
    hline(19, 27, 272);
    const int bars[6] = {4, 7, 10, 13, 10, 7};
    for (int i = 0; i < 6; ++i) {
        const int gx = 38 + i * 7;     // 静态柱高，不假装实时电平
        fill_rect(gx, 270 - bars[i], gx + 3, 270);
    }
    const char *last_error = lan_rtc_last_error();
    if (last_error && last_error[0]) {
        // 没有串口的时候，这就是唯一的诊断出口：上一次会话为什么断的，直接写脸上。
        char line[64];
        snprintf(line, sizeof(line), "MIC 待启用 · RTC %s", last_error);
        text12(88, 256, line);
    } else {
        text12(88, 256, "MIC 待启用 · 语音通道未接入");
    }
}

// 右侧「用户气泡」（右对齐）。数据源是语音通道 kind 9 CAPTION 的字幕，
// 协议里还没有承载用户原话的字段，本轮 user_text 恒为空：直接不画，
// 不留空框、不写占位文字，AI 气泡的起点因此自然回到 y=80。
int draw_user_bubble(const LanBoardMessage &msg, int y)
{
    if (!msg.user_text[0]) return y;
    char wrap_buf[sizeof(msg.user_text) + 16];
    const int lines = wrap_text12(wrap_buf, sizeof(wrap_buf), msg.user_text, 340, 3);
    const int w = wrapped_max_width(wrap_buf);
    int x0 = kBubbleRight - (w + 14);
    if (x0 < kDetailLeft) x0 = kDetailLeft;
    int h = lines * kBodyStep + 12;
    if (h < 30) h = 30;
    rect_frame(x0, y, kBubbleRight, y + h);
    draw_wrapped(wrap_buf, x0 + 7, y + 6, kBodyStep);
    bubble_tail_right(kBubbleRight, y + h / 2 - 2);
    return y + h + 6;
}

// 气泡流：用户气泡（右对齐，有字幕才画）→ AI 回复气泡 → THINKING 气泡。
void draw_detail_view(const LanBoardMessage &msg)
{
    draw_detail_title(msg);
    draw_detail_status(msg);

    const int ai_top = draw_user_bubble(msg, 80);
    const int avail = kDetailBottom - ai_top;
    const char *hint = thinking_hint_for(msg.state);

    char body_wrap[sizeof(msg.body) + 24];
    int body_lines = 0;
    if (msg.body[0]) {
        body_lines = wrap_text12(body_wrap, sizeof(body_wrap), msg.body, 356, 14);
    } else {
        body_wrap[0] = '\0';
    }

    int think_h = hint ? 32 : 0;
    int think_lines = hint ? 2 : 0;
    int ai_h = 16 + body_lines * kBodyStep + 6;
    // 空间不够时的牺牲顺序（用户气泡已先摆好，不参与）：
    // ① THINKING 只留一行 → ② 整个 THINKING 不画 → ③ 才截断 AI 正文。
    if (hint && think_lines == 2 && ai_h + 8 + think_h > avail) {
        think_h = 18;
        think_lines = 1;
    }
    if (hint && think_h > 0 && ai_h + 8 + think_h > avail) {
        think_h = 0;
        think_lines = 0;
    }
    const int room = avail - (think_h ? 8 + think_h : 0);
    if (ai_h > room) {
        ai_h = room;
        const int fit = (ai_h - 22) / kBodyStep;
        if (body_lines > 0) {
            body_lines = fit > 0
                             ? wrap_text12(body_wrap, sizeof(body_wrap), msg.body, 356, fit)
                             : 0;
            if (body_lines == 0) body_wrap[0] = '\0';
        }
    }
    if (ai_h < 22) ai_h = 22;   // 极端情况也要留住来源行

    rect_frame(kBubbleLeft, ai_top, kBubbleRight, ai_top + ai_h);
    char src[48];
    fit_text12(src, sizeof(src), msg.source[0] ? msg.source : "AGENT", 340);
    if (ascii_only(src)) {
        text8(20, ai_top + 4, src);
    } else {
        text12(20, ai_top + 3, src);
    }
    if (body_lines > 0) draw_wrapped(body_wrap, 20, ai_top + 16, kBodyStep);
    bubble_tail_left(kBubbleLeft, ai_top + 14);

    if (think_h > 0) {
        const int ty = ai_top + ai_h + 8;
        rect_frame(kBubbleLeft, ty, kBubbleRight, ty + think_h);
        fill_rect(20, ty + 5, 22, ty + 16);
        const int tx = text8(28, ty + 4, "THINKING", 1, 0, true, true);
        char state[32];
        uppercase_copy(state, sizeof(state), msg.state);
        text12(tx + 6, ty + 5, state);
        if (think_lines == 2 && hint) {
            char line[96];
            fit_text12(line, sizeof(line), hint, 348);
            text12(28, ty + 18, line);
        }
        bubble_tail_left(kBubbleLeft, ty + 12);
    }

    draw_detail_mic();
}

// 手动选了 LAN 视图但还没收到快照：同一套标题条/状态行/MIC 条，中间写占位。
void draw_lan_placeholder()
{
    LanBoardMessage empty = {};
    draw_detail_title(empty);
    draw_detail_status(empty);

    const char *msg = "等待 LAN 快照";
    int x = (W - text_width12(msg, 2)) / 2;
    if (x < kDetailLeft) x = kDetailLeft;
    text12(x, 140, msg, 2, 0, true, true);

    const char *hint = "HachimoDock 客户端推送后显示";
    x = (W - text_width12(hint)) / 2;
    if (x < kDetailLeft) x = kDetailLeft;
    text12(x, 170, hint);

    text12(kDetailLeft, 192, "A / KEY 单击切换视图 · BOOT 同步");
    draw_detail_mic();
}

// AI 任务完成提示音：只在「上一条 active -> 本条 done」时响一声。
// 词表按客户端实际 state 取值；其余终结态（stopped/reply_complete 等）不响。
// TODO(mode 13/20)：error / failed 是否要另一种提示音，等语音通道一起落地再定。
const char *const kActiveStates[] = {
    "working", "thinking", "tool_running", "speaking", "waiting_user",
};
const char *const kDoneStates[] = {"done", "complete", "completed"};

bool state_in_list(const char *state, const char *const *list, size_t count)
{
    if (!state || !state[0]) return false;
    char lower[32];
    lower_copy(lower, sizeof(lower), state);
    for (size_t k = 0; k < count; ++k) {
        if (std::strcmp(lower, list[k]) == 0) return true;
    }
    return false;
}

// 以 state 字符串本身是否变化去重：同一帧 done 反复推送只响一次。
void chime_on_state_change(const char *state)
{
    const char *next = state ? state : "";
    if (s_last_lan_state_valid && std::strcmp(s_last_lan_state, next) == 0) return;

    const bool was_active = state_in_list(s_last_lan_state, kActiveStates,
                                          sizeof(kActiveStates) / sizeof(kActiveStates[0]));
    const bool now_done = state_in_list(next, kDoneStates,
                                        sizeof(kDoneStates) / sizeof(kDoneStates[0]));
    if (s_last_lan_state_valid && was_active && now_done) {
        ESP_LOGI(TAG, "lan task done (%s -> %s), chime", s_last_lan_state, next);
        request_settings_confirmation_chime();
    }
    std::snprintf(s_last_lan_state, sizeof(s_last_lan_state), "%s", next);
    s_last_lan_state_valid = true;
}

void draw_content()
{
    fill_rect(0, CONTENT_Y0, W - 1, CONTENT_Y1, false);
    const LanBoardMessage message = lan_board_message_snapshot();
    const bool has_lan = message.title[0] || message.body[0];
    const uint8_t mode = s_view_mode.load(std::memory_order_acquire);
    // 默认（kAuto）跟随内容；手动选择后以用户选择为准。
    const bool show_lan = (mode == kViewLan) || (mode == kViewAuto && has_lan);
    if (show_lan) {
        if (has_lan) draw_detail_view(message);
        else draw_lan_placeholder();
        return;
    }
    const AiStatusSnapshot &snap = ai_status_snapshot();
    draw_title();
    draw_identity(snap);
    draw_work_state(snap);
    draw_session(snap, ai_status_rtt_ms());
    draw_connection(ai_status_connected(), ai_status_rtt_ms(),
                    snap.updated_at);
}

void draw_all(const struct tm *local, int battery_percent)
{
    fill_rect(0, 0, W - 1, H - 1, false);
    status_bar_draw(s_canvas, s_buf,
                    status_bar_system_data(local, battery_percent));
    draw_content();
    draw_bottom_bar();
}

} // namespace

void build_ai_ui()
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
    set_auxiliary_page_root(AuxiliaryPage::kAi, s_root);
}

lv_obj_t *ai_root()
{
    return auxiliary_page_root(AuxiliaryPage::kAi);
}

bool ai_shown()
{
    return s_shown.load(std::memory_order_acquire);
}

void ai_show()
{
    build_ai_ui();
    s_shown.store(true, std::memory_order_release);
    // 每次进页都回到默认视图（kAuto）：刚到页面上有 LAN 快照就显示 LAN，
    // 没有就显示原来的 PC 状态版式。手动选择只对本次停留生效。
    s_view_mode.store(kViewAuto, std::memory_order_release);
    // 进 AI 页才拉起局域网兼容板服务（射频常开）；离开页面时停服务、归还射频。
    // 调用点在 UI 模块内，进/出页的两条输入路径都会覆盖到。
    lan_board_server_set_enabled(true);
}

void ai_hide()
{
    // ai_hide 可能在从未 show 的情况下被调：只在真正处于展示态时才关服务。
    const bool was_shown = s_shown.exchange(false, std::memory_order_acq_rel);
    if (was_shown) lan_board_server_set_enabled(false);
}

void ai_redraw_all(const struct tm *local, int battery_percent)
{
    if (!s_canvas || !s_buf) return;
    if (!book_font_ui_ready()) (void)book_font_ui_ready();
    draw_all(local, battery_percent);
    invalidate_rect(0, 0, W - 1, H - 1);
    s_content_valid = false;
}

void ai_refresh_status_bar(const struct tm *local, int battery_percent)
{
    if (!s_canvas || !s_buf) return;
    const StatusBarData data = status_bar_system_data(local, battery_percent);
    status_bar_refresh_clock(s_canvas, s_buf, local);
    status_bar_refresh_env(s_canvas, s_buf, data.sensor_ok,
                           data.temperature, data.humidity);
    status_bar_refresh_wifi(s_canvas, s_buf, data.wifi_on);
    status_bar_refresh_pad(s_canvas, s_buf, data.pad_ready);
    status_bar_refresh_battery(s_canvas, s_buf, battery_percent);
}

bool ai_refresh_content(uint32_t *last_version)
{
    const uint32_t version = ai_status_store_version();
    const uint32_t lan_version = lan_board_message_version();
    const uint32_t view_gen = s_view_gen.load(std::memory_order_acquire);
    if (!s_canvas || !s_buf) {
        if (last_version) *last_version = version;
        return false;
    }
    if (s_content_valid && version == s_last_version &&
        lan_version == s_last_lan_version && view_gen == s_last_view_gen) {
        if (last_version) *last_version = version;
        return false;
    }
    // 提示音放在判脏段里：只有真有变化才比较 state，且由 chime_on_state_change
    // 按 state 字符串去重，空闲期反复推同样的 done 不会重复响。
    // 只取 32 字节的 state：快照结构涨到 ~1.4KB，不必在 UI 任务栈上再拷一份。
    char lan_state[sizeof(LanBoardMessage::state)];
    if (lan_board_message_state(lan_state, sizeof(lan_state))) {
        chime_on_state_change(lan_state);
    }
    draw_content();
    invalidate_rect(0, CONTENT_Y0, W - 1, CONTENT_Y1);
    s_content_valid = true;
    s_last_version = version;
    s_last_lan_version = lan_version;
    s_last_view_gen = view_gen;
    if (last_version) *last_version = version;
    return true;
}

bool ai_toggle_view()
{
    const LanBoardMessage message = lan_board_message_snapshot();
    const bool has_lan = message.title[0] || message.body[0];
    const uint8_t mode = s_view_mode.load(std::memory_order_acquire);
    const bool showing_lan = (mode == kViewLan) || (mode == kViewAuto && has_lan);
    const bool next_lan = !showing_lan;
    s_view_mode.store(next_lan ? kViewLan : kViewPc, std::memory_order_release);
    // 让 UI 任务的判脏条件失效一次，下一拍重画内容区。
    s_view_gen.fetch_add(1, std::memory_order_acq_rel);
    ESP_LOGI(TAG, "view -> %s", next_lan ? "lan" : "pc");
    return next_lan;
}
