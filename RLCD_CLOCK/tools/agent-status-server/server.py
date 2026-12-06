#!/usr/bin/env python3
"""PC 端 Agent 状态服务：供 ReflectDesk 通过局域网 HTTP 拉取 WorkBuddy 实时状态。

仅使用 Python 3 标准库，只读访问 ~/.workbuddy/workbuddy.db，每次请求重新读库。
"""

from __future__ import annotations

import argparse
import datetime
import json
import os
import sqlite3
import sys
import traceback
from contextlib import closing
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import urlparse

DB_PATH = os.path.expanduser("~/.workbuddy/workbuddy.db")
DEFAULT_PORT = 8791

STATE_TEXT = {
    "working": "执行中",
    "active": "活动中",
    "completed": "已完成",
    "Completed": "已完成",
    "error": "异常",
    "pending": "等待中",
    "archived": "已归档",
    "terminated": "已结束",
}
DETAIL_TEXT = {
    "working": "请求已收到 · 正在处理会话",
    "active": "等待新的指令",
    "completed": "任务已完成 · 等待确认",
    "Completed": "任务已完成 · 等待确认",
    "error": "会话异常 · 等待处理",
    "pending": "等待用户确认",
    "archived": "会话已结束",
    "terminated": "会话已结束",
}
UNKNOWN_STATE_TEXT = "未知"
UNKNOWN_DETAIL = "状态已同步"


def offline_payload():
    """字段齐全的降级响应，任何异常都返回它。"""
    return {
        "source": "WorkBuddy",
        "state": "offline",
        "state_text": "未连接",
        "session_title": "状态读取失败",
        "detail": "PC 状态服务异常",
        "used": 0,
        "size": 0,
        "pct": 0,
        "updated_at": "--",
        "ts_ms": 0,
    }


def truncate(value, limit: int) -> str:
    """按 Unicode 字符数截断，避免设备端缓冲溢出。"""
    text = "" if value is None else str(value)
    return text[:limit]


def to_int(value) -> int:
    """尽量把数据库数值转成 int，失败时按 0 处理。"""
    if value is None:
        return 0
    try:
        return int(value)
    except (TypeError, ValueError, OverflowError):
        try:
            return int(float(value))
        except (TypeError, ValueError, OverflowError):
            return 0


def parse_ts_ms(value) -> int:
    """校验并返回毫秒级时间戳；异常值直接抛出，交给上层降级。"""
    if value is None:
        raise ValueError("updated_at is null")
    try:
        ts_ms = int(value)
    except (TypeError, ValueError, OverflowError):
        try:
            ts_ms = int(float(value))
        except (TypeError, ValueError, OverflowError) as exc:
            raise ValueError(f"invalid updated_at: {value!r}") from exc
    # 1970 秒级戳约 1.8e9；毫秒戳约 1.8e12。以此区分，避免误当秒处理。
    if not (1_000_000_000_000 <= ts_ms <= 100_000_000_000_000):
        raise ValueError(f"updated_at is not a millisecond timestamp: {ts_ms}")
    return ts_ms


def read_status():
    """每次调用都重新以只读方式打开数据库并读取一行会话状态。"""
    with closing(
        sqlite3.connect(f"file:{DB_PATH}?mode=ro", uri=True, timeout=5.0)
    ) as conn:
        conn.execute("PRAGMA busy_timeout = 5000")
        conn.row_factory = sqlite3.Row

        row = conn.execute(
            """
            SELECT id, status, title, custom_title, updated_at
            FROM sessions
            WHERE deleted_at IS NULL AND status IN ('working', 'active')
            ORDER BY updated_at DESC
            LIMIT 1
            """
        ).fetchone()
        if row is None:
            row = conn.execute(
                """
                SELECT id, status, title, custom_title, updated_at
                FROM sessions
                WHERE deleted_at IS NULL
                ORDER BY updated_at DESC
                LIMIT 1
                """
            ).fetchone()
        if row is None:
            raise RuntimeError("no available session in sessions table")

        state = "" if row["status"] is None else str(row["status"])
        custom_title = row["custom_title"]
        raw_title = (
            custom_title
            if custom_title is not None and str(custom_title).strip()
            else row["title"]
        )
        session_title = truncate(
            str(raw_title).strip() if raw_title is not None else "", 40
        ) or "无会话"

        ts_ms = parse_ts_ms(row["updated_at"])
        updated_at = (
            datetime.datetime.fromtimestamp(ts_ms / 1000.0)
            .astimezone()
            .strftime("%H:%M")
        )

        usage = conn.execute(
            """
            SELECT used, size
            FROM session_usage
            WHERE session_id = ?
            ORDER BY updated_at DESC
            LIMIT 1
            """,
            (row["id"],),
        ).fetchone()
        used = to_int(usage["used"]) if usage is not None else 0
        size = to_int(usage["size"]) if usage is not None else 0
        pct = round(used * 100 / size) if size > 0 else 0

        return {
            "source": "WorkBuddy",
            "state": state,
            "state_text": STATE_TEXT.get(state, UNKNOWN_STATE_TEXT),
            "session_title": session_title,
            "detail": truncate(DETAIL_TEXT.get(state, UNKNOWN_DETAIL), 30),
            "used": used,
            "size": size,
            "pct": pct,
            "updated_at": updated_at,
            "ts_ms": ts_ms,
        }


