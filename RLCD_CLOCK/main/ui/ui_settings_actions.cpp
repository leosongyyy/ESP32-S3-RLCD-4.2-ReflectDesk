// 处理设置页网络、声音和系统操作，不承担页面绘制。
#include "ui_settings_actions.h"

#include "active_work_page_state_internal.h"
#include "app_event_group.h"
#include "app_metadata.h"
#include "app_runtime_timing.h"
#include "audio_services.h"
#include "chime_runtime_state.h"
#include "chime_settings.h"
#include "manual_weather_city_state.h"
#include "device_settings_persistence.h"
#include "file_service.h"
#include "music_player.h"
#include "network_config.h"
#include "network_diagnostics.h"
#include "network_diagnostics_state.h"
#include "network_runtime_events.h"
#include "offline_mode_state.h"
#include "setup_portal_control.h"
#include "ui_game_bind.h"
#include "ui_info_page_state_internal.h"
#include "ui_settings_activity_state.h"
#include "ui_settings_confirmation_state_internal.h"
#include "ui_settings_content.h"
#include "ui_settings_feedback.h"
#include "ui_settings_navigation.h"
#include "ui_settings_navigation_state_internal.h"
#include "ui_text_format.h"
#include "work_page_ids.h"

#include <cstdarg>
#include <esp_log.h>
#include <stdio.h>

