#!/usr/bin/env python3
"""离线预览「AI 状态页 · 方案 B 信息版」在 400x300 反射屏上的样子（仅评估用，未落地固件）。

参考用户提供的 AI ASSISTANT 截图，保留识别度最高的三件事：
  - 对话气泡流：用户请求（右）+ AI 回复（左，带要点列表）+ THINKING 状态气泡；
  - 右侧 QUICK 快捷功能栏（摘要 / 翻译 / 定时 / 天气）；
  - 底部麦克风状态条（麦克风 + 音量柱 + MIC 已开启）。
400x300 单色屏放不下截图全部内容，故压缩为双栏，且严格 1bit：
PIL "1" 模式，无灰度、无抗锯齿、不用网点（dither）——气泡用白底细框，不用截图里的网点底纹。

运行（在 tests/ 目录）：python3 ai_preview_b.py
输出：ai_preview_b.png（400x300）+ ai_preview_b_zoom.png（1200x900）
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


def pt(x, top, s, scale=1, bold=False, extra=0, c=INK):
    fn = pf.bold_draw if bold else pf.draw
    return fn(img, x, top + FONT_ASCENT * scale, s, scale, extra, c)


def pts(x, top, s, extra=0, c=INK):
    return pf.small_draw(img, x, top + pf.SMALL_ASCENT, s, 1, extra, c)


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
rect(0, STATUS_H, W - 1, STATUS_H + 2)

# ================= 标题条：机器人图标 + AI ASSISTANT + 模型/在线状态 =================
img.paste(lr.pixelart_icon("robot-face", 16), (10, 40))
pt(30, 41, "AI ASSISTANT", bold=True)
text_sd(30 + tw("AI ASSISTANT") + 4, 42, "AI 助手")
_model = "MODEL WorkBuddy · ONLINE 在线"
text_sd(392 - text_sd_w(_model), 42, _model)
hline(0, W - 1, 56, w=1)

# ================= 状态行：工作状态 + 连接状态（响应显式化） =================
text_sd(10, 60, "STATUS 状态 执行中 · 8 / 12")
_conn = "PC 已连接 · 响应 0.4s"
text_sd(392 - text_sd_w(_conn), 60, _conn)
hline(0, W - 1, 74, w=1)

# ================= 主区域左栏：对话气泡流 x=8..284，y=76..246 =================
# 用户气泡（右对齐，带右向小尾巴）
_user = "分析 Q3 财报数据"
uw = text_sd_w(_user)
ux0 = 282 - uw - 14
frame(ux0, 80, 282, 110)
text_sd(ux0 + 7, 86, _user)
tri([(282, 93), (288, 97), (282, 101)])

# AI 回复气泡（左对齐，两行要点）
frame(12, 116, 258, 174)
pts(20, 120, "WorkBuddy")
text_sd(20, 132, "正在读取 12 个文件")
for i, line in enumerate(("已完成 8 / 12", "状态 执行中")):
    y = 148 + i * 14
    rect(22, y + 3, 26, y + 7)
    text_sd(32, y, line)
tri([(12, 132), (6, 136), (12, 140)])

# THINKING 气泡（左对齐，过渡态文案替代纯图形脉冲，单色屏必须靠文字表达状态）
frame(12, 182, 260, 214)
rect(20, 187, 22, 198)
pt(28, 186, "THINKING", bold=True)
text_sd(28 + tw("THINKING") + 6, 187, "执行中")
text_sd(28, 200, "已收到 · 正在处理，请稍候")
tri([(12, 194), (6, 198), (12, 202)])

# 进度日志（与气泡内容不重复：只记时间戳事件 + 响应时延）
pt(12, 218, "LOG", bold=True)
text_sd(12 + tw("LOG") + 6, 218, "14:30 会话开始 · 14:31 连接 PC")
text_sd(12 + tw("LOG") + 6, 232, "14:32 同步状态 · 响应 0.4s")

# ================= 主区域右栏：QUICK 快捷功能 x=292..390 =================
vline(288, 76, 246)
pt(294, 78, "QUICK", bold=True)
text_sd(294 + tw("QUICK") + 4, 78, "快捷")
QUICK = [
    ("SUMMARY", "摘要", "file-text"),
    ("TRANSLATE", "翻译", None),
    ("TIMER", "定时", "clock"),
    ("WEATHER", "天气", "cloud-sun"),
]
for i, (eng, zh, icon_name) in enumerate(QUICK):
    y = 92 + i * 38
    frame(292, y, 390, y + 36)
    frame(296, y + 4, 318, y + 32)
    if icon_name:
        img.paste(lr.pixelart_icon(icon_name, 18), (298, y + 11))
    else:
        # pixelarticons 没有翻译图标，照参考图用「文A」直绘
        text_sd(300, y + 12, "文")
        pt(309, y + 14, "A", bold=True)
    # 仅 TRANSLATE 需要收紧字距，避免顶到按钮右边框；其余保持常规粗体字距
    pt(324, y + 8, eng, bold=True, extra=-1 if eng == "TRANSLATE" else 0)
    text_sd(324, y + 22, zh)

# ================= 底部麦克风状态条 y=250..276 =================
frame(10, 250, 390, 276)
d.rounded_rectangle((18, 254, 28, 268), radius=5, outline=INK)
d.line((23, 268, 23, 272), fill=INK)
hline(19, 27, 273)
for i, hgt in enumerate((4, 7, 10, 13, 10, 7)):
    gx = 38 + i * 7
    rect(gx, 270 - hgt, gx + 3, 270)
text_sd(88, 256, "MIC 已开启 · 按住 A 说话")

# ================= 底部按键提示栏（两版统一：SELECT 详情 / A TALK 说话 / B BACK 返回） =================
BAR_Y = 282
hline(0, W - 1, BAR_Y)
img.paste(lr.icon("dpad", 12, ss=1, width_px=1), (8, BAR_Y + 4))
pt(30, BAR_Y + 6, "SELECT", bold=True)
text_sd(30 + tw("SELECT") + 4, BAR_Y + 7, "详情")
vline(124, BAR_Y + 3, H - 3)
d.rounded_rectangle((130, BAR_Y + 4, 144, BAR_Y + 15), radius=2, fill=INK)
pf.draw(img, 135, BAR_Y + 6 + pf.FONT_ASCENT, "A", 1, 0, PAPER)
pt(150, BAR_Y + 5, "TALK", bold=True)
text_sd(150 + tw("TALK") + 4, BAR_Y + 7, "说话")
vline(224, BAR_Y + 3, H - 3)
d.rounded_rectangle((230, BAR_Y + 4, 244, BAR_Y + 15), radius=2, fill=INK)
pf.draw(img, 235, BAR_Y + 6 + pf.FONT_ASCENT, "B", 1, 0, PAPER)
pt(250, BAR_Y + 5, "BACK", bold=True)
text_sd(250 + tw("BACK") + 4, BAR_Y + 7, "返回")
for k in range(4):
    gx = W - 40 + k * 9
    if k < 3:
        rect(gx, BAR_Y + 5, gx + 6, BAR_Y + 13)
    else:
        frame(gx, BAR_Y + 5, gx + 6, BAR_Y + 13)

img.save("ai_preview_b.png")
img.resize((W * 3, H * 3), Image.NEAREST).save("ai_preview_b_zoom.png")
print("saved ai_preview_b.png", img.size, "mode", img.mode)
