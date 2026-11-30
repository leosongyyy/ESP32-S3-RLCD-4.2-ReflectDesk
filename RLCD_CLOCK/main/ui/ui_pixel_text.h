// 1bpp canvas 上的取模文字：12px 中英混排 + 8px 小字。
//
// 与主菜单、音乐页、阅读页同一套字形口径：
//   - ASCII 永远用固件内置的 fusion_pixel_12 子集（0x20-0x7E 全覆盖）
//   - 汉字先查内置子集，查不到再落 TF 卡上的全字库（book_font，12px）
// 这样 ROM 名、歌名这类运行时才出现的字不会画成空白方块。
//
// 为什么单独成模块：本项目已有三处各自实现同一套字形 blit（主菜单 / 音乐 /
// 阅读），游戏页再抄一份就是第四份。这里把它抽成「传缓冲」的版本，
// 谁有 canvas 缓冲谁就能画，不再各自维护 scale / 白缝 / 基线换算。
#pragma once

#include "lvgl.h"

// 卡上全字库按需挂载（幂等）。首次要画含汉字的文本前调一次即可，
// 之后每帧调也只会命中一个 bool 判断。
void pixel_text_ensure_font();

// UTF-8 取一个码点并把指针推进到下一个字符。非法首字节按 1 字节前进，
// 保证调用方的循环一定收敛。
uint32_t pixel_text_next_cp(const char **p);

// 12px 中英混排。top 是「英文大写顶部」，内部换算基线；
// scale 为整数倍放大（2 倍字用于标题），extra 为附加字距（负数收紧）。
// 返回末端的 x（不含额外留白）。
int pixel_text_12(lv_color_t *buf, int x, int top, const char *s,
                  int scale = 1, int extra = 0, bool ink = true);
int pixel_text_12_width(const char *s, int scale = 1, int extra = 0);
void pixel_text_12_center(lv_color_t *buf, int cx, int top, const char *s,
                          int scale = 1, int extra = 0, bool ink = true);

// 局部画布版本：显式给出行步长与高度。配网弹窗这类小 canvas 的 buffer
// 不是 400px 宽，必须走这组接口，否则会写穿到画布外面。
int pixel_text_12_s(lv_color_t *buf, int stride, int height,
                    int x, int top, const char *s,
                    int scale = 1, int extra = 0, bool ink = true);
void pixel_text_12_center_s(lv_color_t *buf, int stride, int height,
                            int cx, int top, const char *s,
                            int scale = 1, int extra = 0, bool ink = true);

// 8px 小字（仅 ASCII，用于体积/扩展名/计数这类次要信息）。
int pixel_text_8(lv_color_t *buf, int x, int top, const char *s,
                 int extra = 0, bool ink = true);
int pixel_text_8_width(const char *s, int extra = 0);
int pixel_text_8_s(lv_color_t *buf, int stride, int height,
                   int x, int top, const char *s,
                   int extra = 0, bool ink = true);

// 按像素宽截断到 max_width：先按 UTF-8 码点累加宽度，超了就在字符边界
// 停下并补 "..."（ASCII 三点，字库里一定有）。全部放得下时原样拷贝。
void pixel_text_fit(char *dst, size_t cap, const char *src, int max_width,
                    int scale = 1, int extra = 0);
