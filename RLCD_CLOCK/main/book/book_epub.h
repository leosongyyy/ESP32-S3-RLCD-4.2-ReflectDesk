// epub 纯文字提取：解析 epub（zip 容器），按 OPF spine 顺序取出 XHTML 正文，
// 剥掉所有标签、脚本、样式与图片，只留下 UTF-8 纯文本，交给阅读数据层排版分页。
//
// 本模块不显示图片，也不产生图片的替代文字，符合电子纸设备只做文字的定位。
//
// 解压通过回调注入：设备端传 ROM 的 tinfl，主机测试传 zlib，逻辑层不依赖 IDF。
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace book_epub {

// raw deflate 解压回调。out_cap 必须足够容纳解压结果；成功返回写入字节数，
// 失败返回 0。ctx 由调用方透传。method=0（stored）时不会调用它。
using InflateFn = size_t (*)(void *out, size_t out_cap,
                             const void *in, size_t in_len, void *ctx);

struct ExtractResult {
    char *text = nullptr;   // 调用方负责释放，用传入的 free_fn
    size_t len = 0;         // 不含结尾 NUL
};

struct Alloc {
    void *(*malloc_fn)(size_t) = nullptr;   // 设备端传 PSRAM 分配器
    void (*free_fn)(void *) = nullptr;
    InflateFn inflate = nullptr;            // 可为 nullptr（此时仅支持 stored）
    void *inflate_ctx = nullptr;
    size_t max_text = 0;                    // 输出上限（字节），0 表示不限制
};

// 从 path 指向的 epub 提取纯文本。成功 text 非空、返回 true；失败在 diag 写原因。
// 无论成败，text 都由 Alloc::malloc_fn 分配，用完由 Alloc::free_fn 释放。
bool extract(const char *path, const Alloc &alloc,
             ExtractResult *out, char *diag, size_t diag_cap);

// 主机测试与设备共用的 XHTML→纯文本核心逻辑（输入 UTF-8 XHTML，输出追加到 buf）。
// append_line 回调按行输出结果，便于两层解耦。产出的每行不含换行符。
bool xhtml_to_text(const char *html, size_t len,
                   void (*append_line)(const char *line, size_t len, void *ctx),
                   void *ctx);

} // namespace book_epub
