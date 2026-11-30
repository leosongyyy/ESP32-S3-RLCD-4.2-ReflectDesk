#!/usr/bin/env python3
"""离线预览「NEWS 新闻」页在 400x300 反射屏上的样子（仅评估用，未落地固件）。

数据源 rebang.today，分类 综合/科技/新闻/财经 各取今日前 10 条。
版式：状态栏与底部操作栏与 music_preview.py 完全同款；中间为
标题条 + 分类页签行 + 左侧新闻列表（4 行，选中行反白）+ 右侧 TOP 10 热度榜。

运行：python3 tests/news_preview.py
输出：tests/news_preview.png + tests/news_preview_zoom.png
"""
from PIL import Image, ImageDraw, ImageOps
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


def text_sd_bold(x, top, s, c=INK):
    """CJK 伪粗体：同串错位 1px 重画。返回末端 x。"""
    text_sd(x, top, s, c=c)
    return text_sd(x + 1, top, s, c=c)


def text_sd_trunc(x, top, s, max_w, c=INK, bold=False):
    """按 UTF-8 码点截断到 max_w 后绘制。返回实际画的字符串。"""
    out = ""
    w = 0
    for ch in s:
        g, _ = glyph_for(ch)
        cw = g[4] if g else 6
        if w + cw > max_w:
            break
        w += cw
        out += ch
    (text_sd_bold if bold else text_sd)(x, top, out, c=c)
    return out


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


def tw(s, scale=1, extra=0):
    return pf.text_w(s, scale, extra)


def icon_lucide(name, size=24):
    return lr.icon(name, size, ss=4, width_px=2)


def icon_pixelart(name, size=24):
    return lr.pixelart_icon(name, size)


# ================= 顶部状态栏（与 music_preview.py 同款） =================
STATUS_H = 32
ICON_KW = dict(ss=1, width_px=1)
pt(6, 6, "09:41", scale=2)
pt(70, 10, "2026-11-30", extra=-1)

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

# ================= 播放器标题条（对齐天气/音乐页：x=10 / top=40 / y=56 通栏细线） =================
_end = pt(10, 40, "NEWS", bold=True)
text_sd(_end + 4, 40, "新闻")
_right = "48 NEW · 今天 11-30"
text_sd(392 - text_sd_w(_right), 40, _right)
hline(0, W - 1, 56, w=1)

# ================= 分类页签行 y=58..74 =================
TABS = [("ALL", "综合"), ("TECH", "科技"), ("NEWS", "新闻"), ("FIN", "财经")]
ACTIVE_TAB = 1  # TECH 科技
tx = 4
for i, (eng, zh) in enumerate(TABS):
    w = tw(eng) + 4 + text_sd_w(zh)
    full = w + 16
    if i == ACTIVE_TAB:
        rect(tx, 58, tx + full - 1, 73)
        pt(tx + 8, 61, eng, bold=True, c=PAPER)
        text_sd(tx + 8 + tw(eng) + 4, 61, zh, c=PAPER)
    else:
        pt(tx + 8, 61, eng, bold=True)
        text_sd(tx + 8 + tw(eng) + 4, 61, zh)
    tx += full
    if i < len(TABS) - 1:
        vline(tx, 58, 73)
        tx += 1
_sync = "SYNC 09:40"
text_sd(392 - text_sd_w(_sync), 61, _sync)
hline(0, W - 1, 74, w=1)

# ================= 列表区 x=0..297，y=75..266 =================
NEWS_ROWS = [
    ("国产开源芯片发布 能效提升三成", "36氪 · 28.8万热度"),
    ("城市夜间公交延长运营至凌晨", "IT之家 · 23万热度"),
    ("小额跨境结算手续费下调", "财联社 · 15.2万热度"),
    ("像素艺术展本地巡展开幕", "知乎 · 9.8万热度"),
    ("大众与工会薪资谈判两小时破裂", "知乎 · 34万热度"),
]
ROW_H = 38
LIST_X1 = 297
for i, (title, meta) in enumerate(NEWS_ROWS):
    row = 75 + i * ROW_H
    selected = i == 0
    if selected:
        rect(0, row, LIST_X1, row + ROW_H - 1)
        # 行首 ▶ 三角（白）
        tri([(12, row + 19), (3, row + 13), (3, row + 25)], c=PAPER)
        text_sd_trunc(17, row + 3, title, LIST_X1 - 17 - 6, c=PAPER, bold=True)
        text_sd(17, row + 20, meta, c=PAPER)
    else:
        text_sd_trunc(8, row + 3, title, LIST_X1 - 8 - 6, bold=True)
        text_sd(8, row + 20, meta)
        if i < len(NEWS_ROWS) - 1:
            hline(8, 289, row + ROW_H - 1)

# ================= 右侧栏 x=299..399 =================
vline(298, 75, 266)
_end = pt(306, 82, "TOP 10", bold=True)
text_sd(_end + 3, 82, "热度榜")

# 前三条带热度条
TOP3 = [("01", "开源芯片", 0.80), ("02", "城市公交", 0.55), ("03", "跨境结算", 0.30)]
for i, (rank, kw, pct) in enumerate(TOP3):
    top = 100 + i * 20
    _end = pt(306, top, rank, bold=True)
    text_sd(_end + 3, top, kw)
    frame(306, top + 14, 390, top + 18)
    fill_w = round(82 * pct)
    if fill_w > 0:
        rect(307, top + 15, 307 + fill_w - 1, top + 17)

# 04..10 紧凑排列
REST = [("04", "像素艺术展"), ("05", "谷歌 Play"), ("06", "大众谈判"),
        ("07", "男篮世预赛"), ("08", "影视寒冬"), ("09", "张朝阳访谈"),
        ("10", "游泳协会回应")]
for i, (rank, kw) in enumerate(REST):
    top = 162 + i * 15
    _end = pt(306, top, rank, bold=True)
    text_sd(_end + 3, top, kw)

# ================= UNREAD 信息行 =================
_end = pt(10, 266, "UNREAD", bold=True)
text_sd(_end + 4, 266, "未读 12 · 长按 A 收藏 · 共 48 条今日更新")

# ================= 底部操作栏（与 music_preview.py 同款，第一组改 ▲▼） =================
BAR_Y = 282
hline(0, W - 1, BAR_Y)
tri([(26, BAR_Y + 1), (19, BAR_Y + 8), (33, BAR_Y + 8)])
tri([(26, BAR_Y + 17), (19, BAR_Y + 10), (33, BAR_Y + 10)])
pt(48, BAR_Y + 5, "MOVE", bold=True)
text_sd(48 + tw("MOVE") + 4, BAR_Y + 7, "浏览")
vline(124, BAR_Y + 3, H - 3)
d.rounded_rectangle((130, BAR_Y + 4, 144, BAR_Y + 15), radius=2, fill=INK)
pf.draw(img, 135, BAR_Y + 6 + pf.FONT_ASCENT, "A", 1, 0, PAPER)
pt(150, BAR_Y + 5, "READ")
text_sd(150 + tw("READ") + 4, BAR_Y + 7, "阅读")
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

_out = "news_preview.png"
img.save(_out)
zoom = img.resize((img.width * 3, img.height * 3), Image.NEAREST)
zoom.save(_out.replace(".png", "_zoom.png"))
print("saved", _out, img.size)
