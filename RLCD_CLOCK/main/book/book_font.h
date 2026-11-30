// 阅读页字体：优先用 TF 卡上的 Fusion Pixel 12px 中文字库，
// 与主界面卡片模块名同一套取模字形；加载失败时回退内置 zh_font_16。
//
// 字库文件由 tools/gen_sd_font.py 生成，放 /sdcard/font/fusion_pixel_12.bin。
// ASCII（0x20-0x7E）不在卡上字库里，始终用固件内置的 fusion_pixel_12，
// 这样中英文都与主菜单一致，卡上文件也能小 30KB。
#pragma once

#include <stdint.h>

// 一个已解析的字形。bits 指向 PSRAM 里点阵的起点，按行打包，1bpp。
struct BookGlyph {
    int w, h;
    int xoff;   // 相对笔位的横向偏移
    int ytop;   // 相对行顶的纵向偏移，可为负
    int dw;     // 步进宽度
    int row_bytes;
    const uint8_t *bits;
};

// 从 NVS 记住的字库文件（默认 /sdcard/font/fusion_pixel_12.bin）载入（幂等）。
// TF 卡没挂载、文件不存在、magic 不对都会返回 false，调用方走内置字体。
bool book_font_load(void);
// 按文件名载入 /sdcard/font/ 下的 FPX1 字库（不改变 NVS 记忆）。
bool book_font_load_named(const char *filename);
void book_font_unload(void);
bool book_font_ready(void);

// 切换「当前字库」：写进 NVS（reading/font）并卸载现有字形，
// 之后 book_font_load() 会载入新文件。同名时什么也不做直接返回 true。
bool book_font_set_active(const char *filename);
// 当前字库文件名（只含文件名，不含目录）。
bool book_font_active_name(char *buf, int cap);

// 字库自带 ASCII（0x20-0x7E）字形时为 true；此时排版与渲染都应优先用字库
// 自己的 ASCII，保证换字号后中英文大小一致。默认字库没有 ASCII。
bool book_font_has_ascii(void);
// 字库字号（px），未就绪返回 0。
int book_font_px(void);

// ---------- UI 固定字库（永远是 fusion_pixel_12.bin，不随阅读字体切换） ----------
// 面板、标题、书架等界面文字用这套；首次调用时自动加载，卡上没有则返回
// false（调用方回退内置 16px 字库）。
bool book_font_ui_ready(void);
// 取 UI 字库的非 ASCII 字形；未就绪或没有该字返回 nullptr。
const BookGlyph *book_font_ui_glyph(uint32_t cp);
int book_font_ui_full_w(void);
int book_font_ui_ascent(void);

// 取非 ASCII 字形；字库未就绪或没有该字返回 nullptr。
// 返回的是模块内静态对象，只能立即使用，不要长期保存指针。
const BookGlyph *book_font_glyph(uint32_t cp);

// 排版度量：字库就绪时全角 12 / 行距 13 / 每页 13 行，
// 回退内置 16px 时全角 16 / 行距 17 / 每页 9 行。
int book_font_full_w(void);
int book_font_ascii_w(uint32_t cp);   // 内置 12px 取模字库的真实 dw

// 128 项 ASCII 宽度表，索引即 ASCII 码，字库未就绪时返回 nullptr。
// 排版循环要对每个西文字符取宽度，走这张 DRAM 里的表比逐个线性查
// flash 里的 fusion_pixel_12_index 快一个数量级。
const uint8_t *book_font_ascii_table(void);
int book_font_line_pitch(void);
int book_font_gap_pitch(void);
int book_font_max_lines(void);
int book_font_ascent(void);
