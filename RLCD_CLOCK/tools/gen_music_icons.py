#!/usr/bin/env python3
"""把音乐页播放控制图标栅格化成 C 点阵，供固件 canvas 直接 blit。

图标来源（用户选定方案 B 后的实测调整）：
  - 上一曲 / 暂停 / 下一曲 / 喇叭走 Pixelart（与点阵字体风格统一）
  - 循环 / 随机走 Lucide 描边（Phosphor 实心版在 24px 下会糊成块，
    Lucide 用 4 倍超采样 + 2px 描边反而最清楚）
与 tests/music_preview.py 的 mix 模式共用同一套渲染调用，
保证预览和固件的图标逐点一致。输出 main/assets/music_icons.h，
每个图标一组 MSB-first 的 1bit 行字节，1=墨(黑)，0=纸(白)，不加网点。
"""
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
TESTS = ROOT / "tests"
sys.path.insert(0, str(TESTS))
import lucide_raster as lr  # noqa: E402

PIXEL_DIR = TESTS / "icons" / "pixelart"
LUCIDE_DIR = TESTS / "icons" / "lucide"
OUT = ROOT / "main" / "assets" / "music_icons.h"

# (C 符号后缀, 渲染方式, 源文件, 尺寸)
#   fill = 像素风 SVG，按实心填充栅格化
#   stroke = 线性 SVG，超采样后按描边宽度栅格化
ICONS = [
    ("prev_24", "fill", PIXEL_DIR / "arrow-bar-left.svg", 24),
    ("pause_24", "fill", PIXEL_DIR / "pause-solid.svg", 24),
    ("next_24", "fill", PIXEL_DIR / "arrow-bar-right.svg", 24),
    ("repeat_24", "stroke", LUCIDE_DIR / "repeat-2.svg", 24),
    ("shuffle_24", "stroke", LUCIDE_DIR / "shuffle.svg", 24),
    ("volume_18", "fill", PIXEL_DIR / "volume-2.svg", 18),
    ("play_24", "fill", PIXEL_DIR / "play.svg", 24),  # 暂停态显示播放键
]

# 线性图标：4 倍超采样 + 2px 描边，24px 下最清楚（对比过 1px/2px × 1/3/4 倍）
STROKE_SS = 4
STROKE_W = 2


def render(kind, path, size):
    if kind == "stroke":
        return lr.icon(path.stem, size, ss=STROKE_SS, width_px=STROKE_W)
    return lr.render_filled_svg(path, size)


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
        "/* 由 tools/gen_music_icons.py 自动生成，勿手工编辑。",
        " * 音乐页播放控制点阵，1=墨(黑)，0=纸(白)，MSB-first 行对齐。",
        " * 上一曲/暂停/下一曲/喇叭来自 Pixelarticons（MIT），循环/随机来自 Phosphor（MIT）。",
        " * 与 tests/music_preview.py mix 模式同源栅格化。",
        " */",
        "#pragma once",
        "#include <stdint.h>",
        "#include <stddef.h>",
        "",
        "typedef struct {",
        "    uint8_t w, h, stride;",
        "    const uint8_t *bits;",
        "} music_icon_t;",
        "",
    ]

    entries = []
    for sym, kind, path, size in ICONS:
        im = render(kind, path, size)
        bits, stride = pack(im)
        lines.append(f"static const uint8_t music_{sym}_bits[] = {{")
        for i in range(0, len(bits), 16):
            chunk = ", ".join(f"0x{b:02X}" for b in bits[i:i + 16])
            lines.append(f"    {chunk},")
        lines.append("};")
        lines.append("")
        entries.append((sym, size, stride, f"music_{sym}_bits"))

    lines.append("static const music_icon_t kMusicIcons[] = {")
    for sym, size, stride, bits_name in entries:
        lines.append(f"    {{{size}, {size}, {stride}, {bits_name}}},")
    lines.append("};")
    lines.append("")
    lines.append("enum MusicIconIndex {")
    for i, (sym, _, _, _) in enumerate(entries):
        lines.append(f"    kMusicIcon_{sym} = {i},")
    lines.append("    kMusicIconCount,")
    lines.append("};")
    lines.append("")

    OUT.write_text("\n".join(lines), encoding="utf-8")
    total = sum(len(bits) for _, _, _, _ in entries)
    print(f"wrote {OUT.relative_to(ROOT)} ({len(entries)} icons, {total} bytes)")


if __name__ == "__main__":
    main()
