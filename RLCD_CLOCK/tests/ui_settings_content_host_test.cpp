// 验证设置页文案表、数值格式与「提醒时段」三态换算。
#include "ui_settings_content.h"

#include "app_metadata.h"
#include "chime_runtime_state.h"
#include "music_player.h"
#include "offline_mode_state.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

namespace {
// content.cpp 依赖的运行态，这里给出可控替身。
ChimeRuntimeSnapshot g_chime = {true, false, 60, 1};
int g_music_volume = 6;
bool g_offline = false;
const char *g_city = "";
} // namespace

ChimeRuntimeSnapshot chime_runtime_snapshot_load()
{
    return g_chime;
}

MusicPlayerStatus music_player_status()
{
    MusicPlayerStatus st = {};
    st.volume = g_music_volume;
    return st;
}

bool offline_mode_enabled_load()
{
    return g_offline;
}

bool manual_weather_city_snapshot(char *out, size_t out_len)
{
    if (!out || out_len == 0) {
        return false;
    }
    if (!g_city || !g_city[0]) {
        out[0] = '\0';
        return false;
    }
    snprintf(out, out_len, "%s", g_city);
    return true;
}

const char *const APP_VERSION = "v1.2.3";

int main()
{
    static_assert(kSettingsPrimaryCount == 3, "settings must have three groups");
    static_assert(kSettingsItemCount == 4, "standard groups keep four items");
    static_assert(kSettingsItemCountMax == 5, "system group has five items");

    assert(strcmp(settings_primary_en(0), "NETWORK") == 0);
    assert(strcmp(settings_primary_zh(2), "系统") == 0);

    assert(strcmp(settings_item_en(kSettingsPrimaryNetwork, kNetworkSettingsWifiItem), "WiFi") == 0);
    assert(strcmp(settings_item_zh(kSettingsPrimarySound, kSoundSettingsMusicVolumeItem),
                  "音乐音量") == 0);
    assert(strcmp(settings_item_en(kSettingsPrimarySystem, kSystemSettingsFileServiceItem),
                  "FILE") == 0);
    assert(strcmp(settings_item_zh(kSettingsPrimarySystem, kSystemSettingsFileServiceItem),
                  "文件服务") == 0);
    assert(strcmp(settings_item_zh(kSettingsPrimarySystem, kSystemSettingsInfoItem),
                  "关于本机") == 0);

    // 越界索引一律给空串，绘制代码不用自己判断
    assert(settings_item_en(kSettingsPrimaryNetwork, -1)[0] == '\0');
    // 短组第 5 槽留空，系统组第 6 槽越界
    assert(settings_item_zh(kSettingsPrimaryNetwork, kSettingsItemCount)[0] == '\0');
    assert(settings_item_zh(kSettingsPrimarySystem, kSettingsItemCountMax)[0] == '\0');
    assert(settings_item_count(kSettingsPrimaryNetwork) == kSettingsItemCount);
    assert(settings_item_count(kSettingsPrimarySound) == kSettingsItemCount);
    assert(settings_item_count(kSettingsPrimarySystem) == kSettingsItemCountMax);
    assert(settings_item_count(99) == 0);

    char value[kSettingsValueSize] = {};

    g_offline = true;
    settings_item_value(kSettingsPrimaryNetwork, kNetworkSettingsNtpItem, false, value, sizeof(value));
    assert(strcmp(value, "离线") == 0);
    g_offline = false;
    settings_item_value(kSettingsPrimaryNetwork, kNetworkSettingsNtpItem, false, value, sizeof(value));
    assert(strcmp(value, "在线") == 0);

    settings_item_value(kSettingsPrimaryNetwork, kNetworkSettingsWeatherCityItem, false, value, sizeof(value));
    assert(strcmp(value, "自动") == 0);
    g_city = "杭州";
    settings_item_value(kSettingsPrimaryNetwork, kNetworkSettingsWeatherCityItem, false, value, sizeof(value));
    assert(strcmp(value, "杭州") == 0);

    g_chime.volume_percent = 60;
    g_chime.sound_index = 1;
    settings_item_value(kSettingsPrimarySound, kSoundSettingsVolumeItem, false, value, sizeof(value));
    assert(strcmp(value, "60%") == 0);
    settings_item_value(kSettingsPrimarySound, kSoundSettingsToneItem, false, value, sizeof(value));
    assert(strcmp(value, "2") == 0);

    g_music_volume = 7;
    settings_item_value(kSettingsPrimarySound, kSoundSettingsMusicVolumeItem, false, value, sizeof(value));
    assert(strcmp(value, "7") == 0);

    // 手柄连接态由页面从引擎层取来传参，这里只验文案分流
    settings_item_value(kSettingsPrimarySystem, kSystemSettingsGamepadItem, false, value, sizeof(value));
    assert(strcmp(value, "未连接") == 0);
    settings_item_value(kSettingsPrimarySystem, kSystemSettingsGamepadItem, true, value, sizeof(value));
    assert(strcmp(value, "已连接") == 0);

    // 格条：5 格按 20% 一档，10 格按音量原值
    SettingsRowSpec spec = settings_item_row_spec(kSettingsPrimarySound, kSoundSettingsVolumeItem);
    assert(spec.control == SettingsRowControl::kLevelCells);
    assert(spec.cells == 5 && spec.selected == 3);
    spec = settings_item_row_spec(kSettingsPrimarySound, kSoundSettingsMusicVolumeItem);
    assert(spec.cells == 10 && spec.selected == 7);
    spec = settings_item_row_spec(kSettingsPrimarySound, kSoundSettingsToneItem);
    assert(spec.control == SettingsRowControl::kRadios && spec.selected == 1);
    spec = settings_item_row_spec(kSettingsPrimarySystem, kSystemSettingsOfflineItem);
    assert(spec.control == SettingsRowControl::kSwitch);

    // 三态换算：全天必须同时打开整点，否则底层判据不响
    assert(settings_chime_window_from_flags(false, false) == kChimeWindowOff);
    assert(settings_chime_window_from_flags(true, false) == kChimeWindowDaytime);
    assert(settings_chime_window_from_flags(true, true) == kChimeWindowAllDay);

    bool hourly = false;
    bool all_day = false;
    settings_chime_window_to_flags(kChimeWindowAllDay, &hourly, &all_day);
    assert(hourly && all_day);
    settings_chime_window_to_flags(kChimeWindowDaytime, &hourly, &all_day);
    assert(hourly && !all_day);
    settings_chime_window_to_flags(kChimeWindowOff, &hourly, &all_day);
    assert(!hourly && !all_day);

    char foot[kSettingsFootnoteSize] = {};
    settings_group_footnote(kSettingsPrimarySystem, foot, sizeof(foot));
    assert(strstr(foot, "v1.2.3") != nullptr);

    // 声音组摘要不能再说蜂鸣器：这机器只有扬声器
    settings_group_footnote(kSettingsPrimarySound, foot, sizeof(foot));
    assert(strstr(foot, "扬声器") != nullptr);
    assert(strstr(foot, "蜂鸣器") == nullptr);

    // 每行都有功能简介，越界给空串
    for (int g = 0; g < kSettingsPrimaryCount; ++g) {
        for (int i = 0; i < settings_item_count(g); ++i) {
            char hint[kSettingsFootnoteSize] = {};
            settings_item_hint(g, i, hint, sizeof(hint));
            assert(hint[0] != '\0');
        }
    }
    char hint[kSettingsFootnoteSize] = {};
    settings_item_hint(kSettingsPrimarySound, kSoundSettingsToneItem, hint, sizeof(hint));
    assert(strstr(hint, "试听") != nullptr);
    settings_item_hint(kSettingsPrimarySound, -1, hint, sizeof(hint));
    assert(hint[0] == '\0');
    settings_item_hint(kSettingsPrimarySystem, kSettingsItemCountMax, hint, sizeof(hint));
    assert(hint[0] == '\0');
    char hint_file[kSettingsFootnoteSize] = {};
    settings_item_hint(kSettingsPrimarySystem, kSystemSettingsFileServiceItem,
                       hint_file, sizeof(hint_file));
    assert(strstr(hint_file, "TF") != nullptr);

    puts("Settings content host tests passed");
    return 0;
}
