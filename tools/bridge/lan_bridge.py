#!/usr/bin/env python3
"""HachimoDock 兼容板：LAN 语音下行桥。

用途：把一段文字（或一段正弦波）通过 mode 13 的 RTC 长连接推给板子播放。
它不依赖 HachimoDock 客户端里的 LLM / ASR 配置，只复用客户端已经配对好的
Wi-Fi 密钥（从 ~/.claw-pet/lan-agent 解密读出），所以两边可以并存。

板子侧前提：必须停在 AI 助手页，LAN 服务只在这个页面里启动。

用法：
    python3 lan_bridge.py --status
    python3 lan_bridge.py --tone 440 --seconds 2
    python3 lan_bridge.py --text "你好，我是你的助手"      # 需要火山 TTS Key
"""
from __future__ import annotations

import argparse
import base64
import hashlib
import hmac
import json
import os
import pathlib
import socket
import struct
import sys
import threading
import time

from cryptography.hazmat.primitives.ciphers.aead import AESGCM

# ---------------------------------------------------------------- 配对信息

PAIR_DIR = pathlib.Path.home() / ".claw-pet" / "lan-agent"
PAIR_PURPOSE = "wifi6-agent-lan-v1"
LAN_PORT = 29461
DOMAIN = b"P4LAN1"
RTC_LABEL = b"P4LAN-RTC-v1"

MODE_PROBE = 0
MODE_SNAPSHOT = 2
MODE_STATUS = 6
MODE_RTC = 13
MODE_VOICE = 30

KIND_AUDIO = 1
KIND_KEEPALIVE = 2
KIND_CLOSE = 3
KIND_PLAY_BEGIN = 4
KIND_PLAY_END = 5

DIR_TO_DEVICE = 1
DIR_TO_CLIENT = 2

PCM_BYTES = 640          # 16 kHz 单声道 S16LE，20ms
PCM_MS = 20


def load_pairing() -> tuple[str, bytes]:
    """从客户端加密配置里取设备地址和 16 字节配对密钥。"""
    key_file = PAIR_DIR / "private" / "config-key-v1"
    peer_file = PAIR_DIR / "peer.secure.json"
    if not key_file.exists() or not peer_file.exists():
        raise SystemExit(f"找不到配对配置：{PAIR_DIR}（先在客户端配对一次）")
    local_key = key_file.read_bytes()
    blob = json.loads(peer_file.read_text())
    nonce = base64.b64decode(blob["nonce"])
    cipher = base64.b64decode(blob["ciphertext"])
    plain = AESGCM(local_key).decrypt(nonce, cipher, PAIR_PURPOSE.encode())
    ip, code = plain.decode().split("\n", 1)
    return ip, bytes.fromhex(code.strip())


# ---------------------------------------------------------------- 控制通道


