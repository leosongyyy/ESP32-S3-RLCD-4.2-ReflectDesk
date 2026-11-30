// 设置页的文案与行状态，版式无关。
#include "ui_settings_content.h"

#include "app_metadata.h"
#include "chime_runtime_state.h"
#include "manual_weather_city_state.h"
#include "music_player.h"
#include "offline_mode_state.h"
#include "ui_text_format.h"

#include <stdio.h>

namespace {
// 组标题：英文在上、中文在下，和左侧标签列同一套叫法。
constexpr const char *kPrimaryEn[kSettingsPrimaryCount] = {
    "NETWORK", "SOUND", "SYSTEM"};
constexpr const char *kPrimaryZh[kSettingsPrimaryCount] = {
    "网络", "声音", "系统"};

// 行标题。英文走 12px 常规字重，中文紧跟其后，一律不加粗。
// 数组开满 5 槽，短组尾部留空串，遍历以 settings_item_count() 为准。
constexpr const char *kNetworkEn[kSettingsItemCountMax] = {
    "WiFi", "SYNC", "WEATHER", "CITY", ""};
constexpr const char *kNetworkZh[kSettingsItemCountMax] = {
    "配网", "同步时间", "同步天气", "天气城市", ""};

constexpr const char *kSoundEn[kSettingsItemCountMax] = {
    "VOLUME", "MUSIC", "TONE", "CHIME", ""};
constexpr const char *kSoundZh[kSettingsItemCountMax] = {
    "提示音量", "音乐音量", "提示音色", "提醒时段", ""};

constexpr const char *kSystemEn[kSettingsItemCountMax] = {
    "FILE", "GAMEPAD", "OFFLINE", "DIAGNOSE", "ABOUT"};
constexpr const char *kSystemZh[kSettingsItemCountMax] = {
    "文件服务", "蓝牙手柄", "离线模式", "网络检测", "关于本机"};

constexpr const char *kChimeWindowText[kSettingsChimeWindowCount] = {
    "关", "7:00-22:00", "全天"};

constexpr const char *kOfflineOn = "开";
constexpr const char *kOfflineOff = "关";
constexpr const char *kGamepadReady = "已连接";
constexpr const char *kGamepadIdle = "未连接";
constexpr const char *kCityAuto = "自动";

constexpr const char *kNetworkFootnote = "WiFi 与密码在第一项里改";
// 这机器没有蜂鸣器，提示音和音乐都从同一只喇叭出来，
// 原来说「提示音走蜂鸣器」是错的。
constexpr const char *kSoundFootnote = "提示音与音乐都走扬声器";

// 每行的功能简介，光标停在该行时显示在卡片脚注上。
// 一行放得下的长度（卡片内宽 244px，12px 中文约 18 个字）。
constexpr const char *kNetworkHint[kSettingsItemCountMax] = {
    "手机连热点填 WiFi 密码",
    "用网络校准系统时间",
    "立刻拉一次天气数据",
    "不填则按所在位置自动选",
    "",
};
constexpr const char *kSoundHint[kSettingsItemCountMax] = {
    "整点与番茄钟提示的响度",
    "背景音乐单独调节",
    "四种提示音，按 A 试听",
    "整点提醒的响铃时段",
    "",
};
constexpr const char *kSystemHint[kSettingsItemCountMax] = {
    "浏览器管理 TF 卡内容",
    "配对后当方向键与 A B 用",
    "断网只留时钟与传感器",
    "查 WiFi 与服务器连通性",
    "固件版本与运行信息",
};
} // namespace

int settings_item_count(int primary)
{
    switch (primary) {
    case kSettingsPrimaryNetwork:
    case kSettingsPrimarySound:
        return kSettingsItemCount;
    case kSettingsPrimarySystem:
        return kSettingsItemCountMax;
    default:
        return 0;
    }
}

SettingsChimeWindow settings_chime_window_from_flags(bool hourly_enabled,
                                                     bool all_day)
{
    if (all_day) {
        return kChimeWindowAllDay;
    }
    return hourly_enabled ? kChimeWindowDaytime : kChimeWindowOff;
}

void settings_chime_window_to_flags(SettingsChimeWindow window,
                                    bool *hourly_enabled,
                                    bool *all_day)
{
    // 全天必须同时打开整点开关：底层判据是「hourly_enabled && all_day」，
    // 只置 all_day 不会响。
    const bool enabled = window != kChimeWindowOff;
    if (hourly_enabled) {
        *hourly_enabled = enabled;
    }
    if (all_day) {
        *all_day = window == kChimeWindowAllDay;
    }
}

const char *settings_primary_en(int primary)
{
    return (primary >= 0 && primary < kSettingsPrimaryCount)
               ? kPrimaryEn[primary]
               : "";
}

const char *settings_primary_zh(int primary)
{
    return (primary >= 0 && primary < kSettingsPrimaryCount)
               ? kPrimaryZh[primary]
               : "";
}

const char *settings_item_en(int primary, int index)
{
    if (index < 0 || index >= settings_item_count(primary)) {
        return "";
    }
    switch (primary) {
    case kSettingsPrimaryNetwork:
        return kNetworkEn[index];
    case kSettingsPrimarySound:
        return kSoundEn[index];
    case kSettingsPrimarySystem:
        return kSystemEn[index];
    default:
        return "";
    }
}