class StatusHandler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    server_version = "AgentStatusServer/1.0"

    def log_message(self, fmt, *args):
        # 关闭 BaseHTTPRequestHandler 默认访问日志，保留下方自定义 /status 日志。
        return

    def _discard_request_body(self):
        """兼容带 Content-Length 的 GET/OPTIONS，避免残留 body 干扰连接。"""
        raw = self.headers.get("Content-Length")
        if not raw:
            return
        try:
            length = int(raw)
        except ValueError:
            return
        if length > 0:
            self.rfile.read(length)

    def _send(self, status: int, body, content_type: str):
        if isinstance(body, str):
            body = body.encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.send_header("Access-Control-Allow-Origin", "*")
        self.send_header("Access-Control-Allow-Methods", "GET, OPTIONS")
        self.send_header("Access-Control-Allow-Headers", "Content-Type")
        self.send_header("Connection", "close")
        self.end_headers()
        if body and self.command != "HEAD":
            self.wfile.write(body)

    def do_GET(self):
        self._discard_request_body()
        path = urlparse(self.path).path.rstrip("/") or "/"

        if path == "/status":
            try:
                payload = read_status()
            except Exception as exc:
                print(f"[status] read failed: {exc}", file=sys.stderr, flush=True)
                traceback.print_exc(file=sys.stderr)
                payload = offline_payload()

            now = datetime.datetime.now().astimezone().strftime("%Y-%m-%d %H:%M:%S")
            print(
                f"{now} /status state={payload['state']} "
                f"session_title={payload['session_title']}",
                file=sys.stderr,
                flush=True,
            )
            body = json.dumps(payload, ensure_ascii=False).encode("utf-8")
            self._send(200, body, "application/json; charset=utf-8")
            return

        if path == "/health":
            self._send(200, b"ok", "text/plain; charset=utf-8")
            return

        self._send(404, b"not found", "text/plain; charset=utf-8")

    def do_OPTIONS(self):
        self._discard_request_body()
        self._send(204, b"", "text/plain; charset=utf-8")


class AgentStatusServer(ThreadingHTTPServer):
    daemon_threads = True
    allow_reuse_address = True


def parse_args():
    parser = argparse.ArgumentParser(description="WorkBuddy Agent 状态服务")
    parser.add_argument(
        "-p",
        "--port",
        type=int,
        default=DEFAULT_PORT,
        help=f"监听端口，默认 {DEFAULT_PORT}",
    )
    args = parser.parse_args()
    if not (1 <= args.port <= 65535):
        parser.error("port must be between 1 and 65535")
    return args.port


def main() -> int:
    port = parse_args()
    try:
        httpd = AgentStatusServer(("0.0.0.0", port), StatusHandler)
    except OSError as exc:
        print(f"[server] bind failed on 0.0.0.0:{port}: {exc}", file=sys.stderr)
        return 1

    print(
        f"[server] listening on http://0.0.0.0:{port}/status "
        f"(db={DB_PATH})",
        file=sys.stderr,
        flush=True,
    )
    try:
        httpd.serve_forever()
    except KeyboardInterrupt:
        print("[server] stopped", file=sys.stderr)
    finally:
        httpd.server_close()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
