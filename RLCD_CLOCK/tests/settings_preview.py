#!/usr/bin/env python3
"""离线预览「SETTINGS 设置」页的新版式（400x300 1bit 反射屏）。

版式来源：用户给的设置页参考图 —— 左侧图标标签列（选中项带点阵底），
右侧按组分卡片，卡片标题行下压一条分隔线，最后一行是信息脚注。
但状态栏与底部操作栏改用主菜单那套（与阅读/游戏/音乐页一致）。

菜单项按 2026-11-29 确认的表：3 组 12 项
  网络   WiFi 配网 / 同步时间 / 同步天气 / 天气城市
  声音   提示音量 / 音乐音量 / 提示音色 / 提醒时段
  系统   蓝牙手柄 / 离线模式 / 网络检测 / 关于本机

字库与固件同源：12px = fusion_pixel_12（并入卡上全字库，汉字才不画方框），
8px = fusion_pixel_8（仅 ASCII），图标 = lucide 描边体。

运行：cd RLCD_CLOCK/tests && python3 settings_preview.py
输出：settings_preview_network.png / _sound.png / _system.png，
      settings_preview_invert.png（选中态换反白，供对比选型）
"""

import pathlib

from PIL import Image, ImageDraw

import lucide_raster as lr
import pixel_font as pf

W, H = 400, 300
INK, PAPER = 0, 255

# ---------- 版式常量（后续 ui_settings_page.cpp 落地时对齐这份几何） ----------
STATUS_H = 32
HEADER_TOP = 40
CONTENT_Y0 = 56
CONTENT_Y1 = 266
TAB_X0, TAB_X1 = 8, 130          # 左标签列 122 宽
CARD_X0, CARD_X1 = 136, 392      # 右卡片列 256 宽
TAB_H = 70                       # 3 个标签铺满 56..266
CARD_TITLE_H = 20
ROW_H = 24
FOOT_H = 18
BAR_Y = 282
ROW_ICON = 18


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

    def ptb(self, x, top, s, extra=0, c=INK):
        return pf.bold_draw(self.img, x, top + pf.FONT_ASCENT, s, 1, extra, c)

    def pt_right(self, x1, top, s, extra=0, c=INK):
        return self.pt(x1 - self.tw(s, 1, extra), top, s, 1, extra, c)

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

    def frame(self, x0, y0, x1, y1, c=INK, w=1):
        self.d.rectangle((x0, y0, x1, y1), outline=c, width=w)

    def hline(self, x0, x1, y, c=INK):
        self.d.line((x0, y, x1, y), fill=c)

    def vline(self, x, y0, y1, c=INK):
        self.d.line((x, y0, x, y1), fill=c)

    # 图标
    def icon(self, name, size, x, y, c=INK):
        ico = lr.icon(name, size, ss=1, width_px=1).convert("1")
        mask = ico.point(lambda p: 255 if p < 128 else 0)
        self.img.paste(Image.new("1", (size, size), c), (x, y), mask)

    def pin(self, x, y):
        self.d.ellipse((x + 2, y + 1, x + 14, y + 12), outline=INK, width=2)
        self.hline(x + 6, x + 9, y + 6)
        self.hline(x + 6, x + 9, y + 9)
        self.d.polygon([(x + 3, y + 10), (x + 13, y + 10), (x + 8, y + 17)], fill=INK)

    def info(self, x, y):
        self.d.ellipse((x + 2, y + 1, x + 14, y + 13), outline=INK, width=2)
        self.hline(x + 7, x + 9, y + 4)
        self.vline(x + 8, y + 6, y + 10)


# ---------- 状态栏（主菜单同款） ----------
ICON_CX = [170, 225, 300, 322, 365]


def draw_status_bar(s, batt=75):
    s.pt(6, 6, "09:41", scale=2)
    s.pt(6 + s.tw("09:41", 2) + 6 + 8, 10, "2026-11-29", extra=-1)

    def group(icon_name, text, cx):
        gw = 18 + 2 + s.tw(text)
        sx = cx - gw // 2
        s.icon(icon_name, 18, sx, 7)
        s.pt(sx + 20, 11, text)

    group("thermometer-sun", "26°C", ICON_CX[0])
    group("droplets", "45%", ICON_CX[1])
    s.icon("wifi", 18, ICON_CX[2] - 9, 7)
    s.icon("bluetooth-off", 18, ICON_CX[3] - 9, 7)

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


