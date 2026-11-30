#!/usr/bin/env python3
"""离线预览「GAMES 游戏」页在 400x300 1bit 反射屏上的新版式。

版式来源：用户给的参考图（游戏库：左封面 + 右列表 + 底部上次游玩），
但状态栏与底部操作栏改用主菜单那套（与阅读/音乐页一致，status_bar 共享模块），
题头字号与阅读模块的「BOOKS 书库」完全一致（12px 粗体英文 + 12px 粗体中文）。

字库与固件同源：
  - 12px 中英混排 = fusion_pixel_12（tests/pixel_font.py，卡上全字库同款）
  - 8px 小字 = fusion_pixel_8（VOL 标签、元信息）
  - 图标 = pixelarticons（tests/icons/pixelart/），走 lr.pixelart_icon()
  - 状态栏图标仍用 Lucide（pixelarticons 无湿度/蓝牙/十字键）

运行：cd RLCD_CLOCK/tests && python3 game_preview.py
输出：game_preview.png / game_preview_empty.png（3 倍最近邻放大）
"""

import pathlib

from PIL import Image, ImageDraw

import lucide_raster as lr
import pixel_font as pf

W, H = 400, 300
INK, PAPER = 0, 255

# ---------- 版式常量（与 ui_game.cpp 将要落地的几何一致） ----------
STATUS_H = 32
HEADER_TOP = 40            # 与阅读页 SHELF_HEADER_TOP+2 对齐
CONTENT_Y0 = 58
CONTENT_Y1 = 246
LEFT_X0, LEFT_X1 = 8, 191      # 184 宽，与阅读书库格同宽
RIGHT_X0, RIGHT_X1 = 208, 391
FOOTER_LINE_Y = 256
FOOTER_TOP = 260
BAR_Y = 282

ICON_CX = [170, 225, 300, 322, 365]
ICON_KW = dict(ss=1, width_px=1)


class Sheet:
    """一张 1bit 画布 + 与固件同源的绘制原语。"""

    def __init__(self):
        self.img = Image.new("1", (W, H), PAPER)
        self.d = ImageDraw.Draw(self.img)

    # 文本
    def tw(self, s, scale=1, extra=0):
        return pf.text_w(s, scale, extra)

    def pt(self, x, top, s, scale=1, extra=0, c=INK):
        return pf.draw(self.img, x, top + pf.FONT_ASCENT * scale, s, scale, extra, c)

    def ptb(self, x, top, s, scale=1, extra=0, c=INK):
        return pf.bold_draw(self.img, x, top + pf.FONT_ASCENT * scale, s, scale, extra, c)

    def pt_center(self, cx, top, s, scale=1, extra=0, c=INK, bold=False):
        x = cx - self.tw(s, scale, extra) // 2
        return self.ptb(x, top, s, scale, extra, c) if bold else self.pt(x, top, s, scale, extra, c)

    def pts(self, x, top, s, extra=0, c=INK):
        return pf.small_draw(self.img, x, top + pf.SMALL_ASCENT, s, 1, extra, c)

    def pts_right(self, x1, top, s, extra=0, c=INK):
        return self.pts(x1 - pf.small_text_w(s, 1, extra), top, s, extra, c)

    # 图形
    def px(self, x, y, c=INK):
        if 0 <= x < W and 0 <= y < H:
            self.d.point((x, y), fill=c)

    def rect(self, x0, y0, x1, y1, c=INK):
        self.d.rectangle((x0, y0, x1, y1), fill=c)

    def frame(self, x0, y0, x1, y1, c=INK):
        self.d.rectangle((x0, y0, x1, y1), outline=c)

    def hline(self, x0, x1, y, c=INK):
        self.d.line((x0, y, x1, y), fill=c)

    def vline(self, x, y0, y1, c=INK):
        self.d.line((x, y0, x, y1), fill=c)

    def icon(self, name, x, y):
        self.img.paste(lr.icon(name, 18, **ICON_KW), (x, y))

    def pa(self, name, size, x, y):
        self.img.paste(lr.pixelart_icon(name, size), (x, y))


# ---------- 状态栏（与 status_bar 共享模块一致） ----------
def draw_status_bar(s, batt=75):
    s.pt(6, 6, "09:41", scale=2)
    s.pt(6 + s.tw("09:41", 2) + 6 + 8, 10, "2026-11-29", extra=-1)

    def group(icon_name, text, cx):
        gw = 18 + 2 + s.tw(text)
        sx = cx - gw // 2
        s.icon(icon_name, sx, 7)
        s.pt(sx + 20, 11, text)

    group("thermometer-sun", "26°C", ICON_CX[0])
    group("droplets", "45%", ICON_CX[1])
    s.icon("wifi", ICON_CX[2] - 9, 7)
    s.icon("bluetooth-off", ICON_CX[3] - 9, 7)

    pct = "%d%%" % batt
    gw = 28 + 3 + s.tw(pct)
    bx = ICON_CX[4] - gw // 2
    s.frame(bx, 10, bx + 24, 22)
    s.rect(bx + 25, 14, bx + 27, 18)
    filled = 4 if batt >= 75 else 3 if batt >= 50 else 2 if batt >= 25 else 1
    for k in range(4):
        qx = bx + 2 + k * 5
        (s.rect if k < filled else s.frame)(qx, 12, qx + 3, 20)
    s.pt(bx + 31, 12, pct)

    s.rect(0, STATUS_H, W - 1, STATUS_H + 2)


