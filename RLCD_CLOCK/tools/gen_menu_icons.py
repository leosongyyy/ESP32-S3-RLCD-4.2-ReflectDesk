#!/usr/bin/env python3
"""把主菜单用到的图标栅格化成 C 点阵，供固件直接 blit。

图标有两个来源：
  - pixelarticons（tests/icons/pixelart/）：8 个模块卡图标，24x24 像素网格
    的纯填充图标，走 lr.pixelart_icon()（裁墨迹 + 最近邻放大 + 居中）
  - Lucide（tests/icons/lucide/）：状态栏小图标、底部十字键，以及天气页
    放大 2 倍用的大云太阳（pixelart 实心版放大到 68px 会糊成黑块）

输出 main/assets/menu_icons.h：每个图标一组 MSB-first 的 1bit 行字节，
1=墨(黑)，0=纸(白)。预览与固件共用 tests/lucide_raster.py 的同一套输出。
"""
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
TESTS = HERE.parent / "tests"
sys.path.insert(0, str(TESTS))
import lucide_raster as lr  # noqa: E402

# 主菜单 8 个模块卡图标：pixelarticons，(C 符号后缀, svg 名, 尺寸)
PIXEL_ICONS = [
    ("weather_cloud_sun_34", "cloud-sun", 34),
    ("pomodoro_clock_34", "clock", 34),
    ("games_gamepad_34", "gamepad", 34),
    # 游戏页封面位的占位插画：21x17 墨迹 ×3 整数放大，线条不抖
    ("games_gamepad_63", "gamepad", 63),
    ("reading_book_34", "book-open", 34),
    ("music_note_34", "music", 34),
    ("news_file_34", "file-text", 34),
    ("ai_robot_34", "robot", 34),
]

# (C 符号后缀, svg 名, 尺寸, stroke)
ICONS = [
    # 主菜单设置卡：与设置页题头那颗齿轮同源（Lucide settings），
    # 只是放大到 34px。原先用的 pixelart settings-cog-2 是个方头方脑的
    # 像素齿轮，和页内那颗八齿圆齿轮不是同一个形状。
    ("settings_gear_34", "settings", 34, 1.0),
    # 天气页大云太阳：34px 图标 2 倍放大，保持描边，实心图标放大太重
    ("cloud_sun_34", "cloud-sun", 34, 1.0),
    ("thermometer_sun_18", "thermometer-sun", 18, 1.0),
    ("droplets_18", "droplets", 18, 1.0),
    ("wifi_18", "wifi", 18, 1.35),
    ("wifi_off_18", "wifi-off", 18, 1.35),
    ("bluetooth_18", "bluetooth", 18, 1.35),
    ("bluetooth_off_18", "bluetooth-off", 18, 1.35),
    # 设置页行内小图标与左侧标签列
    ("settings_sync_18", "timer", 18, 1.35),
    ("settings_weather_18", "cloud-sun", 18, 1.35),
    ("settings_city_18", "map-pin", 18, 1.35),
    ("settings_volume_18", "volume-2", 18, 1.35),
    ("settings_music_18", "music-2", 18, 1.35),
    ("settings_tone_18", "audio-lines", 18, 1.35),
    ("settings_chime_18", "bell", 18, 1.35),
    ("settings_diag_18", "activity", 18, 1.35),
    ("settings_info_18", "info", 18, 1.35),
    ("settings_files_18", "folder", 18, 1.35),
    ("settings_gear_18", "settings", 18, 1.35),
    ("settings_tab_network_26", "wifi", 26, 1.35),
    ("settings_tab_sound_26", "volume-2", 26, 1.35),
    ("settings_tab_system_26", "settings", 26, 1.35),
    ("chevron_left_12", "chevron-left", 12, 1.0),
    ("chevron_right_12", "chevron-right", 12, 1.0),
    ("dpad_12", "dpad", 12, 1.0),
]

