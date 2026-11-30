#!/usr/bin/env python3
"""生成 GB2312 -> Unicode 映射表，供固件把 GBK 编码的中文标签转成 UTF-8。

GB2312 的区位排列是线性的：index = (hi - 0xA1) * 94 + (lo - 0xA1)，
hi 取 0xA1..0xF7，lo 取 0xA1..0xFE，共 87 * 94 = 8178 个位置。
大部分位置有字，用 0 表示该位置无字符。

输出 main/music/gbk_table.h，固件里 O(1) 查表，约 16KB 常量。
"""
import pathlib

ROWS = range(0xA1, 0xF8)
COLS = range(0xA1, 0xFF)
TOTAL = len(ROWS) * 94

table = [0] * TOTAL
filled = 0
for hi in ROWS:
    for lo in COLS:
        idx = (hi - 0xA1) * 94 + (lo - 0xA1)
        try:
            ch = bytes([hi, lo]).decode("gb2312")
        except UnicodeDecodeError:
            continue
        cp = ord(ch)
        if cp <= 0xFFFF:
            table[idx] = cp
            filled += 1

out = pathlib.Path(__file__).resolve().parent.parent / "main" / "music" / "gbk_table.h"
lines = [
    "// 自动生成，勿手改。生成脚本：tools/gen_gbk_table.py",
    "// GB2312 区位表 -> Unicode 码点，index = (hi - 0xA1) * 94 + (lo - 0xA1)，0 表示无字符。",
    f"// 有效字符 {filled} 个，表长 {TOTAL}。",
    "#pragma once",
    "",
    "#include <cstdint>",
    "",
    f"static constexpr int kGbkTableCols = 94;",
    f"static constexpr int kGbkTableRows = {len(ROWS)};",
    f"static const uint16_t kGbkToUnicode[{TOTAL}] = {{",
]
for i in range(0, TOTAL, 12):
    chunk = ", ".join(f"0x{v:04X}" for v in table[i:i + 12])
    lines.append("    " + chunk + ",")
lines.append("};")
lines.append("")
out.write_text("\n".join(lines), encoding="utf-8")
print(f"wrote {out} ({out.stat().st_size} bytes, {filled} chars)")
