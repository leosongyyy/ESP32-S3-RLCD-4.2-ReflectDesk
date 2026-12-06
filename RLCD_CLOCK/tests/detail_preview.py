#!/usr/bin/env python3
"""离线预览 AI 状态页「详细视图」（预览方案 B，去掉右栏 QUICK）的 400x300 1bit 样子。

版式与固件 main/ui/ui_ai.cpp 的 draw_detail_title / draw_detail_status /
draw_detail_view / draw_detail_mic / draw_bottom_bar 一一对应：
  y=0..34   顶部状态栏（时间/日期/温湿度/WiFi/蓝牙/电量）—— 真机由 status_bar_draw() 画，
            这里照 ai_preview_b.py 那段原样复制，保证和真机同一套版式
  y=35..40  页面顶部空隙（不画东西，别让状态栏压到标题条）
  y=41/42   标题条 AI ASSISTANT + AI 助手 + MODEL ... · ONLINE/离线，线 56
  y=60      状态行 STATUS ... / 响应 x.xs，线 74
  y=80..246 气泡流：用户气泡（右对齐）→ AI 回复气泡 → THINKING（仅 active）
  y=250..276 MIC 条（语音未接入，写「待启用」，电平柱是静态的）
  y=282..300 底栏 [A] VIEW 视图 | [B] BACK 返回 | SYNC 同步

严格 1bit：PIL "1" 模式，白底黑线，气泡白底细框，无灰度、无网点、无抗锯齿。
运行（在 tests/ 目录）：python3 detail_preview.py
输出：tests/ai_preview_detail.png（400x300）+ tests/ai_preview_detail_zoom.png（1200x900）
"""
import pathlib
import struct
import sys

from PIL import Image, ImageDraw

import lucide_raster as lr
import pixel_font as pf
from fusion_pixel_font import FONT_ASCENT, GLYPHS

HERE = pathlib.Path(__file__).resolve().parent

# ---- 加载 sdcard 全量字库（FPX1），路径解析与 ai_preview_b.py 一致 ----
_SD_FONT = next(
    (p for p in (
        HERE.parents[1] / "sd-assets/font/fusion_pixel_12.bin",
        HERE.parents[2] / "sd-assets/font/fusion_pixel_12.bin",
    ) if p.exists()),
    None,
)
SD_GLYPHS = {}
if _SD_FONT:
    _data = _SD_FONT.read_bytes()
    if _data[:4] == b"FPX1":
        _count, _px, _lh, _asc, _blob = struct.unpack_from("<HHHHI", _data, 4)
        _base = 16 + _count * 11
        for _i in range(_count):
            cp, off, w, h, xoff, ytop, dw = struct.unpack_from("<HIBBBBB", _data, 16 + _i * 11)
            if ytop >= 128:
                ytop -= 256
            rb = (w + 7) // 8
            blob = _data[_base + off: _base + off + rb * h]
            SD_GLYPHS[cp] = (w, h, xoff, ytop, dw, rb,
                             [int.from_bytes(blob[r * rb:(r + 1) * rb], "big") for r in range(h)])

W, H = 400, 300
INK, PAPER = 0, 255
img = Image.new("1", (W, H), PAPER)
d = ImageDraw.Draw(img)


def glyph_for(ch):
    cp = ord(ch)
    if cp >= 0x80 and cp in SD_GLYPHS:
        return SD_GLYPHS[cp], True
    return GLYPHS.get(cp), False


# ---------- 12px 中英混排（对应固件 text12） ----------
def t12(x, top, s, scale=1, c=INK):
    cx = x
    for ch in s:
        g, sd = glyph_for(ch)
        if not g:
            cx += 6 * scale
            continue
        w, h, xoff, yoff, dw, rb, rows = g
        gt = top + yoff * scale if sd else (top + 9 * scale) - (yoff + h) * scale
        for r in range(h):
            val = rows[r]
            for col in range(w):
                if val & (1 << (rb * 8 - 1 - col)):
                    d.rectangle((cx + (xoff + col) * scale, gt + r * scale,
                                 cx + (xoff + col) * scale + scale - 1,
                                 gt + r * scale + scale - 1), fill=c)
        cx += dw * scale
    return cx


def w12(s, scale=1):
    t = 0
    for ch in s:
        g, _ = glyph_for(ch)
        t += (g[4] if g else 6) * scale
    return t


def fit(s, max_w, scale=1):
    out = ""
    for ch in s:
        if w12(out + ch, scale) > max_w:
            break
        out += ch
    return out


