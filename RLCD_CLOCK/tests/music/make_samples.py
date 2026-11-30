#!/usr/bin/env python3
"""生成音频元数据测试样本，覆盖固件需要处理的编码形态。

产物在 tests/music/samples/：
  id3v23_utf16.mp3   ID3v2.3 + UTF-16 标签 + Xing 帧数（26.122s）
  id3v24_utf8.mp3    ID3v2.4 + UTF-8 标签（同步安全 size）
  id3v1_gbk.mp3      只有 ID3v1，中文用 GBK
  m4a_moov_tail.m4a  moov 在文件尾部，mvhd v0 + ilst UTF-8
  wav_16k.wav        16kHz 单声道 3 秒
  aac_adts.aac       ADTS 帧，44.1kHz
"""
import pathlib
import struct

OUT = pathlib.Path(__file__).resolve().parent / "samples"
OUT.mkdir(parents=True, exist_ok=True)


def synchsafe(n: int) -> bytes:
    return bytes([(n >> 21) & 0x7F, (n >> 14) & 0x7F, (n >> 7) & 0x7F, n & 0x7F])


def mp3_frame(bitrate_idx=9, sr_idx=0, pad=0) -> bytes:
    """MPEG1 Layer III 128kbps/44.1k 的帧头 + 填充数据，帧长 417 字节。"""
    hdr = bytes([0xFF, 0xFB, (bitrate_idx << 4) | (sr_idx << 2) | (pad << 1), 0x64])
    return hdr + b"\x00" * (417 - 4)


def xing_frame(frames: int, stereo=True) -> bytes:
    body = bytearray(mp3_frame())
    off = 4 + (32 if stereo else 17)
    body[off:off + 4] = b"Xing"
    body[off + 4:off + 8] = struct.pack(">I", 0x1)      # 有帧数字段
    body[off + 8:off + 12] = struct.pack(">I", frames)
    return bytes(body)


def id3v23(frames: list[tuple[str, bytes]]) -> bytes:
    payload = bytearray()
    for fid, body in frames:
        payload += fid.encode() + struct.pack(">I", len(body)) + b"\x00\x00" + body
    return b"ID3\x03\x00\x00" + synchsafe(len(payload)) + bytes(payload)


def id3v24(frames: list[tuple[str, bytes]]) -> bytes:
    payload = bytearray()
    for fid, body in frames:
        payload += fid.encode() + synchsafe(len(body)) + b"\x00\x00" + body
    return b"ID3\x04\x00\x00" + synchsafe(len(payload)) + bytes(payload)


def txt(enc: int, s: str) -> bytes:
    if enc == 0:
        return b"\x00" + s.encode("gbk")
    if enc == 1:
        return b"\x01" + s.encode("utf-16")     # 带 BOM，LE
    if enc == 3:
        return b"\x03" + s.encode("utf-8")
    raise ValueError(enc)


# 1) ID3v2.3 + UTF-16（中文 MP3 最常见）
tag = id3v23([
    ("TIT2", txt(1, "晴天")),
    ("TPE1", txt(1, "周杰伦")),
    ("TALB", txt(1, "叶惠美")),
])
audio = xing_frame(1000) + mp3_frame() * 200
(OUT / "id3v23_utf16.mp3").write_bytes(tag + audio)

# 2) ID3v2.4 + UTF-8
tag = id3v24([
    ("TIT2", txt(3, "夜行集")),
    ("TPE1", txt(3, "Neon Echo")),
    ("TALB", txt(3, "Midnight Drive")),
])
(OUT / "id3v24_utf8.mp3").write_bytes(tag + xing_frame(500) + mp3_frame() * 100)

# 3) 只有 ID3v1，GBK 编码
v1 = b"TAG" + "晴天".encode("gbk").ljust(30, b"\x00") + "周杰伦".encode("gbk").ljust(30, b"\x00") \
     + "叶惠美".encode("gbk").ljust(30, b"\x00") + b"2003" + b"\x00" * 30 + b"\x0c"
(OUT / "id3v1_gbk.mp3").write_bytes(mp3_frame() * 300 + v1)

# 4) M4A，moov 在尾部
def atom(typ: bytes, payload: bytes) -> bytes:
    return struct.pack(">I", 8 + len(payload)) + typ + payload


def data_atom(text: str) -> bytes:
    return atom(b"data", struct.pack(">I", 1) + b"\x00\x00\x00\x00" + text.encode())


def item(typ: bytes, text: str) -> bytes:
    return atom(typ, data_atom(text))


mvhd = atom(b"mvhd", b"\x00\x00\x00\x00" + b"\x00" * 8 + struct.pack(">II", 44100, 44100 * 180))
ilst = atom(b"ilst", item(b"\xa9nam", "晴天") + item(b"\xa9ART", "周杰伦") + item(b"\xa9alb", "叶惠美"))
hdlr = atom(b"hdlr", b"\x00" * 8 + b"mdirappl" + b"\x00" * 9)
meta = atom(b"meta", b"\x00\x00\x00\x00" + hdlr + ilst)
moov = atom(b"moov", mvhd + atom(b"udta", meta))
ftyp = atom(b"ftyp", b"M4A \x00\x00\x02\x00M4A mp42isom")
mdat = atom(b"mdat", b"\x00" * 4096)
(OUT / "m4a_moov_tail.m4a").write_bytes(ftyp + mdat + moov)

# 5) WAV：16kHz 单声道 16bit，3 秒
sr, ch, bits, secs = 16000, 1, 16, 3
data = b"\x00" * (sr * ch * bits // 8 * secs)
fmt = struct.pack("<HHIIHH", 1, ch, sr, sr * ch * bits // 8, ch * bits // 8, bits)
wav = b"RIFF" + struct.pack("<I", 4 + 8 + len(fmt) + 8 + len(data)) + b"WAVE" \
      + b"fmt " + struct.pack("<I", len(fmt)) + fmt \
      + b"data" + struct.pack("<I", len(data)) + data
(OUT / "wav_16k.wav").write_bytes(wav)

# 6) AAC ADTS：44.1kHz，每帧 1024 采样，共 100 帧
def adts(frame_len: int) -> bytes:
    # sync 0xFFF, MPEG-4, layer 0, protection absent
    b = bytearray(7)
    b[0] = 0xFF
    b[1] = 0xF1
    b[2] = (1 << 6) | (4 << 2)        # profile=LC(1), sr_idx=4(44100)
    b[3] = ((2 & 0x3) << 6) | ((frame_len >> 11) & 0x3)
    b[4] = (frame_len >> 3) & 0xFF
    b[5] = ((frame_len & 0x7) << 5) | 0x1F
    b[6] = 0xFC
    return bytes(b)


FLEN = 256
frame = adts(FLEN) + b"\x00" * (FLEN - 7)
(OUT / "aac_adts.aac").write_bytes(frame * 100)

for p in sorted(OUT.iterdir()):
    print(f"{p.name:22s} {p.stat().st_size:8d} bytes")
