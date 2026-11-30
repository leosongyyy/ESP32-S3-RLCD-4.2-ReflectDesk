// 音乐数据层：扫描 TF 卡 /sdcard/music 下的音频文件，维护歌单与当前曲目信息。
// 支持格式：mp3 / m4a / aac / wav（与 esp_audio_simple_dec 注册的类型对应）。
// 歌单放 PSRAM，避免占用本就紧张的 internal RAM。
#pragma once

#include <cstdint>

// 单首曲目信息。path 是完整路径，title/artist/album 是 UTF-8 显示文本。
struct MusicTrack {
    char path[256];
    char title[96];
    char artist[64];
    char album[64];
    uint32_t duration_ms;   // 从文件头解析的时长，0 表示未知
    uint32_t file_size;
    int format;             // MusicFormat：按文件头嗅探，扩展名只作兜底
};

// 挂载 TF 卡并扫描 /sdcard/music，按文件名排序。幂等。
// 返回曲目数量，0 表示目录为空或扫描失败（可用 music_store_diag() 看原因）。
int music_store_scan();

// 歌单访问。index 越界返回 nullptr。
int music_store_count();
const MusicTrack *music_store_track(int index);

// 状态
bool music_store_ready();
const char *music_store_diag();

// 按扩展名返回 simple decoder 能处理的类型标识，供播放层选解码器。
// 返回 0 表示不支持。
enum MusicFormat {
    MUSIC_FMT_NONE = 0,
    MUSIC_FMT_MP3,
    MUSIC_FMT_M4A,
    MUSIC_FMT_AAC,
    MUSIC_FMT_WAV,
};
MusicFormat music_track_format(const MusicTrack *track);
