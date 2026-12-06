#!/usr/bin/env python3
"""桥服务：把 PC 状态服务、设备地址写入、Agent 结束语音合成一个常驻进程。

之前这三件事是散的：
  - 状态服务在 RLCD_CLOCK/tools/agent-status-server/server.py，监听 8791，
    设备靠硬编码 IP 去拉，DHCP 一换就「未连接」；
  - 语音片段要手动敲 say.py；
  - 设备上的会话内容需要有人推 mode 2 快照。

这个服务只做三件事：
  1. 在本机起 /status 服务（端口被占用就复用现成的，不抢）；
  2. 用 mode 31 把本机当前 IP 写进设备 NVS，设备以后按新地址拉状态；
  3. 发现会话从 working 变成 completed / active，就用 mode 30 触发一条语音。

注意：这里**不推 mode 2 会话快照**。快照由 HachimoDock 客户端负责推，
桥服务再推一份空的气泡会和客户端打架，覆盖真实会话内容。桥只读本机状态
用于状态机判定，不往设备写任何显示内容。

状态来源仍是 ~/.workbuddy/workbuddy.db，逻辑直接复用现有 agent-status-server，
不在桥里另写一份。

用法：
    python3 bridge_service.py                  # 常驻
    python3 bridge_service.py --once           # 只读一轮状态，用来验证
    python3 bridge_service.py --no-voice       # 只做状态服务，不自动播语音
    python3 bridge_service.py --port 8791 --interval 3
"""
from __future__ import annotations

import argparse
import importlib.util
import json
import pathlib
import socket
import subprocess
import sys
import threading
import time

from lan_bridge import MODE_VOICE, LanLink, load_pairing

REPO_ROOT = pathlib.Path(__file__).resolve().parents[2]
STATUS_SERVER_PY = (
    REPO_ROOT / "RLCD_CLOCK/tools/agent-status-server/server.py"
)
MODE_SET_STATUS_URL = 31
DEFAULT_PORT = 8791
DONE_STATES = {"completed", "Completed", "active"}


def load_status_server():
    """借现成的 server.py，不在桥里复制一份读库逻辑。"""
    spec = importlib.util.spec_from_file_location("agent_status_server", STATUS_SERVER_PY)
    if spec is None or spec.loader is None:
        raise SystemExit(f"加载状态服务失败：{STATUS_SERVER_PY}")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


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
    try:
        return socket.gethostbyname(socket.gethostname())
    except OSError:
        raise SystemExit("拿不到本机局域网 IP，请检查 Wi-Fi 连接")


def link_request(ip: str, key: bytes, mode: int, body: bytes):
    link = LanLink(ip, key, timeout=3.0)
    try:
        return link.request(mode, body)[0]
    finally:
        link.close()


def start_http_server(module, port: int) -> bool:
    """端口被占用就复用已有的服务，不打断用户原来的进程。"""
    try:
        server = module.AgentStatusServer(("0.0.0.0", port), module.StatusHandler)
    except OSError as error:
        print(f"[bridge] 8791 已被占用，复用现有状态服务（{error}）", file=sys.stderr)
        return False

    def serve():
        try:
            server.serve_forever()
        finally:
            server.server_close()

    threading.Thread(target=serve, name="agent-status-http", daemon=True).start()
    print(f"[bridge] 本机 /status 已监听 0.0.0.0:{port}", file=sys.stderr)
    return True


def read_status(module) -> dict:
    try:
        return module.read_status()
    except Exception as error:
        print(f"[bridge] 状态读取失败：{error}", file=sys.stderr)
        return module.offline_payload()


def read_state(module) -> str:
    """只读本机状态用于语音状态机判定，不往设备推任何显示内容。"""
    status = read_status(module)
    print(f"[bridge] state={status.get('state')} pct={status.get('pct')}",
          file=sys.stderr)
    return str(status.get("state") or "")


def main() -> int:
    parser = argparse.ArgumentParser(description="Agent 状态桥服务")
    parser.add_argument("--port", type=int, default=DEFAULT_PORT, help="本机状态服务端口")
    parser.add_argument("--interval", type=float, default=3.0, help="状态轮询间隔（秒）")
    parser.add_argument("--once", action="store_true", help="只读一轮状态")
    parser.add_argument("--no-http", action="store_true", help="不启动本机 /status 服务")
    parser.add_argument("--no-voice", action="store_true", help="Agent 结束时不要自动播语音")
    parser.add_argument("--voice-tag", default="done", help="结束时播的标签，默认 done")
    args = parser.parse_args()

    module = load_status_server()
    device_ip, key = load_pairing()

    if not args.no_http:
        start_http_server(module, args.port)

    if not args.once:
        # 把本机当前地址写进设备，避免硬编码 IP 在 DHCP 后失效。
        url = f"http://{local_ip()}:{args.port}/status"
        try:
            reply = link_request(device_ip, key, MODE_SET_STATUS_URL, url.encode())
            result = json.loads(reply.decode("utf-8", "replace")) if reply else {}
            print(f"[bridge] 设备 statusUrl = {result.get('url') or '?'}", file=sys.stderr)
        except (OSError, ConnectionError, json.JSONDecodeError) as error:
            print(f"[bridge] 写 statusUrl 失败（设备可能不在 AI 页）：{error}", file=sys.stderr)

    previous_state: str | None = None
    while True:
        state = read_state(module)
        if (not args.no_voice and previous_state == "working" and state in DONE_STATES):
            try:
                reply = link_request(device_ip, key, MODE_VOICE, args.voice_tag.encode())
                result = json.loads(reply.decode("utf-8", "replace")) if reply else {}
                print(f"[bridge] 会话结束，触发语音 {args.voice_tag} → {result}", file=sys.stderr)
            except (OSError, ConnectionError, json.JSONDecodeError) as error:
                print(f"[bridge] 语音触发失败：{error}", file=sys.stderr)
        previous_state = state
        if args.once:
            return 0
        time.sleep(max(1.0, args.interval))


if __name__ == "__main__":
    raise SystemExit(main())
