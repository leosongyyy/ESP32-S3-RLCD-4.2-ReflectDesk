// 设置页版式常量，与 tests/settings_preview.py 一一对应（400x300 1bit）。
//
//   状态栏 0..33 → 题头 40 → 内容区 56..266（左标签列 + 右卡片列）→ 操作栏 282..299
//
// 左列 3 个标签铺满内容区高度，右列是「当前组完整卡片 + 下一组卡片露头」。
#pragma once

namespace ui_settings_layout {

inline constexpr int kStatusHeight = 34;   // 状态栏 32 + 2px 分隔线

inline constexpr int kHeaderTop = 40;
inline constexpr int kHeaderIconX = 8;
inline constexpr int kHeaderIconY = 36;    // 18px 图标按 12px 字墨迹中心对齐
inline constexpr int kHeaderIconSize = 18;
inline constexpr int kHeaderTextX = 32;
inline constexpr int kHeaderPageTop = 44;

inline constexpr int kTabX0 = 8;
inline constexpr int kTabX1 = 130;
inline constexpr int kTabCount = 3;
inline constexpr int kTabHeight = 70;      // 3 × 70 = 210，正好铺满 56..266
inline constexpr int kTabIconX = 16;
inline constexpr int kTabIconSize = 26;

inline constexpr int kCardX0 = 136;
inline constexpr int kCardX1 = 392;
inline constexpr int kCardTitleHeight = 20;
inline constexpr int kCardRowHeight = 24;
inline constexpr int kCardFootHeight = 18;

inline constexpr int kContentTop = 56;
inline constexpr int kContentBottom = 266;

inline constexpr int kRowIconX = kCardX0 + 6;
inline constexpr int kRowIconYOffset = 3;
inline constexpr int kRowIconSize = 18;
inline constexpr int kRowTextX = kCardX0 + 30;
inline constexpr int kRowTextTopOffset = 6;
inline constexpr int kRowEnZhGap = 5;
inline constexpr int kRowValueRight = kCardX1 - 25;   // 有箭头时值右端
inline constexpr int kRowControlRight = kCardX1 - 8;

inline constexpr int kBarY = 282;
inline constexpr int kBarTextTop = 288;

// 右列「下一组」露头时最多露两行，再多会顶出内容区。
inline constexpr int kPeekMaxRows = 2;

} // namespace ui_settings_layout