const char *settings_item_zh(int primary, int index)
{
    if (index < 0 || index >= settings_item_count(primary)) {
        return "";
    }
    switch (primary) {
    case kSettingsPrimaryNetwork:
        return kNetworkZh[index];
    case kSettingsPrimarySound:
        return kSoundZh[index];
    case kSettingsPrimarySystem:
        return kSystemZh[index];
    default:
        return "";
    }
}

void settings_item_value(int primary, int index, bool pad_connected,
                         char *out, size_t bytes)
{
    if (!out || bytes == 0) {
        return;
    }
    out[0] = '\0';
    if (index < 0 || index >= settings_item_count(primary)) {
        return;
    }

    if (primary == kSettingsPrimaryNetwork) {
        if (index == kNetworkSettingsNtpItem || index == kNetworkSettingsWeatherItem) {
            ui_text::copy(out, bytes,
                          offline_mode_enabled_load() ? "离线" : "在线");
        } else if (index == kNetworkSettingsWeatherCityItem) {
            char city[kManualWeatherCityLen] = {};
            if (manual_weather_city_snapshot(city, sizeof(city))) {
                ui_text::copy(out, bytes, city);
            } else {
                ui_text::copy(out, bytes, kCityAuto);
            }
        }
        return;
    }

    if (primary == kSettingsPrimarySound) {
        const ChimeRuntimeSnapshot chime = chime_runtime_snapshot_load();
        if (index == kSoundSettingsVolumeItem) {
            snprintf(out, bytes, "%d%%", static_cast<int>(chime.volume_percent));
        } else if (index == kSoundSettingsMusicVolumeItem) {
            snprintf(out, bytes, "%d", music_player_status().volume);
        } else if (index == kSoundSettingsToneItem) {
            snprintf(out, bytes, "%d", static_cast<int>(chime.sound_index) + 1);
        } else if (index == kSoundSettingsChimeWindowItem) {
            const SettingsChimeWindow window =
                settings_chime_window_from_flags(chime.hourly_enabled, chime.all_day);
            ui_text::copy(out, bytes, kChimeWindowText[window]);
        }
        return;
    }

    if (primary == kSettingsPrimarySystem) {
        if (index == kSystemSettingsGamepadItem) {
            ui_text::copy(out, bytes, pad_connected ? kGamepadReady : kGamepadIdle);
        } else if (index == kSystemSettingsOfflineItem) {
            ui_text::copy(out, bytes,
                          offline_mode_enabled_load() ? kOfflineOn : kOfflineOff);
        } else if (index == kSystemSettingsInfoItem) {
            ui_text::copy(out, bytes, APP_VERSION ? APP_VERSION : "");
        }
    }
}

SettingsRowSpec settings_item_row_spec(int primary, int index)
{
    SettingsRowSpec spec = {SettingsRowControl::kChevron, 0, 0};
    if (primary == kSettingsPrimarySound) {
        const ChimeRuntimeSnapshot chime = chime_runtime_snapshot_load();
        if (index == kSoundSettingsVolumeItem) {
            spec.control = SettingsRowControl::kLevelCells;
            spec.cells = 5;
            spec.selected = static_cast<int>(chime.volume_percent) / 20;
        } else if (index == kSoundSettingsMusicVolumeItem) {
            spec.control = SettingsRowControl::kLevelCells;
            spec.cells = 10;
            spec.selected = music_player_status().volume;
        } else if (index == kSoundSettingsToneItem) {
            spec.control = SettingsRowControl::kRadios;
            spec.cells = 4;
            spec.selected = static_cast<int>(chime.sound_index);
        }
    } else if (primary == kSettingsPrimarySystem &&
               index == kSystemSettingsOfflineItem) {
        spec.control = SettingsRowControl::kSwitch;
        spec.selected = offline_mode_enabled_load() ? 1 : 0;
    }
    return spec;
}

void settings_group_footnote(int primary, char *out, size_t bytes)
{
    if (!out || bytes == 0) {
        return;
    }
    out[0] = '\0';
    switch (primary) {
    case kSettingsPrimaryNetwork:
        ui_text::copy(out, bytes, kNetworkFootnote);
        break;
    case kSettingsPrimarySound:
        ui_text::copy(out, bytes, kSoundFootnote);
        break;
    case kSettingsPrimarySystem:
        snprintf(out, bytes, "固件 %s", APP_VERSION ? APP_VERSION : "");
        break;
    default:
        break;
    }
}

void settings_item_hint(int primary, int index, char *out, size_t bytes)
{
    if (!out || bytes == 0) {
        return;
    }
    out[0] = '\0';
    if (index < 0 || index >= settings_item_count(primary)) {
        return;
    }
    switch (primary) {
    case kSettingsPrimaryNetwork:
        ui_text::copy(out, bytes, kNetworkHint[index]);
        break;
    case kSettingsPrimarySound:
        ui_text::copy(out, bytes, kSoundHint[index]);
        break;
    case kSettingsPrimarySystem:
        ui_text::copy(out, bytes, kSystemHint[index]);
        break;
    default:
        break;
    }
}
