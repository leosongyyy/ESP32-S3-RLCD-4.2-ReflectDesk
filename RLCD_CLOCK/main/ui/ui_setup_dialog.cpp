// 配网模式弹窗实现。版式参照主菜单的像素风格：2px 黑边框、反白标题条、
// 12px 取模字体，叠在 lv_layer_top() 上，不切页、不动背景页面的内容。
#include "ui_setup_dialog.h"

#include "app_constexpr.h"
#include "app_display_config.h"
#include "app_network_config.h"
#include "file_service.h"
#include "network_credentials_state.h"
#include "ui_canvas_primitives.h"
#include "ui_pixel_text.h"
#include "wifi_portal_state.h"

#include "esp_log.h"

#include <cstdio>
#include <cstring>

namespace {

constexpr char TAG[] = "ui_setup_dialog";

constexpr int kDlgW = 320;
constexpr int kDlgH = 190;
constexpr int kDlgX = (kDisplayWidth - kDlgW) / 2;
constexpr int kDlgY = (kDisplayHeight - kDlgH) / 2;

constexpr int kBorder = 2;
constexpr int kTitleTop = 2;
constexpr int kTitleBottom = 22;
constexpr int kTitleTextTop = 6;
constexpr int kRowTop0 = 32;
constexpr int kRowStep = 22;
constexpr int kLabelX = 12;
constexpr int kValueX = 46;
constexpr int kValueRight = kDlgW - 12;
constexpr int kDividerY = 138;
constexpr int kHintTop = 144;
constexpr int kHintExitTop = 159;

constexpr const char *kTitle = "SETUP MODE  配网模式";
constexpr const char *kHint = "手机连上热点后自动弹出配网页";
constexpr const char *kHintExit = "长按 KEY 退出配网";
constexpr const char *kPlaceholder = "--";
constexpr const char *kRowLabels[] = {"热点", "密码", "门户", "路由", "本机"};
constexpr size_t kRowCount = array_count(kRowLabels);

// 文件服务模式的文案与行。4 行，尾部留白交给分隔线上方的空隙。
constexpr const char *kFileTitle = "FILE MODE  文件服务";
constexpr const char *kFileHint = "手机连同一 Wi-Fi 打开上面的网址";
constexpr const char *kFileHintExit = "长按 KEY 退出文件服务";
constexpr const char *kFileRowLabels[] = {"网址", "网络", "目录", "状态"};
constexpr size_t kFileRowCount = array_count(kFileRowLabels);
constexpr const char *kFileRootText = "TF 卡";
constexpr const char *kFileRunningText = "运行中";
constexpr const char *kFileWaitingText = "等待网络";
constexpr const char *kFileUrlPrefix = "http://";
constexpr size_t kLineSize = 40;
constexpr size_t kValueSize = 48;

EXT_RAM_BSS_ATTR lv_obj_t *s_canvas = nullptr;
EXT_RAM_BSS_ATTR lv_color_t *s_buf = nullptr;
bool s_sig_valid = false;
uint32_t s_sig = 0;
SetupDialogKind s_kind = SetupDialogKind::kSetupPortal;

void put_px(int x, int y, bool ink)
{
    if (!s_buf || x < 0 || x >= kDlgW || y < 0 || y >= kDlgH) return;
    s_buf[y * kDlgW + x] = ink ? lv_color_black() : lv_color_white();
}

void fill_rect_px(int x0, int y0, int x1, int y1, bool ink)
{
    for (int y = y0; y <= y1; ++y)
        for (int x = x0; x <= x1; ++x) put_px(x, y, ink);
}

uint32_t hash_text(uint32_t h, const char *s)
{
    if (!s) return h;
    for (const unsigned char *p = reinterpret_cast<const unsigned char *>(s); *p; ++p) {
        h ^= *p;
        h *= 16777619u;
    }
    h ^= 0xFFu;          // 分隔符，避免两段拼接后撞车
    h *= 16777619u;
    return h;
}

void draw_dialog(const char *const labels[], const char *const values[], size_t count,
                 const char *title, const char *hint, const char *hint_exit)
{
    if (!s_buf) return;

    fill_rect_px(0, 0, kDlgW - 1, kDlgH - 1, false);
    fill_rect_px(0, 0, kDlgW - 1, kBorder - 1, true);
    fill_rect_px(0, kDlgH - kBorder, kDlgW - 1, kDlgH - 1, true);
    fill_rect_px(0, 0, kBorder - 1, kDlgH - 1, true);
    fill_rect_px(kDlgW - kBorder, 0, kDlgW - 1, kDlgH - 1, true);

    // 标题条反白，和主菜单选中态一致：实心黑条 + 白字，不用网点。
    fill_rect_px(kBorder, kTitleTop, kDlgW - kBorder - 1, kTitleBottom, true);
    pixel_text_12_center_s(s_buf, kDlgW, kDlgH,
                           kDlgW / 2, kTitleTextTop, title, 1, 0, false);

    for (size_t i = 0; i < count; ++i) {
        const int top = kRowTop0 + static_cast<int>(i) * kRowStep;
        pixel_text_12_s(s_buf, kDlgW, kDlgH, kLabelX, top, labels[i]);
        char fit[kValueSize] = {};
        pixel_text_fit(fit, sizeof(fit), values[i], kValueRight - kValueX);
        pixel_text_12_s(s_buf, kDlgW, kDlgH, kValueX, top, fit);
    }

    fill_rect_px(12, kDividerY, kDlgW - 13, kDividerY, true);
    pixel_text_12_center_s(s_buf, kDlgW, kDlgH,
                           kDlgW / 2, kHintTop, hint, 1, 0, true);
    pixel_text_12_center_s(s_buf, kDlgW, kDlgH,
                           kDlgW / 2, kHintExitTop, hint_exit, 1, 0, true);

    invalidate_canvas_rect(s_canvas, 0, 0, kDlgW - 1, kDlgH - 1);
}

} // namespace

