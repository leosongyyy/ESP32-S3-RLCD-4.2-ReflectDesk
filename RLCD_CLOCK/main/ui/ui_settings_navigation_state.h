// 声明设置页导航状态的单原子完整快照。
//
// 2026-11-29 起只剩「三组主菜单 + 组内四项」两层，
// 页面开关 / 页面顺序两个子模式随「显示」组一起删掉了。
#pragma once

struct SettingsNavigationSnapshot {
    bool focus_secondary = false;
    int primary_selection = 0;
    int selection = 0;
};

SettingsNavigationSnapshot settings_navigation_snapshot();
