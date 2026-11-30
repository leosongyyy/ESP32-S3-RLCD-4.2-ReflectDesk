#!/usr/bin/env python3
"""状态栏时间局刷「切掉日期首字」的成因与修复对比（固件同源 12px 字模）。

三个页面的状态栏画法几乎相同，差别只在分钟级局刷的擦除范围：
  - 主菜单：擦 x=2..126，再整块重画时间+日期        → 正常
  - 天气页（修复前）：擦 x=2..72，只重画时间        → 日期起点 70 被切掉左 3 列
  - 天气页（修复后）：擦 x=2..126，重画时间+日期    → 正常
  - 音乐页：擦 0..W-1 整条重画                      → 正常

日期首字「2」只剩右侧一列时，屏幕上看着就是时间后面多了一条竖线。
"""
import re
from pathlib import Path

from PIL import Image, ImageDraw

HDR = Path(__file__).resolve().parents[1] / "main/assets/fusion_pixel_12_font.h"
src = HDR.read_text(encoding="utf-8")

blob_txt = re.search(r"fusion_pixel_12_bits\[\] = \{(.*?)\};", src, re.S).group(1)
BLOB = bytes(int(h, 16) for h in re.findall(r"0x([0-9A-Fa-f]{2})", blob_txt))

idx_txt = re.search(r"fusion_pixel_12_index\[\] = \{(.*?)\};", src, re.S).group(1)
GLYPHS = {}
for m in re.finditer(r"\{\s*(0x[0-9A-Fa-f]+|\d+),\s*(\d+),\s*(\d+),\s*(\d+),\s*(\d+),\s*(-?\d+),\s*(\d+),\s*(\d+)\s*\}",
                     idx_txt):
    cp, off, w, h, xoff, yoff, dw, rb = (int(v, 0) for v in m.groups())
    GLYPHS[cp] = dict(off=off, w=w, h=h, xoff=xoff, yoff=yoff, dw=dw, rb=rb)

ASCENT = 9
ROW_W, ROW_H = 140, 32


def draw_text(img, x, top, s, scale=1, extra=0):
    cx = x
    px = img.load()
    for ch in s:
        g = GLYPHS.get(ord(ch))
        if not g:
            cx += 6 * scale + extra
            continue
        gtop = (top + ASCENT * scale) - (g["yoff"] + g["h"]) * scale
        for r in range(g["h"]):
            for col in range(g["w"]):
                byte = BLOB[g["off"] + r * g["rb"] + col // 8]
                if byte & (1 << (7 - (col % 8))):
                    for dy in range(scale):
                        for dx in range(scale):
                            xx = cx + (g["xoff"] + col) * scale + dx
                            yy = gtop + r * scale + dy
                            if 0 <= xx < ROW_W and 0 <= yy < ROW_H:
                                px[xx, yy] = 0
        cx += g["dw"] * scale + extra
    return cx


def clock(img, hhmm="10:05"):
    cursor = draw_text(img, 6, 6, hhmm, 2)
    draw_text(img, cursor + 8, 10, "2026-11-29", 1, -1)
    return cursor


def wipe(img, x0, y0, x1, y1):
    ImageDraw.Draw(img).rectangle((x0, y0, x1, y1), fill=255)


rows = []

img = Image.new("1", (ROW_W, ROW_H), 255)
c = clock(img, "09:41")
rows.append(("1 首次整页绘制（三页一致）", img, c))

# 天气页修复前：擦 2..72 只画时间
img2 = img.copy()
wipe(img2, 2, 0, 72, 29)
c2 = draw_text(img2, 6, 6, "10:05", 2)
rows.append(("2 天气页修复前：擦 2..72 只画时间", img2, c2))

# 天气页修复后 / 主菜单：擦 2..126 重画时间+日期
img3 = img.copy()
wipe(img3, 2, 0, 126, 30)
c3 = clock(img3, "10:05")
rows.append(("3 修复后（天气页/主菜单）：擦 2..126 一起重画", img3, c3))

SCALE = 6
LINE_H = ROW_H + 18
out = Image.new("1", (ROW_W + 150, LINE_H * len(rows)), 255)
d = ImageDraw.Draw(out)
for i, (label, img, cursor) in enumerate(rows):
    y = i * LINE_H
    d.text((2, y + 3), label, fill=0)
    d.text((2, y + 15), f"time_end={cursor} date_x={cursor + 8}", fill=0)
    out.paste(img, (0, y + 28))
out.resize((out.width * SCALE, out.height * SCALE), Image.NEAREST).save("status_cmp.png")
print("wrote status_cmp.png")