def wrap(s, max_w, max_lines, scale=1):
    """按像素宽折行，行为与固件 wrap_text12 一致：达到行数上限还有剩余就补 "..."。"""
    lines, cur = [], ""
    for ch in s:
        if cur and w12(cur + ch, scale) > max_w:
            lines.append(cur)
            cur = ch
            if len(lines) == max_lines:
                lines[-1] += "..."
                return "\n".join(lines)
        else:
            cur += ch
    if cur:
        lines.append(cur)
    return "\n".join(lines[:max_lines])


def frame(x0, y0, x1, y1):
    d.rectangle((x0, y0, x1, y1), outline=INK)


def rect(x0, y0, x1, y1):
    d.rectangle((x0, y0, x1, y1), fill=INK)


def hl(x0, x1, y):
    d.line((x0, y, x1, y), fill=INK)


def vl(x, y0, y1):
    d.line((x, y0, x, y1), fill=INK)


# ---------- 8px 小字（对应固件 text8） ----------
def t8(x, top, s, bold=False):
    fn = pf.bold_draw if bold else pf.draw
    return fn(img, x, top + pf.SMALL_ASCENT, s, 1, 0, INK)


def w8(s):
    return pf.text_w(s)


def pt(x, top, s, scale=1, bold=False, extra=0, c=INK):
    fn = pf.bold_draw if bold else pf.draw
    return fn(img, x, top + FONT_ASCENT * scale, s, scale, extra, c)


def tw(s, scale=1, extra=0):
    return pf.text_w(s, scale, extra)


# ================= 顶部状态栏 y=0..34（照抄 ai_preview_b.py:112-145） =================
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

# ================= 以下 y 从 41 起（35..40 是页面顶部空隙） =================

# ---- 模拟数据（与真机日志里的快照同形）----
SOURCE = "workbuddy"
STATE = "working"
STATUSTEXT = "8 / 12"
# 项目标题：来自 status.sessionTitle（没有就 status.title），显示在顶部状态行左侧。
SESSION_TITLE = "分析 Q3 财报数据"
# 用户原话：语音通道 kind 9 CAPTION 接入前恒为空，右侧气泡不画（真实行为）。
USER_TEXT = ""
# AI 回复正文：speech.displayContent。
BODY = ("正在读取 12 个文件，已完成 8 / 12，状态执行中。"
        "预计还需 20 秒完成剩余文件，完成后会整理要点。")
RTT_MS = 412

KL, KR, BLL, BLR, KBOT = 10, 386, 12, 382, 246
STEP = 14

# ---- 标题条（draw_detail_title）----
x = t8(KL, 41, "AI ASSISTANT", bold=True)
x = t12(x + 4, 42, "AI 助手")
_line = "MODEL %s · %s" % (SOURCE.upper(), "ONLINE 在线")
_f = fit(_line, max(40, KR - x - 16))
t12(KR - w12(_f), 42, _f)
hl(0, W - 1, 56)

