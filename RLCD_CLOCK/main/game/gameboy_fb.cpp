// 把 Game Boy 扫描线直接写成 RLCD 打包帧缓冲，不做 160x144 中间缓冲。
//
// 面板字节推导见 PHASE2_SPEC.md §2.1，但**不要照抄那份文档正文的公式**：
// 该文基于 staging 参考实现的 Y0=4（block_y ∈ [2,73]、k = 146 - 2*block_y），
// 而主工程实际取 kWindowY = 0（block_y ∈ [3,74]、k = 148 - 2*block_y）。
// 两者差 4 个面板像素，照抄会让画面整体下移 2 个 GB 行并出现错位瓦片行。
// 改这里时以 game_config.h 的常量 + 本文件末尾的 static_assert 为准。
//
//   index = byte_x * 75 + block_y
//   一个面板字节覆盖 x = 2*byte_x..2*byte_x+1、y = 296-4*block_y..299-4*block_y
//   在 2 倍放大下这两列来自同一个 GB 源列 c = byte_x - 20，
//   4 行来自 GB 源行 k = 148 - 2*block_y 与 k+1，且
//   bit7..bit4 = 源行 k+1，bit3..bit0 = 源行 k。
#include "gameboy_fb.h"

#include "app_hardware.h"
#include "book_font.h"
#include "game_config.h"
#include "gameboy_chrome.h"

#include "assets/fusion_pixel_12_font.h"

#include <esp_log.h>