# 不超采样，直接在目标分辨率画硬边图。
# 状态栏 18px 用 1px 线宽，与电池框一致。
DIRECT_1X = {
    "thermometer_sun_18": 1, "droplets_18": 1,
    "wifi_18": 1, "wifi_off_18": 1, "bluetooth_18": 1, "bluetooth_off_18": 1,
    "settings_sync_18": 1, "settings_weather_18": 1, "settings_city_18": 1,
    "settings_volume_18": 1, "settings_music_18": 1, "settings_tone_18": 1,
    "settings_chime_18": 1, "settings_diag_18": 1, "settings_info_18": 1,
    "settings_files_18": 1,
    "settings_tab_network_26": 1, "settings_tab_sound_26": 1,
    "settings_tab_system_26": 1, "dpad_12": 1,
    # 34px 齿轮用 1 倍硬边、3px 线宽：4px 时齿和环黏成一朵花，
    # 2px 又比周围实心卡片图标轻太多。
    "settings_gear_34": 3,
}

# 天气页 34px 云太阳用 1 倍图，线宽保留 Lucide 原 SVG 的 stroke-width=2
# 按比例换算（34px 下约 3px），不手动写死像素值。
SS1_ORIGINAL_STROKE = {"cloud_sun_34"}


def pack(im):
    """1bit PIL 图 → 行字节数组，1=墨。"""
    px = im.load()
    w, h = im.size
    stride = (w + 7) // 8
    out = bytearray()
    for y in range(h):
        for b in range(stride):
            byte = 0
            for bit in range(8):
                x = b * 8 + bit
                if x < w and px[x, y] < 128:
                    byte |= 1 << (7 - bit)
            out.append(byte)
    return bytes(out), stride


def main():
    lines = [
        "/* 由 tools/gen_menu_icons.py 自动生成，勿手工编辑。",
        " * 主菜单图标点阵，1=墨(黑)，0=纸(白)，MSB-first 行对齐。",
        " * 模块卡 8 个：pixelarticons (https://pixelarticons.com) MIT 许可，",
        " *   经 tests/lucide_raster.py 的 pixelart_icon() 裁墨迹 + 最近邻放大。",
        " * 状态栏 / 底栏 / 天气页大云太阳：Lucide (https://lucide.dev) ISC 许可。",
        " */",
        "#pragma once",
        "#include <stdint.h>",
        "#include <stddef.h>",
        "",
        "typedef struct {",
        "    const char *name;",
        "    uint8_t w, h, stride;",
        "    const uint8_t *bits;",
        "} menu_icon_t;",
        "",
    ]
    total = 0

    def emit(sym, im):
        nonlocal total
        bits, _stride = pack(im)
        total += len(bits)
        lines.append(f"static const uint8_t menu_{sym}_bits[] = {{")
        for i in range(0, len(bits), 16):
            lines.append("    " + " ".join(f"0x{b:02X}," for b in bits[i:i + 16]))
        lines.append("};")
        lines.append("")

    # 模块卡：pixelarticons，24 网格像素图标
    for sym, svg, size in PIXEL_ICONS:
        emit(sym, lr.pixelart_icon(svg, size))

    # 状态栏 / 底栏 / 天气页：Lucide 描边图标
    for sym, svg, size, stroke in ICONS:
        if sym in DIRECT_1X:
            kw = dict(ss=1, width_px=DIRECT_1X[sym])
        elif sym in SS1_ORIGINAL_STROKE:
            kw = dict(ss=1, stroke=stroke)   # 1 倍图，线宽沿用原 SVG stroke-width
        else:
            kw = dict(stroke=stroke)
        emit(sym, lr.render_svg(TESTS / "icons" / "lucide" / (svg + ".svg"),
                                size, **kw))

    lines.append("static const menu_icon_t kMenuIcons[] = {")
    for sym, _svg, size in PIXEL_ICONS:
        stride = (size + 7) // 8
        lines.append(f'    {{"{sym}", {size}, {size}, {stride}, menu_{sym}_bits}},')
    for sym, _svg, size, _stroke in ICONS:
        stride = (size + 7) // 8
        lines.append(f'    {{"{sym}", {size}, {size}, {stride}, menu_{sym}_bits}},')
    lines.append("};")
    lines.append("")
    lines.append("#define MENU_ICON_COUNT " + str(len(PIXEL_ICONS) + len(ICONS)))
    lines.append("")
    out = HERE.parent / "main" / "assets" / "menu_icons.h"
    out.write_text("\n".join(lines), encoding="utf-8")
    print(f"wrote {out}  icons={len(PIXEL_ICONS) + len(ICONS)}  bytes={total}")


if __name__ == "__main__":
    main()
