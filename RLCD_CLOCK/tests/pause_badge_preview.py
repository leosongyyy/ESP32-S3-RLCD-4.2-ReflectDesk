"""模拟器暂停角标的离线预览（400x300 1bpp，与固件同一套常量）。

对应的固件实现是 main/game/gameboy_fb.cpp 的 game_fb_draw_pause_badge()。
改那边的框/文字坐标时，把这里的常量一起改，然后重跑这个脚本确认排版。

    python3 pause_badge_preview.py
    -> pause_badge_preview.png（3 倍放大）

背景画成 2x2 棋盘格，用来模拟「角标压在游戏画面中间调上」的对比度，
真机上背后是什么画面都有可能，黑底白框必须在最亮和最暗的场景里都看得出来。
"""
import pathlib

from PIL import Image, ImageDraw

import pixel_font as pf

W, H = 400, 300

# ---- 与 gameboy_fb.cpp 保持一致 ----
BOX_X0, BOX_X1 = 120, 279
BOX_Y0, BOX_Y1 = 110, 186
BAR_W = 10
BAR_Y0, BAR_Y1 = 120, 151
BAR_LEFT_X, BAR_RIGHT_X = 182, 208
HINT_TOP = 160
HINT = "按住双键 1.5 秒退出"
ASCENT12 = 9


def main():
    card_font = (pathlib.Path(__file__).resolve().parent.parent.parent
                 / "sd-assets" / "font" / "fusion_pixel_12.bin")
    if card_font.exists():
        pf.load_card_font(card_font)

    img = Image.new("1", (W, H), 255)
    d = ImageDraw.Draw(img)

    # 模拟游戏画面：2x2 棋盘格（中间调），角标区域之外也铺满
    for y in range(0, H, 2):
        for x in range(0, W, 2):
            if ((x // 2) + (y // 2)) % 2 == 0:
                d.rectangle([x, y, x + 1, y + 1], fill=0)

    # 角标：黑底 + 白框
    d.rectangle([BOX_X0, BOX_Y0, BOX_X1, BOX_Y1], fill=0)
    d.rectangle([BOX_X0, BOX_Y0, BOX_X1, BOX_Y0 + 1], fill=255)
    d.rectangle([BOX_X0, BOX_Y1 - 1, BOX_X1, BOX_Y1], fill=255)
    d.rectangle([BOX_X0, BOX_Y0, BOX_X0 + 1, BOX_Y1], fill=255)
    d.rectangle([BOX_X1 - 1, BOX_Y0, BOX_X1, BOX_Y1], fill=255)

    # 两条竖杠（暂停符号）
    d.rectangle([BAR_LEFT_X, BAR_Y0, BAR_LEFT_X + BAR_W - 1, BAR_Y1], fill=255)
    d.rectangle([BAR_RIGHT_X, BAR_Y0, BAR_RIGHT_X + BAR_W - 1, BAR_Y1], fill=255)

    # 提示文字：行顶 + ascent = 基线
    hint_w = pf.text_w(HINT)
    pf.draw(img, (W - hint_w) // 2, HINT_TOP + ASCENT12, HINT, c=255)

    img.resize((W * 3, H * 3), Image.NEAREST).save("pause_badge_preview.png")
    # 顺带打一行度量，改文案时能立刻看出会不会顶到框
    print("hint width =", hint_w, "box inner width =", BOX_X1 - BOX_X0 - 3)


if __name__ == "__main__":
    main()
