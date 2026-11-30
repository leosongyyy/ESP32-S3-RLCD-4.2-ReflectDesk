#!/usr/bin/env python3
"""离线预览「MUSIC 音乐」播放器页在 400x300 反射屏上的样子（仅评估用，未落地固件）。

约束：
  - 1bit 电子纸，无灰度、无抗锯齿、不用网点（dither）。
  - 中文走 /sdcard/font/fusion_pixel_12.bin 全量字库（与固件天气页/阅读页一致），
    英文数字走内置 Fusion Pixel 12px 点阵；图标全部手绘点阵。
  - 保留主界面顶部状态栏（0..34）与底部操作栏（y=282），播放器只在中间内容区。

运行：python3 RLCD_CLOCK/tests/music_preview.py
输出：tests/music_preview.png
"""
from PIL import Image, ImageDraw
import pathlib
import struct
import pixel_font as pf
from fusion_pixel_font import FONT_ASCENT, GLYPHS
import lucide_raster as lr

# ---- 加载 sdcard 全量字库（FPX1） ----
_SD_FONT = next(
    (p for p in (
        pathlib.Path(__file__).resolve().parents[1] / "sd-assets/font/fusion_pixel_12.bin",
        pathlib.Path(__file__).resolve().parents[2] / "sd-assets/font/fusion_pixel_12.bin",
    ) if p.exists()),
    None,
)
SD_GLYPHS = {}
if _SD_FONT:
    data = _SD_FONT.read_bytes()
    if data[:4] == b"FPX1":
        count, _px, _lh, _asc, _blob = struct.unpack_from("<HHHHI", data, 4)
        base = 16 + count * 11
        for i in range(count):
            cp, off, w, h, xoff, ytop, dw = struct.unpack_from("<HIBBBBB", data, 16 + i * 11)
            if ytop >= 128:
                ytop -= 256
            rb = (w + 7) // 8
            blob = data[base + off: base + off + rb * h]
            rows = [int.from_bytes(blob[r * rb:(r + 1) * rb], "big") for r in range(h)]
            SD_GLYPHS[cp] = (w, h, xoff, ytop, dw, rb, rows)

# 播放控制图标（默认 mix，与固件 main/assets/music_icons.h 同源）：
#   上一曲/暂停/下一曲/喇叭用 Pixelart（与界面点阵字体风格统一），
#   循环/随机用 Lucide 描边 + 4 倍超采样（Phosphor 实心版在 24px 会糊成块）。
# 每个图标单独指定来源，MUSIC_ICON_SET 仍可整组切换 lucide/phosphor/pixelart 做对比。
# phosphor、pixelart 是填充式 SVG 走 render_filled_svg；lucide4 走描边渲染。
import os
ICON_SET = os.environ.get("MUSIC_ICON_SET", "mix")
_ICON_ROOT = pathlib.Path(__file__).resolve().parent / "icons"
_PHOS_DIR = _ICON_ROOT / "phosphor" / "regular"
_PIXEL_DIR = _ICON_ROOT / "pixelart"

def music_icon(name, size, source):
    if source == "phosphor":
        return lr.render_filled_svg(_PHOS_DIR / (name + ".svg"), size)
    if source == "pixelart":
        return lr.render_filled_svg(_PIXEL_DIR / (name + ".svg"), size)
    if source == "lucide4":
        return lr.icon(name, size, ss=4, width_px=2)
    return lr.icon(name, size, ss=2, width_px=2)

if ICON_SET == "mix":
    # pixelarticons 免费集没有 skip 图标，arrow-bar-left/right 即竖线加箭头
    PLAY_ICONS = [("arrow-bar-left", "pixelart"), ("pause-solid", "pixelart"),
                  ("arrow-bar-right", "pixelart"), ("repeat-2", "lucide4"),
                  ("shuffle", "lucide4")]
    VOL_ICON = ("volume-2", "pixelart")
elif ICON_SET == "phosphor":
    PLAY_ICONS = [(n, "phosphor") for n in ("skip-back", "pause", "skip-forward", "repeat", "shuffle")]
    VOL_ICON = ("speaker-high", "phosphor")
elif ICON_SET == "pixelart":
    PLAY_ICONS = [(n, "pixelart") for n in ("arrow-bar-left", "pause-solid", "arrow-bar-right", "repeat", "shuffle")]
    VOL_ICON = ("volume-2", "pixelart")
else:
    PLAY_ICONS = [(n, "lucide") for n in ("skip-back", "pause", "skip-forward", "repeat-2", "shuffle")]
    VOL_ICON = ("volume-2", "lucide")

