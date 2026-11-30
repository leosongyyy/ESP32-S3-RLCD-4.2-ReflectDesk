// 设置页的菜单结构：3 组 × 4 项，以及各组内的项编号。
//
// 2026-11-29 定版：去掉「显示」整组、闹钟、页面顺序、页面开关、恢复出厂、
// 更新一言；新增 WiFi 配网、音乐音量、蓝牙手柄，整点/全天提醒合并成三态。
#pragma once

inline constexpr int kSettingsPrimaryCount = 3;
// 网络组与声音组是标准 4 项；系统组多了「文件服务」是 5 项。
// 所有数组与绘制缓冲一律开到 kSettingsItemCountMax，逐组遍历用
// settings_item_count()（在 ui_settings_content.h）。
inline constexpr int kSettingsItemCount = 4;
inline constexpr int kSettingsItemCountMax = 5;

enum SettingsPrimaryMenu {
    kSettingsPrimaryNetwork = 0,
    kSettingsPrimarySound = 1,
    kSettingsPrimarySystem = 2,
};

enum NetworkSettingsItem {
    kNetworkSettingsWifiItem = 0,
    kNetworkSettingsNtpItem = 1,
    kNetworkSettingsWeatherItem = 2,
    kNetworkSettingsWeatherCityItem = 3,
};

enum SoundSettingsItem {
    kSoundSettingsVolumeItem = 0,
    kSoundSettingsMusicVolumeItem = 1,
    kSoundSettingsToneItem = 2,
    kSoundSettingsChimeWindowItem = 3,
};

enum SystemSettingsItem {
    kSystemSettingsFileServiceItem = 0,
    kSystemSettingsGamepadItem = 1,
    kSystemSettingsOfflineItem = 2,
    kSystemSettingsNetworkDiagItem = 3,
    kSystemSettingsInfoItem = 4,
};

// 提醒时段三态。原先是「整点提醒」+「全天提醒」两个独立开关，
// 同时打开时全天覆盖整点，语义重复，合并成一个三态循环。
enum SettingsChimeWindow {
    kChimeWindowOff = 0,
    kChimeWindowDaytime = 1,
    kChimeWindowAllDay = 2,
};

inline constexpr int kSettingsChimeWindowCount = 3;

// 设置页能触发的静默同步动作。kSettingsSyncSaying 保留编号：
// 一言的网络管道仍在运行，只是菜单里不再有入口。
enum SettingsSyncOp {
    kSettingsSyncNone = 0,
    kSettingsSyncNtp = 1,
    kSettingsSyncWeather = 2,
    kSettingsSyncSaying = 3,
    kSettingsSyncNetworkDiag = 4,
};

static_assert(kSettingsPrimarySystem + 1 == kSettingsPrimaryCount,
              "settings primary count must match the final menu id");
static_assert(kNetworkSettingsWeatherCityItem + 1 == kSettingsItemCount,
              "network group must keep four items");
static_assert(kSoundSettingsChimeWindowItem + 1 == kSettingsItemCount,
              "sound group must keep four items");
static_assert(kSystemSettingsInfoItem + 1 == kSettingsItemCountMax,
              "system group must keep five items");
static_assert(kSettingsItemCountMax <= 8,
              "settings group size must stay within one card");
