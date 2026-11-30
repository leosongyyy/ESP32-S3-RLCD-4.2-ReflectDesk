// 音乐页（静态展示）：状态栏 + 标题 + 封面 + 曲目信息 + 音量 + 进度 +
// 5 个播放控制键 + NEXT UP + 操作栏。版式逐点复刻 tests/music_preview.png，
// 写进一张 400x300 LVGL canvas。本页目前只展示，不接播放功能。
// 用户的音乐文件放在 TF 卡 /sdcard/music，接播放功能时从该目录扫描。
#pragma once

#include "lvgl.h"

// 建立 canvas 对象树（幂等）。必须在持有 LVGL 锁的 ui_task 里调用。
void build_music_ui();
lv_obj_t *music_root();

// 显示状态（供视图循环与输入任务共享，线程安全）。
bool music_shown();
void music_show();
void music_hide();

// 全量重画（首帧/状态栏变化时）。local 为空用预览占位时间。
void music_redraw_all(const struct tm *local, int battery_percent);

// 状态栏局刷（分钟变化或电量变化时调用）。
void music_refresh_status_bar(const struct tm *local, int battery_percent);

// 播放动态区局刷（曲目/进度/音量/控制状态变化时调用）。
// 传入上一次看到的 version，若未变化则不重绘，返回当前 version。
uint32_t music_refresh_player(uint32_t last_version);

// 进入音乐页时扫描歌单并初始化播放器。返回曲目数。
int music_prepare_playlist();
