// 维护设置页 KEY 导航、返回状态和二次确认清理逻辑。
#include "ui_settings_navigation.h"

#include "app_tick_time.h"
#include "file_service.h"
#include "ui_main_menu.h"
#include "ui_settings_content.h"
#include "wifi_portal_state.h"
#include "ui_settings_activity_state.h"
#include "ui_settings_confirmation_state_internal.h"
#include "ui_settings_feedback.h"
#include "ui_settings_navigation_state_internal.h"
#include "ui_task_notify.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <atomic>

namespace {
// 从组内退回主栏后，长按要再等一会儿才允许退出整页：
// 用户连按两下长按时，第一下收组、第二下就整页退出了，很容易误退。
std::atomic<TickType_t> s_settings_primary_exit_block_until{0};
constexpr uint32_t kSettingsPrimaryExitBlockMs = 800;

constexpr int clamp_selection_to_count(int selected, int count)
{
    return count > 0 && selected >= 0 && selected < count ? selected : 0;
}

static_assert(kSettingsPrimaryExitBlockMs > 0,
              "settings primary exit block duration must be positive");
static_assert(kSettingsPrimaryCount <= 256 && kSettingsItemCount <= 256,
              "settings navigation selections must fit in the atomic snapshot fields");
} // namespace

int settings_secondary_count(int primary)
{
    // 每组项数的唯一真源在文案层；系统组 5 项，其余 4 项。
    return settings_item_count(primary);
}

void reset_settings_confirmation()
{
    settings_confirmation_clear_all();
}

void reset_settings_navigation_state()
{
    SettingsNavigationSnapshot navigation = settings_navigation_snapshot();
    navigation.focus_secondary = false;
    settings_navigation_store(navigation);
    s_settings_primary_exit_block_until.store(0, std::memory_order_relaxed);
    reset_settings_confirmation();
}

void enter_settings_primary_navigation()
{
    SettingsNavigationSnapshot navigation;
    navigation.primary_selection = kSettingsPrimaryNetwork;
    settings_navigation_store(navigation);
    s_settings_primary_exit_block_until.store(0, std::memory_order_relaxed);
}

void enter_settings_system_item_navigation(int selection)
{
    const int selected = clamp_settings_secondary(kSettingsPrimarySystem, selection);
    SettingsNavigationSnapshot navigation;
    navigation.focus_secondary = true;
    navigation.primary_selection = kSettingsPrimarySystem;
    navigation.selection = selected;
    settings_navigation_store(navigation);
}

int clamp_settings_primary(int primary)
{
    if (primary < 0 || primary >= kSettingsPrimaryCount) {
        return kSettingsPrimaryNetwork;
    }
    return primary;
}

int clamp_settings_secondary(int primary, int selected)
{
    return clamp_selection_to_count(selected, settings_secondary_count(primary));
}

void handle_settings_key_short()
{
    // 服务弹窗（配网 / 文件服务）盖在设置页上时按键一律不作数：
    // 屏幕看不到，放行就会在背后悄悄改掉设置项。
    if (setup_portal_active_load() || file_service_engaged_load()) {
        return;
    }
    settings_activity_record(xTaskGetTickCount());
    SettingsNavigationSnapshot navigation = settings_navigation_snapshot();
    int primary = clamp_settings_primary(navigation.primary_selection);
    if (!navigation.focus_secondary) {
        // 光标还在左栏时，第一次按 KEY 落到当前组第一项。
        navigation.focus_secondary = true;
        navigation.selection = 0;
    } else {
        // 条目之间连续走，走到本组最后一项就进下一组第一项，
        // 最后一组走完回到第一组，整页是一个循环。
        int selected =
            clamp_settings_secondary(primary, navigation.selection) + 1;
        if (selected >= settings_secondary_count(primary)) {
            selected = 0;
            primary = (primary + 1) % kSettingsPrimaryCount;
        }
        navigation.primary_selection = primary;
        navigation.selection = selected;
    }
    settings_navigation_store(navigation);
    reset_settings_confirmation();
    clear_settings_feedback();
    notify_ui_task();
}

void handle_settings_key_long()
{
    if (setup_portal_active_load() || file_service_engaged_load()) {
        return;
    }
    settings_activity_record(xTaskGetTickCount());
    SettingsNavigationSnapshot navigation = settings_navigation_snapshot();
    navigation.primary_selection =
        clamp_settings_primary(navigation.primary_selection);

    if (navigation.focus_secondary) {
        navigation.focus_secondary = false;
        navigation.selection = 0;
        settings_navigation_store(navigation);
        s_settings_primary_exit_block_until.store(
            xTaskGetTickCount() + pdMS_TO_TICKS(kSettingsPrimaryExitBlockMs),
            std::memory_order_relaxed);
        reset_settings_confirmation();
        clear_settings_feedback();
        notify_ui_task();
        return;
    }

    const TickType_t now = xTaskGetTickCount();
    const TickType_t exit_block_until =
        s_settings_primary_exit_block_until.load(std::memory_order_relaxed);
    if (exit_block_until != 0 && app_tick_deadline_pending(now, exit_block_until)) {
        settings_activity_record(now);
        notify_ui_task();
        return;
    }
    s_settings_primary_exit_block_until.store(0, std::memory_order_relaxed);
    settings_page_clear();
    // 设置只能从主菜单进，退出就该回主菜单。只清请求的话，
    // 视图循环会按「恢复辅助页之前的工作页」退回天气时钟，
    // 用户看到的是一按返回就跳进时间页。
    main_menu_show();
    reset_settings_navigation_state();
    clear_settings_feedback();
    notify_ui_task();
}
