// 声明设置页三类二次确认状态的统一访问接口。
//
// 三项都是「按一下只提示，再按一下才执行」的动作：进出配网、
// 关闭离线模式、清除手动天气城市。恢复出厂已随菜单一起移除。
#pragma once

enum class SettingsConfirmation {
    kSetupPortal,
    kOfflineDisable,
    kWeatherCityClear,
};

bool settings_confirmation_pending(SettingsConfirmation confirmation);
