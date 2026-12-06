#!/usr/bin/env python3
"""火山（豆包）TTS 合成，输出 16kHz / 单声道 / S16LE PCM。

完全按 HachimoDock 客户端 doubao_tts.rs 的 v3 双向流协议实现：
  StartConnection(1) → ConnectionStarted(50) → StartSession(100) → SessionStarted(150)
  → TaskRequest(200) + FinishSession(102) → 一串 TTSResponse(352) 音频帧 → SessionFinished(152)

凭证不写死在代码里，直接读客户端已加密保存的那份语音配置，跟读配对密钥同一个路子。
"""
from __future__ import annotations

import base64
import gzip
import json
import pathlib
import struct
import uuid

from cryptography.hazmat.primitives.ciphers.aead import AESGCM

SETTINGS_DIR = pathlib.Path.home() / "Library/Application Support/com.petmanager.desktop"
SETTINGS_PURPOSE = "voice-chat"
SETTINGS_FILE = "voice-chat-settings.json"

WS_URL = "wss://openspeech.bytedance.com/api/v3/tts/bidirection"
DEFAULT_SPEAKER = "zh_female_vv_uranus_bigtts"
DEFAULT_RESOURCE_ID = "seed-tts-2.0"
DEFAULT_MODEL = "seed-tts-2.0-standard"
SAMPLE_RATE = 16000

MSG_FULL_CLIENT_REQUEST = 0b0001
MSG_FULL_SERVER_RESPONSE = 0b1001
MSG_AUDIO_ONLY_SERVER = 0b1011
MSG_ERROR = 0b1111
FLAG_WITH_EVENT = 0b0100

EVENT_START_CONNECTION = 1
EVENT_FINISH_CONNECTION = 2
EVENT_CONNECTION_STARTED = 50
EVENT_CONNECTION_FAILED = 51
EVENT_START_SESSION = 100
EVENT_FINISH_SESSION = 102
EVENT_SESSION_STARTED = 150
EVENT_SESSION_FINISHED = 152
EVENT_SESSION_FAILED = 153
EVENT_TASK_REQUEST = 200
EVENT_TTS_RESPONSE = 352

_CONNECTION_EVENTS = (EVENT_START_CONNECTION, EVENT_FINISH_CONNECTION)


def load_settings() -> dict:
    key = (SETTINGS_DIR / "private" / "config-key-v1").read_bytes()
    blob = json.loads((SETTINGS_DIR / SETTINGS_FILE).read_text())
    plain = AESGCM(key).decrypt(
        base64.b64decode(blob["nonce"]),
        base64.b64decode(blob["ciphertext"]),
        SETTINGS_PURPOSE.encode(),
    )
    return json.loads(plain)


def load_tts_config() -> dict:
    s = load_settings()
    key = (s.get("ttsApiKey") or "").strip()
    if not key:
        key = ((s.get("speechProfiles") or {}).get("apiKey") or "").strip()
    if not key:
        raise SystemExit("客户端里没有保存语音合成 Key，先在「API 配置」里配一次")
    return {
        "api_key": key,
        "resource_id": (s.get("ttsResourceId") or "").strip() or DEFAULT_RESOURCE_ID,
        "speaker": (s.get("ttsVoice") or "").strip() or DEFAULT_SPEAKER,
        "model": DEFAULT_MODEL,
    }


def encode_client_event(event: int, session_id: str, payload: bytes) -> bytes:
    out = bytearray()
    out.append((1 << 4) | 1)          # version 1, header 4 bytes
    out.append((MSG_FULL_CLIENT_REQUEST << 4) | FLAG_WITH_EVENT)
    out.append((1 << 4) | 0)          # JSON, 不压缩
    out.append(0)
    out += struct.pack(">i", event)
    if event not in _CONNECTION_EVENTS:
        out += struct.pack(">I", len(session_id))
        out += session_id.encode()
    out += struct.pack(">I", len(payload))
    out += payload
    return bytes(out)


def _u32(data: bytes, pos: int) -> tuple[int, int]:
    if pos + 4 > len(data):
        raise ValueError("帧被截断")
    return struct.unpack(">I", data[pos:pos + 4])[0], pos + 4


