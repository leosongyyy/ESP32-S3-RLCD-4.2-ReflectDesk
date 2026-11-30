// LRC 歌词：读取与音频文件同名的 .lrc（扩展名替换），按 [mm:ss.xx] 时间戳
// 建立逐句索引，供音乐页歌词区按播放进度局刷。
// 数据全部放 PSRAM；同一首歌重复载入幂等，换歌由 UI 触发重载。
#pragma once

#include <cstdint>

// 载入与 audio_path 同名的 .lrc。audio_path 为空/无扩展名/.lrc 不存在时
// 载入失败并清空当前歌词（返回 false）。同一路径已载入时幂等返回 true。
bool music_lrc_load_for_track(const char *audio_path);

// 释放歌词（换歌/退出时无需显式调用，载入新歌会自动覆盖）。
void music_lrc_unload();

// 是否有已载入的歌词。
bool music_lrc_ready();

// 歌词总行数。
int music_lrc_count();

// 播放位置对应的当前行号（时间戳 <= position_ms 的最后一行）。
// 无歌词或位置早于第一句时返回 -1。
int music_lrc_index_at(uint32_t position_ms);

// 行文本（UTF-8，已去掉时间戳）。index 越界返回 nullptr。
const char *music_lrc_line(int index);
