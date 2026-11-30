"""2 倍字渲染对比：复现主菜单「白色竖线」并验证修复。

读固件里的 fusion_pixel_12_font.h，按 ui_main_menu.cpp 的 blit_glyph12
规则分别用两种写法渲染：
  A 旧写法：每个源像素只填 1px 宽（源列 ×2 偏移，中间留 1px 白缝）
  B 新写法：每个源像素填满 scale×scale
输出 scale2_glyph_cmp.png（A/B 各一行，附 1 倍参考）。
"""

import re
import pathlib

from PIL import Image

HERE = pathlib.Path(__file__).resolve().parent
HDR = HERE.parent / "main" / "assets" / "fusion_pixel_12_font.h"

src = HDR.read_text(encoding="utf-8")
bits_txt = re.search(r"fusion_pixel_12_bits\[\]\s*=\s*\{(.*?)\};", src, re.S).group(1)
BITS = [int(v, 16) for v in re.findall(r"0x([0-9A-Fa-f]{2})", bits_txt)]

idx_txt = re.search(r"fusion_pixel_12_index\[\]\s*=\s*\{(.*?)\};", src, re.S).group(1)
GLYPHS = {}
for m in re.finditer(r"\{\s*0x([0-9A-Fa-f]+),\s*(\d+),\s*(\d+),\s*(\d+),\s*(-?\d+),"
                     r"\s*(-?\d+),\s*(\d+),\s*(\d+)\s*\}", idx_txt):
    cp, off, w, h, xoff, yoff, dw, rb = m.groups()
    GLYPHS[int(cp, 16)] = dict(off=int(off), w=int(w), h=int(h), xoff=int(xoff),
                               yoff=int(yoff), dw=int(dw), rb=int(rb))

ASCENT = 9


def blit(img, s, x, top, scale, fill_horizontal):
    px = img.load()
    cx = x
    for ch in s:
        g = GLYPHS.get(ord(ch))
        if not g:
            cx += 6 * scale
            continue
        if g["rb"] == 0:
            cx += g["dw"] * scale
            continue
        glyph_top = (top + ASCENT * scale) - (g["yoff"] + g["h"]) * scale
        for r in range(g["h"]):
            for col in range(g["w"]):
                byte = BITS[g["off"] + r * g["rb"] + col // 8]
                if not byte & (1 << (7 - (col % 8))):
                    continue
                gx = cx + (g["xoff"] + col) * scale
                gy = glyph_top + r * scale
                w = scale if fill_horizontal else 1
                for sy in range(scale):
                    for sx in range(w):
                        if 0 <= gx + sx < img.width and 0 <= gy + sy < img.height:
                            px[gx + sx, gy + sy] = 0
        cx += g["dw"] * scale
    return cx


rows = [
    ("A 旧写法 scale2", "09:41 MAIN MENU 主菜单", 2, False),
    ("B 新写法 scale2", "09:41 MAIN MENU 主菜单", 2, True),
    ("参考 scale1", "09:41 MAIN MENU 主菜单", 1, True),
]
W, H = 340, 34
img = Image.new("1", (W, H * len(rows) + 8), 1)
from PIL import ImageDraw  # noqa: E402
d = ImageDraw.Draw(img)
y = 4
for label, text, scale, fill in rows:
    blit(img, text, 6, y + 2 + (2 if scale == 2 else 0), scale, fill)
    d.text((6, y + 24), label, fill=0)
    y += H

img.resize((W * 3, img.height * 3), Image.NEAREST).save(HERE / "scale2_glyph_cmp.png")
print("wrote scale2_glyph_cmp.png")