# ---------- 题头 ----------
def draw_header(s, page_index, page_total):
    # 齿轮按 12px 文字的墨迹中心对齐：字墨迹落在 top..top+10，中心 top+5，
    # 18px 图标的墨迹在框内偏下 1px，所以框顶要放到 top-4 才是视觉居中。
    s.icon("settings", 18, 8, HEADER_TOP - 4)
    x = s.pt(32, HEADER_TOP, "SETTINGS")
    s.pt(x + 6, HEADER_TOP, "设置")
    s.pts_right(CARD_X1, 44, "PAGE %d / %d" % (page_index, page_total))


# ---------- 左标签列 ----------
TABS = [
    ("wifi", "NETWORK", "网络"),
    ("volume-2", "SOUND", "声音"),
    ("settings", "SYSTEM", "系统"),
]


def draw_tabs(s, selected):
    """选中标签走反白（实心黑底 + 纸色字/图标）。不用网点底纹：400px 屏上
    50% 点阵垫在 12px 字下面会糊成一团灰块，参考图那份只在 1080px 稿子里成立。"""
    s.frame(TAB_X0, CONTENT_Y0, TAB_X1, CONTENT_Y1)
    for i, (icon_name, en, zh) in enumerate(TABS):
        y0 = CONTENT_Y0 + i * TAB_H
        y1 = y0 + TAB_H
        is_sel = i == selected
        fg = INK
        if i:
            s.hline(TAB_X0 + 1, TAB_X1 - 1, y0)
        if is_sel:
            s.rect(TAB_X0 + 1, y0 + 1, TAB_X1 - 1, y1 - 1)
            fg = PAPER
        cy = y0 + (TAB_H - 34) // 2
        s.icon(icon_name, 26, TAB_X0 + 8, cy, c=fg)
        s.pt(TAB_X0 + 40, cy + 1, en, c=fg)
        s.pt(TAB_X0 + 40, cy + 17, zh, c=fg)


# ---------- 控制件 ----------
def draw_switch(s, x1, ytop, on):
    """34x16 胶囊开关。开 = 实心轨道 + 纸色圆钮在右；关 = 空心轨道 + 墨色圆钮在左。"""
    x0 = x1 - 34
    y0, y1 = ytop, ytop + 15
    if on:
        s.d.rounded_rectangle((x0, y0, x1, y1), radius=8, fill=INK)
        s.d.ellipse((x1 - 14, y0 + 1, x1 - 2, y1 - 1), fill=PAPER)
    else:
        s.d.rounded_rectangle((x0, y0, x1, y1), radius=8, outline=INK)
        s.d.ellipse((x0 + 3, y0 + 3, x0 + 12, y1 - 3), fill=INK)


def draw_chevron(s, x1, ytop):
    cx = x1 - 6
    for k in range(4):
        s.hline(cx - 4 + k, cx - 3 + k, ytop + 4 + k)
        s.hline(cx - 4 + k, cx - 3 + k, ytop + 12 - k)


CELL_W = {5: (5, 2), 10: (4, 1)}


def cells_w(total):
    cw, gap = CELL_W[total]
    return total * cw + (total - 1) * gap


def draw_cells(s, x1, ytop, filled, total):
    cw, gap = CELL_W[total]
    x = x1 - cells_w(total)
    for k in range(total):
        bx = x + k * (cw + gap)
        if k < filled:
            s.rect(bx, ytop, bx + cw - 1, ytop + 9)
        else:
            s.frame(bx, ytop, bx + cw - 1, ytop + 9)


def radios_w(count):
    dot, num_w, gap = 9, 6, 10
    return count * (dot + 2 + num_w) + (count - 1) * gap


def draw_radios(s, x1, ytop, count, selected):
    """方块单选：未选中空心、选中填实，右侧跟 8px 序号。"""
    dot, num_w, gap = 9, 6, 10
    x = x1 - radios_w(count)
    for k in range(count):
        cx0 = x + k * (dot + 2 + num_w + gap)
        if k == selected:
            s.rect(cx0, ytop, cx0 + dot - 1, ytop + dot - 1)
        else:
            s.frame(cx0, ytop, cx0 + dot - 1, ytop + dot - 1)
        s.pts(cx0 + dot + 2, ytop + 1, str(k + 1))


