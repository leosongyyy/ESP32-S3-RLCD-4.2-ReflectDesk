// 各页面共用的状态栏：左上「HH:MM + 日期」，右侧温度/湿度/Wi-Fi/蓝牙/电量，
// 底部 3px 分隔线。所有页面以前各写一份，同一个坐标算法要改五遍，
// 字号缩放漏了横向展开也只在部分页面暴露——统一收到这里。
//
// 页面只负责给出 canvas 与它的帧缓冲，模块直接按 400px 步长写像素，
// 需要局刷时自己 invalidate 对应矩形，不依赖调用方的 put/fill_rect。
#pragma once

#include "lvgl.h"

#include <ctime>

struct StatusBarData {
    const struct tm *local = nullptr;  // 空指针回落 09:41 / 2026-11-24
    int battery_percent = -1;          // 负数按 75% 画
    bool sensor_ok = false;
    float temperature = 0.0f;
    float humidity = 0.0f;
    bool wifi_on = false;
    bool pad_ready = false;            // 蓝牙手柄已连接
};

// 用系统快照补齐温湿度 / Wi-Fi / 手柄；时间与电量由调用方给。
StatusBarData status_bar_system_data(const struct tm *local, int battery_percent);

// 整条状态栏（含底部 3px 分隔线）。首次构建或整页重画时用。
void status_bar_draw(lv_obj_t *canvas, lv_color_t *buf, const StatusBarData &data);

// 分钟刷新：擦左上「时间 + 日期」整块再重画。
// 擦除范围必须覆盖日期，只擦时间会把日期首字切掉一半。
void status_bar_refresh_clock(lv_obj_t *canvas, lv_color_t *buf,
                              const struct tm *local);

// 单字段局刷。值没变时调用方不必调，各自只擦自己那一小块。
void status_bar_refresh_env(lv_obj_t *canvas, lv_color_t *buf, bool sensor_ok,
                            float temperature, float humidity);
void status_bar_refresh_wifi(lv_obj_t *canvas, lv_color_t *buf, bool connected);
void status_bar_refresh_pad(lv_obj_t *canvas, lv_color_t *buf, bool ready);
void status_bar_refresh_battery(lv_obj_t *canvas, lv_color_t *buf,
                                int battery_percent);

// 状态栏高度（含底部 3px 黑线）。页面排标题时用它避开状态栏。
constexpr int kStatusBarHeight = 32;
