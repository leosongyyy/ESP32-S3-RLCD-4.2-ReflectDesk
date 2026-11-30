// 新闻页声明：状态栏 + 标题 + 分类页签 + 左侧新闻列表 + 右侧 TOP 10
// 热度榜 + 状态行 + 操作栏，写进一张 400x300 LVGL canvas。
// 版式逐点复刻 tests/news_preview.png（无图标、5 行信息最大化版），
// 数据来自 news_store（rebang.today 四分类今日前 10 条）。
#pragma once

#include "lvgl.h"

// 建立 canvas 对象树（幂等）。必须在持有 LVGL 锁的 ui_task 里调用。
void build_news_ui();
lv_obj_t *news_root();

// 显示状态（供视图循环与输入任务共享，线程安全）。
bool news_shown();
void news_show();
void news_hide();

// 全量重画（首帧/状态栏变化时）。local 为空时标题右侧不显示日期。
void news_redraw_all(const struct tm *local, int battery_percent);

// 状态栏局刷（分钟变化或电量变化时调用）。
void news_refresh_status_bar(const struct tm *local, int battery_percent);

// 内容区局刷。last_version 传入上次的数据版本号（会被更新为当前版本）；
// 版本变化（后台同步完成）重画全部内容，页签/选中变化只重画页签行 +
// 列表 + 热度榜 + 状态行。返回 true 表示这次真的画了（调用方需要
// lv_refr_now 提交），false 表示无事可画。
bool news_refresh_content(uint32_t *last_version);

// 供输入任务调用的页面操作（改内部状态后由输入任务 notify UI 刷新）。
void news_switch_tab(int delta);       // ◀▶ 切分类页签
void news_move_selection(int delta);   // ▲▼ 浏览条目（含滚动窗口）

// 简介弹窗切换（A 键 / BOOT 单击）：开=显示选中条目的标题+摘要，
// 关=恢复列表。打开时 ▲▼/◀▶ 会先关弹窗再继续导航。
void news_toggle_popup();
bool news_popup_open();

// 走马灯步进（UI 任务每个轮询周期调用）。选中标题超宽时局部刷新滚动一次，
// 返回 true 表示这次真的画了（调用方需要 lv_refr_now 提交）。
bool news_marquee_tick();

// 走马灯是否激活（超宽标题在滚动中）。UI 任务据此缩短轮询等待。
bool news_marquee_active();