class LanLink:
    """一次 TCP 连接：nonce 交换 + 一帧请求一帧回复。"""

    def __init__(self, ip: str, key: bytes, timeout: float = 3.0):
        self.ip = ip
        self.master = key
        self.sock = socket.create_connection((ip, LAN_PORT), timeout=timeout)
        self.sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self.client_nonce = os.urandom(16)
        self.sock.sendall(self.client_nonce)
        self.server_nonce = self._recv_exact(16)
        transcript = DOMAIN + self.client_nonce + self.server_nonce
        self.frame_key = hmac.new(key, transcript, hashlib.sha256).digest()[:16]

    def _recv_exact(self, size: int) -> bytes:
        buf = bytearray()
        while len(buf) < size:
            chunk = self.sock.recv(size - len(buf))
            if not chunk:
                raise ConnectionError("连接被对端关闭")
            buf += chunk
        return bytes(buf)

    def request(self, mode: int, body: bytes) -> tuple[bytes, bytes]:
        header = bytes([mode, (len(body) >> 8) & 0xFF, len(body) & 0xFF])
        sealed = AESGCM(self.frame_key).encrypt(b"\x00" * 12, body, header)
        self.sock.sendall(header + sealed)
        # 回复统一是 [len u16][密文][tag]，AAD = 帧头 + len
        size_bytes = self._recv_exact(2)
        size = (size_bytes[0] << 8) | size_bytes[1]
        payload = self._recv_exact(size + 16)
        aad = header + size_bytes
        plain = AESGCM(self.frame_key).decrypt(b"\x01" + b"\x00" * 11, payload, aad)
        return plain, header

    def request_empty_ack(self, mode: int, body: bytes) -> bool:
        """mode 0 / 2 的回执只有 16 字节 tag，没有长度前缀。

        常规 request() 会先读 2 字节当长度，用在这两个 mode 上必然错位，
        所以单独走一条路。AAD 是三字节帧头，nonce 首字节仍是 0x01。
        """
        header = bytes([mode, (len(body) >> 8) & 0xFF, len(body) & 0xFF])
        sealed = AESGCM(self.frame_key).encrypt(b"\x00" * 12, body, header)
        self.sock.sendall(header + sealed)
        tag = self._recv_exact(16)
        try:
            AESGCM(self.frame_key).decrypt(b"\x01" + b"\x00" * 11, tag, header)
            return True
        except Exception:
            return False

    def close(self) -> None:
        try:
            self.sock.close()
        except OSError:
            pass


def query_status(ip: str, key: bytes) -> dict:
    link = LanLink(ip, key)
    try:
        plain, _ = link.request(MODE_STATUS, b"\x01")
    finally:
        link.close()
    return json.loads(plain.decode())


# ---------------------------------------------------------------- 语音长连接


def rtc_header(kind: int, flags: int, length: int, seq: int) -> bytes:
    return struct.pack(">BBHI", kind, flags, length, seq)


def rtc_nonce(direction: int, seq: int) -> bytes:
    return b"RTC\x01" + bytes([direction, 0, 0, 0]) + struct.pack(">I", seq)