namespace {
constexpr const char *kFbLogTag = "GameBoyFb";

// 两行 GB 像素组成的行配对缓冲，共 320 字节。
// ⚠ 存的是**每个 GB 像素的 2x2 子像素图案**（4 位），不是 0/1 位：
//   面板字节的高 4 位 = 源行 k+1、低 4 位 = 源行 k，两个半字节位序相同，
//   所以只要在 push_line 阶段把 shade 换算成 4 位图案，写盘时直接拼即可。
//   灰度换算全部集中在 shade_to_nibble()，写盘通路与抖动模式无关。
uint8_t s_row_pair[2][game_config::kGbWidth];
bool s_row_ready[2] = {false, false};
bool s_frame_dirty = false;

// ---- 模式 1（kDitherSpatial2x2）的图案表 ----

// 2x2 有序抖动矩阵的 4 种旋转，基准是标准 2x2 Bayer [[0,2],[3,1]]。
//
// ⚠ 为什么要 4 种旋转：若所有像素都用同一个取向，"1/4 亮"的水滴永远点在
//   左上角、"3/4 亮"永远缺左下角，整片中间灰会连成一张**规则的点阵网格**，
//   在电子纸上非常显眼、很像噪点。按 (row + col) & 3 轮换 4 种取向，
//   相邻像素的图案互相错开，网格被打散成近似随机的细纹。
constexpr uint8_t kBayer2[4][2][2] = {
    {{0, 2}, {3, 1}},   // 基准
    {{3, 0}, {1, 2}},   // 顺时针 90°
    {{1, 3}, {2, 0}},   // 180°
    {{2, 1}, {0, 3}},   // 顺时针 270°
};

// 2x2 子像素在面板字节半字节里的位号，索引 [行][列]，行 0 = 上、列 0 = 左。
//
// 由文件头的位序推导：每个 GB 行占 2 个面板行、2 个面板列，组内位序恒为
//   bit3 = 下-左   bit2 = 下-右   bit1 = 上-左   bit0 = 上-右
// 上半组（源行 k+1，bit7..4）与下半组（源行 k，bit3..0）的位序完全一致，
// 这正是"同一个 4 位图案能整体左移 4 位复用"的前提。
constexpr uint8_t kSubBit[2][2] = {{1, 0}, {3, 2}};

struct DensityLut {
    uint8_t v[4][4];    // [旋转][shade] -> 4 位子像素图案
};

// 密度 d 的子像素点亮规则就是有序抖动本身：子像素亮 ⟺ 该位置的阈值 < d。
// d=4 全亮、d=0 全黑，d=1/2/3 由矩阵决定点亮哪几个，因此同一密度下
// 4 种旋转给出 4 种不同的点法，正好用来打散网格。
constexpr uint8_t density_nibble(int rot, int shade)
{
    uint8_t p = 0;
    const uint8_t d = game_config::kShadeDensity[shade];
    for (int i = 0; i < 2; ++i) {
        for (int j = 0; j < 2; ++j) {
            if (kBayer2[rot][i][j] < d) {
                p = (uint8_t)(p | (uint8_t)(1U << kSubBit[i][j]));
            }
        }
    }
    return p;
}

constexpr DensityLut make_density_lut(void)
{
    DensityLut t{};
    for (int r = 0; r < 4; ++r) {
        for (int s = 0; s < 4; ++s) {
            t.v[r][s] = density_nibble(r, s);
        }
    }
    return t;
}

constexpr DensityLut kDensityLut = make_density_lut();

constexpr int popcount4(uint8_t nibble)
{
    return ((nibble >> 3) & 1) + ((nibble >> 2) & 1) +
           ((nibble >> 1) & 1) + (nibble & 1);
}

// ---- 模式 2（kDitherBayer4x4）的阈值矩阵 ----
//
// 标准 4x4 Bayer 有序抖动矩阵，值域 0..15。在 160x144 原生分辨率上按
// (line & 3, column & 3) 取阈值，与 kShadeLevel 比较后决定这个 GB 像素
// 是纯黑还是纯白，再交给 2x 最近邻放大 —— 与 gambatte-k2 的做法一致。
constexpr uint8_t kBayer4x4[4][4] = {
    { 0,  8,  2, 10},
    {12,  4, 14,  6},
    { 3, 11,  1,  9},
    {15,  7, 13,  5},
};

// ---- 模式 3（kDitherSpatialBayer4x4）的相位图案表 ----
//
// 做法：把一张 4x4 阈值矩阵按 2x2 切成 4 个象限，由 (line&1, column&1)
// 选象限，于是相邻 2x2 个 GB 像素（4 个块）各取一个象限，合起来铺满整张
// 16 阈值矩阵 —— 抖动周期从 2 物理像素扩到 4 物理像素。
//
// ⚠ 不能直接用上面那张标准 Bayer kBayer4x4 来切象限。标准 Bayer 是递归
//   构造的（M(2n) = 4*M(n) + pattern），每个 2x2 象限里最小阈值恒在左上角、
//   最大恒在右下角，4 个象限的 2x2 图案**完全相同**，切了等于没切。
//   实测标准矩阵下 shade1 的 4 相位全是 0x0D —— 只是把旧模式的旋转退化成
//   固定图案。所以这里用一张专门为分相位设计的矩阵：
//     · 0..15 各出现一次（保持 16 阈值的均匀密度）
//     · 每个 2x2 象限恰好 1 个 <4、2 个 4..11、1 个 >=12（密度曲线不变）
//     · 4 个象限的 <4 那格分别落在左上/右上/左下/右下（图案才真不同）
constexpr uint8_t kPhaseBayer[4][4] = {
    { 0,  6,  4,  1},
    {10, 15, 14,  9},
    { 5, 13, 12,  7},
    { 2, 11,  8,  3},
};

// 黑点判定用 16 制密度 d = 16 - kShadeLevel[shade]（0=最白 16=最黑）：
//   子像素黑 ⟺ d > 该物理位置的阈值（d 个最小阈值处落黑点）
// 与 LinTOS gray_quant.c 的 (d > th) ? 黑 : 白 同构。
// ⚠ kShadeLevel 是**亮度**刻度（16 最亮），必须先反相成黑度再比，直接拿它
//   当 d 会让黑白完全颠倒 —— 下面的纯白/纯黑编译期断言就是钉这条的。
constexpr uint8_t bay4_phase_nibble(int line_phase, int col_phase, int shade)
{
    const uint8_t d = (uint8_t)(16 - game_config::kShadeLevel[shade]);  // 黑度 0..16
    uint8_t p = 0;
    for (int i = 0; i < 2; ++i) {
        for (int j = 0; j < 2; ++j) {
            const int by = (line_phase * 2 + i) & 3;
            const int bx = (col_phase * 2 + j) & 3;
            if (!(d > kPhaseBayer[by][bx])) {   // 非黑即亮
                p = (uint8_t)(p | (uint8_t)(1U << kSubBit[i][j]));
            }
        }
    }
    return p;
}

struct PhaseLut {
    uint8_t v[2][2][4];   // [line&1][column&1][shade] -> 4 位子像素图案
};

constexpr PhaseLut make_phase_lut(void)
{
    PhaseLut t{};
    for (int lp = 0; lp < 2; ++lp) {
        for (int cp = 0; cp < 2; ++cp) {
            for (int s = 0; s < 4; ++s) {
                t.v[lp][cp][s] = bay4_phase_nibble(lp, cp, s);
            }
        }
    }
    return t;
}

constexpr PhaseLut kPhaseLut = make_phase_lut();

// GB 的 2bit shade（0=最白、3=最黑）→ 该像素在面板上的 2x2 子像素图案。
//
// 三种模式都收敛到同一个"4 位图案"表示，写盘通路因此只有一份。
// line/column 是 GB 原生坐标，抖动图案必须按**源坐标**取，不能按面板坐标，
// 否则图案会随放大倍率拉伸、周期对不上。
inline uint8_t shade_to_nibble(uint8_t shade, int line, int column)
{
    switch (game_config::kDitherMode) {
    case game_config::kDitherBinary:
        return (shade < game_config::kWhiteShadeLimit) ? 0x0FU : 0x00U;
    case game_config::kDitherBayer4x4: {
        const uint8_t level = game_config::kShadeLevel[shade];
        const bool white = level > kBayer4x4[line & 3][column & 3];
        return white ? 0x0FU : 0x00U;
    }
    case game_config::kDitherSpatialBayer4x4:
        return kPhaseLut.v[line & 1][column & 1][shade];
    case game_config::kDitherSpatial2x2:
    default:
        return kDensityLut.v[(line + column) & 3][shade];
    }
}

// GB 偶数行 k 对应的面板瓦片行：k = 0 -> 74（屏幕底部），k = 142 -> 3（顶部）。
constexpr int block_row_for_even_line(int even_line)
{
    return game_config::kFirstBlockY + game_config::kRowPairs - 1 -
           (even_line / 2);
}

static_assert(game_config::kGbWidth > 0, "GB row width must be positive");
// 图案表的不变式：最白一档必须四个子像素全亮、最黑一档全灭，中间两档的
// 点亮个数必须严格等于 kShadeDensity（否则灰度层次会悄悄塌成两级）。
// 四条断言覆盖全部 4 种旋转，只验 rot=0 会漏掉旋转实现写错的情况。
static_assert(kDensityLut.v[0][0] == 0x0F && kDensityLut.v[1][0] == 0x0F &&
                  kDensityLut.v[2][0] == 0x0F && kDensityLut.v[3][0] == 0x0F,
              "shade 0 must light every subpixel");
static_assert(kDensityLut.v[0][3] == 0x00 && kDensityLut.v[1][3] == 0x00 &&
                  kDensityLut.v[2][3] == 0x00 && kDensityLut.v[3][3] == 0x00,
              "shade 3 must light no subpixel");
static_assert(popcount4(kDensityLut.v[0][1]) == game_config::kShadeDensity[1] &&
                  popcount4(kDensityLut.v[1][1]) == game_config::kShadeDensity[1] &&
                  popcount4(kDensityLut.v[2][1]) == game_config::kShadeDensity[1] &&
                  popcount4(kDensityLut.v[3][1]) == game_config::kShadeDensity[1],
              "shade 1 density must match the config table");
static_assert(popcount4(kDensityLut.v[0][2]) == game_config::kShadeDensity[2] &&
                  popcount4(kDensityLut.v[1][2]) == game_config::kShadeDensity[2] &&
                  popcount4(kDensityLut.v[2][2]) == game_config::kShadeDensity[2] &&
                  popcount4(kDensityLut.v[3][2]) == game_config::kShadeDensity[2],
              "shade 2 density must match the config table");
// 4 种旋转必须真的互不相同，否则"打散网格"的用意就没落地。
static_assert(kDensityLut.v[0][1] != kDensityLut.v[1][1] &&
                  kDensityLut.v[0][1] != kDensityLut.v[2][1] &&
                  kDensityLut.v[0][1] != kDensityLut.v[3][1],
              "bayer rotations must yield distinct shade-1 patterns");

// ---- 模式 3 的编译期不变量 ----
// kPhaseBayer 必须是 0..15 的一个排列，否则 16 阈值就不均匀。
constexpr bool phase_bayer_is_permutation(void)
{
    bool seen[16] = {};
    for (int y = 0; y < 4; ++y) {
        for (int x = 0; x < 4; ++x) {
            const int v = kPhaseBayer[y][x];
            if (v < 0 || v > 15 || seen[v]) {
                return false;
            }
            seen[v] = true;
        }
    }
    return true;
}
static_assert(phase_bayer_is_permutation(),
              "phase Bayer must be a permutation of 0..15");
// 每个 2x2 象限必须恰有 1 个 <4 和 1 个 >=12，否则 shade1/2 的密度会偏。
constexpr int quadrant_low_count(int lp, int cp, int lo, int hi)
{
    int n = 0;
    for (int i = 0; i < 2; ++i) {
        for (int j = 0; j < 2; ++j) {
            const int v = kPhaseBayer[(lp * 2 + i) & 3][(cp * 2 + j) & 3];
            n += (v >= lo && v < hi) ? 1 : 0;
        }
    }
    return n;
}
static_assert(quadrant_low_count(0, 0, 0, 4) == 1 &&
                  quadrant_low_count(0, 1, 0, 4) == 1 &&
                  quadrant_low_count(1, 0, 0, 4) == 1 &&
                  quadrant_low_count(1, 1, 0, 4) == 1 &&
                  quadrant_low_count(0, 0, 12, 16) == 1 &&
                  quadrant_low_count(0, 1, 12, 16) == 1 &&
                  quadrant_low_count(1, 0, 12, 16) == 1 &&
                  quadrant_low_count(1, 1, 12, 16) == 1,
              "each phase Bayer quadrant must hold exactly one low and one high threshold");
// 纯白必须 4 个子像素全亮、纯黑全灭，4 个相位一个都不能例外。
static_assert(kPhaseLut.v[0][0][0] == 0x0F && kPhaseLut.v[0][1][0] == 0x0F &&
                  kPhaseLut.v[1][0][0] == 0x0F && kPhaseLut.v[1][1][0] == 0x0F &&
                  kPhaseLut.v[0][0][3] == 0x00 && kPhaseLut.v[0][1][3] == 0x00 &&
                  kPhaseLut.v[1][0][3] == 0x00 && kPhaseLut.v[1][1][3] == 0x00,
              "phase LUT must keep pure white / pure black exact");
// 关键：Bayer 4x4 的 2x2 象限里恰有一个阈值 < 4、三个 >= 12，
// 所以 d=4(shade1) 每块亮 3 个、d=12(shade2) 每块亮 1 个 —— 与 4 制模式
// 的密度曲线严格相同。任一相位写错密度会在这里直接编译失败。
static_assert(popcount4(kPhaseLut.v[0][0][1]) == game_config::kShadeDensity[1] &&
                  popcount4(kPhaseLut.v[0][1][1]) == game_config::kShadeDensity[1] &&
                  popcount4(kPhaseLut.v[1][0][1]) == game_config::kShadeDensity[1] &&
                  popcount4(kPhaseLut.v[1][1][1]) == game_config::kShadeDensity[1] &&
                  popcount4(kPhaseLut.v[0][0][2]) == game_config::kShadeDensity[2] &&
                  popcount4(kPhaseLut.v[0][1][2]) == game_config::kShadeDensity[2] &&
                  popcount4(kPhaseLut.v[1][0][2]) == game_config::kShadeDensity[2] &&
                  popcount4(kPhaseLut.v[1][1][2]) == game_config::kShadeDensity[2],
              "phase LUT density must match the DMG curve in every quadrant");
// 4 个象限的 shade1 图案必须互不相同，否则"扩周期打散网格"就没落地。
static_assert(kPhaseLut.v[0][0][1] != kPhaseLut.v[0][1][1] &&
                  kPhaseLut.v[0][0][1] != kPhaseLut.v[1][0][1] &&
                  kPhaseLut.v[0][0][1] != kPhaseLut.v[1][1][1] &&
                  kPhaseLut.v[0][1][1] != kPhaseLut.v[1][0][1] &&
                  kPhaseLut.v[0][1][1] != kPhaseLut.v[1][1][1] &&
                  kPhaseLut.v[1][0][1] != kPhaseLut.v[1][1][1],
              "four Bayer quadrants must yield four distinct shade-1 patterns");
static_assert(game_config::kPanelBytesPerColumn == 75,
              "panel byte column height must stay 75");
static_assert(block_row_for_even_line(0) == 74,
              "GB line pair 0 must land on the last panel byte row");
static_assert(block_row_for_even_line(game_config::kGbHeight - 2) == 3,
              "GB line pair 71 must land on panel byte row 3");

void write_panel_row(const uint8_t *row_even, const uint8_t *row_odd, int block_y)
{
    uint8_t *framebuffer = app_display().RLCD_Framebuffer();
    if (!framebuffer) {
        return;
    }
    const size_t stride = (size_t)game_config::kPanelBytesPerColumn;
    size_t offset = (size_t)game_config::kFirstByteX * stride + (size_t)block_y;
    for (int column = 0; column < game_config::kGbWidth; ++column) {
        // 高 4 位 = 源行 k+1（row_odd，画面上方），低 4 位 = 源行 k（row_even）。
        // ⚠ 顺序不能反：写反会让画面每两行上下对调。
        //    主机端穷举验证见 tools/blit_verify.c（15000 字节全比对）。
        framebuffer[offset] =
            (uint8_t)((uint8_t)(row_odd[column] << 4) | row_even[column]);
        offset += stride;
    }
}
} // namespace

