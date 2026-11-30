// 配网模式弹窗：叠在当前页面之上的一块 canvas 面板。
//
// 早先配网会切到天气时钟页、隐藏整页内容、铺六行 LVGL 文本，看上去像
// 另一个页面。现在改成独立弹窗画在 lv_layer_top() 上，背景页面照常
// 显示（主菜单 / 设置页 / 时钟都行），按键仍由输入任务按配网态屏蔽。
// 字形与主菜单同源（fusion_pixel_12 + 卡上全字库），不再用 montserrat。
#pragma once

#include "lvgl.h"

// 弹窗内容模式：配网门户（热点信息）与文件服务（局域网地址）共用同一块
// canvas，切模式时整块重画。
enum class SetupDialogKind {
    kSetupPortal = 0,
    kFileService = 1,
};

// 懒创建：第一次显示时才建 canvas，开机不占这块 PSRAM。
bool build_setup_dialog();
// 内容有变化才重画，返回是否发生了重绘。
bool update_setup_dialog();
void set_setup_dialog_visible(bool visible);
void set_setup_dialog_kind(SetupDialogKind kind);
SetupDialogKind setup_dialog_kind();
void clear_setup_dialog_object_refs();
