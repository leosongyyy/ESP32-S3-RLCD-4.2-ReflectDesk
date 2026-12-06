#!/usr/bin/env python3
"""离线预览「AI 状态页 · 方案 A 简洁版」在 400x300 反射屏上的样子（最终固件实现版）。

数据取自 PC 端 192.168.31.91:8791/status 的真实快照（WorkBuddy 会话标题 /
上下文用量百分比 / 过渡态文案 / HTTP 往返时延），与固件 main/ui/ui_ai.cpp 一致。

约束：
  - 1bit 反射屏：PIL "1" 模式，无灰度、无抗锯齿、不用网点（dither）。
  - 中文走 sd-assets/font/fusion_pixel_12.bin 全量字库（FPX1），英文数字走内置
    Fusion Pixel 12px 点阵；机器人图标复用主菜单的 pixelarticons。
  - 顶部状态栏 / 标题条 / 底部按键栏与 music_preview.py、news_preview.py 同款。

运行（在 tests/ 目录）：python3 ai_preview_a.py
输出：ai_preview_a.png（400x300）+ ai_preview_a_zoom.png（1200x900）
"""
import pathlib
import struct

from PIL import Image, ImageDraw

import lucide_raster as lr
import pixel_font as pf
from fusion_pixel_font import FONT_ASCENT, GLYPHS

# ---- 加载 sdcard 全量字库（FPX1），路径解析与现有预览脚本一致 ----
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

W, H = 400, 300
INK, PAPER = 0, 255
img = Image.new("1", (W, H), PAPER)
d = ImageDraw.Draw(img)


def glyph_for(ch):
    cp = ord(ch)
    if cp >= 0x80 and cp in SD_GLYPHS:
        return SD_GLYPHS[cp], True
    return GLYPHS.get(cp), False


def text_sd(x, top, s, scale=1, extra=0, c=INK):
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
                                 glyph_top + r * scale + scale - 1), fill=c)
        cx += dw * scale + extra
    return cx


def text_sd_w(s, scale=1, extra=0):
    return sum((glyph_for(c)[0][4] if glyph_for(c)[0] else 6) * scale + extra for c in s)


def text_sd_bold(x, top, s, scale=1, c=INK):
    """CJK 伪粗体：同串错位 1px 重画。"""
    text_sd(x, top, s, scale=scale, c=c)
    return text_sd(x + 1, top, s, scale=scale, c=c)


def frame(x0, y0, x1, y1, c=INK, w=1):
    d.rectangle((x0, y0, x1, y1), outline=c, width=w)


def rect(x0, y0, x1, y1, c=INK):
    d.rectangle((x0, y0, x1, y1), fill=c)


def hline(x0, x1, y, c=INK, w=1):
    d.line((x0, y, x1, y), fill=c, width=w)


def vline(x, y0, y1, c=INK, w=1):
    d.line((x, y0, x, y1), fill=c, width=w)


def pt(x, top, s, scale=1, bold=False, extra=0, c=INK):
    fn = pf.bold_draw if bold else pf.draw
    return fn(img, x, top + FONT_ASCENT * scale, s, scale, extra, c)


def tw(s, scale=1, extra=0):
    return pf.text_w(s, scale, extra)


# ================= 顶部状态栏（与 music_preview.py 同款，时间换成 14:32） =================
STATUS_H = 32
ICON_KW = dict(ss=1, width_px=1)
pt(6, 6, "14:32", scale=2)
pt(70, 10, "2026-12-06", extra=-1)


def icon_text_group(icon_name, text, cx):
    group_w = 18 + 2 + tw(text)
    sx = cx - group_w // 2
    img.paste(lr.icon(icon_name, 18, **ICON_KW), (sx, 7))
    pt(sx + 20, 11, text)


icon_text_group("thermometer-sun", "26°C", 170)
icon_text_group("droplets", "45%", 225)
img.paste(lr.icon("wifi", 18, **ICON_KW), (300 - 9, 7))
img.paste(lr.icon("bluetooth", 18, **ICON_KW), (322 - 9, 7))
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

# ================= 标题条（x=10 / top=40 / y=56 通栏细线） =================
_end = pt(10, 40, "AI", bold=True)
text_sd(_end + 4, 40, "状态")
text_sd(392 - text_sd_w("AGENT STATUS"), 40, "AGENT STATUS")
hline(0, W - 1, 56, w=1)

# ================= Agent 身份区 y=64..116 =================
img.paste(lr.pixelart_icon("robot-face", 40), (14, 68))
pt(66, 68, "WorkBuddy", scale=2, bold=True)
text_sd(66, 94, "AGENT 当前跟随")
hline(14, 386, 116)

# ================= 工作状态区 y=120..190（真实快照：上下文用量替代演示进度） =================
text_sd(14, 120, "STATE 状态 · WORKING")
text_sd(14, 136, "执行中", scale=3)
pt(300, 138, "44 %", scale=2, bold=True)
text_sd(300, 162, "上下文")
frame(14, 176, 386, 184)
rect(15, 177, 15 + round(371 * 44 / 100), 183)
hline(14, 386, 190)

# ================= 会话标题 + 状态气泡 y=196..264 =================
text_sd(14, 196, "TASK 会话")
text_sd_bold(14, 212, "反射屏游戏机")
frame(14, 230, 386, 264)
rect(18, 235, 20, 246)                       # 气泡左侧强调竖条
text_sd(26, 234, "请求已收到 · 正在处理会话")
text_sd(26, 249, "同步 20:25 · 响应 380ms")

# ================= 连接状态行 y=266..279（响应显式化：连接 + 时延 + 同步时刻） =================
text_sd(14, 268, "PC 已连接 · 响应 380ms · 同步 20:25")

# ================= 底部按键提示栏（两版统一：SELECT 详情 / A TALK 说话 / B BACK 返回） =================
BAR_Y = 282
hline(0, W - 1, BAR_Y)
img.paste(lr.icon("dpad", 12, ss=1, width_px=1), (8, BAR_Y + 4))
pt(30, BAR_Y + 6, "SELECT", bold=True)
text_sd(30 + tw("SELECT") + 4, BAR_Y + 7, "详情")
vline(124, BAR_Y + 3, H - 3)
d.rounded_rectangle((130, BAR_Y + 4, 144, BAR_Y + 15), radius=2, fill=INK)
pf.draw(img, 135, BAR_Y + 6 + pf.FONT_ASCENT, "A", 1, 0, PAPER)
pt(150, BAR_Y + 5, "SYNC", bold=True)
text_sd(150 + tw("SYNC") + 4, BAR_Y + 7, "同步")
vline(224, BAR_Y + 3, H - 3)
d.rounded_rectangle((230, BAR_Y + 4, 244, BAR_Y + 15), radius=2, fill=INK)
pf.draw(img, 235, BAR_Y + 6 + pf.FONT_ASCENT, "B", 1, 0, PAPER)
pt(250, BAR_Y + 5, "BACK")
text_sd(250 + tw("BACK") + 4, BAR_Y + 7, "返回")
for k in range(4):
    gx = W - 40 + k * 9
    if k < 3:
        rect(gx, BAR_Y + 5, gx + 6, BAR_Y + 13)
    else:
        frame(gx, BAR_Y + 5, gx + 6, BAR_Y + 13)

img.save("ai_preview_a.png")
img.resize((W * 3, H * 3), Image.NEAREST).save("ai_preview_a_zoom.png")
print("saved ai_preview_a.png", img.size, "mode", img.mode)
