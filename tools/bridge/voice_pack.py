#!/usr/bin/env python3
"""把「常见回复」批量合成成设备能直接播的 PCM 片段。

产物格式和固件 main/audio/voice_clip.cpp 约定一致：
    /sdcard/voice/<tag>/<NN>.pcm   s16le 单声道 16 kHz 裸流
这里先在本地生成 voice_pack/ 目录，再由 voice_push.py 推到板子卡上。

为什么预生成而不是实时合成：设备侧只要「开文件 → 写 I2S」，没有网络、
没有解码、没有流协议，触发到出声只差一次读盘。
"""
from __future__ import annotations

import argparse
import array
import json
import pathlib
import sys

import tts as tts_module

SAMPLE_RATE = 16000
OUT_DIR = pathlib.Path(__file__).resolve().parent.parent / "voice_pack"

# 标签 → 台词。标签是桥侧决定「此刻该说什么」的最小单位：
#   greet 打招呼 / ack 收到 / wait 要等 / done 办完了 /
#   fail 没办成 / ask 要澄清 / note 已记录 / bye 收尾 / default 兜底
PACK: dict[str, list[str]] = {
    "greet": [
        "我在呢。",
        "在的，你说。",
        "嗯，我听着。",
    ],
    "ack": [
        "好，我看看。",
        "收到，这就去办。",
        "嗯，明白了。",
    ],
    "wait": [
        "稍等，我还在想。",
        "这个得花点时间，别急。",
        "正在处理，你等一下。",
    ],
    "done": [
        "好了，都弄完了。",
        "搞定了，你看看。",
        "做完了。",
    ],
    "fail": [
        "这个我没办成。",
        "试了几次都不行。",
        "出错了，你看看是不是哪里卡住了。",
    ],
    "ask": [
        "你能说得再具体点吗？",
        "这里我不太确定，你确认一下。",
        "我没太听明白。",
    ],
    "note": [
        "记下了。",
        "行，给你记着了。",
        "已经存好了。",
    ],
    "bye": [
        "那就先这样。",
        "回头再聊。",
        "好，先这样吧。",
    ],
    "default": [
        "嗯。",
        "好。",
    ],
}

SILENCE_THRESHOLD = 260        # 约 -42 dBFS，低于此值当静音
TRIM_PAD_MS = 30               # 掐头去尾后各留 30ms，别把起音/尾音咬掉
NORMALIZE_PEAK = 24000         # 统一到同一响度，避免某条特别轻或特别炸
NORMALIZE_FLOOR = 8000         # 本来就很响的不要放大，免得削顶


def pcm_to_samples(data: bytes) -> array.array:
    samples = array.array("h")
    samples.frombytes(data[: len(data) - (len(data) % 2)])
    if sys.byteorder == "big":
        samples.byteswap()
    return samples


def trim_silence(samples: array.array) -> array.array:
    if not samples:
        return samples
    first = 0
    last = len(samples) - 1
    while first <= last and abs(samples[first]) < SILENCE_THRESHOLD:
        first += 1
    while last >= first and abs(samples[last]) < SILENCE_THRESHOLD:
        last -= 1
    if first > last:
        return samples
    pad = SAMPLE_RATE * TRIM_PAD_MS // 1000
    return samples[max(0, first - pad): min(len(samples), last + 1 + pad)]


def normalize(samples: array.array) -> array.array:
    peak = max((abs(value) for value in samples), default=0)
    if peak <= 0 or peak >= NORMALIZE_FLOOR:
        return samples
    scale = NORMALIZE_PEAK / peak
    for index, value in enumerate(samples):
        scaled = int(value * scale)
        samples[index] = max(-32768, min(32767, scaled))
    return samples


def build(tags: list[str] | None, force: bool) -> int:
    OUT_DIR.mkdir(parents=True, exist_ok=True)
    selected = tags or list(PACK)
    manifest: dict[str, dict] = {}
    total_bytes = 0
    total_seconds = 0.0
    for tag in selected:
        lines = PACK.get(tag)
        if not lines:
            print(f"跳过未知标签 {tag}", file=sys.stderr)
            continue
        tag_dir = OUT_DIR / tag
        tag_dir.mkdir(parents=True, exist_ok=True)
        entries = []
        for index, text in enumerate(lines, start=1):
            name = f"{index:02d}.pcm"
            path = tag_dir / name
            if path.exists() and not force:
                print(f"  已有 {tag}/{name}，跳过（--force 覆盖）")
            else:
                print(f"  合成 {tag}/{name}  {text}")
                raw = tts_module.synthesize(text)
                samples = normalize(trim_silence(pcm_to_samples(raw)))
                data = samples.tobytes()
                path.write_bytes(data)
            size = path.stat().st_size
            seconds = size / (SAMPLE_RATE * 2)
            entries.append({"file": name, "text": text, "bytes": size, "seconds": round(seconds, 2)})
            total_bytes += size
            total_seconds += seconds
        manifest[tag] = {"count": len(entries), "clips": entries}

    (OUT_DIR / "manifest.json").write_text(
        json.dumps(
            {
                "sample_rate": SAMPLE_RATE,
                "channels": 1,
                "format": "s16le",
                "tags": manifest,
                "total_bytes": total_bytes,
                "total_seconds": round(total_seconds, 1),
            },
            ensure_ascii=False,
            indent=2,
        )
        + "\n"
    )
    print(
        f"\n完成：{sum(v['count'] for v in manifest.values())} 条 / "
        f"{total_bytes / 1024:.0f} KB / {total_seconds:.1f} 秒 → {OUT_DIR}"
    )
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description="批量生成语音片段")
    parser.add_argument("--tags", nargs="*", help="只生成这些标签，默认全部")
    parser.add_argument("--force", action="store_true", help="覆盖已存在的文件")
    parser.add_argument("--list", action="store_true", help="列出标签与台词")
    args = parser.parse_args()
    if args.list:
        for tag, lines in PACK.items():
            print(f"{tag}:")
            for line in lines:
                print(f"  - {line}")
        return 0
    return build(args.tags, args.force)


if __name__ == "__main__":
    raise SystemExit(main())