bool build_setup_dialog()
{
    if (s_canvas) return true;
    lv_obj_t *canvas = lv_canvas_create(lv_layer_top());
    if (!canvas) {
        ESP_LOGW(TAG, "setup dialog canvas create failed");
        return false;
    }
    lv_color_t *buf = alloc_canvas_buffer(kDlgW, kDlgH);
    if (!buf) {
        lv_obj_del(canvas);
        ESP_LOGW(TAG, "setup dialog buffer alloc failed");
        return false;
    }
    configure_canvas_base(canvas, buf, kDlgX, kDlgY, kDlgW, kDlgH);
    s_canvas = canvas;
    s_buf = buf;
    s_sig_valid = false;
    // 弹窗上的汉字（热点 / 密码 / 门户 / 提示语）不在内置子集里，
    // 必须先把 TF 卡上的 12px 全字库挂上。
    pixel_text_ensure_font();
    return true;
}

bool update_setup_dialog()
{
    if (!s_canvas || !s_buf) return false;

    char values[5][kValueSize] = {};
    const char *value_ptrs[5] = {values[0], values[1], values[2], values[3], values[4]};
    const char *labels[kFileRowCount > kRowCount ? kFileRowCount : kRowCount] = {};
    size_t count = 0;
    const char *title = kTitle;
    const char *hint = kHint;
    const char *hint_exit = kHintExit;

    if (s_kind == SetupDialogKind::kFileService) {
        // 文件服务：网址 / 网络 / 目录 / 状态。请求刚发出、httpd 还没起来
        // 时也尽量把地址亮出来，别让用户对着一个空弹窗猜。
        char url[kValueSize] = {};
        char ssid[kWifiSetupApSsidTextLen] = {};
        const bool have_url = file_service_url_snapshot(url, sizeof(url));
        if (!have_url) {
            char ip[16] = {};
            if (wifi_station_ip_snapshot(ip, sizeof(ip))) {
                snprintf(url, sizeof(url), "%s%s/", kFileUrlPrefix, ip);
            }
        }
        const bool have_ssid =
            network_wifi_ssid_snapshot(ssid, sizeof(ssid)) && ssid[0];
        snprintf(values[0], kValueSize, "%s", url[0] ? url : kPlaceholder);
        snprintf(values[1], kValueSize, "%s", have_ssid ? ssid : kPlaceholder);
        snprintf(values[2], kValueSize, "%s", kFileRootText);
        snprintf(values[3], kValueSize, "%s",
                 have_url ? kFileRunningText : kFileWaitingText);
        for (size_t i = 0; i < kFileRowCount; ++i) {
            labels[i] = kFileRowLabels[i];
        }
        count = kFileRowCount;
        title = kFileTitle;
        hint = kFileHint;
        hint_exit = kFileHintExit;
    } else {
        char ap_ssid[kWifiSetupApSsidTextLen] = {};
        char sta_ssid[kWifiSetupApSsidTextLen] = {};
        char sta_ip[kWifiStationIpTextLen] = {};
        const bool have_ap = wifi_setup_ap_ssid_snapshot(ap_ssid, sizeof(ap_ssid)) && ap_ssid[0];
        const bool have_sta = network_wifi_ssid_snapshot(sta_ssid, sizeof(sta_ssid)) && sta_ssid[0];

        char sta_line[kLineSize] = {};
        if (wifi_station_ip_snapshot(sta_ip, sizeof(sta_ip))) {
            snprintf(sta_line, sizeof(sta_line), "%s", sta_ip);
        } else {
            const int reason = wifi_last_disconnect_reason();
            if (reason) {
                snprintf(sta_line, sizeof(sta_line), "-- reason %d", reason);
            } else {
                snprintf(sta_line, sizeof(sta_line), "%s", kPlaceholder);
            }
        }

        snprintf(values[0], kValueSize, "%s", have_ap ? ap_ssid : kPlaceholder);
        snprintf(values[1], kValueSize, "%s", kSetupApPassword);
        snprintf(values[2], kValueSize, "%s", kSetupPortalIp);
        snprintf(values[3], kValueSize, "%s", have_sta ? sta_ssid : kPlaceholder);
        snprintf(values[4], kValueSize, "%s", sta_line);
        for (size_t i = 0; i < kRowCount; ++i) {
            labels[i] = kRowLabels[i];
        }
        count = kRowCount;
    }

    uint32_t sig = 2166136261u;
    sig = hash_text(sig, (s_kind == SetupDialogKind::kFileService) ? "F" : "P");
    for (size_t i = 0; i < count; ++i) {
        sig = hash_text(sig, labels[i]);
        sig = hash_text(sig, value_ptrs[i]);
    }
    if (s_sig_valid && sig == s_sig) {
        return false;
    }
    s_sig = sig;
    s_sig_valid = true;
    draw_dialog(labels, value_ptrs, count, title, hint, hint_exit);
    return true;
}

void set_setup_dialog_visible(bool visible)
{
    if (!visible) {
        if (s_canvas) {
            lv_obj_add_flag(s_canvas, LV_OBJ_FLAG_HIDDEN);
        }
        return;
    }
    if (!build_setup_dialog()) return;
    lv_obj_clear_flag(s_canvas, LV_OBJ_FLAG_HIDDEN);
    // 重新显示时内容缓存作废，下一帧必须整块重画。
    s_sig_valid = false;
}

void set_setup_dialog_kind(SetupDialogKind kind)
{
    if (kind == s_kind) return;
    s_kind = kind;
    // 模式切换必须整块重画。
    s_sig_valid = false;
}

SetupDialogKind setup_dialog_kind()
{
    return s_kind;
}

void clear_setup_dialog_object_refs()
{
    s_canvas = nullptr;
    s_buf = nullptr;
    s_sig_valid = false;
}