# ---------- 题头：与阅读模块 BOOKS 书库 同字号 ----------
def draw_header(s, right_text):
    # 题头整行不加粗（用户明确要求）：12px 里加粗中文会糊成块，英文一起走常规
    # 才有一致的观感，靠字母间距与字号和正文拉开层次。
    x = s.pt(10, HEADER_TOP, "GAMES")
    s.pt(x + 6, HEADER_TOP, "游戏")
    en, zh = right_text.split(" ")
    rx = RIGHT_X1 - (s.tw(en) + 6 + s.tw(zh))
    s.pt(rx, HEADER_TOP, en)
    s.pt(rx + s.tw(en) + 6, HEADER_TOP, zh)


# ---------- 左栏：封面位（暂用「标题卡」，固件没有 ROM 封面图） ----------
def draw_cover_panel(s, title, lines, size_text, ext_text):
    s.frame(LEFT_X0, CONTENT_Y0, LEFT_X1, CONTENT_Y1)
    cx = (LEFT_X0 + LEFT_X1) // 2

    # 大标题：24px（12px 两倍），最多两行，居中
    n = len(lines)
    top = 76 if n == 1 else 70
    for i, line in enumerate(lines):
        s.pt_center(cx, top + i * 27, line, scale=2)

    # 插画位：gamepad 64px（后续可换成 TF 卡里的封面位图）
    art = lr.pixelart_icon("gamepad", 63)   # 21x17 墨迹 ×3 整数放大，线条才不抖
    s.img.paste(art, (cx - 31, 140 if n > 1 else 146))

    s.hline(LEFT_X0 + 6, LEFT_X1 - 6, 208)
    s.pts(LEFT_X0 + 6, 215, size_text)
    s.pts_right(LEFT_X1 - 6, 215, ext_text)


# ---------- 右栏：选择列表 ----------
ROWS = 6
ROW_PITCH = 25
ROW_TOP = 82


def draw_list_panel(s, names, selected, total):
    s.frame(RIGHT_X0, CONTENT_Y0, RIGHT_X1, CONTENT_Y1)

    # 表头
    x = s.ptb(RIGHT_X0 + 6, 62, "SELECT")
    s.pt(x + 6, 62, "选择游戏")

    for i, name in enumerate(names[:ROWS]):
        y = ROW_TOP + i * ROW_PITCH
        if i == selected:
            # 右向实心三角：左边垂直、右边收到中点，9 行高 5 列宽
            for k in range(9):
                w = 5 - abs(4 - k)
                s.hline(RIGHT_X0 + 8, RIGHT_X0 + 8 + w - 1, y + 2 + k)
            # 固件里选中行不加粗（12px 中文加粗会糊成块），只靠三角标记
            s.pt(RIGHT_X0 + 20, y, name)
        else:
            s.pt(RIGHT_X0 + 20, y, name)

    # 底部计数条
    s.hline(RIGHT_X0 + 1, RIGHT_X1 - 1, 224)
    label = "%d GAMES  ·  共 %d 个" % (total, total)
    s.pt(RIGHT_X0 + 6, 228, label)


# ---------- 底部：上次游玩 + 总时长 + 音量 ----------
def draw_footer(s, last_time, total_time, vol_step, vol_pct, no_history=False):
    s.hline(0, W - 1, FOOTER_LINE_Y)
    if no_history:
        s.pt(10, FOOTER_TOP, "还没有记录")
        _volume_cells(s, vol_step)
        return 10
    x = s.ptb(10, FOOTER_TOP, "LAST PLAYED")
    s.pt(x + 6, FOOTER_TOP, "上次游玩")
    x = s.pt(x + 6 + s.tw("上次游玩") + 8, FOOTER_TOP, last_time)
    s.pt(x + 8, FOOTER_TOP, "·")
    x = s.pt(x + 12, FOOTER_TOP, "累计")
    s.pt(x + 4, FOOTER_TOP, total_time)

    _volume_cells(s, vol_step)
    return x


def _volume_cells(s, vol_step, focused=False):
    """底栏右端的 5 格音量。focused=True 时整组反白（与固件 draw_volume_block 一致）。"""
    cells_w = 5 * 6 + 4 * 2
    gx = RIGHT_X1 - cells_w
    gx0 = gx - 28
    if focused:
        s.rect(gx0, 258, RIGHT_X1, 277)
    ink = PAPER if focused else INK
    s.pts(gx - 24, FOOTER_TOP + 3, "VOL", c=ink)
    for k in range(5):
        bx = gx + k * 8
        if k < vol_step:
            s.rect(bx, FOOTER_TOP + 2, bx + 5, FOOTER_TOP + 11, c=ink)
        else:
            s.frame(bx, FOOTER_TOP + 2, bx + 5, FOOTER_TOP + 11, c=ink)