class RtcStream:
    """mode 13 握手成功后的双向记录层。读写在两个线程里，各用各的 GCM 上下文。"""

    def __init__(self, ip: str, key: bytes, boot_id: str):
        self.link = LanLink(ip, key)
        body = boot_id.encode("ascii")
        if len(body) != 16:
            raise SystemExit(f"bootId 必须是 16 个 ASCII 字符，实际 {len(body)}")
        plain, header = self.link.request(MODE_RTC, body)
        if plain != b"\x01":
            raise SystemExit("设备拒绝建立语音会话（返回 %r）" % plain)
        transcript = RTC_LABEL + self.link.client_nonce + self.link.server_nonce + body
        self.media_key = hmac.new(key, transcript, hashlib.sha256).digest()[:16]
        self.sock = self.link.sock
        self.tx_seq = 0
        self.rx_seq = 0
        self.tx_cipher = AESGCM(self.media_key)
        self.rx_cipher = AESGCM(self.media_key)
        self._stop = threading.Event()
        self.on_play_end = None
        self.on_record = lambda kind, flags, plain: None
        self._reader = threading.Thread(target=self._read_loop, name="rtc-read", daemon=True)

    # -- 收发 --

    def send(self, kind: int, flags: int, body: bytes) -> None:
        header = rtc_header(kind, flags, len(body), self.tx_seq)
        sealed = self.tx_cipher.encrypt(rtc_nonce(DIR_TO_DEVICE, self.tx_seq), body, header)
        self.sock.sendall(header + sealed)
        self.tx_seq += 1

    def _recv_exact(self, size: int) -> bytes:
        buf = bytearray()
        while len(buf) < size:
            chunk = self.sock.recv(size - len(buf))
            if not chunk:
                raise ConnectionError("语音连接被对端关闭")
            buf += chunk
        return bytes(buf)

    def _read_loop(self) -> None:
        try:
            while not self._stop.is_set():
                header = self._recv_exact(8)
                kind, flags, length, _seq = struct.unpack(">BBHI", header)
                payload = self._recv_exact(length + 16)
                plain = self.rx_cipher.decrypt(rtc_nonce(DIR_TO_CLIENT, self.rx_seq), payload, header)
                self.rx_seq += 1
                self.on_record(kind, flags, plain)
                if kind == KIND_PLAY_END and self.on_play_end:
                    self.on_play_end(struct.unpack(">I", plain)[0] if len(plain) == 4 else 0)
                elif kind == KIND_CLOSE:
                    self._stop.set()
        except (ConnectionError, OSError) as error:
            if not self._stop.is_set():
                print(f"读线程结束：{type(error).__name__}", file=sys.stderr)
            self._stop.set()

    # -- 会话流程 --

    def open(self) -> None:
        """第一帧必须是 KEEPALIVE，设备看到它才过激活门闸并开喇叭。"""
        self.send(KIND_KEEPALIVE, 0, b"")
        self._reader.start()

    def play_pcm(self, pcm: bytes, turn: int) -> None:
        self.send(KIND_PLAY_BEGIN, 0, struct.pack(">I", turn))
        deadline = time.monotonic()
        for offset in range(0, len(pcm) - PCM_BYTES + 1, PCM_BYTES):
            frame = pcm[offset:offset + PCM_BYTES]
            self.send(KIND_AUDIO, 0, struct.pack(">I", turn) + frame)
            deadline += PCM_MS / 1000.0
            delay = deadline - time.monotonic()
            if delay > 0:
                time.sleep(delay)
        self.send(KIND_PLAY_END, 0, struct.pack(">I", turn))

    def idle(self, seconds: float) -> None:
        """不说话的时候也要每 500ms 发一条心跳，否则设备 1.5 秒判闲置。"""
        end = time.monotonic() + seconds
        while time.monotonic() < end and not self._stop.is_set():
            time.sleep(0.5)
            self.send(KIND_KEEPALIVE, 0, b"")

    def close(self) -> None:
        try:
            self.send(KIND_CLOSE, 0, b"")
        except OSError:
            pass
        self._stop.set()
        self.link.close()


# ---------------------------------------------------------------- 音频来源


def sine_pcm(freq: float, seconds: float, sample_rate: int = 16000, gain: float = 0.35) -> bytes:
    import math

    total = int(sample_rate * seconds)
    out = bytearray()
    for i in range(total):
        value = int(32767 * gain * math.sin(2 * math.pi * freq * i / sample_rate))
        out += struct.pack("<h", max(-32768, min(32767, value)))
    # 补到 640 字节整数倍，避免最后一帧丢掉
    if len(out) % PCM_BYTES:
        out += b"\x00" * (PCM_BYTES - len(out) % PCM_BYTES)
    return bytes(out)


# ---------------------------------------------------------------- 入口