void game_fb_frame_begin(void)
{
    s_row_ready[0] = false;
    s_row_ready[1] = false;
    s_frame_dirty = false;
}

void game_fb_push_line(uint32_t line, const uint8_t *pixels)
{
    if (!pixels || line >= (uint32_t)game_config::kGbHeight) {
        return;
    }
    const uint32_t slot = line & 1U;
    uint8_t *row = s_row_pair[slot];
    const int gb_line = (int)line;
    for (int column = 0; column < game_config::kGbWidth; ++column) {
        // 灰度换算只在这里发生一次，写盘通路拿到的已经是 2x2 子像素图案。
        row[column] = shade_to_nibble((uint8_t)(pixels[column] & 0x03U),
                                      gb_line, column);
    }
    s_row_ready[slot] = true;

    // 只在奇数行到来时配对写出：此时 (line-1, line) 正是面板的一个瓦片行。
    if (slot != 1U || !s_row_ready[0]) {
        return;
    }
    const int even_line = (int)line - 1;
    write_panel_row(s_row_pair[0], s_row_pair[1], block_row_for_even_line(even_line));
    s_row_ready[0] = false;
    s_row_ready[1] = false;
    s_frame_dirty = true;
}

bool game_fb_prepare_surface(void)
{
    DisplayPort &display = app_display();
    if (!display.RLCD_Framebuffer()) {
        ESP_LOGE(kFbLogTag, "panel framebuffer unavailable");
        return false;
    }
    // 全屏黑底：GB 窗口之外（左右各 40px、上下 12px）保持黑边。
    display.RLCD_ColorClear((uint8_t)ColorBlack);
    if (!display.RLCD_FillRange(0, (uint16_t)(game_config::kFirstByteX - 1), (uint8_t)ColorBlack) ||
        !display.RLCD_FillRange((uint16_t)(game_config::kLastByteX + 1),
                                (uint16_t)(game_config::kPanelByteColumns - 1),
                                (uint8_t)ColorBlack)) {
        ESP_LOGW(kFbLogTag, "panel border fill rejected");
    }
    // 左右两条 40px 原来整片留黑，看着就是两条黑边。这里画成 Game Boy 机身
    // （电量 / 日期 / 时间 / 手柄 / 音量 + 十字键 A/B 键喇叭栅格等装饰）。
    // ⚠ 必须放在 RLCD_Present() **之前**：本函数这一次的推屏是整屏的，顺带
    //   就把侧栏一起推上去了，不需要再单独做一次局部刷新。
    game_chrome_draw_all();

    // 黑边只在整屏推一次，之后逐帧只推 GB 窗口（省 20% SPI 时间）。
    display.RLCD_Present();
    s_row_ready[0] = false;
    s_row_ready[1] = false;
    s_frame_dirty = true;
    return true;
}