# ---- 状态行（draw_detail_status）：左=项目标题原文，右=STATE · 响应 ----
_left = SESSION_TITLE if SESSION_TITLE else STATE.upper()
_right = "%s · 响应 %d.%ds" % (STATE.upper(), RTT_MS // 1000, (RTT_MS % 1000) // 100)
rw = w12(_right)
_f = fit(_left, max(40, KR - KL - rw - 10))
t12(KL, 60, _f)
t12(KR - rw, 60, _right)
hl(0, W - 1, 74)


def tail_r(x1, y):
    hl(x1, x1 + 4, y)
    hl(x1, x1 + 2, y + 2)
    hl(x1, x1, y + 4)


def tail_l(x0, y):
    hl(x0 - 4, x0, y)
    hl(x0 - 2, x0, y + 2)
    hl(x0, x0, y + 4)


# ---- 用户气泡（右对齐，有字幕才画；本轮 USER_TEXT 恒空，故不画）----
y0 = 80
y = y0
if USER_TEXT:
    ulines = wrap(USER_TEXT, 340, 3).split("\n")
    bx0 = max(KL, BLR - (max(w12(l) for l in ulines) + 14))
    bh = max(30, len(ulines) * STEP + 12)
    frame(bx0, y0, BLR, y0 + bh)
    for i, l in enumerate(ulines):
        t12(bx0 + 7, y0 + 6 + i * STEP, l)
    tail_r(BLR, y0 + bh // 2 - 2)
    y = y0 + bh + 6

# ---- AI 气泡 + THINKING（含空间不足的牺牲顺序）----
ai_top = y
avail = KBOT - ai_top
HINTS = {
    "working": "已收到 · 正在处理，请稍候",
    "thinking": "思考中 · 正在整理答案",
    "tool_running": "调用工具中 · 请稍候",
    "speaking": "正在朗读 · 可说停止",
    "waiting_user": "等待你确认",
}
hint = HINTS.get(STATE.lower())
bw = wrap(BODY, 356, 14)
blines = len(bw.split("\n"))
think_h = 32 if hint else 0
think_lines = 2 if hint else 0
ai_h = 16 + blines * STEP + 6
if hint and think_lines == 2 and ai_h + 8 + think_h > avail:
    think_h, think_lines = 18, 1
if hint and think_h > 0 and ai_h + 8 + think_h > avail:
    think_h, think_lines = 0, 0
room = avail - (8 + think_h if think_h else 0)
if ai_h > room:
    ai_h = room
    fitn = (ai_h - 22) // STEP
    if blines > 0:
        bw = wrap(BODY, 356, fitn) if fitn > 0 else ""
        blines = len(bw.split("\n")) if bw else 0
if ai_h < 22:
    ai_h = 22
frame(BLL, ai_top, BLR, ai_top + ai_h)
t8(20, ai_top + 4, SOURCE)
if blines > 0:
    for i, l in enumerate(bw.split("\n")):
        t12(20, ai_top + 16 + i * STEP, l)
tail_l(BLL, ai_top + 14)
if think_h > 0:
    ty = ai_top + ai_h + 8
    frame(BLL, ty, BLR, ty + think_h)
    rect(20, ty + 5, 22, ty + 16)
    tx = t8(28, ty + 4, "THINKING", bold=True)
    t12(tx + 6, ty + 5, STATE.upper())
    if think_lines == 2 and hint:
        t12(28, ty + 18, fit(hint, 348))
    tail_l(BLL, ty + 12)

# ---- MIC 条（语音未接入：只写「待启用」，6 根静态柱）----
frame(KL, 250, KR, 276)
frame(19, 255, 27, 265)
for px, py in ((19, 255), (27, 255), (19, 265), (27, 265)):
    d.point((px, py), fill=PAPER)
vl(23, 266, 271)
hl(19, 27, 272)
for i, hgt in enumerate((4, 7, 10, 13, 10, 7)):
    gx = 38 + i * 7
    rect(gx, 270 - hgt, gx + 3, 270)
t12(88, 256, "MIC 待启用 · 语音通道未接入")

# ---- 底栏（[A] VIEW 视图 | [B] BACK 返回 | SYNC 同步 纯文字）----
BAR = 282
hl(0, W - 1, BAR)


def cap(cx2):
    d.rounded_rectangle((cx2, BAR + 4, cx2 + 14, BAR + 15), radius=2, fill=INK)


def white_text(x, top, s):
    """键帽里的白字：与 text12 同度量，只是墨色取白。"""
    t12(x, top, s, 1, PAPER)


cap(8)
white_text(13, BAR + 6, "A")
x = t12(28, BAR + 5, "VIEW")
x = t12(x + 4, BAR + 6, "视图")
vl(x + 14, BAR + 3, H - 3)
bcap = x + 22
cap(bcap)
white_text(bcap + 5, BAR + 6, "B")
x = t12(bcap + 20, BAR + 5, "BACK")
x = t12(x + 4, BAR + 6, "返回")
sy = w12("SYNC") + 4 + w12("同步")
sx = 348 - sy
if sx < x + 24:
    sx = x + 24
vl(sx - 10, BAR + 3, H - 3)
x = t12(sx, BAR + 5, "SYNC")
t12(x + 4, BAR + 6, "同步")
for k in range(4):
    gx = W - 40 + k * 9
    if k < 3:
        rect(gx, BAR + 5, gx + 6, BAR + 13)
    else:
        frame(gx, BAR + 5, gx + 6, BAR + 13)

img.save(HERE / "ai_preview_detail.png")
img.resize((W * 3, H * 3), Image.NEAREST).save(HERE / "ai_preview_detail_zoom.png")
print("detail: status bar y=0..%d, title top=41/42, rule 56, status 60, rule 74, "
      "bubbles %d..%d, thinking %s, mic 250..276, bar 282..300"
      % (STATUS_H + 2, ai_top, ai_top + ai_h + (8 + think_h if think_h else 0),
         ("%d..%d" % (ai_top + ai_h + 8, ai_top + ai_h + 8 + think_h)) if think_h else "none"))
print("saved", img.size, img.mode)
