#!/usr/bin/env python3
"""预览配网弹窗（叠在设置页之上）。

几何与固件 main/ui/ui_setup_dialog.cpp 一致：
  面板 320x176，居中于 400x300 → (40, 62) 起
  2px 黑边框、反白标题条、5 行信息、分隔线、底部提示
字体与主菜单同源：fusion_pixel_12（ASCII 内置 + 卡上全字库）。

运行：cd RLCD_CLOCK/tests && python3 setup_dialog_preview.py
输出：setup_dialog_preview.png（3 倍放大）
"""

import pathlib

from PIL import Image, ImageDraw

import pixel_font as pf

W, H = 400, 300
INK, PAPER = 0, 255

DLG_W, DLG_H = 320, 190
DLG_X = (W - DLG_W) // 2
DLG_Y = (H - DLG_H) // 2

BORDER = 2
TITLE_TOP = 2
TITLE_BOTTOM = 22
TITLE_TEXT_TOP = 6
ROW_TOP0 = 32
ROW_STEP = 22
LABEL_X = 12
VALUE_X = 46
VALUE_RIGHT = DLG_W - 12
DIVIDER_Y = 138
HINT_TOP = 144
HINT_EXIT_TOP = 159

TITLE = "SETUP MODE  配网模式"
HINT = "手机连上热点后自动弹出配网页"
HINT_EXIT = "长按 KEY 退出配网"
ROWS = [
    ("热点", "WeatherClock-0D1D"),
    ("密码", "12345678"),
    ("门户", "192.168.4.1"),
    ("路由", "MyHomeWiFi"),
    ("本机", "192.168.1.42"),
]
ASCENT = pf.FONT_ASCENT


def fit(s, max_w):
    if pf.text_w(s) <= max_w:
        return s
    out = ""
    for ch in s:
        if pf.text_w(out + ch + "...") > max_w:
            break
        out += ch
    return out + "..."


def main():
    card_font = (pathlib.Path(__file__).resolve().parent.parent.parent
                 / "sd-assets" / "font" / "fusion_pixel_12.bin")
    if card_font.exists():
        pf.load_card_font(card_font)

    # 背景：拿设置页「声音」组当底，模拟「设置里点 WiFi 配网」的场景。
    base = pathlib.Path("settings_preview_sound.png")
    if base.exists():
        img = Image.open(base).convert("1").resize((W, H), Image.NEAREST)
    else:
        img = Image.new("1", (W, H), PAPER)
    d = ImageDraw.Draw(img)

    x0, y0 = DLG_X, DLG_Y

    # 白底 + 2px 黑框
    d.rectangle((x0, y0, x0 + DLG_W - 1, y0 + DLG_H - 1), fill=PAPER)
    d.rectangle((x0, y0, x0 + DLG_W - 1, y0 + BORDER - 1), fill=INK)
    d.rectangle((x0, y0 + DLG_H - BORDER, x0 + DLG_W - 1, y0 + DLG_H - 1), fill=INK)
    d.rectangle((x0, y0, x0 + BORDER - 1, y0 + DLG_H - 1), fill=INK)
    d.rectangle((x0 + DLG_W - BORDER, y0, x0 + DLG_W - 1, y0 + DLG_H - 1), fill=INK)

    # 反白标题条
    d.rectangle((x0 + BORDER, y0 + TITLE_TOP,
                 x0 + DLG_W - BORDER - 1, y0 + TITLE_BOTTOM), fill=INK)
    tw = pf.text_w(TITLE)
    pf.draw(img, x0 + (DLG_W - tw) // 2, y0 + TITLE_TEXT_TOP + ASCENT,
            TITLE, c=PAPER)

    for i, (label, value) in enumerate(ROWS):
        top = y0 + ROW_TOP0 + i * ROW_STEP
        pf.draw(img, x0 + LABEL_X, top + ASCENT, label)
        pf.draw(img, x0 + VALUE_X, top + ASCENT,
                fit(value, VALUE_RIGHT - VALUE_X))

    d.rectangle((x0 + 12, y0 + DIVIDER_Y, x0 + DLG_W - 13, y0 + DIVIDER_Y), fill=INK)

    hw = pf.text_w(HINT)
    pf.draw(img, x0 + (DLG_W - hw) // 2, y0 + HINT_TOP + ASCENT, HINT)
    ew = pf.text_w(HINT_EXIT)
    pf.draw(img, x0 + (DLG_W - ew) // 2, y0 + HINT_EXIT_TOP + ASCENT, HINT_EXIT)

    out = "setup_dialog_preview.png"
    img.resize((W * 3, H * 3), Image.NEAREST).save(out)
    print("wrote", out)


if __name__ == "__main__":
    main()
