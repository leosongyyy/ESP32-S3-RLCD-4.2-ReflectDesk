// 阅读字体：两个 FPX1 实例。
//   body  正文用，文件来自 NVS（reading/font），可在阅读弹层「字体」页签切换；
//   ui    界面用，固定 fusion_pixel_12.bin（面板、书架、标题等 UI 永远 12px）。
// ASCII（0x20-0x7E）：UI 实例始终用固件内置 fusion_pixel_12 取模字库；
// 正文实例若字库自带 ASCII（换字号后中英文大小一致）则优先用字库自己的。
// 加载失败时调用方回退内置 zh_font_16（正文）/ 12px UI 字库（界面）。
//
// 字库文件由 tools/gen_sd_font.py 或文件服务网页「字体转换」生成。
// 不把整份索引复制成结构体数组，而是直接在原始 buffer 上按偏移解码。
#include "book_font.h"

#include "engine_api.h"                 // 门面：TF 卡挂载
#include "assets/fusion_pixel_12_font.h" // ASCII 回落字形与真实步进宽度

#include <esp_heap_caps.h>
#include <esp_log.h>
#include <nvs.h>

#include <cstdio>
#include <cstring>

namespace {

constexpr const char *kTag = "BookFont";
constexpr const char *kFontDir = "/sdcard/font";
constexpr const char *kDefaultFont = "fusion_pixel_12.bin";
constexpr uint32_t kMaxFileBytes = 4 * 1024 * 1024;
constexpr int kIndexBytes = 11;

// 一个已解析的 FPX1 字库实例。
struct FpxFont {
    uint8_t *data = nullptr;
    uint32_t size = 0;
    int count = 0;
    int px = 0;
    int line_h = 0;
    int ascent = 0;
    bool ready = false;
    bool has_ascii = false;
    bool tried = false;      // 本会话是否已尝试过加载（UI 实例只试一次）
    bool owns = false;       // data 是自己 malloc 的（false = 与另一实例共享）
    char name[64] = {};
    BookGlyph view = {};
    // ASCII 宽度快查表：字库自带 ASCII 用字库 dw，否则用内置取模字库。
    uint8_t ascii_w[128] = {};
};

FpxFont s_body;   // 正文：可切换
FpxFont s_ui;     // 界面：固定 fusion_pixel_12.bin

inline uint16_t rd16(const uint8_t *p)
{
    return static_cast<uint16_t>(p[0] | (p[1] << 8));
}

inline uint32_t rd32(const uint8_t *p)
{
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

const uint8_t *index_entry(const FpxFont &f, int i)
{
    return f.data + 16 + i * kIndexBytes;
}

int entry_cp(const FpxFont &f, int i)
{
    return rd16(index_entry(f, i));
}

uint32_t blob_offset(const FpxFont &f)
{
    return 16 + static_cast<uint32_t>(f.count) * kIndexBytes;
}

void font_unload(FpxFont &f)
{
    if (f.data && f.owns) {
        heap_caps_free(f.data);
    }
    f.data = nullptr;
    f.owns = false;
    f.ready = false;
    f.has_ascii = false;
    f.size = 0;
    f.count = 0;
}

void build_ascii_table(FpxFont &f)
{
    for (int i = 0; i < 128; ++i) f.ascii_w[i] = 6;   // 缺字按 6px 占位
    // 先铺内置 fusion_pixel_12 的宽度（字库不含 ASCII 时用它）。
    for (int i = 0; i < FUSION_PIXEL_12_INDEX_COUNT; ++i) {
        const uint32_t cp = fusion_pixel_12_index[i].cp;
        if (cp < 128) f.ascii_w[cp] = static_cast<uint8_t>(fusion_pixel_12_index[i].dw);
    }
    // 字库自带 ASCII 时用字库自己的 dw 覆盖，排版宽度与渲染保持同源。
    if (f.has_ascii) {
        for (int i = 0; i < f.count; ++i) {
            const int cp = entry_cp(f, i);
            if (cp >= 0x80) break;
            f.ascii_w[cp] = index_entry(f, i)[10];
        }
    }
}

bool font_load_named(FpxFont &f, const char *filename)
{
    if (f.ready && f.name[0] && std::strcmp(f.name, filename) == 0) return true;
    font_unload(f);
    f.tried = true;
    if (!filename || !filename[0] || std::strlen(filename) >= sizeof(f.name)) {
        return false;
    }
    if (!rom_store_mount()) {
        ESP_LOGW(kTag, "sd not mounted, %s stays unloaded", filename);
        return false;
    }
    char path[160];
    std::snprintf(path, sizeof(path), "%s/%s", kFontDir, filename);
    FILE *fp = std::fopen(path, "rb");
    if (!fp) {
        ESP_LOGW(kTag, "font file missing: %s", path);
        return false;
    }
    std::fseek(fp, 0, SEEK_END);
    const long size = std::ftell(fp);
    std::fseek(fp, 0, SEEK_SET);
    if (size < 16 || size > static_cast<long>(kMaxFileBytes)) {
        std::fclose(fp);
        ESP_LOGW(kTag, "font file size %ld out of range", size);
        return false;
    }
    auto *data = static_cast<uint8_t *>(
        heap_caps_malloc(static_cast<size_t>(size), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!data) {
        std::fclose(fp);
        ESP_LOGW(kTag, "no psram for font %s", filename);
        return false;
    }
    const size_t got = std::fread(data, 1, static_cast<size_t>(size), fp);
    std::fclose(fp);
    if (got != static_cast<size_t>(size)) {
        heap_caps_free(data);
        ESP_LOGW(kTag, "short read %u/%ld", static_cast<unsigned>(got), size);
        return false;
    }
    if (std::memcmp(data, "FPX1", 4) != 0) {
        heap_caps_free(data);
        ESP_LOGW(kTag, "bad magic, not a FPX1 font: %s", filename);
        return false;
    }
    const int count = rd16(data + 4);
    const int px = rd16(data + 6);
    const int line_h = rd16(data + 8);
    const int ascent = rd16(data + 10);
    const uint32_t blob = rd32(data + 12);
    const size_t need = 16u + static_cast<size_t>(count) * kIndexBytes + blob;
    if (count <= 0 || need != static_cast<size_t>(size)) {
        heap_caps_free(data);
        ESP_LOGW(kTag, "font layout mismatch count=%d blob=%u size=%ld", count,
                 static_cast<unsigned>(blob), size);
        return false;
    }
    // 正文实例要载入的文件和 UI 实例（默认字库）相同时，直接共享同一份
    // PSRAM 数据，不再复制第二份（默认字库约 680KB，省下就是纯赚）。
    FpxFont &other = (&f == &s_body) ? s_ui : s_body;
    if (other.ready && other.owns && other.name[0] &&
        std::strcmp(other.name, filename) == 0) {
        heap_caps_free(data);
        f.data = other.data;
        f.size = other.size;
        f.count = other.count;
        f.px = other.px;
        f.line_h = other.line_h;
        f.ascent = other.ascent;
        f.has_ascii = other.has_ascii;
        f.owns = false;
        f.ready = true;
        std::snprintf(f.name, sizeof(f.name), "%s", filename);
        build_ascii_table(f);
        ESP_LOGI(kTag, "shared %s (%s) with %s instance, %u bytes", filename,
                 &f == &s_body ? "body" : "ui", (&f == &s_body) ? "ui" : "body",
                 static_cast<unsigned>(f.size));
        return true;
    }
    f.data = data;
    f.owns = true;
    f.size = static_cast<uint32_t>(size);
    f.count = count;
    f.px = px;
    f.line_h = line_h;
    f.ascent = ascent;
    std::snprintf(f.name, sizeof(f.name), "%s", filename);
    // 索引按码点升序，首项 < 0x80 即代表字库自带 ASCII 字形。
    f.has_ascii = count > 0 && entry_cp(f, 0) < 0x80;
    f.ready = true;
    build_ascii_table(f);
    ESP_LOGI(kTag, "loaded %s (%s): %d glyphs, %d px, line_h=%d, %u bytes%s", path,
             &f == &s_body ? "body" : "ui", count, px, line_h,
             static_cast<unsigned>(f.size), f.has_ascii ? " (ascii incl.)" : "");
    return true;
}

// 读 NVS 里记住的正文字库文件名，没有就用默认。
void load_active_name(char *buf, int cap)
{
    std::snprintf(buf, cap, "%s", kDefaultFont);
    nvs_handle_t h;
    if (nvs_open("reading", NVS_READONLY, &h) != ESP_OK) return;
    size_t len = static_cast<size_t>(cap);
    if (nvs_get_str(h, "font", buf, &len) != ESP_OK || buf[0] == '\0') {
        std::snprintf(buf, cap, "%s", kDefaultFont);
    }
    nvs_close(h);
}

const BookGlyph *font_glyph(FpxFont &f, uint32_t cp)
{
    if (!f.ready) return nullptr;
    // 字库自带 ASCII 时连半角也走字库（换字号后中英文大小一致）；
    // 否则 ASCII 始终用固件内置取模字库。
    if (cp < 0x80 && !f.has_ascii) return nullptr;
    int lo = 0, hi = f.count - 1;
    while (lo <= hi) {
        const int mid = (lo + hi) / 2;
        const int cur = entry_cp(f, mid);
        if (cur == static_cast<int>(cp)) {
            const uint8_t *e = index_entry(f, mid);
            const uint32_t off = rd32(e + 2);
            const int w = e[6];
            const int h = e[7];
            const int row_bytes = (w + 7) / 8;
            if (off + static_cast<uint32_t>(row_bytes) * h > f.size) return nullptr;
            f.view.w = w;
            f.view.h = h;
            f.view.xoff = static_cast<int8_t>(e[8]);
            f.view.ytop = static_cast<int8_t>(e[9]);
            f.view.dw = e[10];
            f.view.row_bytes = row_bytes;
            f.view.bits = f.data + blob_offset(f) + off;
            return &f.view;
        }
        if (cur < static_cast<int>(cp)) lo = mid + 1; else hi = mid - 1;
    }
    return nullptr;
}

}  // namespace

// ---------------- 正文实例（可切换） ----------------

bool book_font_load(void)
{
    if (s_body.ready) return true;
    char name[64];
    load_active_name(name, sizeof(name));
    return font_load_named(s_body, name);
}

bool book_font_load_named(const char *filename)
{
    return font_load_named(s_body, filename);
}

void book_font_unload(void)
{
    font_unload(s_body);
}

bool book_font_ready(void)
{
    return s_body.ready;
}

bool book_font_set_active(const char *filename)
{
    if (!filename || !filename[0] || std::strlen(filename) >= sizeof(s_body.name)) return false;
    if (s_body.ready && s_body.name[0] && std::strcmp(s_body.name, filename) == 0) return true;
    nvs_handle_t h;
    if (nvs_open("reading", NVS_READWRITE, &h) != ESP_OK) return false;
    esp_err_t err = nvs_set_str(h, "font", filename);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    if (err != ESP_OK) {
        ESP_LOGW(kTag, "persist active font failed: %s", esp_err_to_name(err));
        return false;
    }
    font_unload(s_body);
    return true;
}

bool book_font_active_name(char *buf, int cap)
{
    if (!buf || cap <= 0) return false;
    if (s_body.ready && s_body.name[0]) {
        std::snprintf(buf, static_cast<size_t>(cap), "%s", s_body.name);
        return true;
    }
    load_active_name(buf, cap);
    return buf[0] != '\0';
}

bool book_font_has_ascii(void)
{
    return s_body.ready && s_body.has_ascii;
}

int book_font_px(void)
{
    return s_body.ready ? s_body.px : 0;
}

const BookGlyph *book_font_glyph(uint32_t cp)
{
    return font_glyph(s_body, cp);
}

int book_font_full_w(void)
{
    return s_body.ready ? (s_body.px > 0 ? s_body.px : 12) : 16;
}

const uint8_t *book_font_ascii_table(void)
{
    return s_body.ready ? s_body.ascii_w : nullptr;
}

int book_font_ascii_w(uint32_t cp)
{
    if (!s_body.ready) return 8;
    return cp < 128 ? s_body.ascii_w[cp] : 6;
}

int book_font_line_pitch(void)
{
    return s_body.ready ? (s_body.line_h > 0 ? s_body.line_h + 2 : 13) : 17;
}

int book_font_gap_pitch(void)
{
    return s_body.ready ? 6 : 8;
}

int book_font_max_lines(void)
{
    return s_body.ready ? 12 : 9;
}

int book_font_ascent(void)
{
    return s_body.ready && s_body.ascent > 0 ? s_body.ascent : 14;
}

// ---------------- UI 实例（固定 fusion_pixel_12.bin） ----------------

bool book_font_ui_ready(void)
{
    if (!s_ui.ready && !s_ui.tried) {
        font_load_named(s_ui, kDefaultFont);
    }
    return s_ui.ready;
}

const BookGlyph *book_font_ui_glyph(uint32_t cp)
{
    return font_glyph(s_ui, cp);
}

int book_font_ui_full_w(void)
{
    return s_ui.ready ? (s_ui.px > 0 ? s_ui.px : 12) : 16;
}

int book_font_ui_ascent(void)
{
    return s_ui.ready && s_ui.ascent > 0 ? s_ui.ascent : 9;
}
