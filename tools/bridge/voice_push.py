#!/usr/bin/env python3
"""把 voice_pack/ 推到板子 TF 卡的 /sdcard/voice/ 下。

走的是固件自带的文件服务（设置 → 文件服务，屏幕会显示局域网地址），
接口约定见 main/network/file_service.cpp：
    POST /api/mkdir?path=/dir&name=n     → 建目录，已存在返回 409
    POST /api/upload?path=/dir&name=n    → raw body 上传，.part 原子替换
    GET  /api/list?path=/dir             → JSON 列表，用来核对

用法：
    python3 voice_push.py                # 推全部
    python3 voice_push.py --tags done    # 只推某几个标签
    python3 voice_push.py --ip 192.168.1.7
    python3 voice_push.py --check        # 只核对卡上已有什么
"""
from __future__ import annotations

import argparse
import json
import pathlib
import sys
import urllib.parse
import urllib.request

from lan_bridge import load_pairing

PACK_DIR = pathlib.Path(__file__).resolve().parent.parent / "voice_pack"
REMOTE_ROOT = "/voice"
TIMEOUT = 20.0


def post(ip: str, path: str, params: dict[str, str], body: bytes | None = None) -> tuple[int, str]:
    query = urllib.parse.urlencode(params)
    url = f"http://{ip}{path}?{query}"
    request = urllib.request.Request(url, data=body if body is not None else b"",
                                     method="POST")
    try:
        with urllib.request.urlopen(request, timeout=TIMEOUT) as response:
            return response.status, response.read().decode("utf-8", "replace")
    except urllib.error.HTTPError as error:
        return error.code, error.read().decode("utf-8", "replace")
    except OSError as error:
        raise SystemExit(
            f"连不上 {ip}:80（{error}）。先在板子上进「设置 → 文件服务」，"
            "屏幕会显示局域网地址；离线模式下这项不可用。"
        )


def get_json(ip: str, path: str, params: dict[str, str]) -> dict | None:
    query = urllib.parse.urlencode(params)
    url = f"http://{ip}{path}?{query}"
    try:
        with urllib.request.urlopen(url, timeout=TIMEOUT) as response:
            raw = response.read().decode("utf-8", "replace")
    except urllib.error.HTTPError as error:
        print(f"  {path} 返回 {error.code}", file=sys.stderr)
        return None
    except OSError as error:
        raise SystemExit(f"连不上 {ip}:80（{error}）")
    try:
        return json.loads(raw)
    except json.JSONDecodeError:
        print(f"  {path} 返回的不是 JSON：{raw[:120]}", file=sys.stderr)
        return None


def ensure_dir(ip: str, parent: str, name: str) -> None:
    code, text = post(ip, "/api/mkdir", {"path": parent, "name": name})
    if code in (200, 409):
        return
    raise SystemExit(f"建目录 {parent}/{name} 失败：{code} {text}")


def push_tag(ip: str, tag: str, files: list[pathlib.Path]) -> int:
    parent = f"{REMOTE_ROOT}"
    ensure_dir(ip, "/", REMOTE_ROOT.lstrip("/"))
    ensure_dir(ip, parent, tag)
    sent = 0
    for file in files:
        body = file.read_bytes()
        code, text = post(ip, "/api/upload",
                          {"path": f"{parent}/{tag}", "name": file.name}, body)
        if code != 200:
            print(f"  ✗ {tag}/{file.name} → {code} {text}", file=sys.stderr)
            continue
        sent += 1
        print(f"  ✓ {tag}/{file.name}  {len(body) / 1024:.0f} KB")
    return sent


def list_entries(ip: str, path: str) -> list[dict] | None:
    """目录列表。固件返回的键是短名：n=名字 d=是否目录 s=字节数。"""
    listing = get_json(ip, "/api/list", {"path": path})
    if listing is None:
        return None
    return listing.get("entries") or []


def check(ip: str, tags: list[str]) -> int:
    entries = list_entries(ip, REMOTE_ROOT)
    if entries is None:
        print(f"卡上还没有 {REMOTE_ROOT}，需要先推一次")
        return 1
    names = {entry.get("n") for entry in entries}
    print(f"卡上 {REMOTE_ROOT} 下有：{', '.join(sorted(n for n in names if n)) or '（空）'}")
    missing = [tag for tag in tags if tag not in names]
    if missing:
        print(f"缺少标签：{', '.join(missing)}")
    total = 0
    for tag in tags:
        if tag not in names:
            continue
        inner = list_entries(ip, f"{REMOTE_ROOT}/{tag}")
        if inner is None:
            continue
        pcms = [e for e in inner if str(e.get("n", "")).endswith(".pcm")]
        total += len(pcms)
        print(f"  {tag}: {len(pcms)} 条")
    print(f"合计 {total} 条 .pcm")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description="推送语音片段到板子 TF 卡")
    parser.add_argument("--ip", help="板子局域网地址，默认从配对配置里读")
    parser.add_argument("--tags", nargs="*", help="只推这些标签")
    parser.add_argument("--check", action="store_true", help="只核对，不上传")
    args = parser.parse_args()

    ip = args.ip
    if not ip:
        try:
            ip, _key = load_pairing()
        except SystemExit as error:
            raise SystemExit(f"{error}\n也可以用 --ip 直接给地址。")

    if not PACK_DIR.exists():
        raise SystemExit(f"找不到 {PACK_DIR}，先跑 voice_pack.py 生成")

    local_tags = sorted(p.name for p in PACK_DIR.iterdir()
                        if p.is_dir() and any(p.glob("*.pcm")))
    tags = args.tags or local_tags

    print(f"目标 {ip}，标签：{', '.join(tags)}")
    if args.check:
        return check(ip, tags)

    total = 0
    for tag in tags:
        files = sorted((PACK_DIR / tag).glob("*.pcm"))
        if not files:
            print(f"跳过 {tag}：本地没有片段", file=sys.stderr)
            continue
        print(f"{tag}:")
        total += push_tag(ip, tag, files)
    print(f"\n推送完成 {total} 条")
    check(ip, tags)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