W, H = 400, 300
INK, PAPER = 0, 255
img = Image.new("1", (W, H), PAPER)
d = ImageDraw.Draw(img)


def glyph_for(ch):
    cp = ord(ch)
    if 0x4E00 <= cp <= 0x9FFF and cp in SD_GLYPHS:
        return SD_GLYPHS[cp], True
    return GLYPHS.get(cp), False


def text_sd(x, top, s, scale=1, extra=0):
    """中英混排：中文走 sdcard FPX1，英文数字走内置点阵。返回末端 x。"""
    cx = x
    for ch in s:
        g, sd = glyph_for(ch)
        if not g:
            cx += 6 * scale + extra
            continue
        w, h, xoff, yoff, dw, rb, rows = g
        glyph_top = top + yoff * scale if sd else (top + FONT_ASCENT * scale) - (yoff + h) * scale
        for r in range(h):
            val = rows[r]
            for col in range(w):
                if val & (1 << (rb * 8 - 1 - col)):
                    d.rectangle((cx + (xoff + col) * scale, glyph_top + r * scale,
                                 cx + (xoff + col) * scale + scale - 1,
                                 glyph_top + r * scale + scale - 1), fill=INK)
        cx += dw * scale + extra
    return cx


def text_sd_w(s, scale=1, extra=0):
    return sum((glyph_for(c)[0][4] if glyph_for(c)[0] else 6) * scale + extra for c in s)


def frame(x0, y0, x1, y1, c=INK, w=1):
    d.rectangle((x0, y0, x1, y1), outline=c, width=w)


def rect(x0, y0, x1, y1, c=INK):
    d.rectangle((x0, y0, x1, y1), fill=c)


def hline(x0, x1, y, c=INK, w=1):
    d.line((x0, y, x1, y), fill=c, width=w)


def vline(x, y0, y1, c=INK, w=1):
    d.line((x, y0, x, y1), fill=c, width=w)


def tri(points, c=INK):
    d.polygon(points, fill=c)


def pt(x, top, s, scale=1, bold=False, extra=0):
    fn = pf.bold_draw if bold else pf.draw
    return fn(img, x, top + FONT_ASCENT * scale, s, scale, extra)


def tw(s, scale=1, extra=0):
    return pf.text_w(s, scale, extra)


# ================= 顶部状态栏（复用主菜单样式） =================
STATUS_H = 32
ICON_KW = dict(ss=1, width_px=1)
pt(6, 6, "09:41", scale=2)
pt(70, 10, "2026-11-24", extra=-1)   # 与固件 text12 返回的 cursor+8 对齐

def icon_text_group(icon_name, text, cx):
    group_w = 18 + 2 + tw(text)
    sx = cx - group_w // 2
    img.paste(lr.icon(icon_name, 18, **ICON_KW), (sx, 7))
    pt(sx + 20, 11, text)

icon_text_group("thermometer-sun", "26°C", 170)
icon_text_group("droplets", "45%", 225)
img.paste(lr.icon("wifi", 18, **ICON_KW), (300 - 9, 7))
img.paste(lr.icon("bluetooth", 18, **ICON_KW), (322 - 9, 7))
# 电池格子
bx = 365 - (28 + 3 + tw("75%")) // 2
frame(bx, 10, bx + 24, 22)
rect(bx + 25, 14, bx + 27, 18)
for k in range(4):
    qx = bx + 2 + k * 5
    if k < 3:
        rect(qx, 12, qx + 3, 20)
    else:
        frame(qx, 12, qx + 3, 20)
pt(bx + 31, 12, "75%")
rect(0, STATUS_H, W - 1, STATUS_H + 2)   # 3px 粗横线

# ================= 播放器标题条（对齐天气页：x=10 / top=40 / y=56 通栏 1px 细线） =================
text_sd(10, 40, "MUSIC 音乐")
text_sd(392 - text_sd_w("PLAYLIST 歌单 12 首"), 40, "PLAYLIST 歌单 12 首")
hline(0, W - 1, 56, w=1)

# ================= 专辑封面：纯线条同心方框 + 对角线（无网点） =================
fx0, fy0, fx1, fy1 = 14, 64, 90, 140
frame(fx0, fy0, fx1, fy1)
frame(fx0 + 7, fy0 + 7, fx1 - 7, fy1 - 7)
frame(fx0 + 14, fy0 + 14, fx1 - 14, fy1 - 14)
frame(fx0 + 21, fy0 + 21, fx1 - 21, fy1 - 21)
rect(fx0 + 27, fy0 + 27, fx1 - 27, fy1 - 27)
d.line((fx0, fy1, fx1, fy0), fill=INK)
d.line((fx0 + 1, fy1, fx1 - 1, fy0), fill=INK)