def draw_row(s, y, icon, en, zh, value=None, control=None, amount=None,
             selected=False):
    if icon == "pin":
        s.pin(CARD_X0 + 6, y + 3)
    elif icon == "info":
        s.info(CARD_X0 + 6, y + 3)
    else:
        s.icon(icon, ROW_ICON, CARD_X0 + 6, y + 3)
    x = s.pt(CARD_X0 + 30, y + 6, en)
    s.pt(x + 5, y + 6, zh)

    if control == "chev":
        draw_chevron(s, CARD_X1 - 8, y + 5)
        vx = CARD_X1 - 25
    elif control == "switch_on":
        draw_switch(s, CARD_X1 - 8, y + 4, True)
        vx = CARD_X1 - 48
    elif control == "switch_off":
        draw_switch(s, CARD_X1 - 8, y + 4, False)
        vx = CARD_X1 - 48
    elif control == "cells5":
        draw_cells(s, CARD_X1 - 8, y + 7, amount, 5)
        vx = CARD_X1 - 14 - cells_w(5)
    elif control == "cells10":
        draw_cells(s, CARD_X1 - 8, y + 7, amount, 10)
        vx = CARD_X1 - 14 - cells_w(10)
    elif control == "radios":
        draw_radios(s, CARD_X1 - 8, y + 7, 4, amount)
        vx = CARD_X1 - 12 - radios_w(4)
    else:
        vx = CARD_X1 - 12
    if value:
        s.pt_right(vx, y + 5, value)

    if selected:
        # 与固件一致：选中行不反白，只用左右两条细竖线框住
        s.vline(CARD_X0 + 1, y - 2, y - 2 + ROW_H - 1)
        s.vline(CARD_X1 - 1, y - 2, y - 2 + ROW_H - 1)


def draw_card(s, ytop, en, zh, rows, foot, row_limit=None, focus_row=None):
    """一张分组卡片。row_limit 用在「下一组」露头：只画标题和前几行，
    且不封底边，读起来是「下面还有」。"""
    shown = rows if row_limit is None else rows[:row_limit]
    full = row_limit is None
    height = CARD_TITLE_H + len(shown) * ROW_H + (FOOT_H if foot and full else 0)
    if full:
        s.frame(CARD_X0, ytop, CARD_X1, ytop + height)
    else:
        s.hline(CARD_X0, CARD_X1, ytop)
        s.vline(CARD_X0, ytop, ytop + height)
        s.vline(CARD_X1, ytop, ytop + height)
    x = s.pt(CARD_X0 + 6, ytop + 4, en)
    s.pt(x + 5, ytop + 4, zh)
    s.hline(CARD_X0 + 1, CARD_X1 - 1, ytop + CARD_TITLE_H)
    for i, row in enumerate(shown):
        draw_row(s, ytop + CARD_TITLE_H + i * ROW_H + 2, *row,
                 selected=(i == focus_row))
    if foot and full:
        s.hline(CARD_X0 + 1, CARD_X1 - 1, ytop + height - FOOT_H)
        s.pt(CARD_X0 + 6, ytop + height - FOOT_H + 3, foot)
    return height


# ---------- 三组数据 ----------
NETWORK_ROWS = [
    ("wifi", "WiFi", "配网", "已连接 HOME-5G", "chev"),
    ("repeat-2", "SYNC", "同步时间", "10:32", "chev"),
    ("cloud-sun", "WEATHER", "同步天气", "12°C 晴", "chev"),
    ("pin", "CITY", "天气城市", "自动", "chev"),
]
SOUND_ROWS = [
    ("volume-2", "VOLUME", "提示音量", "60%", "cells5", 3),
    ("music-2", "MUSIC", "音乐音量", "6", "cells10", 6),
    ("music", "TONE", "提示音色", "", "radios", 1),
    ("timer", "CHIME", "提醒时段", "7:00-22:00", "chev"),
]
SYSTEM_ROWS = [
    ("bluetooth", "GAMEPAD", "蓝牙手柄", "未连接", "chev"),
    ("wifi-off", "OFFLINE", "离线模式", "关", "switch_off"),
    ("audio-lines", "DIAGNOSE", "网络检测", "", "chev"),
    ("info", "ABOUT", "关于本机", "v1.2.3", "chev"),
]

