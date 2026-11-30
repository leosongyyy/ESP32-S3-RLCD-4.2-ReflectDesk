// 设置页的文案来源：组标题、行标题（英文 + 中文）、行右侧的值、卡片脚注。
//
// 版式在 ui_settings_page.cpp，这里只负责「这一行长什么样」，
// 需要读运行态（音量、离线、手柄、城市）时都在这层补齐，
// 免得绘制代码里散着一堆 load() 调用。
#pragma once

#include "ui_settings_contract.h"

#include <stddef.h>

inline constexpr size_t kSettingsValueSize = 24;
// 脚注一行放得下一句中文简介，UTF-8 三字节一个字，留到 21 字左右。
inline constexpr size_t kSettingsFootnoteSize = 72;

enum class SettingsRowControl {
    kChevron,     // 动作行，按 BOOT 进下一步
    kSwitch,      // 开关行，右侧胶囊
    kLevelCells,  // 等分格条（音量）
    kRadios,      // 圆点单选（音色）
};

struct SettingsRowSpec {
    SettingsRowControl control;
    unsigned char cells;   // 格条：总格数；单选：选项数；其余忽略
    int selected;          // 格条：已填格数；单选：选中序号；其余忽略
};

const char *settings_primary_en(int primary);
const char *settings_primary_zh(int primary);

// 每组实际项数（网络 4、声音 4、系统 5）。所有逐行遍历的唯一真源。
int settings_item_count(int primary);

const char *settings_item_en(int primary, int index);
const char *settings_item_zh(int primary, int index);

// 行右侧的值。空的就写空串（绘制代码会跳过）。
// pad_connected 由页面从引擎层取（上层只能走 engine_api），
// 这里只收结果，免得文案模块被拉进游戏子头。
void settings_item_value(int primary, int index, bool pad_connected,
                         char *out, size_t bytes);

// 行右端的控件形态与当前取值。
SettingsRowSpec settings_item_row_spec(int primary, int index);

// 卡片脚注。反馈信息活着时由页面优先显示反馈，这里给的是静态摘要。
void settings_group_footnote(int primary, char *out, size_t bytes);

// 单行功能简介：光标停在哪一行就显示哪一句。
// 页面按「反馈 > 行简介 > 组摘要」的顺序取文案。
void settings_item_hint(int primary, int index, char *out, size_t bytes);

// 三态提醒时段与底层两个布尔量的换算，写入侧也用这一对。
SettingsChimeWindow settings_chime_window_from_flags(bool hourly_enabled,
                                                     bool all_day);
void settings_chime_window_to_flags(SettingsChimeWindow window,
                                    bool *hourly_enabled,
                                    bool *all_day);