bool game_fb_present(void)
{
    if (!s_frame_dirty) {
        return false;
    }
    DisplayPort &display = app_display();
    if (!display.RLCD_Framebuffer()) {
        return false;
    }
    // GB 窗口在帧缓冲里是连续的一段：byte_x 20..179，每条 75 字节。
    // 边距是静态黑边，无需每帧重推，用局部刷新通路即可。
    display.RLCD_DisplayXRange((uint16_t)game_config::kWindowX,
                               (uint16_t)(game_config::kWindowX +
                                          game_config::kWindowWidth - 1));
    s_frame_dirty = false;
    return true;
}

void game_fb_fill_rect(int x0, int y0, int x1, int y1, bool white)
{
    uint8_t *framebuffer = app_display().RLCD_Framebuffer();
    if (!framebuffer || x0 > x1 || y0 > y1) {
        return;
    }
    if (x0 < 0) {
        x0 = 0;
    }
    if (y0 < 0) {
        y0 = 0;
    }
    if (x1 >= kDisplayWidth) {
        x1 = kDisplayWidth - 1;
    }
    if (y1 >= kDisplayHeight) {
        y1 = kDisplayHeight - 1;
    }
    // 与 display_bsp.cpp 的 RLCD_SetPixel() 同一套位映射：
    //   index = (x >> 1) * 75 + ((299 - y) >> 2)，bit = 7 - ((local_y << 1) | local_x)
    // 这里逐像素写，和 game_fb_push_line() 的行配对通路互不影响（配对通路写的是
    // 同一批 bit，只是每次都写满一整对行）。
    for (int y = y0; y <= y1; ++y) {
        const int inv_y = kDisplayHeight - 1 - y;
        const int block_y = inv_y >> 2;
        const int local_y = inv_y & 3;
        for (int x = x0; x <= x1; ++x) {
            const int index =
                (x >> 1) * game_config::kPanelBytesPerColumn + block_y;
            const int bit = 7 - ((local_y << 1) | (x & 1));
            if (white) {
                framebuffer[index] |= (uint8_t)(1U << bit);
            } else {
                framebuffer[index] &= (uint8_t)~(1U << bit);
            }
        }
    }
}