CARDS = [
    ("NETWORK", "网络", NETWORK_ROWS, "WiFi 与密码在第一项里改"),
    ("SOUND", "声音", SOUND_ROWS, "提示音与音乐都走扬声器"),
    ("SYSTEM", "系统", SYSTEM_ROWS, "固件 v1.2.3"),
]

# 光标停在某一行时，脚注改显示这一行的功能简介（与固件 settings_item_hint 同文案）
HINTS = [
    ["手机连热点填 WiFi 密码", "用网络校准系统时间",
     "立刻拉一次天气数据", "不填则按所在位置自动选"],
    ["整点与番茄钟提示的响度", "背景音乐单独调节",
     "四种提示音，按 A 试听", "整点提醒的响铃时段"],
    ["配对后当方向键与 A B 用", "断网只留时钟与传感器",
     "查 WiFi 与服务器连通性", "固件版本与运行信息"],
]


def draw_action_bar(s):
    s.hline(0, W - 1, BAR_Y)
    s.icon("dpad", 12, 8, BAR_Y + 4)
    # 底栏与主菜单/游戏页共用同一套坐标，字距也必须是 -1，否则「浏览」会顶到分隔线
    x = s.pt(30, BAR_Y + 6, "MOVE", extra=-1)
    s.pt(x + 4, BAR_Y + 6, "浏览")
    s.vline(88, BAR_Y + 3, H - 3)

    s.d.rounded_rectangle((94, BAR_Y + 4, 108, BAR_Y + 15), radius=2, fill=INK)
    s.pt(99, BAR_Y + 6, "A", c=PAPER)
    s.pt(113, BAR_Y + 5, "EDIT")
    s.pt(113 + s.tw("EDIT") + 4, BAR_Y + 6, "修改")
    s.vline(186, BAR_Y + 3, H - 3)

    s.d.rounded_rectangle((192, BAR_Y + 4, 206, BAR_Y + 15), radius=2, fill=INK)
    s.pt(197, BAR_Y + 6, "B", c=PAPER)
    s.pt(211, BAR_Y + 5, "BACK")
    s.pt(211 + s.tw("BACK") + 4, BAR_Y + 6, "返回")

    for k in range(4):
        bx = W - 40 + k * 9
        (s.rect if k < 1 else s.frame)(bx, BAR_Y + 5, bx + 6, BAR_Y + 13)


def render(selected, focus_row=None):
    s = Sheet()
    draw_status_bar(s)
    draw_header(s, selected + 1, len(CARDS))
    draw_tabs(s, selected)

    en, zh, rows, foot = CARDS[selected]
    if focus_row is not None:
        foot = HINTS[selected][focus_row]
    # 三页一律从内容区顶部开始，最后一组下面没有「下一组」可露头就留白，
    # 不做居中特例：固件里少一个分支，翻页时卡片位置也不会跳。
    y = CONTENT_Y0
    y += draw_card(s, y, en, zh, rows, foot, focus_row=focus_row) + 6

    for i in range(selected + 1, len(CARDS)):
        if y + CARD_TITLE_H + ROW_H > CONTENT_Y1 - 2:
            break
        en, zh, rows, foot = CARDS[i]
        # 露头卡只放能完整落进内容区的行，宁可露一行也不要半行被裁
        limit = max(1, (CONTENT_Y1 - 2 - y - CARD_TITLE_H) // ROW_H)
        y += draw_card(s, y, en, zh, rows, foot, row_limit=min(limit, 2)) + 4

    draw_action_bar(s)
    return s


def main():
    card_font = (pathlib.Path(__file__).resolve().parent.parent.parent
                 / "sd-assets" / "font" / "fusion_pixel_12.bin")
    if card_font.exists():
        pf.load_card_font(card_font)

    outs = [
        (render(0), "settings_preview_network.png"),
        (render(1), "settings_preview_sound.png"),
        # 光标停在「提示音色」上：脚注换成这一行的功能简介
        (render(1, focus_row=2), "settings_preview_sound_focus.png"),
        (render(2), "settings_preview_system.png"),
    ]
    for sheet, name in outs:
        sheet.img.resize((W * 3, H * 3), Image.NEAREST).save(name)
        print("wrote", name)


if __name__ == "__main__":
    main()
