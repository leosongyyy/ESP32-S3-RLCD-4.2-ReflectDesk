// 音乐播放引擎：基于 esp_audio_simple_dec 解码 TF 卡音频，经 CodecPort 写 I2S 播放。
// 独立任务边解码边播放，UI 只读状态快照，不阻塞。
// 按需注册 mp3/aac/m4a/wav 四种解码器，避免全量注册挤爆应用分区。
#pragma once

#include <cstdint>

enum MusicPlayState {
    MUSIC_STOPPED = 0,
    MUSIC_PLAYING = 1,
    MUSIC_PAUSED = 2,
};

enum MusicLoopMode {
    MUSIC_LOOP_OFF = 0,   // 播完整张表停止
    MUSIC_LOOP_ALL = 1,   // 列表循环
    MUSIC_LOOP_ONE = 2,   // 单曲循环
};

// 状态快照，供 UI 读取。version 每次变化 +1，UI 据此判断要不要重绘动态区。
struct MusicPlayerStatus {
    MusicPlayState state;
    int current;          // 当前曲目下标，-1 表示无
    int count;            // 歌单数量
    MusicLoopMode loop;
    bool shuffle;
    int volume;           // 0-10
    uint32_t position_ms;
    uint32_t duration_ms;
    char title[96];
    char artist[64];
    char album[64];
    uint32_t version;
};

enum MusicCommand {
    MUSIC_CMD_TOGGLE_PLAY = 0,  // 播放/暂停切换
    MUSIC_CMD_PLAY,             // 从当前曲目开始播放
    MUSIC_CMD_NEXT,
    MUSIC_CMD_PREV,
    MUSIC_CMD_STOP,
    MUSIC_CMD_LOOP,             // 循环模式轮换 off->all->one
    MUSIC_CMD_SHUFFLE,          // 随机开关
    MUSIC_CMD_VOL_UP,
    MUSIC_CMD_VOL_DOWN,
};

// 初始化解码器注册（幂等）并创建常驻播放任务。返回 true 表示任务就绪。
bool music_player_init();

// 发送控制命令（非阻塞，从 UI/输入任务调用）。
bool music_player_command(MusicCommand cmd);

// 直接设定播放音量（0-10），越界自动夹紧。
// 正在播放时下一个解码轮次生效，没在播就只更新状态与 NVS，下次播放用新音量。
void music_player_set_volume(int volume);

// 读取线程安全的状态快照。
MusicPlayerStatus music_player_status();

// 播放任务是否在运行。
bool music_player_active();

// 播放会话是否占着音频资源（播放中或暂停中都算）。
// 后台播放时歌单不能重扫，UI 用它判断要不要重新扫描 TF 卡。
bool music_player_session_active();

// 让出音频通道：停止当前会话并等 codec / 电源锁 / 播放门真正释放。
// 闹钟、整点报时、游戏这些更高优先级的音源在抢播放门前先调它，
// 否则后台音乐会把它们静音。原本就没在放时立即返回 true。
bool music_player_yield_audio(uint32_t timeout_ms);
