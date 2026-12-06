// AI 状态页声明：状态栏 + 标题 + Agent 身份 + 工作状态 + 会话 +
// 连接状态 + 底部按键栏，全部画进一张 400x300 LVGL canvas。
// 版式按 tests/ai_preview_a.py 的 A 版，数据来自 ai_status_store。
#pragma once

#include "lvgl.h"

// 建立 canvas 对象树（幂等）。必须在持有 LVGL 锁的 ui_task 里调用。
void build_ai_ui();
lv_obj_t *ai_root();

// 显示状态（供视图循环与输入任务共享，线程安全）。
bool ai_shown();
void ai_show();
void ai_hide();

// 全量重画（首帧）。
void ai_redraw_all(const struct tm *local, int battery_percent);

// 状态栏局刷（分钟或电量变化时调用）。
void ai_refresh_status_bar(const struct tm *local, int battery_percent);

// 内容区局刷。last_version 传入上次数据版本（会被更新为当前版本）；
// 版本变化时重画 y=35..280 的内容区。返回 true 表示调用方需 lv_refr_now。
bool ai_refresh_content(uint32_t *last_version);

// AI 页视图切换（AI 页 KEY 单击）：LAN 消息视图 <-> PC 状态视图。
// 默认（未被手动切换过）跟随内容：有 LAN 快照就显示 LAN 视图。手动切换后
// 以用户选择为准，新到的快照不会把画面拉回另一视图。返回 true 表示切换后
// 停在 LAN 视图（此时若无快照会画占位提示）。可在输入任务里直接调用。
bool ai_toggle_view();
