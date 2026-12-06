#!/usr/bin/env python3
"""把本机 WorkBuddy 状态服务地址写进板子，AI 页的上下文占比才有数据。

根因：固件原本把 PC 地址硬编码成 192.168.31.91:8791。DHCP 一换租，
设备就去 ping 一个不存在的地址，页面显示「未连接」。现在固件支持 mode 31
改这个地址并存进 NVS，这个脚本自动用当前 en0 地址写进去。

用法：
    python3 set_pc.py                 # 自动取本机 en0 IP
    python3 set_pc.py --ip 192.168.1.7
    python3 set_pc.py --port 8791
    python3 set_pc.py --show          # 只看设备当前存的地址

写入后 AI 页停留时每 5 秒会自动同步一次，不用重启设备。
"""
from __future__ import annotations

import argparse
import json
import socket
import subprocess
import sys

from lan_bridge import LanLink, load_pairing, query_status

MODE_SET_STATUS_URL = 31

# 和固件 tools/agent-status-server/server.py 的默认端口一致
DEFAULT_PORT = 8791


def local_ip() -> str:
    for interface in ("en0", "en1"):
        try:
            result = subprocess.run(["ipconfig", "getifaddr", interface],
                                    capture_output=True, text=True, timeout=3, check=False)
        except (OSError, subprocess.TimeoutExpired):
            continue
        address = result.stdout.strip()
        if address and not address.startswith("127."):
            return address
    # 兜底：DNS 查本机名，不依赖命令行
    try:
        return socket.gethostbyname(socket.gethostname())
    except OSError:
        raise SystemExit("拿不到本机局域网 IP，请用 --ip 明确指定")


def check_local(url: str) -> None:
    """写入前先确认本机服务真的在应答，免得把一个死地址写进设备。"""
    try:
        from urllib.request import urlopen
        with urlopen(url, timeout=3) as response:
            payload = json.loads(response.read().decode("utf-8", "replace"))
    except Exception as error:
        print(f"警告：本机 {url} 没有正常应答（{error}），仍会写入", file=sys.stderr)
        return
    print(f"本机服务正常：source={payload.get('source')} state={payload.get('state')} "
          f"pct={payload.get('pct')}")


def main() -> int:
    parser = argparse.ArgumentParser(description="设置板子的 PC 状态服务地址")
    parser.add_argument("--ip", help="本机局域网 IP，默认自动取 en0")
    parser.add_argument("--port", type=int, default=DEFAULT_PORT)
    parser.add_argument("--show", action="store_true", help="只看设备当前存的地址")
    args = parser.parse_args()

    device_ip, key = load_pairing()
    if args.show:
        status = query_status(device_ip, key)
        print("设备当前 statusUrl =", status.get("statusUrl", "（固件未上报）"))
        return 0

    ip = args.ip or local_ip()
    url = f"http://{ip}:{args.port}/status"
    check_local(url)

    link = LanLink(device_ip, key)
    try:
        plain, _ = link.request(MODE_SET_STATUS_URL, url.encode("utf-8"))
    except (OSError, ConnectionError) as error:
        print(f"连不上 {device_ip}:29461（{error}）。板子的 LAN 服务只在 AI 助手页里启动。",
              file=sys.stderr)
        return 1
    finally:
        link.close()
    try:
        reply = json.loads(plain.decode("utf-8", "replace"))
    except json.JSONDecodeError:
        print(f"设备回了看不懂的内容：{plain!r}")
        return 1

    if not reply.get("ok"):
        print(f"写入失败：{reply}")
        return 1
    print(f"已写入并持久化：{reply.get('url')}")
    print("AI 页停留时每 5 秒自动同步，稍等片刻看上下文占比。")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