// ------------------------------------------------------------- 角标上的 12px 文字
//
// 暂停角标盖在 GB 画面上，此刻整屏归门闸独占：不能调 LVGL，也用不了
// ui_pixel_text —— 那个模块写的是 LVGL canvas 缓冲（400 步长），跟面板的
// 「按列打包、75 字节一组」完全不是一回事。所以这里自带一条只够角标用的
// 最小绘制通路：12px、scale=1、只画白墨。
//
// 字形口径与主菜单 / 游戏页一致：ASCII 取固件内置 fusion_pixel_12 子集，
// 汉字取 TF 卡全字库。卡上字库不含 ASCII，这是 gen_sd_font.py 故意省的 30KB。
// 游戏 ROM 就在卡上，能进游戏就一定有字库文件，所以中文这条路不会落空。
namespace {

constexpr int kAscent12 = 9;   // 行顶到大写顶部，与 ui_pixel_text 同一口径

struct Glyph12 {
    int w, h, xoff, ytop, dw, row_bytes;
    const uint8_t *bits;
    // 卡上 FPX1 的 ytop 相对行顶，内置子集的 yoff 相对基线，两套换算不同。
    bool line_top;
};

Glyph12 s_glyph12;

// 与 game_fb_fill_rect 同一套位映射，只是这里只点一个像素。
void put_px(int x, int y, bool white)
{
    uint8_t *fb = app_display().RLCD_Framebuffer();
    if (!fb || x < 0 || x >= kDisplayWidth || y < 0 || y >= kDisplayHeight) {
        return;
    }
    const int inv_y = kDisplayHeight - 1 - y;
    const int index = (x >> 1) * game_config::kPanelBytesPerColumn + (inv_y >> 2);
    const int bit = 7 - (((inv_y & 3) << 1) | (x & 1));
    if (white) {
        fb[index] = (uint8_t)(fb[index] | (uint8_t)(1U << bit));
    } else {
        fb[index] = (uint8_t)(fb[index] & (uint8_t)~(1U << bit));
    }
}

uint32_t next_cp(const char **p)
{
    const unsigned char *s = reinterpret_cast<const unsigned char *>(*p);
    uint32_t cp = s[0];
    int n = 1;
    if (s[0] < 0x80) {
        n = 1;
    } else if ((s[0] & 0xE0) == 0xC0) {
        cp = s[0] & 0x1F;
        n = 2;
    } else if ((s[0] & 0xF0) == 0xE0) {
        cp = s[0] & 0x0F;
        n = 3;
    } else if ((s[0] & 0xF8) == 0xF0) {
        cp = s[0] & 0x07;
        n = 4;
    }
    for (int i = 1; i < n; ++i) {
        cp = (cp << 6) | (s[i] & 0x3F);
    }
    *p = reinterpret_cast<const char *>(s + n);
    return cp;
}

const Glyph12 *find_glyph12(uint32_t cp)
{
    if (cp >= 0x80 && book_font_ui_ready()) {
        const BookGlyph *g = book_font_ui_glyph(cp);
        if (g != nullptr && g->row_bytes > 0) {
            s_glyph12 = {g->w, g->h, g->xoff, g->ytop, g->dw, g->row_bytes,
                         g->bits, true};
            return &s_glyph12;
        }
    }
    int lo = 0;
    int hi = FUSION_PIXEL_12_INDEX_COUNT - 1;
    while (lo <= hi) {
        const int mid = (lo + hi) / 2;
        const uint32_t cur = fusion_pixel_12_index[mid].cp;
        if (cur == cp) {
            const fusion_pixel_12_glyph_t *b = &fusion_pixel_12_index[mid];
            s_glyph12 = {b->w, b->h, b->xoff, b->yoff, b->dw, b->row_bytes,
                         fusion_pixel_12_bits + b->off, false};
            return &s_glyph12;
        }
        if (cur < cp) {
            lo = mid + 1;
        } else {
            hi = mid - 1;
        }
    }
    // 缺字返回 nullptr，调用方跳过并留出同样的步进，绝不画方框。
    return nullptr;
}

int text12_width(const char *s)
{
    int w = 0;
    const char *p = s;
    while (*p != '\0') {
        const Glyph12 *g = find_glyph12(next_cp(&p));
        w += (g != nullptr) ? g->dw : 6;
    }
    return w;
}

// top = 行顶。inner 取 xoff，横向不做 scale —— 角标只用 1 倍字。
void text12(int x, int top, const char *s)
{
    const char *p = s;
    int cx = x;
    while (*p != '\0') {
        const Glyph12 *g = find_glyph12(next_cp(&p));
        if (g == nullptr) {
            cx += 6;
            continue;
        }
        const int glyph_top = g->line_top
                                  ? top + g->ytop
                                  : (top + kAscent12) - (g->ytop + g->h);
        for (int r = 0; r < g->h; ++r) {
            for (int col = 0; col < g->w; ++col) {
                const uint8_t byte = g->bits[r * g->row_bytes + col / 8];
                if ((byte & (uint8_t)(1U << (7 - (col % 8)))) == 0) {
                    continue;
                }
                put_px(cx + g->xoff + col, glyph_top + r, true);
            }
        }
        cx += g->dw;
    }
}

}  // namespace