namespace {
constexpr int kSettingsFeedbackDefaultMs = 2500;
constexpr int kSettingsFeedbackBusyMs = 2000;
constexpr int kSettingsFeedbackInstructionMs = 3500;
constexpr size_t kSettingsFeedbackTextSize = 48;

constexpr const char *kSettingsSaveFailedFeedback = "保存失败";
constexpr const char *kSettingsSyncBusyFeedback = "请等待同步完成";
constexpr const char *kOfflinePageUnavailableFeedback = "当前处于离线模式";
constexpr const char *kManualWeatherCityEditFeedback = "请进入配网页修改";
constexpr const char *kManualWeatherCityClearConfirmFeedback = "再次确认清除";
constexpr const char *kManualWeatherCityAutoFeedback = "已恢复自动定位";
constexpr const char *kManualNtpSyncFeedback = "正在同步时间...";
constexpr const char *kManualWeatherSyncFeedback = "正在同步天气...";
constexpr const char *kSoundVolumeFeedbackFormat = "提示音量 %d%%";
constexpr const char *kMusicVolumeFeedbackFormat = "音乐音量 %d";
constexpr const char *kSoundToneFeedbackFormat = "提示音色 %d";
constexpr const char *kChimeWindowFeedbackFormat = "提醒 %s";
constexpr const char *kOfflineSetupConfirmFeedback = "再次确认进入配网";
constexpr const char *kSetupConfirmFeedback = "再次确认进入配网";
constexpr const char *kSetupStartFailedFeedback = "配网启动失败";
constexpr const char *kSetupStartedFeedback = "配网已启动，连机器热点";
constexpr const char *kFileServiceStartFeedback = "文件服务启动中…";
constexpr const char *kOfflineEnabledFeedback = "离线模式已开启";
constexpr const char *kOfflineDisabledFeedback = "离线模式已关闭";
constexpr const char *kOfflineSetupInstructionFeedback = "请完成配网后关闭";
constexpr const char *kNetworkDiagSyncFeedback = "正在网络检测...";
constexpr const char *kGamepadUnavailableFeedback = "手柄绑定页打不开";

#define MANUAL_WEATHER_CITY_CLEARED_SYNC_LOG "manual weather city cleared, requesting weather sync"
#define MANUAL_NTP_SYNC_REQUESTED_LOG "manual ntp sync requested"
#define MANUAL_WEATHER_SYNC_REQUESTED_LOG "manual weather sync requested"
#define MANUAL_NETWORK_DIAG_REQUESTED_LOG "manual network diagnostics requested"
#define SETTINGS_SETUP_PORTAL_REQUESTED_LOG "setup portal requested from settings"
#define SETTINGS_GAMEPAD_BIND_REQUESTED_LOG "gamepad bind page requested from settings"
#define SYSTEM_INFO_REQUESTED_LOG "system info requested from settings"

void set_formatted_settings_feedback(const char *format, ...)
{
    if (!format) {
        set_settings_feedback(kSettingsSaveFailedFeedback, kSettingsFeedbackDefaultMs);
        return;
    }
    char feedback[kSettingsFeedbackTextSize] = {};
    va_list args;
    va_start(args, format);
    int written = vsnprintf(feedback, sizeof(feedback), format, args);
    va_end(args);
    if (ui_text::format_failed(written, sizeof(feedback))) {
        set_settings_feedback(kSettingsSaveFailedFeedback, kSettingsFeedbackDefaultMs);
        return;
    }
    set_settings_feedback(feedback, kSettingsFeedbackDefaultMs);
}

bool set_chime_setting_or_feedback(const ChimeRuntimeSnapshot &next)
{
    if (set_chime_setting(next)) {
        return true;
    }
    set_settings_feedback(kSettingsSaveFailedFeedback, kSettingsFeedbackDefaultMs);
    return false;
}

void queue_manual_settings_sync(SettingsSyncOp op,
                                const char *feedback,
                                const char *log_message,
                                EventBits_t event_bit)
{
    begin_settings_sync(op, feedback, event_bit);
    ESP_LOGI(TAG, "%s", log_message);
}

void clear_inactive_settings_confirmation(int primary, int selected)
{
    if (!(primary == kSettingsPrimaryNetwork && selected == kNetworkSettingsWifiItem)) {
        settings_confirmation_clear(SettingsConfirmation::kSetupPortal);
    }
    if (!(primary == kSettingsPrimarySystem && selected == kSystemSettingsOfflineItem)) {
        settings_confirmation_clear(SettingsConfirmation::kOfflineDisable);
    }
    if (!(primary == kSettingsPrimaryNetwork && selected == kNetworkSettingsWeatherCityItem)) {
        settings_confirmation_clear(SettingsConfirmation::kWeatherCityClear);
    }
}

// 进配网：离线模式下要关离线，正常模式下直接起热点，两种情况都先要一次确认。
bool start_setup_portal()
{
    if (!request_setup_portal_start()) {
        set_settings_feedback(kSetupStartFailedFeedback, kSettingsFeedbackDefaultMs);
        return false;
    }
    settings_confirmation_clear(SettingsConfirmation::kSetupPortal);
    set_settings_feedback(kSetupStartedFeedback, kSettingsFeedbackInstructionMs);
    return true;
}

void handle_network_settings_action(int selected)
{
    if (selected == kNetworkSettingsWifiItem) {
        if (!settings_confirmation_pending(SettingsConfirmation::kSetupPortal)) {
            settings_confirmation_request(SettingsConfirmation::kSetupPortal);
            set_settings_feedback(kSetupConfirmFeedback, kSettingsTimeoutMs);
            return;
        }
        ESP_LOGI(TAG, "%s", SETTINGS_SETUP_PORTAL_REQUESTED_LOG);
        start_setup_portal();
        return;
    }

    if (selected == kNetworkSettingsWeatherCityItem) {
        if (!manual_weather_city_is_configured()) {
            set_settings_feedback(kManualWeatherCityEditFeedback, kSettingsFeedbackDefaultMs);
            return;
        }
        if (!settings_confirmation_pending(SettingsConfirmation::kWeatherCityClear)) {
            settings_confirmation_request(SettingsConfirmation::kWeatherCityClear);
            set_settings_feedback(kManualWeatherCityClearConfirmFeedback, kSettingsTimeoutMs);
            return;
        }
        if (!clear_manual_weather_city()) {
            set_settings_feedback(kSettingsSaveFailedFeedback, kSettingsFeedbackDefaultMs);
            return;
        }
        settings_confirmation_clear(SettingsConfirmation::kWeatherCityClear);
        if (offline_mode_enabled_load()) {
            set_settings_feedback(kManualWeatherCityAutoFeedback, kSettingsFeedbackDefaultMs);
            return;
        }
        queue_manual_settings_sync(kSettingsSyncWeather,
                                   kManualWeatherSyncFeedback,
                                   MANUAL_WEATHER_CITY_CLEARED_SYNC_LOG,
                                   kManualWeatherSyncBit);
        return;
    }

    if (offline_mode_enabled_load()) {
        set_settings_feedback(kOfflinePageUnavailableFeedback, kSettingsFeedbackDefaultMs);
        return;
    }
    if (selected == kNetworkSettingsNtpItem) {
        queue_manual_settings_sync(kSettingsSyncNtp,
                                   kManualNtpSyncFeedback,
                                   MANUAL_NTP_SYNC_REQUESTED_LOG,
                                   kManualNtpSyncBit);
    } else if (selected == kNetworkSettingsWeatherItem) {
        queue_manual_settings_sync(kSettingsSyncWeather,
                                   kManualWeatherSyncFeedback,
                                   MANUAL_WEATHER_SYNC_REQUESTED_LOG,
                                   kManualWeatherSyncBit);
    }
}

void handle_sound_settings_action(int selected)
{
    if (selected == kSoundSettingsVolumeItem) {
        const ChimeRuntimeSnapshot previous = chime_runtime_snapshot_load();
        ChimeRuntimeSnapshot next = previous;
        next.volume_percent = static_cast<uint8_t>(
            chime_settings::next_volume_percent(previous.volume_percent));
        if (!set_chime_setting_or_feedback(next)) {
            return;
        }
        set_formatted_settings_feedback(kSoundVolumeFeedbackFormat, next.volume_percent);
        request_settings_confirmation_chime();
        return;
    }

    if (selected == kSoundSettingsMusicVolumeItem) {
        const int next = (music_player_status().volume + 1) % 11;
        music_player_set_volume(next);
        set_formatted_settings_feedback(kMusicVolumeFeedbackFormat, next);
        return;
    }

    if (selected == kSoundSettingsToneItem) {
        const ChimeRuntimeSnapshot previous = chime_runtime_snapshot_load();
        ChimeRuntimeSnapshot next = previous;
        next.sound_index = static_cast<uint8_t>(
            (previous.sound_index + 1) % chime_settings::kSoundCount);
        if (!set_chime_setting_or_feedback(next)) {
            return;
        }
        set_formatted_settings_feedback(kSoundToneFeedbackFormat, next.sound_index + 1);
        request_settings_confirmation_chime();
        return;
    }

    if (selected == kSoundSettingsChimeWindowItem) {
        const ChimeRuntimeSnapshot previous = chime_runtime_snapshot_load();
        const SettingsChimeWindow current =
            settings_chime_window_from_flags(previous.hourly_enabled, previous.all_day);
        const SettingsChimeWindow next_window = static_cast<SettingsChimeWindow>(
            (current + 1) % kSettingsChimeWindowCount);
        ChimeRuntimeSnapshot next = previous;
        settings_chime_window_to_flags(next_window, &next.hourly_enabled, &next.all_day);
        if (!set_chime_setting_or_feedback(next)) {
            return;
        }
        const char *text = next_window == kChimeWindowOff ? "关"
                           : next_window == kChimeWindowDaytime ? "7:00-22:00"
                                                                : "全天";
        set_formatted_settings_feedback(kChimeWindowFeedbackFormat, text);
        if (next_window != kChimeWindowOff) {
            request_settings_confirmation_chime();
        }
    }
}

void handle_system_settings_action(int selected, SettingsNavigationSnapshot navigation)
{
    if (selected == kSystemSettingsFileServiceItem) {
        if (offline_mode_enabled_load()) {
            set_settings_feedback(kOfflinePageUnavailableFeedback,
                                  kSettingsFeedbackDefaultMs);
            return;
        }
        // 只置请求标志，真正的 httpd 由网络任务在 WiFi 就绪后拉起。
        // 弹窗显示局域网地址，长按 KEY 退出。
        request_file_service_start();
        set_settings_feedback(kFileServiceStartFeedback,
                              kSettingsFeedbackInstructionMs);
        ESP_LOGI(TAG, "file service requested from settings");
        return;
    }

    if (selected == kSystemSettingsGamepadItem) {
        // 绑定页挂在游戏工作页下面，先切页再打开，否则主菜单独占的帧会挡住它。
        ESP_LOGI(TAG, "%s", SETTINGS_GAMEPAD_BIND_REQUESTED_LOG);
        settings_page_clear();
        reset_settings_navigation_state();
        active_work_page_store(kWorkPageGameBoy);
        game_bind_page_open();
        return;
    }

    if (selected == kSystemSettingsOfflineItem) {
        if (!offline_mode_enabled_load()) {
            if (!set_offline_mode_enabled(true)) {
                set_settings_feedback(kSettingsSaveFailedFeedback, kSettingsFeedbackDefaultMs);
                return;
            }
            settings_confirmation_clear(SettingsConfirmation::kOfflineDisable);
            set_settings_feedback(kOfflineEnabledFeedback, kSettingsFeedbackDefaultMs);
            return;
        }
        if (can_leave_offline_mode_without_setup()) {
            if (!set_offline_mode_enabled(false)) {
                set_settings_feedback(kSettingsSaveFailedFeedback, kSettingsFeedbackDefaultMs);
                return;
            }
            settings_confirmation_clear(SettingsConfirmation::kOfflineDisable);
            set_settings_feedback(kOfflineDisabledFeedback, kSettingsFeedbackDefaultMs);
            return;
        }
        if (!settings_confirmation_pending(SettingsConfirmation::kOfflineDisable)) {
            settings_confirmation_request(SettingsConfirmation::kOfflineDisable);
            set_settings_feedback(kOfflineSetupConfirmFeedback, kSettingsTimeoutMs);
            return;
        }
        if (!request_setup_portal_start()) {
            set_settings_feedback(kSetupStartFailedFeedback, kSettingsFeedbackDefaultMs);
            return;
        }
        settings_confirmation_clear(SettingsConfirmation::kOfflineDisable);
        set_settings_feedback(kOfflineSetupInstructionFeedback, kSettingsFeedbackInstructionMs);
        return;
    }

    if (selected == kSystemSettingsNetworkDiagItem) {
        if (offline_mode_enabled_load()) {
            set_settings_feedback(kOfflineEnabledFeedback, kSettingsFeedbackDefaultMs);
            return;
        }
        ESP_LOGI(TAG, "%s", MANUAL_NETWORK_DIAG_REQUESTED_LOG);
        network_diag_reset();
        settings_page_clear();
        network_diag_page_request();
        navigation.focus_secondary = true;
        navigation.primary_selection = kSettingsPrimarySystem;
        navigation.selection = 0;
        settings_navigation_store(navigation);
        info_page_hold_until_store(0);
        begin_settings_sync(kSettingsSyncNetworkDiag,
                            kNetworkDiagSyncFeedback,
                            kNetworkDiagBit);
        return;
    }

    if (selected == kSystemSettingsInfoItem) {
        settings_page_clear();
        reset_settings_navigation_state();
        info_page_request(xTaskGetTickCount() + pdMS_TO_TICKS(kSettingsTimeoutMs));
        ESP_LOGI(TAG, "%s", SYSTEM_INFO_REQUESTED_LOG);
    }
}
} // namespace

