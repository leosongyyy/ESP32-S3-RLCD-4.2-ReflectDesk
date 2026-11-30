// 游戏页底栏用的「上次游玩 / 累计时长」持久化。
//
// 存在 NVS 的 gameboy 命名空间里，和选中项、音量同一处：
//   last_epoch  上次开始游玩的时间戳（秒，本地时区由显示侧换算）
//   total_sec   累计游玩秒数（跨 ROM 求和，只关心里程碑式的总量）
//   last_rom    上次玩的是哪个 ROM 文件（名字自描述，和 rom_name_v1 同思路）
//
// 只在一局开始/结束时各写一次 NVS，游玩过程中不碰 flash：
// 掉电丢掉的是最后这一局，代价可接受。
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool valid;              // 是否已有记录
    int64_t last_epoch;      // 上次开始游玩的时间戳，0 = 未知（RTC 没对上）
    uint32_t total_seconds;  // 累计游玩秒数
    char last_rom[96];       // 上次游玩的 ROM 文件名，可能为空
} GameHistorySnapshot;

// 读一次快照（首次从 NVS 载入，之后走内存缓存）。
void game_history_load(GameHistorySnapshot *out);

// 一局开始：记下「上次游玩」的时间与 ROM。
void game_history_note_start(const char *rom_name, int64_t epoch);

// 一局结束：把这一局的秒数累加进 total_seconds 与今日累计并落盘。
// seconds 为 0 时不写 flash（暂停后立刻退出这类短会话不值得擦一次）。
void game_history_note_stop(uint32_t seconds);

// 今日游玩秒数（本地日期，跨天归零）。主菜单游戏卡的「今日游玩Nmin」用它。
// 只在退出游戏时结算，所以玩的过程中数字不会涨；跨天的那一局整局算在
// 结束当天（秒数不带时间戳，拆不开），误差不超过一局时长。
uint32_t game_history_today_seconds(void);

#ifdef __cplusplus
}
#endif
