// 1bpp canvas 上的取模文字：12px 中英混排 + 8px 小字。
// 字形口径与主菜单 / 阅读页一致，中文一律走 TF 卡上的全字库
// （/sdcard/font/fusion_pixel_12.bin，由 tools/gen_sd_font.py 生成），
// 卡上字库不含 ASCII，西文固定用固件内置的 fusion_pixel_12 子集。
// 只有卡不在、字库文件缺失时才退回内置子集兜底，保证界面不会整片空白。
#include "ui_pixel_text.h"

#include "app_display_config.h"
#include "book_font.h"

#include "assets/fusion_pixel_12_font.h"
#include "assets/fusion_pixel_8_font.h"

#include <stdio.h>
#include <string.h>

namespace {

constexpr int W = kDisplayWidth;
constexpr int H = kDisplayHeight;
// 行顶 = 英文大写顶部；基线在 top + ascent（与 BDF 的 yoff 口径一致）。
constexpr int kAscent12 = 9;
constexpr int kAscent8 = 6;

// 全屏 canvas 用 kDisplayWidth 作步长；配网弹窗这类「局部画布」自己有
// 更窄的 buffer，步长必须显式传进来，否则会写到画布外面去。
void put(lv_color_t *buf, int stride, int height, int x, int y, bool ink)
{
    if (!buf || x < 0 || x >= stride || y < 0 || y >= height) return;
    buf[y * stride + x] = ink ? lv_color_black() : lv_color_white();
}

void fill(lv_color_t *buf, int stride, int height,
          int x0, int y0, int x1, int y1, bool ink)
{
    for (int y = y0; y <= y1; ++y)
        for (int x = x0; x <= x1; ++x) put(buf, stride, height, x, y, ink);
}

// 统一的内置 / TF 卡字形视图。内置字库的 yoff 相对基线，卡上 FPX1 的
// ytop 相对行顶，两套换算方式不同，用 line_top 区分。
struct GlyphRef {
    int w, h, xoff, yoff, dw, row_bytes;
    const uint8_t *bits;
    bool line_top;
};

GlyphRef s_view = {};

const fusion_pixel_12_glyph_t *find_builtin12(uint32_t cp)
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

const fusion_pixel_8_glyph_t *find_builtin8(uint32_t cp)
{
    int lo = 0, hi = FUSION_PIXEL_8_INDEX_COUNT - 1;
    while (lo <= hi) {
        const int mid = (lo + hi) / 2;
        const uint32_t cur = fusion_pixel_8_index[mid].cp;
        if (cur == cp) return &fusion_pixel_8_index[mid];
        if (cur < cp) lo = mid + 1;
        else hi = mid - 1;
    }
    return nullptr;
}

// ASCII 走内置；非 ASCII 优先卡上全字库，卡不在才回内置子集。
// 注意走的是 UI 固定字库实例（fusion_pixel_12.bin），不随阅读正文换字体。
// 游戏页要画的是 TF 卡里的 ROM 文件名，汉字全是运行时才出现的，
// 内置子集里不可能有，所以这条顺序必须反过来（不能学主菜单的先内置）。
const GlyphRef *find_glyph12(uint32_t cp)
{
    if (cp >= 0x80 && book_font_ui_ready()) {
        const BookGlyph *g = book_font_ui_glyph(cp);
        if (g && g->row_bytes > 0) {
            s_view = {g->w, g->h, g->xoff, g->ytop, g->dw,
                      g->row_bytes, g->bits, true};
            return &s_view;
        }
    }
    const fusion_pixel_12_glyph_t *b = find_builtin12(cp);
    if (b) {
        s_view = {b->w, b->h, b->xoff, b->yoff, b->dw,
                  b->row_bytes, fusion_pixel_12_bits + b->off, false};
        return &s_view;
    }
    return nullptr;
}

}  // namespace

uint32_t pixel_text_next_cp(const char **p)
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

namespace {

uint32_t utf8_next(const char **p) { return pixel_text_next_cp(p); }

// 横向必须铺满 scale 列：只填 1px 会在源列之间留出白缝，2 倍字看起来
// 像被竖线划开（这个坑在状态栏和主菜单标题上都踩过）。
void blit(lv_color_t *buf, int stride, int height,
          const GlyphRef &g, int x, int top, int scale, bool ink)
{
    if (g.row_bytes == 0) return;
    const int glyph_top = g.line_top
                              ? top + g.yoff * scale
                              : (top + kAscent12 * scale) - (g.yoff + g.h) * scale;
    for (int r = 0; r < g.h; ++r) {
        for (int col = 0; col < g.w; ++col) {
            const uint8_t byte = g.bits[r * g.row_bytes + col / 8];
            if (!(byte & (1 << (7 - (col % 8))))) continue;
            const int px = x + (g.xoff + col) * scale;
            const int py = glyph_top + r * scale;
            fill(buf, stride, height, px, py, px + scale - 1, py + scale - 1, ink);
        }
    }
}

}  // namespace