void handle_settings_action()
{
    SettingsNavigationSnapshot navigation = settings_navigation_snapshot();
    int primary = navigation.primary_selection;
    if (primary < 0 || primary >= kSettingsPrimaryCount) {
        primary = kSettingsPrimaryNetwork;
    }
    const int selected = clamp_settings_secondary(primary, navigation.selection);
    if (navigation.primary_selection != primary || navigation.selection != selected) {
        navigation.primary_selection = primary;
        navigation.selection = selected;
        settings_navigation_store(navigation);
    }
    settings_activity_record(xTaskGetTickCount());

    if (!navigation.focus_secondary) {
        // 主栏按一下先进组内第一项，再按才是执行。
        navigation.focus_secondary = true;
        navigation.selection = 0;
        settings_navigation_store(navigation);
        reset_settings_confirmation();
        clear_settings_feedback();
        return;
    }
    if (is_settings_sync_busy()) {
        set_settings_feedback(kSettingsSyncBusyFeedback, kSettingsFeedbackBusyMs);
        return;
    }
    clear_inactive_settings_confirmation(primary, selected);
    if (primary == kSettingsPrimaryNetwork) {
        handle_network_settings_action(selected);
    } else if (primary == kSettingsPrimarySound) {
        handle_sound_settings_action(selected);
    } else if (primary == kSettingsPrimarySystem) {
        handle_system_settings_action(selected, navigation);
    }
}