bool game_fb_draw_pause_badge(void)
{
    if (!app_display().RLCD_Framebuffer()) {
        return false;
    }
    // 卡上全字库没加载时补一次。游戏从卡上跑，字库文件必然存在；
    // 真读不到也只是这行提示不出现，暂停符号照画，不能因此丢掉整个角标。
    // 卡上全字库没加载时补一次（UI 固定实例 fusion_pixel_12.bin，12px）。
    if (!book_font_ui_ready()) {
        (void)book_font_ui_ready();
    }

    // 160x76 黑底白框：上面两条竖杠是通用暂停符号，下面一行 12px 提示。
    // 提示里的 1.5 秒与 input_tasks.cpp 的 kGamepadExitHoldMs 必须一致，
    // 改一处就要改另一处，否则用户按到 1.5 秒松手什么都不会发生。
    constexpr int kBoxX0 = 120;
    constexpr int kBoxX1 = 279;
    constexpr int kBoxY0 = 110;
    constexpr int kBoxY1 = 186;
    constexpr int kBarWidth = 10;
    constexpr int kBarY0 = 120;
    constexpr int kBarY1 = 151;
    constexpr int kBarLeftX = 182;    // 10 + 16 + 10 = 36 宽，围绕 x=200 居中
    constexpr int kBarRightX = 208;
    constexpr int kHintTop = 160;
    constexpr const char *kHint = "按住双键 1.5 秒退出";

    // 底框吃满整个区域，顺手把上一帧角标留下的字擦掉（角标是原地重画的）。
    game_fb_fill_rect(kBoxX0, kBoxY0, kBoxX1, kBoxY1, false);
    game_fb_fill_rect(kBarLeftX, kBarY0, kBarLeftX + kBarWidth - 1, kBarY1, true);
    game_fb_fill_rect(kBarRightX, kBarY0, kBarRightX + kBarWidth - 1, kBarY1, true);
    // 描白边框：浅色场景下纯黑底框会糊在背景里看不清。
    game_fb_fill_rect(kBoxX0, kBoxY0, kBoxX1, kBoxY0 + 1, true);
    game_fb_fill_rect(kBoxX0, kBoxY1 - 1, kBoxX1, kBoxY1, true);
    game_fb_fill_rect(kBoxX0, kBoxY0, kBoxX0 + 1, kBoxY1, true);
    game_fb_fill_rect(kBoxX1 - 1, kBoxY0, kBoxX1, kBoxY1, true);

    text12((kDisplayWidth - text12_width(kHint)) / 2, kHintTop, kHint);

    s_frame_dirty = true;
    return true;
}