void pixel_text_ensure_font()
{
    // UI 实例锁死 fusion_pixel_12.bin，首次调用自动加载。
    (void)book_font_ui_ready();
}

int pixel_text_12_width(const char *s, int scale, int extra)
{
    if (!s) return 0;
    const char *p = s;
    int adv = 0;
    while (*p) {
        const uint32_t cp = utf8_next(&p);
        const GlyphRef *g = find_glyph12(cp);
        adv += (g ? g->dw : 6) * scale + extra;
    }
    return adv;
}

int pixel_text_12_s(lv_color_t *buf, int stride, int height,
                    int x, int top, const char *s,
                    int scale, int extra, bool ink)
{
    if (!s) return x;
    const char *p = s;
    int cx = x;
    while (*p) {
        const uint32_t cp = utf8_next(&p);
        const GlyphRef *g = find_glyph12(cp);
        if (g) {
            blit(buf, stride, height, *g, cx, top, scale, ink);
            cx += g->dw * scale + extra;
        } else {
            cx += 6 * scale + extra;
        }
    }
    return cx;
}

int pixel_text_12(lv_color_t *buf, int x, int top, const char *s,
                  int scale, int extra, bool ink)
{
    return pixel_text_12_s(buf, W, H, x, top, s, scale, extra, ink);
}

void pixel_text_12_center_s(lv_color_t *buf, int stride, int height,
                            int cx, int top, const char *s,
                            int scale, int extra, bool ink)
{
    pixel_text_12_s(buf, stride, height,
                    cx - pixel_text_12_width(s, scale, extra) / 2,
                    top, s, scale, extra, ink);
}

void pixel_text_12_center(lv_color_t *buf, int cx, int top, const char *s,
                          int scale, int extra, bool ink)
{
    pixel_text_12_center_s(buf, W, H, cx, top, s, scale, extra, ink);
}

int pixel_text_8_width(const char *s, int extra)
{
    if (!s) return 0;
    int adv = 0;
    for (const char *p = s; *p; ++p) {
        const auto *g = find_builtin8(static_cast<uint8_t>(*p));
        adv += (g ? g->dw : 6) + extra;
    }
    return adv;
}

int pixel_text_8_s(lv_color_t *buf, int stride, int height,
                   int x, int top, const char *s, int extra, bool ink)
{
    if (!s) return x;
    int cx = x;
    for (const char *p = s; *p; ++p) {
        const auto *g = find_builtin8(static_cast<uint8_t>(*p));
        if (!g) {
            cx += 6 + extra;
            continue;
        }
        if (g->row_bytes > 0) {
            const int glyph_top = (top + kAscent8) - (g->yoff + g->h);
            for (int r = 0; r < g->h; ++r) {
                for (int col = 0; col < g->w; ++col) {
                    const uint8_t byte = fusion_pixel_8_bits[g->off + r * g->row_bytes + col / 8];
                    if (byte & (1 << (7 - (col % 8)))) {
                        put(buf, stride, height, cx + g->xoff + col, glyph_top + r, ink);
                    }
                }
            }
        }
        cx += g->dw + extra;
    }
    return cx;
}

int pixel_text_8(lv_color_t *buf, int x, int top, const char *s,
                 int extra, bool ink)
{
    return pixel_text_8_s(buf, W, H, x, top, s, extra, ink);
}

void pixel_text_fit(char *dst, size_t cap, const char *src, int max_width,
                    int scale, int extra)
{
    if (!dst || cap == 0) return;
    dst[0] = '\0';
    if (!src || !*src) return;

    if (pixel_text_12_width(src, scale, extra) <= max_width) {
        snprintf(dst, cap, "%s", src);
        return;
    }

    constexpr const char *kMarker = "...";
    const int marker_w = pixel_text_12_width(kMarker, scale, extra);
    char out[192] = {};
    size_t used = 0;
    int w = 0;
    const char *p = src;
    while (*p) {
        const char *start = p;
        (void)utf8_next(&p);
        const size_t n = static_cast<size_t>(p - start);
        if (n >= 8) break;                       // 非法 UTF-8，直接收手
        // 逐字测量：只量这一个字，别把后面的也带进来。
        char one[8] = {};
        memcpy(one, start, n);
        const int gw = pixel_text_12_width(one, scale, extra);
        if (w + gw + marker_w > max_width) break;
        if (used + n + 1 >= sizeof(out)) break;
        memcpy(out + used, start, n);
        used += n;
        w += gw;
    }
    out[used] = '\0';
    snprintf(dst, cap, "%s%s", out, kMarker);
}