def decode_frame(data: bytes) -> dict:
    if len(data) < 4:
        raise ValueError(f"帧太短：{len(data)} 字节")
    header_size = 4 * (data[0] & 0x0F)
    msg_type = data[1] >> 4
    flag = data[1] & 0x0F
    compression = data[2] & 0x0F
    pos = max(header_size, 4)
    frame = {"msg_type": msg_type, "flag": flag, "event": 0, "session_id": "", "payload": b""}

    if flag in (1, 3):
        _, pos = _u32(data, pos)                      # 序列号，用不上
    if flag == FLAG_WITH_EVENT:
        frame["event"], pos = _u32(data, pos)
    if msg_type in (MSG_FULL_SERVER_RESPONSE, MSG_AUDIO_ONLY_SERVER, 0b1100, 0b1101):
        if frame["event"] not in (1, 2, 50, 51, 52):
            length, pos = _u32(data, pos)
            frame["session_id"] = data[pos:pos + length].decode("utf-8", "replace")
            pos += length
    length, pos = _u32(data, pos)
    payload = data[pos:pos + length]
    if compression == 1 and payload:
        payload = gzip.decompress(payload)
    frame["payload"] = payload
    return frame


def _failure(frame: dict) -> str:
    body = frame["payload"].decode("utf-8", "replace")
    return f"TTS 失败 event={frame['event'] or frame['msg_type']}: {body[:200]}"


def synthesize(text: str, config: dict | None = None) -> bytes:
    """把一段文字合成成 16kHz S16LE PCM。"""
    from websockets.sync.client import connect

    cfg = config or load_tts_config()
    text = text.strip()
    if not text:
        return b""

    session_id = uuid.uuid4().hex
    headers = {
        "X-Api-Key": cfg["api_key"],
        "X-Api-Resource-Id": cfg["resource_id"],
        "X-Api-Connect-Id": uuid.uuid4().hex,
    }
    pcm = bytearray()
    with connect(WS_URL, additional_headers=headers, open_timeout=10, close_timeout=2) as ws:
        ws.send(encode_client_event(EVENT_START_CONNECTION, "", b"{}"))
        while True:
            frame = decode_frame(ws.recv())
            if frame["msg_type"] == MSG_ERROR:
                raise SystemExit(_failure(frame))
            if frame["event"] == EVENT_CONNECTION_FAILED:
                raise SystemExit(_failure(frame))
            if frame["event"] == EVENT_CONNECTION_STARTED:
                break

        body = {
            "user": {"uid": uuid.uuid4().hex},
            "event": EVENT_START_SESSION,
            "namespace": "BidirectionalTTS",
            "req_params": {
                "speaker": cfg["speaker"],
                "model": cfg["model"],
                "audio_params": {"format": "pcm", "sample_rate": SAMPLE_RATE},
            },
        }
        ws.send(encode_client_event(EVENT_START_SESSION, session_id, json.dumps(body).encode()))
        while True:
            frame = decode_frame(ws.recv())
            if frame["msg_type"] == MSG_ERROR:
                raise SystemExit(_failure(frame))
            if frame["event"] == EVENT_SESSION_FAILED:
                raise SystemExit(_failure(frame))
            if frame["event"] == EVENT_SESSION_STARTED:
                break

        task = json.dumps({"event": EVENT_TASK_REQUEST, "req_params": {"text": text}}).encode()
        ws.send(encode_client_event(EVENT_TASK_REQUEST, session_id, task))
        ws.send(encode_client_event(EVENT_FINISH_SESSION, session_id, b"{}"))

        while True:
            frame = decode_frame(ws.recv())
            if frame["msg_type"] == MSG_ERROR:
                raise SystemExit(_failure(frame))
            if frame["msg_type"] == MSG_AUDIO_ONLY_SERVER and frame["event"] == EVENT_TTS_RESPONSE:
                if frame["payload"]:
                    pcm += frame["payload"]
                continue
            if frame["event"] == EVENT_SESSION_FINISHED:
                break
            if frame["event"] == EVENT_SESSION_FAILED:
                raise SystemExit(_failure(frame))

        try:
            ws.send(encode_client_event(EVENT_FINISH_CONNECTION, "", b"{}"))
        except Exception:
            pass

    if not pcm:
        raise SystemExit("TTS 会话结束但没有返回音频")
    return bytes(pcm)


if __name__ == "__main__":
    import sys

    text = " ".join(sys.argv[1:]) or "你好，我是你的助手。"
    data = synthesize(text)
    out = pathlib.Path("/tmp/tts_test.pcm")
    out.write_bytes(data)
    print(f"{len(data)} 字节 / {len(data) / (SAMPLE_RATE * 2):.2f} 秒 -> {out}")
