// 音频文件元数据解析：MP3(ID3v2/ID3v1)、M4A(MP4 atom)、AAC(ADTS)、WAV。
// 纯 C++ 实现，不依赖 ESP-IDF，方便主机侧跑测试用例。
// 中文标签常见两种编码：ID3v2 的 UTF-16（主流）、老文件的 GBK（ID3v1 或 enc=0）。
// 这里统一转成 UTF-8 再交给界面，GBK 走内置 GB2312 映射表。
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>

enum MusicMetaFormat {
    MUSIC_META_MP3 = 0,
    MUSIC_META_M4A,
    MUSIC_META_AAC,
    MUSIC_META_WAV,
};

struct MusicMeta {
    char title[96];
    char artist[64];
    char album[64];
    uint32_t duration_ms;
};

// 大缓冲（M4A 的 moov、ID3v2 标签）走调用方注入的分配器，设备端用 PSRAM。传 nullptr 恢复默认。
void music_meta_set_allocator(void *(*alloc)(size_t), void (*release)(void *));

// 解析元数据。f 以 "rb" 打开，函数内部会 seek，返回时游标位置无保证。
// 读到任何字段返回 true；读不到时 out 里的字段保持为空、时长为 0。
bool music_meta_parse(FILE *f, long file_size, int fmt, MusicMeta *out);

// GBK(GB2312) 转 UTF-8。返回写入字节数（不含结尾 0），dst 始终以 0 结尾。
size_t gbk_to_utf8(const uint8_t *src, size_t len, char *dst, size_t cap);