# ================= 曲目信息 =================
pt(100, 66, "MIDNIGHT DRIVE", scale=2, bold=True)
# ARTIST / ALBUM 是粗体标签，宽度不同；按最宽者统一中文列起点，让「歌手/专辑」与值上下左对齐
_info_x = 100
_artist_end = pt(_info_x, 92, "ARTIST", bold=True)
_album_end = pt(_info_x, 110, "ALBUM", bold=True)
_zh_x = max(_artist_end, _album_end) + 8
text_sd(_zh_x, 94, "歌手 NEON ECHO")
text_sd(_zh_x, 112, "专辑 夜行集")
text_sd(100, 128, "2:14 / 4:07")

# ================= 右侧竖栏 =================
vline(376, 64, 145)
vy = 64  # 与左侧封面方框上沿 fy0=64 对齐
for i in range(10):
    y0 = vy + i * 6
    if i >= 4:
        rect(382, y0, 390, y0 + 4)
    else:
        frame(382, y0, 390, y0 + 4)
# 喇叭图标
img.paste(music_icon(VOL_ICON[0], 18, VOL_ICON[1]), (379, 131))

# ================= 进度条 =================
frame(14, 150, 366, 162)
rect(15, 151, 240, 161)
pt(14, 165, "2:14")
# 4:07 右对齐
pt(366 - tw("4:07"), 165, "4:07")

# ================= 播放控制按钮 =================
bx = [14, 88, 162, 236, 310]
bw = 68
by0, by1 = 186, 224
cy = (by0 + by1) // 2
for x in bx:
    frame(x, by0, x + bw, by1)

ICON_PX = 24
for i, (name, source) in enumerate(PLAY_ICONS):
    ic = music_icon(name, ICON_PX, source)
    img.paste(ic, (bx[i] + (bw - ICON_PX) // 2, cy - ICON_PX // 2))
text_sd(bx[0] + 16, 227, "上一曲")
text_sd(bx[1] + 24, 227, "暂停")
text_sd(bx[2] + 16, 227, "下一曲")
text_sd(bx[3] + 6, 227, "LOOP 单曲")
text_sd(bx[4] + 2, 227, "SHUFFLE 关")

# ================= NEXT UP（对齐天气页底部信息行：x=10 / top=267 / 操作栏上方无横线） =================
text_sd(10, 267, "NEXT UP 下一首 · LOST SIGNAL · 已缓存 3 首")

# ================= 底部操作栏（原图 TRACK / A PLAY / B BACK） =================
BAR_Y = 282
hline(0, W - 1, BAR_Y)
# ◀▶ 方向键
tri([(26, BAR_Y + 5), (18, BAR_Y + 9), (26, BAR_Y + 13)])
tri([(34, BAR_Y + 5), (42, BAR_Y + 9), (34, BAR_Y + 13)])
pt(48, BAR_Y + 6, "TRACK")
text_sd(48 + tw("TRACK") + 4, BAR_Y + 7, "切歌")
vline(124, BAR_Y + 3, H - 3)
# A 键
d.rounded_rectangle((130, BAR_Y + 4, 144, BAR_Y + 15), radius=2, fill=INK)
pf.draw(img, 135, BAR_Y + 6 + pf.FONT_ASCENT, "A", 1, 0, PAPER)
pt(150, BAR_Y + 5, "PLAY")
text_sd(150 + tw("PLAY") + 4, BAR_Y + 7, "播放")
vline(224, BAR_Y + 3, H - 3)
# B 键
d.rounded_rectangle((230, BAR_Y + 4, 244, BAR_Y + 15), radius=2, fill=INK)
pf.draw(img, 235, BAR_Y + 6 + pf.FONT_ASCENT, "B", 1, 0, PAPER)
pt(250, BAR_Y + 5, "BACK")
text_sd(250 + tw("BACK") + 4, BAR_Y + 7, "返回")
# 手柄指示 4 格
for k in range(4):
    gx = W - 40 + k * 9
    if k < 3:
        rect(gx, BAR_Y + 5, gx + 6, BAR_Y + 13)
    else:
        frame(gx, BAR_Y + 5, gx + 6, BAR_Y + 13)

_out = "music_preview.png" if ICON_SET == "mix" else f"music_preview_{ICON_SET}.png"
img.save(_out)
zoom = img.resize((img.width * 3, img.height * 3), Image.NEAREST)
zoom.save(_out.replace(".png", "_zoom.png"))
print("saved", _out, img.size, "icons=", ICON_SET)