def main() -> int:
    parser = argparse.ArgumentParser(description="HachimoDock 兼容板 LAN 语音桥")
    parser.add_argument("--status", action="store_true", help="只读设备状态")
    parser.add_argument("--probe", action="store_true", help="分段试探：心跳→Begin→单帧→End")
    parser.add_argument("--tone", type=float, help="播放正弦波，给频率（Hz）")
    parser.add_argument("--seconds", type=float, default=2.0, help="正弦波时长")
    parser.add_argument("--text", help="播放一段文字（需要在下方接 TTS）")
    args = parser.parse_args()

    ip, key = load_pairing()
    if args.status:
        print(json.dumps(query_status(ip, key), ensure_ascii=False, indent=2))
        return 0

    status = query_status(ip, key)
    print(f"device={status['boardDeviceId']} boot={status['bootId']} "
          f"realtime={status['wirelessRealtime']} busy={status['wirelessRealtimeBusy']}")

    if args.probe:
        return probe(ip, key, status)

    if args.tone is None and args.text is None:
        parser.print_help()
        return 0

    if args.text is not None:
        pcm = synthesize(args.text)
        if pcm is None:
            return 2
    else:
        pcm = sine_pcm(args.tone, args.seconds)

    stream = RtcStream(ip, key, status["bootId"])
    ended = threading.Event()
    stream.on_play_end = lambda turn: ended.set()
    stream.open()
    print(f"会话已建立，推送 {len(pcm) // PCM_BYTES} 帧 / {len(pcm) / 32000:.1f} 秒音频")
    try:
        stream.play_pcm(pcm, turn=1)
        if ended.wait(timeout=len(pcm) / 32000 + 6):
            print("设备回报本轮播放结束")
        else:
            print("没等到设备的播放结束回执（声音可能已经出来了，只是回执丢了）")
        stream.idle(1.0)
    except (BrokenPipeError, ConnectionResetError, ConnectionError, OSError) as error:
        print(f"播放途中被设备断开：{type(error).__name__}")
        try:
            print("设备侧原因：rtcErr =", query_status(ip, key).get("rtcErr"))
        except Exception:
            pass
    finally:
        stream.close()
    return 0


def probe(ip: str, key: bytes, status: dict) -> int:
    """分段试探，用来判断设备在哪一步把连接关掉。

    只发心跳 → 会话是否存活（心跳修复是否生效）
    Begin → 是否被接受
    单帧音频 → 喇叭是否真的打开了（play_pcm 失败会直接断链）
    End → 是否回 kind 5
    """
    stream = RtcStream(ip, key, status["bootId"])
    stage = "握手"
    start = time.monotonic()

    def note(kind: int, flags: int, plain: bytes) -> None:
        elapsed = time.monotonic() - start
        print(f"  <- {elapsed:5.2f}s kind={kind} len={len(plain)}")

    stream.on_record = note
    try:
        stream.open()
        print(f"会话建立，媒体密钥 {stream.media_key.hex()[:8]}…")
        stage = "心跳 4s"
        stream.idle(4.0)
        print(f"  {time.monotonic() - start:5.2f}s 心跳阶段结束，连接{'仍在' if not stream._stop.is_set() else '已断'}")
        if stream._stop.is_set():
            return 1
        stage = "Begin"
        stream.send(KIND_PLAY_BEGIN, 0, struct.pack(">I", 1))
        stream.idle(1.5)
        print(f"  {time.monotonic() - start:5.2f}s Begin 阶段结束，连接{'仍在' if not stream._stop.is_set() else '已断'}")
        if stream._stop.is_set():
            return 1
        stage = "单帧音频"
        stream.send(KIND_AUDIO, 0, struct.pack(">I", 1) + sine_pcm(440, PCM_MS / 1000.0)[:PCM_BYTES])
        stream.idle(1.5)
        print(f"  {time.monotonic() - start:5.2f}s 音频帧阶段结束，连接{'仍在' if not stream._stop.is_set() else '已断'}")
        if stream._stop.is_set():
            return 1
        stage = "End"
        stream.send(KIND_PLAY_END, 0, struct.pack(">I", 1))
        stream.idle(2.0)
        return 0
    except (BrokenPipeError, ConnectionResetError, ConnectionError, OSError) as error:
        print(f"❌ 在「{stage}」阶段被设备断开：{type(error).__name__} {error}")
        return 1
    finally:
        stream._stop.set()
        stream.link.close()


def synthesize(text: str) -> bytes | None:
    """调火山 TTS 合成 16k PCM，再补齐到 640 字节整帧。"""
    import tts as tts_module

    try:
        pcm = tts_module.synthesize(text)
    except SystemExit as error:
        print(f"合成失败：{error}", file=sys.stderr)
        return None
    if len(pcm) % PCM_BYTES:
        pcm += b"\x00" * (PCM_BYTES - len(pcm) % PCM_BYTES)
    return pcm


if __name__ == "__main__":
    raise SystemExit(main())