# ---------- 底部操作栏（主菜单同款） ----------
def draw_action_bar(s):
    s.hline(0, W - 1, BAR_Y)
    s.img.paste(lr.icon("dpad", 12, ss=1, width_px=1), (8, BAR_Y + 4))
    s.pt(30, BAR_Y + 6, "MOVE", extra=-1)
    s.pt(30 + s.tw("MOVE", extra=-1) + 4, BAR_Y + 6, "选择")
    s.vline(88, BAR_Y + 3, H - 3)

    s.d.rounded_rectangle((94, BAR_Y + 4, 108, BAR_Y + 15), radius=2, fill=INK)
    s.pt(99, BAR_Y + 6, "A", c=PAPER)
    s.pt(113, BAR_Y + 5, "START")
    s.pt(113 + s.tw("START") + 4, BAR_Y + 6, "开始")
    s.vline(186, BAR_Y + 3, H - 3)

    s.d.rounded_rectangle((192, BAR_Y + 4, 206, BAR_Y + 15), radius=2, fill=INK)
    s.pt(197, BAR_Y + 6, "B", c=PAPER)
    s.pt(211, BAR_Y + 5, "BACK")
    s.pt(211 + s.tw("BACK") + 4, BAR_Y + 6, "返回")

    for k in range(4):
        bx = W - 40 + k * 9
        (s.rect if k < 1 else s.frame)(bx, BAR_Y + 5, bx + 6, BAR_Y + 13)


ROMS = [
    "SUPER MARIO LAND",
    "TETRIS",
    "THE LEGEND OF ZELDA",
    "POKEMON RED",
    "METROID II",
    "KIRBY'S DREAM LAND",
]


def render_with_games():
    s = Sheet()
    draw_status_bar(s)
    draw_header(s, "LIBRARY 游戏库")
    # 没有封面图时，封面位显示所选游戏的名称（此处选中项 = SUPER MARIO LAND）
    draw_cover_panel(s, "SUPER MARIO LAND", ["SUPER MARIO", "LAND"], "512 KB", ".GB")
    draw_list_panel(s, ROMS, 0, 6)
    draw_footer(s, "最近 21:14", "3h 22m", 3, 60)
    draw_action_bar(s)
    return s


def render_empty():
    s = Sheet()
    draw_status_bar(s)
    draw_header(s, "LIBRARY 游戏库")
    s.frame(LEFT_X0, CONTENT_Y0, RIGHT_X1, CONTENT_Y1)
    cx = W // 2
    s.pt_center(cx, 100, "未检测到 TF 卡")
    s.pt_center(cx, 132, "把 .gb / .gbc 文件拷进 TF 卡")
    s.pt_center(cx, 152, "根目录下的 rom/gb 文件夹")
    s.pt_center(cx, 190, "TF 卡未挂载", bold=False)
    s.hline(0, W - 1, FOOTER_LINE_Y)
    s.pt(10, FOOTER_TOP, "插卡后自动重扫")
    draw_action_bar(s)
    return s


# 真机上的实际数据：TF 卡 rom/gb 里就这几个（macOS 的 ._xxx 资源叉会被
# rom_store 的隐藏文件过滤挡掉，不会进列表）。
ROMS_CARD = ["口袋妖怪黄", "魂斗罗", "坦克大战", "噗呦噗呦"]


def render_card_data():
    s = Sheet()
    draw_status_bar(s)
    draw_header(s, "LIBRARY 游戏库")
    # 没有封面图 → 封面位写所选游戏名；中文 5 字在 2 倍字下 120px，单行放得下
    draw_cover_panel(s, "口袋妖怪黄", ["口袋妖怪黄"], "1.0 MB", ".GB")
    draw_list_panel(s, ROMS_CARD, 0, len(ROMS_CARD))
    draw_footer(s, "", "", 3, 60, no_history=True)
    draw_action_bar(s)
    return s


def main():
    # 固件里中文一律取 TF 卡全字库，预览也并入同一份，ROM 名才不会画成方框
    card_font = pathlib.Path(__file__).resolve().parent.parent.parent / "sd-assets" / "font" / "fusion_pixel_12.bin"
    if card_font.exists():
        pf.load_card_font(card_font)

    for sheet, out in ((render_with_games(), "game_preview.png"),
                       (render_empty(), "game_preview_empty.png"),
                       (render_card_data(), "game_preview_card.png")):
        sheet.img.resize((W * 3, H * 3), Image.NEAREST).save(out)
        print("wrote", out)


if __name__ == "__main__":
    main()
