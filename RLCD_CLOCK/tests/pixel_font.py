#!/usr/bin/env python3
"""用取模字库在 1bit PIL 画布上渲染文本。

默认主字库 fusion_pixel_font.py（12px，含中文），另备小字库
fusion_pixel_8_font.py（8px，仅 ASCII）用于卡片里的英文副标题。
BDF 位图行 MSB 左对齐：第 col 列 = 行值 bit (row_bytes*8-1-col)。
y 基准：字形顶部落在 (baseline - ascent + yoff)，与 BDF 坐标一致。
"""
import fusion_pixel_8_font as small
import fusion_pixel_font as main
from fusion_pixel_font import FONT_ASCENT, FONT_DESCENT, FONT_SIZE

INK, PAPER = 0, 255
SMALL_ASCENT = small.FONT_ASCENT   # 8px 小字的大写墨迹高，供按顶部对齐用


def _text_w(glyphs, s, scale, extra):
    adv = 0
    for ch in s:
        g = glyphs.get(ord(ch))
        adv += (g[4] if g else 6) * scale + extra
    return adv


def _draw(img, glyphs, ascent, x, baseline, s, scale, extra, c, fallback_dot):
    px = img.load()
    W, H = img.size
    cx = x
    for ch in s:
        g = glyphs.get(ord(ch))
        if g is None:
            if fallback_dot and ch.strip():
                for yy in range(ascent * scale):
                    for xx in range(5 * scale):
                        if xx in (0, 5 * scale - 1) or yy in (0, ascent * scale - 1):
                            X, Y = cx + xx, baseline - ascent * scale + yy
                            if 0 <= X < W and 0 <= Y < H:
                                px[X, Y] = c
            cx += 6 * scale + extra
            continue
        w, h, xoff, yoff, dw, row_bytes, rows = g
        # BDF yoff 是字形底边相对基线的偏移(向上为正)，顶边 = yoff + h
        top = baseline - (yoff + h) * scale
        for r, row in enumerate(rows):
            for col in range(w):
                if row & (1 << (row_bytes * 8 - 1 - col)):
                    for sy in range(scale):
                        for sx in range(scale):
                            X = cx + (xoff + col) * scale + sx
                            Y = top + r * scale + sy
                            if 0 <= X < W and 0 <= Y < H:
                                px[X, Y] = c
        cx += dw * scale + extra
    return cx


def load_card_font(path, ascent=FONT_ASCENT):
    """把 TF 卡上的全字库（FPX1）并入预览字库。

    固件里中文一律取卡上的 fusion_pixel_12.bin（见 main/ui/ui_pixel_text.cpp），
    内置子集只兜底。预览要画 ROM 名、书名这类运行时才出现的汉字，
    必须把这份字库读进来，否则全是方框。

    两套字库的 y 基准不同：内置是「相对基线」的 yoff，卡上是「相对行顶」的
    ytop。换算 yoff = ascent - ytop - h，之后 _draw 的公式两边就一致了。
    """
    import pathlib
    import struct

    data = pathlib.Path(path).read_bytes()
    if data[:4] != b"FPX1":
        raise ValueError("bad font magic")
    count, _px, _line_h, _ascent, blob_bytes = struct.unpack("<HHHHI", data[4:16])
    base = 16
    blob_start = base + count * 11
    blob = data[blob_start:blob_start + blob_bytes]

    added = 0
    for i in range(count):
        e = data[base + i * 11: base + (i + 1) * 11]
        cp, off = struct.unpack("<HI", e[:6])
        w, h, xoff = e[6], e[7], e[8]
        ytop = struct.unpack("<b", e[9:10])[0]
        dw = e[10]
        if cp < 0x80:
            continue          # 卡上字库不含 ASCII，西文继续用内置的
        rb = (w + 7) // 8
        rows = []
        for r in range(h):
            v = 0
            for b in range(rb):
                v = (v << 8) | blob[off + r * rb + b]
            rows.append(v)
        main.GLYPHS[cp] = (w, h, xoff, ascent - ytop - h, dw, rb, rows)
        added += 1
    return added


# 主字库（12px，含中文）
def text_w(s, scale=1, extra=0):
    return _text_w(main.GLYPHS, s, scale, extra)


def draw(img, x, baseline, s, scale=1, extra=0, c=INK, fallback_dot=True):
    return _draw(img, main.GLYPHS, main.FONT_ASCENT, x, baseline, s,
                 scale, extra, c, fallback_dot)


def draw_center(img, cx, baseline, s, scale=1, extra=0, c=INK):
    draw(img, cx - text_w(s, scale, extra) // 2, baseline, s, scale, extra, c)


# 粗体绘制（参考图是 12px 粗像素体，笔画 2px、字腔小）。
# 把每个置位像素向右/向下各扩 1 个目标像素；thick 固定 1px，
# 因此 scale=1 时笔画 2px，scale=4 的大字笔画 5px，与参考图一致。
def _draw_bold(img, glyphs, ascent, x, baseline, s, scale, extra, c,
               thick=1, thick_y=None):
    px = img.load()
    W, H = img.size
    cx = x
    ty = thick if thick_y is None else thick_y
    for ch in s:
        g = glyphs.get(ord(ch))
        if g is None:
            if ch.strip():
                for yy in range(ascent * scale + ty):
                    for xx in range(5 * scale + thick):
                        if xx < thick or yy < ty or \
                           xx >= 5 * scale or yy >= ascent * scale:
                            X, Y = cx + xx, baseline - ascent * scale + yy
                            if 0 <= X < W and 0 <= Y < H:
                                px[X, Y] = c
            cx += 6 * scale + extra
            continue
        w, h, xoff, yoff, dw, row_bytes, rows = g
        top = baseline - (yoff + h) * scale
        for r, row in enumerate(rows):
            for col in range(w):
                if row & (1 << (row_bytes * 8 - 1 - col)):
                    X0 = cx + (xoff + col) * scale
                    Y0 = top + r * scale
                    for sy in range(scale + ty):
                        for sx in range(scale + thick):
                            X, Y = X0 + sx, Y0 + sy
                            if 0 <= X < W and 0 <= Y < H:
                                px[X, Y] = c
        cx += dw * scale + extra
    return cx


def bold_text_w(s, scale=1, extra=0):
    """粗体字宽，末尾 1px 膨胀不计入，避免字距被撑开。"""
    return _text_w(main.GLYPHS, s, scale, extra)


def bold_draw(img, x, baseline, s, scale=1, extra=0, c=INK):
    return _draw_bold(img, main.GLYPHS, main.FONT_ASCENT, x, baseline,
                      s, scale, extra, c)


def bold_draw_center(img, cx, baseline, s, scale=1, extra=0, c=INK):
    bold_draw(img, cx - bold_text_w(s, scale, extra) // 2, baseline,
              s, scale, extra, c)


def small_bold_draw(img, x, baseline, s, scale=1, extra=0, c=INK):
    return _draw_bold(img, small.GLYPHS, small.FONT_ASCENT, x, baseline,
                      s, scale, extra, c)


# 小字库（8px，仅 ASCII），用于卡片英文副标题
def small_text_w(s, scale=1, extra=0):
    return _text_w(small.GLYPHS, s, scale, extra)


def small_draw(img, x, baseline, s, scale=1, extra=0, c=INK):
    return _draw(img, small.GLYPHS, small.FONT_ASCENT, x, baseline, s,
                 scale, extra, c, False)


def small_draw_center(img, cx, baseline, s, scale=1, extra=0, c=INK):
    small_draw(img, cx - small_text_w(s, scale, extra) // 2,
               baseline, s, scale, extra, c)
