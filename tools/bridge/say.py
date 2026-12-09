#!/usr/bin/env python3
"""让板子播一条语音片段：mode 30，body 是标签。

标签决定播哪一组，组内由设备随机挑一条，所以同一句「好了，都弄完了」
不会每次都是同一段录音。可选标签见 voice_pack.py 的 PACK：

    greet / ack / wait / done / fail / ask / note / bye / default

用法：
    python3 say.py done
    python3 say.py --status          # 只看设备状态
    python3 say.py done --ip 192.168.1.7

把「Agent 回答结束」接进来时，只要在回答结束的回调里执行
`python3 say.py <合适的标签>` 即可，不需要设备侧再改。
"""
from __future__ import annotations

import argparse
import json
import sys
import time

from lan_bridge import MODE_VOICE, LanLink, load_pairing, query_status

TAGS = ("greet", "ack", "wait", "done", "fail", "ask", "note", "bye", "default")


def main() -> int:
    parser = argparse.ArgumentParser(description="触发板子播一条语音片段")
    parser.add_argument("tag", nargs="?", default="default", help=f"标签，可选：{', '.join(TAGS)}")
    parser.add_argument("--ip", help="板子局域网地址，默认从配对配置里读")
    parser.add_argument("--status", action="store_true", help="只读设备状态")
    args = parser.parse_args()

    ip, key = load_pairing()
    if args.ip:
        ip = args.ip

    if args.status:
        print(json.dumps(query_status(ip, key), ensure_ascii=False, indent=2))
        return 0

    tag = args.tag.strip() or "default"
    if tag not in TAGS:
        print(f"未知标签 {tag}，仍会发给设备（它会退回 default）：可选 {', '.join(TAGS)}",
              file=sys.stderr)

    link = None
    try:
        link = LanLink(ip, key)
        plain, _ = link.request(MODE_VOICE, tag.encode("utf-8"))
    except (OSError, ConnectionError) as error:
        print(f"连不上 {ip}:{29461}（{error}）。板子的 LAN 服务只在 AI 助手页里启动。",
              file=sys.stderr)
        return 1
    finally:
        if link is not None:
            link.close()

    try:
        reply = json.loads(plain.decode("utf-8", "replace"))
    except json.JSONDecodeError:
        print(f"设备回了看不懂的内容：{plain!r}")
        return 1

    if reply.get("ok"):
        print(f"已受理 tag={tag}，卡上该标签有 {reply.get('clips')} 条")
        # 受理只代表播放任务起来了。真正开扬声器、读文件、写 I2S 都在那之后，
        # 失败的现场只能从状态里读 —— 板子没有可用的串口日志通道。
        time.sleep(1.2)
        try:
            status = query_status(ip, key)
        except (OSError, ConnectionError):
            return 0
        error = status.get("vclErr") or ""
        if error:
            print(f"但设备侧播放失败：vclErr = {error}")
            return 1
        print("设备侧没有记录到失败原因" + ("（仍在播）" if status.get("vclBusy") else ""))
        return 0
    print(f"没受理 tag={tag}：err={reply.get('err')} clips={reply.get('clips')}")
    reasons = {
        "NOSD": "TF 卡没挂上",
        "NOTAG": "卡上 /sdcard/voice 里没有这个标签的片段，先跑 voice_push.py",
        "BUSY": "上一条还在播",
        "OPEN": "文件打不开",
        "SPK": "扬声器打不开",
        "EMPTY": "文件是空的",
        "WRITE": "写 I2S 失败",
        "TASK": "播放任务起不来（内部内存不够）",
        "PM": "音频电源锁拿不到",
    }
    hint = reasons.get(str(reply.get("err")))
    if hint:
        print(f"  → {hint}")
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
