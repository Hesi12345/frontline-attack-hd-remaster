#!/usr/bin/env python3
"""
videotool.py — Narzedzie CLI do analizy, walidacji, przepakowania do MPEG-1 (.m1v)
oraz eksportu klatek PNG dla plikow wideo .twv (TWV\\0) z Frontline Attack: War Over Europe.

Format .twv (zweryfikowany w TwvDecoder @ 0x006A8350..0x006AC040):
  - Naglowek 20 B (big-endian):
      0x00: magic[4]      = b"TWV\\0"
      0x04: uint32        version = 1
      0x08: uint32        width
      0x0C: uint32        height
      0x10: uint32        fps_fixed16 (np. 0x00140000=20, 0x00180000=24, 0x00190000=25, 0x001E0000=30)
  - Strumien klatek oparty na ISO/IEC 11172-2 (MPEG-1 Video):
      * brak Sequence Header (0xB3) oraz GOP Header (0xB8),
      * Picture Header (00 00 01 00): bezposrednio 3 bity picture_coding_type
        (bez temporal_reference [10b], vbv_delay [16b] i extra_bit_picture [1b]),
      * Slice Header (00 00 01 01..AF): 5 bitow quantizer_scale
        (bez 1 bitu extra_bit_slice=0),
      * tablice VLC (MBA B.1, CBP B.9, DC B.12/B.13, AC B.14) oraz macierz kwantyzacji Intra
        sa w 100% zgodne ze standardem ISO/IEC 11172-2 (MPEG-1 Video).
"""

import argparse
import hashlib
import math
import os
import struct
import sys
import zlib
from pathlib import Path
from typing import Dict, List, Optional, Tuple


# ---------------------------------------------------------------------------
# Pomocniczy czytnik archiwum .wd (wylacznie do odczytu)
# ---------------------------------------------------------------------------
def iter_wd_entries(wd_path: str) -> List[Tuple[str, bytes]]:
    """Czyta wpisy .twv z archiwum .wd w trybie read-only przez wdtool.py."""
    wdtool_dir = str(Path(__file__).resolve().parent.parent / "wdtool")
    if wdtool_dir not in sys.path:
        sys.path.insert(0, wdtool_dir)
    import wdtool  # type: ignore

    out: List[Tuple[str, bytes]] = []
    file_size = os.path.getsize(wd_path)
    with open(wd_path, "rb") as f:
        hdr, _ = wdtool.parse_header(f)
        _, entries = wdtool.parse_directory(f, file_size, hdr["header_flags"])
        for e in entries:
            if not e["name"].lower().endswith(".twv"):
                continue
            f.seek(e["offset"])
            chunk = f.read(e["packed"])
            if e["flags"] & wdtool.FLAG_ZLIB:
                payload = zlib.decompress(chunk)
            else:
                payload = chunk
            out.append((e["name"], payload))
    return out


# ---------------------------------------------------------------------------
# Parser naglowka TWV\0 i start-kodow
# ---------------------------------------------------------------------------
TWV_MAGIC = b"TWV\x00"


def parse_twv_header(data: bytes) -> dict:
    if len(data) < 20:
        raise ValueError(f"Plik za krotki na naglowek TWV (len={len(data)})")
    magic = data[:4]
    if magic != TWV_MAGIC:
        raise ValueError(f"Nieprawidlowa sygnatura TWV: {magic!r}")
    version, width, height, fps_fixed16 = struct.unpack_from(">4I", data, 4)
    fps = fps_fixed16 / 65536.0
    if width == 0 or height == 0 or (width % 16) != 0 or (height % 16) != 0:
        raise ValueError(f"Nieprawidlowe wymiary TWV: {width}x{height}")
    return {
        "magic": "TWV\\0",
        "version": version,
        "width": width,
        "height": height,
        "fps_fixed16": fps_fixed16,
        "fps": fps,
    }


def scan_start_codes(buf: bytes, start_pos: int = 0) -> List[Tuple[int, int]]:
    """Zwraca liste (offset, start_code_byte) dla wszystkich znacznikow 00 00 01 XX."""
    markers: List[Tuple[int, int]] = []
    pos = start_pos
    n = len(buf)
    while True:
        idx = buf.find(b"\x00\x00\x01", pos)
        if idx < 0 or idx + 3 >= n:
            break
        code = buf[idx + 3]
        markers.append((idx, code))
        pos = idx + 3
    return markers


def analyze_twv_bytes(data: bytes) -> dict:
    hdr = parse_twv_header(data)
    markers = scan_start_codes(data, 20)

    i_frames = 0
    p_frames = 0
    other_frames = 0
    slice_count = 0
    has_seq_end = False
    frames: List[dict] = []

    cur_frame: Optional[dict] = None
    for idx, code in markers:
        if code == 0x00:
            if idx + 4 >= len(data):
                raise ValueError(f"Urwany Picture Header na offsecie 0x{idx:X}")
            first_byte = data[idx + 4]
            pic_type = (first_byte >> 5) & 0x07
            if pic_type == 1:
                i_frames += 1
            elif pic_type == 2:
                p_frames += 1
            else:
                other_frames += 1
            cur_frame = {
                "offset": idx,
                "pic_type": pic_type,
                "slices": 0,
            }
            frames.append(cur_frame)
        elif 0x01 <= code <= 0xAF:
            slice_count += 1
            if cur_frame is not None:
                cur_frame["slices"] += 1
        elif code == 0xB7:
            has_seq_end = True

    total_frames = len(frames)
    duration = (total_frames / hdr["fps"]) if hdr["fps"] > 0 else 0.0
    expected_slices = hdr["height"] // 16

    return {
        **hdr,
        "file_size": len(data),
        "total_frames": total_frames,
        "i_frames": i_frames,
        "p_frames": p_frames,
        "other_frames": other_frames,
        "total_slices": slice_count,
        "expected_slices_per_frame": expected_slices,
        "has_seq_end": has_seq_end,
        "duration_sec": duration,
        "frames": frames,
    }


# ---------------------------------------------------------------------------
# BitWriter / BitReader MSB-first do przepakowania .twv -> .m1v i dekodera
# ---------------------------------------------------------------------------
class BitWriter:
    def __init__(self) -> None:
        self.buf = bytearray()
        self.cur = 0
        self.nbits = 0

    def write_bits(self, val: int, n: int) -> None:
        for shift in range(n - 1, -1, -1):
            self.cur = (self.cur << 1) | ((val >> shift) & 1)
            self.nbits += 1
            if self.nbits == 8:
                self.buf.append(self.cur)
                self.cur = 0
                self.nbits = 0

    def align_zero(self) -> None:
        if self.nbits > 0:
            self.buf.append(self.cur << (8 - self.nbits))
            self.cur = 0
            self.nbits = 0

    def write_bytes(self, data: bytes) -> None:
        self.align_zero()
        self.buf.extend(data)


class BitReader:
    def __init__(self, data: bytes, pos: int = 0) -> None:
        self.data = data
        self.byte_pos = pos
        self.acc = 0
        self.bits_left = 0

    def _fill(self, need: int) -> None:
        while self.bits_left < need:
            if self.byte_pos < len(self.data):
                b = self.data[self.byte_pos]
                self.byte_pos += 1
            else:
                b = 0
            self.acc = (self.acc << 8) | b
            self.bits_left += 8

    def peek(self, n: int) -> int:
        if n == 0:
            return 0
        self._fill(n)
        return (self.acc >> (self.bits_left - n)) & ((1 << n) - 1)

    def read(self, n: int) -> int:
        val = self.peek(n)
        self.bits_left -= n
        self.acc &= (1 << self.bits_left) - 1 if self.bits_left > 0 else 0
        return val

    def skip(self, n: int) -> None:
        self.read(n)

    def byte_offset_aligned(self) -> int:
        return self.byte_pos - (self.bits_left // 8)

    def align(self) -> None:
        drop = self.bits_left & 7
        if drop:
            self.skip(drop)

    def find_next_start_code(self) -> Optional[int]:
        self.align()
        pos = self.byte_pos - (self.bits_left // 8)
        idx = self.data.find(b"\x00\x00\x01", pos)
        if idx < 0 or idx + 3 >= len(self.data):
            return None
        code = self.data[idx + 3]
        self.byte_pos = idx + 4
        self.acc = 0
        self.bits_left = 0
        return code


# ---------------------------------------------------------------------------
# Przepakowanie .twv -> standardowy MPEG-1 Video (.m1v)
# ---------------------------------------------------------------------------
def fps_to_mpeg1_code(fps: float) -> Tuple[int, float]:
    table = [
        (1, 24000.0 / 1001.0),
        (2, 24.0),
        (3, 25.0),
        (4, 30000.0 / 1001.0),
        (5, 30.0),
        (6, 50.0),
        (7, 60000.0 / 1001.0),
        (8, 60.0),
    ]
    best_code = 3
    best_fps = 25.0
    best_diff = 1e9
    for code, val in table:
        d = abs(val - fps)
        if d < best_diff:
            best_diff = d
            best_code = code
            best_fps = val
    return best_code, best_fps


def build_sequence_header(width: int, height: int, fps_code: int) -> bytes:
    bw = BitWriter()
    bw.write_bytes(b"\x00\x00\x01\xb3")
    bw.write_bits(width, 12)
    bw.write_bits(height, 12)
    bw.write_bits(1, 4)          # pel_aspect_ratio = 1 (1:1 square pixel)
    bw.write_bits(fps_code, 4)   # frame_rate_code
    bw.write_bits(0x3FFFF, 18)   # bit_rate_value = VBR
    bw.write_bits(1, 1)          # marker_bit
    bw.write_bits(20, 10)        # vbv_buffer_size_value
    bw.write_bits(1, 1)          # constrained_parameters_flag
    bw.write_bits(0, 1)          # load_intra_quantiser_matrix (0 = default ISO 11172-2)
    bw.write_bits(0, 1)          # load_non_intra_quantiser_matrix
    bw.align_zero()
    return bytes(bw.buf)


def build_gop_header(frame_index: int, fps_int: int) -> bytes:
    sec_total = frame_index // max(1, fps_int)
    frames = frame_index % max(1, fps_int)
    hours = (sec_total // 3600) % 24
    mins = (sec_total // 60) % 60
    secs = sec_total % 60

    bw = BitWriter()
    bw.write_bytes(b"\x00\x00\x01\xb8")
    bw.write_bits(0, 1)          # drop_frame_flag
    bw.write_bits(hours, 5)
    bw.write_bits(mins, 6)
    bw.write_bits(1, 1)          # marker_bit
    bw.write_bits(secs, 6)
    bw.write_bits(frames, 6)
    bw.write_bits(1, 1)          # closed_gop
    bw.write_bits(0, 1)          # broken_link
    bw.align_zero()
    return bytes(bw.buf)


def twv_to_m1v_bytes(data: bytes) -> Tuple[bytes, dict]:
    info = analyze_twv_bytes(data)
    width = info["width"]
    height = info["height"]
    fps_code, m1v_fps = fps_to_mpeg1_code(info["fps"])
    fps_int = max(1, int(round(m1v_fps)))

    markers = scan_start_codes(data, 20)
    out = bytearray()
    seq_hdr = build_sequence_header(width, height, fps_code)

    gop_interval = 15
    frame_idx = -1

    for mi, (off, code) in enumerate(markers):
        next_off = markers[mi + 1][0] if (mi + 1 < len(markers)) else len(data)
        payload = data[off + 4 : next_off]

        if code == 0x00:
            frame_idx += 1
            frame_in_gop = frame_idx % gop_interval
            if frame_in_gop == 0:
                out.extend(seq_hdr)
                out.extend(build_gop_header(frame_idx, fps_int))

            br = BitReader(payload)
            pic_type = br.read(3)
            bw = BitWriter()
            bw.write_bytes(b"\x00\x00\x01\x00")
            bw.write_bits(frame_in_gop, 10)  # temporal_reference (10 b)
            bw.write_bits(pic_type, 3)       # picture_coding_type (3 b)
            bw.write_bits(0xFFFF, 16)        # vbv_delay (16 b)
            if pic_type == 2 or pic_type == 3:
                full_pel = br.read(1)
                fwd_f = br.read(3)
                bw.write_bits(full_pel, 1)
                bw.write_bits(fwd_f, 3)
            if pic_type == 3:
                full_bwd = br.read(1)
                bwd_f = br.read(3)
                bw.write_bits(full_bwd, 1)
                bw.write_bits(bwd_f, 3)
            bw.write_bits(0, 1)              # extra_bit_picture = 0
            bw.align_zero()
            out.extend(bw.buf)

        elif 0x01 <= code <= 0xAF:
            if len(payload) == 0:
                continue
            # W TWV brak 1 bitu extra_bit_slice (=0) bezposrednio po 5-bitowym quantizer_scale.
            # Wstawiamy 1 bit 0 po pierwszych 5 bitach slice payloadu.
            out.extend(b"\x00\x00\x01" + bytes([code]))
            br = BitReader(payload)
            qscale = br.read(5)
            bw = BitWriter()
            bw.write_bits(qscale, 5)
            bw.write_bits(0, 1)              # extra_bit_slice = 0
            rem_bits = len(payload) * 8 - 5
            if rem_bits > 0:
                # Przepisz pozostale bity w kawalkach po 8 bitow z szybkim przesunieciem
                full_bytes = rem_bits // 8
                tail_bits = rem_bits % 8
                for _ in range(full_bytes):
                    bw.write_bits(br.read(8), 8)
                if tail_bits:
                    bw.write_bits(br.read(tail_bits), tail_bits)
            bw.align_zero()
            out.extend(bw.buf)

        elif code == 0xB7:
            out.extend(b"\x00\x00\x01\xb7")
            break
    else:
        out.extend(b"\x00\x00\x01\xb7")

    return bytes(out), {
        **info,
        "m1v_fps_code": fps_code,
        "m1v_fps": m1v_fps,
        "m1v_size": len(out),
    }


# ---------------------------------------------------------------------------
# Dekoder Intra MPEG-1 / TWV w czystym Pythonie (eksport klatki -> PNG)
# ---------------------------------------------------------------------------
MPEG1_INTRA_QM = [
    8, 16, 19, 22, 26, 27, 29, 34,
    16, 16, 22, 24, 27, 29, 34, 37,
    19, 22, 26, 27, 29, 34, 34, 38,
    22, 22, 26, 27, 29, 34, 37, 40,
    22, 26, 27, 29, 32, 35, 40, 48,
    26, 27, 29, 32, 35, 40, 48, 58,
    26, 27, 29, 34, 38, 46, 56, 69,
    27, 29, 35, 38, 46, 56, 69, 83,
]

MPEG1_ZIGZAG = [
     0,  1,  8, 16,  9,  2,  3, 10,
    17, 24, 32, 25, 18, 11,  4,  5,
    12, 19, 26, 33, 40, 48, 41, 34,
    27, 20, 13,  6,  7, 14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36,
    29, 22, 15, 23, 30, 37, 44, 51,
    58, 59, 52, 45, 38, 31, 39, 46,
    53, 60, 61, 54, 47, 55, 62, 63,
]


class PrefixTree:
    def __init__(self, codes: List[Tuple[str, object]]) -> None:
        self.root: dict = {}
        self.max_len = 0
        for bits_str, val in codes:
            node = self.root
            self.max_len = max(self.max_len, len(bits_str))
            for ch in bits_str:
                b = 1 if ch == "1" else 0
                if b not in node:
                    node[b] = {}
                node = node[b]
            node["val"] = val

    def decode(self, br: BitReader) -> object:
        node = self.root
        while "val" not in node:
            bit = br.read(1)
            if bit not in node:
                raise ValueError("Nieznany kod VLC w strumieniu")
            node = node[bit]
        return node["val"]


# Tabela B.1 — macroblock_address_increment
_MBA_CODES: List[Tuple[str, object]] = [
    ("1", 1), ("011", 2), ("010", 3), ("0011", 4), ("0010", 5),
    ("00011", 6), ("00010", 7), ("0000111", 8), ("0000110", 9),
    ("00001011", 10), ("00001010", 11), ("00001001", 12), ("00001000", 13),
    ("00000111", 14), ("00000110", 15),
    ("0000010111", 16), ("0000010110", 17), ("0000010101", 18),
    ("0000010100", 19), ("0000010011", 20), ("0000010010", 21),
    ("00000100011", 22), ("00000100010", 23), ("00000100001", 24),
    ("00000100000", 25), ("00000011111", 26), ("00000011110", 27),
    ("00000011101", 28), ("00000011100", 29), ("00000011011", 30),
    ("00000011010", 31), ("00000011001", 32), ("00000011000", 33),
    ("00000001111", "STUFF"),
    ("00000001000", "ESCAPE"),
]
MBA_TREE = PrefixTree(_MBA_CODES)

# Tabela B.12 — dct_dc_size_luminance
DC_LUMA_TREE = PrefixTree([
    ("100", 0), ("00", 1), ("01", 2), ("101", 3), ("110", 4),
    ("1110", 5), ("11110", 6), ("111110", 7), ("1111110", 8),
])

# Tabela B.13 — dct_dc_size_chrominance
DC_CHROMA_TREE = PrefixTree([
    ("00", 0), ("01", 1), ("10", 2), ("110", 3), ("1110", 4),
    ("11110", 5), ("111110", 6), ("1111110", 7), ("11111110", 8),
])

# Tabela B.14 — dct_coeff_next (ISO/IEC 11172-2, bez bita znaku 's')
_AC_B14_CODES: List[Tuple[str, object]] = [
    ("10", "EOB"),
    ("000001", "ESCAPE"),
    ("11", (0, 1)),
    ("011", (1, 1)),
    ("0100", (0, 2)),
    ("0101", (2, 1)),
    ("00101", (0, 3)),
    ("00111", (3, 1)),
    ("00110", (4, 1)),
    ("000110", (1, 2)),
    ("000111", (5, 1)),
    ("000101", (6, 1)),
    ("000100", (7, 1)),
    ("0000110", (0, 4)),
    ("0000100", (2, 2)),
    ("0000111", (8, 1)),
    ("0000101", (9, 1)),
    ("00100110", (0, 5)),
    ("00100001", (0, 6)),
    ("00100101", (1, 3)),
    ("00100100", (3, 2)),
    ("00100111", (10, 1)),
    ("00100011", (11, 1)),
    ("00100010", (12, 1)),
    ("00100000", (13, 1)),
    ("0000001010", (0, 7)),
    ("0000001100", (1, 4)),
    ("0000001011", (2, 3)),
    ("0000001111", (4, 2)),
    ("0000001001", (5, 2)),
    ("0000001110", (14, 1)),
    ("0000001101", (15, 1)),
    ("0000001000", (16, 1)),
    ("000000011101", (0, 8)),
    ("000000011000", (0, 9)),
    ("000000010011", (0, 10)),
    ("000000010000", (0, 11)),
    ("000000011011", (1, 5)),
    ("000000010100", (2, 4)),
    ("000000011100", (3, 3)),
    ("000000010010", (4, 3)),
    ("000000011110", (6, 2)),
    ("000000010101", (7, 2)),
    ("000000010001", (8, 2)),
    ("000000011111", (17, 1)),
    ("000000011010", (18, 1)),
    ("000000011001", (19, 1)),
    ("000000010111", (20, 1)),
    ("000000010110", (21, 1)),
    ("0000000011010", (0, 12)),
    ("0000000011001", (0, 13)),
    ("0000000011000", (0, 14)),
    ("0000000010111", (0, 15)),
    ("0000000010110", (1, 6)),
    ("0000000010101", (1, 7)),
    ("0000000010100", (2, 5)),
    ("0000000010011", (3, 4)),
    ("0000000010010", (5, 3)),
    ("0000000010001", (9, 2)),
    ("0000000010000", (10, 2)),
    ("0000000011111", (22, 1)),
    ("0000000011110", (23, 1)),
    ("0000000011101", (24, 1)),
    ("0000000011100", (25, 1)),
    ("0000000011011", (26, 1)),
    ("00000000011111", (0, 16)),
    ("00000000011110", (0, 17)),
    ("00000000011101", (0, 18)),
    ("00000000011100", (0, 19)),
    ("00000000011011", (0, 20)),
    ("00000000011010", (0, 21)),
    ("00000000011001", (0, 22)),
    ("00000000011000", (0, 23)),
    ("00000000010111", (0, 24)),
    ("00000000010110", (0, 25)),
    ("00000000010101", (0, 26)),
    ("00000000010100", (0, 27)),
    ("00000000010011", (0, 28)),
    ("00000000010010", (0, 29)),
    ("00000000010001", (0, 30)),
    ("00000000010000", (0, 31)),
    ("000000000011000", (0, 32)),
    ("000000000010111", (0, 33)),
    ("000000000010110", (0, 34)),
    ("000000000010101", (0, 35)),
    ("000000000010100", (0, 36)),
    ("000000000010011", (0, 37)),
    ("000000000010010", (0, 38)),
    ("000000000010001", (0, 39)),
    ("000000000010000", (0, 40)),
    ("000000000011111", (1, 8)),
    ("000000000011110", (1, 9)),
    ("000000000011101", (1, 10)),
    ("000000000011100", (1, 11)),
    ("000000000011011", (1, 12)),
    ("000000000011010", (1, 13)),
    ("000000000011001", (1, 14)),
    ("0000000000010011", (1, 15)),
    ("0000000000010010", (1, 16)),
    ("0000000000010001", (1, 17)),
    ("0000000000010000", (1, 18)),
    ("0000000000010100", (6, 3)),
    ("0000000000011010", (11, 2)),
    ("0000000000011001", (12, 2)),
    ("0000000000011000", (13, 2)),
    ("0000000000010111", (14, 2)),
    ("0000000000010110", (15, 2)),
    ("0000000000010101", (16, 2)),
    ("0000000000011111", (27, 1)),
    ("0000000000011110", (28, 1)),
    ("0000000000011101", (29, 1)),
    ("0000000000011100", (30, 1)),
    ("0000000000011011", (31, 1)),
]
AC_B14_TREE = PrefixTree(_AC_B14_CODES)


def _build_idct_matrix() -> List[List[float]]:
    mat = [[0.0] * 8 for _ in range(8)]
    for u in range(8):
        cu = math.sqrt(0.125) if u == 0 else math.sqrt(0.25)
        for x in range(8):
            mat[x][u] = cu * math.cos(((2 * x + 1) * u * math.pi) / 16.0)
    return mat


_IDCT_C = _build_idct_matrix()


def idct_8x8(coeffs: List[int]) -> List[int]:
    """Separowalna 2D IDCT (IEEE-1180) dla bloku 8x8 -> int [0..255]."""
    tmp = [0.0] * 64
    c = _IDCT_C
    for row in range(8):
        r8 = row * 8
        b0, b1, b2, b3, b4, b5, b6, b7 = (
            coeffs[r8], coeffs[r8 + 1], coeffs[r8 + 2], coeffs[r8 + 3],
            coeffs[r8 + 4], coeffs[r8 + 5], coeffs[r8 + 6], coeffs[r8 + 7],
        )
        if not (b1 or b2 or b3 or b4 or b5 or b6 or b7):
            dc = b0 * c[0][0]
            for x in range(8):
                tmp[r8 + x] = dc
        else:
            for x in range(8):
                cx = c[x]
                tmp[r8 + x] = (
                    b0 * cx[0] + b1 * cx[1] + b2 * cx[2] + b3 * cx[3] +
                    b4 * cx[4] + b5 * cx[5] + b6 * cx[6] + b7 * cx[7]
                )
    out = [0] * 64
    for col in range(8):
        for y in range(8):
            cy = c[y]
            s = (
                tmp[col] * cy[0] + tmp[8 + col] * cy[1] +
                tmp[16 + col] * cy[2] + tmp[24 + col] * cy[3] +
                tmp[32 + col] * cy[4] + tmp[40 + col] * cy[5] +
                tmp[48 + col] * cy[6] + tmp[56 + col] * cy[7]
            )
            v = int(round(s))
            if v < 0:
                v = 0
            elif v > 255:
                v = 255
            out[y * 8 + col] = v
    return out


def _read_dc_diff(br: BitReader, tree: PrefixTree) -> int:
    sz = tree.decode(br)
    if sz == 0:
        return 0
    val = br.read(sz)
    if val & (1 << (sz - 1)):
        return val
    return val - (1 << sz) + 1


def _decode_intra_block(
    br: BitReader,
    dc_tree: PrefixTree,
    dc_pred: int,
    qscale: int,
    intra_qm: List[int],
) -> Tuple[List[int], int]:
    diff = _read_dc_diff(br, dc_tree)
    new_dc = dc_pred + diff
    coeffs = [0] * 64
    coeffs[0] = new_dc * 8

    zz_idx = 0
    while True:
        tok = AC_B14_TREE.decode(br)
        if tok == "EOB":
            break
        if tok == "ESCAPE":
            run = br.read(6)
            lv = br.read(8)
            if lv == 0:
                lv = br.read(8)
            elif lv == 128:
                lv = br.read(8) - 256
            elif lv > 128:
                lv = lv - 256
            neg = lv < 0
            mag = -lv if neg else lv
        else:
            run, mag = tok
            neg = br.read(1) != 0

        zz_idx += run + 1
        if zz_idx >= 64:
            raise ValueError(f"Przekroczony indeks ZigZag ({zz_idx}) w bloku Intra")
        pos = MPEG1_ZIGZAG[zz_idx]
        val = (mag * 2 * qscale * intra_qm[zz_idx]) // 16
        if val != 0:
            val = (val - 1) | 1
        if val > 2047:
            val = 2047
        coeffs[pos] = -val if neg else val

    return idct_8x8(coeffs), new_dc


def decode_frame_to_rgb(data: bytes, frame_index: int = 0) -> Tuple[int, int, bytes, dict]:
    """Dekoduje I-frame z .twv lub .m1v do bufora RGB24 w czystym Pythonie."""
    is_twv = data[:4] == TWV_MAGIC
    if is_twv:
        hdr = parse_twv_header(data)
        width, height = hdr["width"], hdr["height"]
        markers = scan_start_codes(data, 20)
        intra_qm = list(MPEG1_INTRA_QM)
    else:
        markers = scan_start_codes(data, 0)
        width = height = 0
        intra_qm = list(MPEG1_INTRA_QM)
        for off, code in markers:
            if code == 0xB3:
                br = BitReader(data[off + 4 :])
                width = br.read(12)
                height = br.read(12)
                br.skip(4 + 4 + 18 + 1 + 10 + 1)
                if br.read(1):
                    intra_qm = [br.read(8) for _ in range(64)]
                break
        if width == 0 or height == 0:
            raise ValueError("Brak Sequence Header (0xB3) w pliku .m1v")

    pic_markers = [(i, off) for i, (off, code) in enumerate(markers) if code == 0x00]
    if frame_index < 0 or frame_index >= len(pic_markers):
        raise IndexError(f"Indeks klatki {frame_index} poza zakresem [0..{len(pic_markers) - 1}]")

    start_mi, pic_off = pic_markers[frame_index]
    next_pic_mi = pic_markers[frame_index + 1][0] if (frame_index + 1 < len(pic_markers)) else len(markers)

    # Sprawdz coding_type
    pic_br = BitReader(data[pic_off + 4 :])
    if not is_twv:
        pic_br.skip(10)  # temporal_reference
    pic_type = pic_br.read(3)
    if pic_type != 1:
        raise ValueError(f"Klatka {frame_index} ma typ {pic_type} (wymagany I-frame = 1)")

    mb_w = width // 16
    mb_h = height // 16
    y_plane = bytearray(width * height)
    cb_plane = bytearray((width // 2) * (height // 2))
    cr_plane = bytearray((width // 2) * (height // 2))

    slices_decoded = 0
    for mi in range(start_mi + 1, next_pic_mi):
        s_off, code = markers[mi]
        if code in (0xB3, 0xB8, 0xB7):
            if code == 0xB7:
                break
            continue
        if not (0x01 <= code <= 0xAF):
            continue

        s_end = markers[mi + 1][0] if (mi + 1 < len(markers)) else len(data)
        br = BitReader(data[s_off + 4 : s_end])
        qscale = br.read(5)
        if not is_twv:
            while br.read(1) == 1:
                br.skip(8)

        dc_y = 128
        dc_cb = 128
        dc_cr = 128
        mb_addr = (code - 1) * mb_w - 1

        while True:
            # Sprawdz koniec slice'a (23 zerowe bity start-kodu lub koniec bufora slice)
            if br.byte_offset_aligned() >= len(data[s_off + 4 : s_end]):
                break
            if br.peek(23) == 0:
                break

            inc = 0
            while True:
                tok = MBA_TREE.decode(br)
                if tok == "STUFF":
                    continue
                if tok == "ESCAPE":
                    inc += 33
                    continue
                inc += int(tok)
                break
            mb_addr += inc
            if mb_addr >= mb_w * mb_h:
                break
            mb_y, mb_x = divmod(mb_addr, mb_w)

            # I-frame MB type: '1' -> intra, '01' -> intra+quant
            if br.read(1) == 0:
                if br.read(1) == 0:
                    raise ValueError(f"Nieprawidlowy mb_type w I-frame przy MB {mb_addr}")
                qscale = br.read(5)

            blocks: List[List[int]] = []
            for bi in range(4):
                blk, dc_y = _decode_intra_block(br, DC_LUMA_TREE, dc_y, qscale, intra_qm)
                blocks.append(blk)
            blk_cb, dc_cb = _decode_intra_block(br, DC_CHROMA_TREE, dc_cb, qscale, intra_qm)
            blk_cr, dc_cr = _decode_intra_block(br, DC_CHROMA_TREE, dc_cr, qscale, intra_qm)

            # Zapis 4 blokow Y (8x8)
            bx0, by0 = mb_x * 16, mb_y * 16
            for bi, blk in enumerate(blocks):
                ox = bx0 + (8 if (bi & 1) else 0)
                oy = by0 + (8 if (bi & 2) else 0)
                for row in range(8):
                    dst = (oy + row) * width + ox
                    src = row * 8
                    y_plane[dst : dst + 8] = bytes(blk[src : src + 8])

            # Zapis Cb / Cr (8x8 dla 16x16 MB)
            cx0, cy0 = mb_x * 8, mb_y * 8
            cw = width // 2
            for row in range(8):
                dst = (cy0 + row) * cw + cx0
                src = row * 8
                cb_plane[dst : dst + 8] = bytes(blk_cb[src : src + 8])
                cr_plane[dst : dst + 8] = bytes(blk_cr[src : src + 8])

        slices_decoded += 1

    # Konwersja YUV 4:2:0 -> RGB24 (BT.601 studio swing)
    rgb = bytearray(width * height * 3)
    cw = width // 2
    out_i = 0
    for y in range(height):
        cy_off = (y >> 1) * cw
        y_off = y * width
        for x in range(width):
            yv = y_plane[y_off + x] - 16
            cb = cb_plane[cy_off + (x >> 1)] - 128
            cr = cr_plane[cy_off + (x >> 1)] - 128
            c = 298 * yv
            r = (c + 409 * cr + 128) >> 8
            g = (c - 100 * cb - 208 * cr + 128) >> 8
            b = (c + 516 * cb + 128) >> 8
            rgb[out_i] = 0 if r < 0 else (255 if r > 255 else r)
            rgb[out_i + 1] = 0 if g < 0 else (255 if g > 255 else g)
            rgb[out_i + 2] = 0 if b < 0 else (255 if b > 255 else b)
            out_i += 3

    return width, height, bytes(rgb), {
        "frame_index": frame_index,
        "pic_type": pic_type,
        "slices_decoded": slices_decoded,
        "source_format": "TWV" if is_twv else "MPEG-1",
    }


def write_png_rgb24(path: str, width: int, height: int, rgb: bytes) -> None:
    def chunk(tag: bytes, payload: bytes) -> bytes:
        crc = zlib.crc32(tag + payload) & 0xFFFFFFFF
        return struct.pack(">I", len(payload)) + tag + payload + struct.pack(">I", crc)

    stride = width * 3
    raw_rows = bytearray()
    for y in range(height):
        raw_rows.append(0)  # filter type 0
        raw_rows.extend(rgb[y * stride : (y + 1) * stride])

    ihdr = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    idat = zlib.compress(bytes(raw_rows), 6)

    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n")
        f.write(chunk(b"IHDR", ihdr))
        f.write(chunk(b"IDAT", idat))
        f.write(chunk(b"IEND", b""))


# ---------------------------------------------------------------------------
# Komendy CLI
# ---------------------------------------------------------------------------
def cmd_info(args: argparse.Namespace) -> int:
    with open(args.input, "rb") as f:
        data = f.read()
    st = analyze_twv_bytes(data)
    print(f"File       : {args.input}")
    print(f"Size       : {st['file_size']:,} B")
    print(f"Header     : magic={st['magic']} version={st['version']} "
          f"resolution={st['width']}x{st['height']} fps={st['fps']:.3f} (0x{st['fps_fixed16']:08X})")
    print(f"Frames     : total={st['total_frames']} (I={st['i_frames']}, P={st['p_frames']}, other={st['other_frames']})")
    print(f"Slices     : total={st['total_slices']} (expected/frame={st['expected_slices_per_frame']}, seq_end={st['has_seq_end']})")
    print(f"Duration   : {st['duration_sec']:.3f} s")
    return 0


def cmd_scan_wd(args: argparse.Namespace) -> int:
    entries = iter_wd_entries(args.wd_file)
    ok_cnt = 0
    err_cnt = 0
    total_frames = 0
    total_i = 0
    total_p = 0
    print(f"{'Plik .twv':32s} {'Rozmiar':>10s} {'Wymiary':>9s} {'FPS':>6s} {'Klatki':>7s} {'I/P':>9s} {'Czas(s)':>8s} Status")
    print("-" * 96)
    for name, payload in entries:
        try:
            st = analyze_twv_bytes(payload)
            expected_total_slices = st["total_frames"] * st["expected_slices_per_frame"]
            valid = (
                st["version"] == 1
                and st["total_frames"] > 0
                and st["other_frames"] == 0
                and st["total_slices"] == expected_total_slices
                and st["has_seq_end"]
            )
            status = "OK" if valid else "WARN"
            if valid:
                ok_cnt += 1
            else:
                err_cnt += 1
            total_frames += st["total_frames"]
            total_i += st["i_frames"]
            total_p += st["p_frames"]
            res_str = f"{st['width']}x{st['height']}"
            ip_str = f"{st['i_frames']}/{st['p_frames']}"
            print(f"{name:32s} {st['file_size']:10d} {res_str:>9s} {st['fps']:6.2f} "
                  f"{st['total_frames']:7d} {ip_str:>9s} {st['duration_sec']:8.2f} {status}")
        except Exception as exc:
            err_cnt += 1
            print(f"{name:32s} ERROR: {exc}")

    print("-" * 96)
    print(f"SUMMARY: total={len(entries)}, ok={ok_cnt}, errors={err_cnt}, "
          f"frames={total_frames} (I={total_i}, P={total_p})")
    return 0 if err_cnt == 0 else 1


def cmd_to_m1v(args: argparse.Namespace) -> int:
    with open(args.input, "rb") as f:
        data = f.read()
    m1v_bytes, meta = twv_to_m1v_bytes(data)
    os.makedirs(os.path.dirname(os.path.abspath(args.output)), exist_ok=True)
    with open(args.output, "wb") as f:
        f.write(m1v_bytes)
    sha = hashlib.sha256(m1v_bytes).hexdigest().upper()
    fps_note = ""
    if abs(meta["fps"] - meta["m1v_fps"]) > 0.1:
        fps_note = f" (uwaga: MPEG-1 nie ma kodu 20 fps, uzyto kodu {meta['m1v_fps_code']} = {meta['m1v_fps']:.2f} fps)"
    print(f"Converted {args.input} -> {args.output} ({meta['width']}x{meta['height']}, "
          f"{meta['total_frames']} I-frames, {meta['total_slices']} slices, "
          f"{len(m1v_bytes):,} B, SHA256={sha[:16]}...){fps_note}")
    return 0


def cmd_export_frame(args: argparse.Namespace) -> int:
    with open(args.input, "rb") as f:
        data = f.read()
    w, h, rgb, info = decode_frame_to_rgb(data, args.frame)
    write_png_rgb24(args.output, w, h, rgb)
    sha_rgb = hashlib.sha256(rgb).hexdigest().upper()
    print(f"Exported frame {args.frame} ({info['source_format']} {w}x{h}, slices={info['slices_decoded']}) -> "
          f"{args.output} (RGB SHA256={sha_rgb})")
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description="Narzedzie do wideo .twv (Frontline Attack: War Over Europe)")
    sub = ap.add_subparsers(dest="cmd", required=True)

    p_info = sub.add_parser("info", help="Wyswietl naglowek i statystyki klatek pliku .twv")
    p_info.add_argument("input", help="Sciezka do pliku .twv")
    p_info.set_defaults(func=cmd_info)

    p_scan = sub.add_parser("scan-wd", help="Waliduj wszystkie pliki .twv wewnatrz archiwum Video.wd")
    p_scan.add_argument("wd_file", help="Sciezka do Video.wd (tryb read-only)")
    p_scan.set_defaults(func=cmd_scan_wd)

    p_m1v = sub.add_parser("to-m1v", help="Przepakuj strumien .twv do standardowego MPEG-1 Video (.m1v)")
    p_m1v.add_argument("input", help="Wejsciowy plik .twv")
    p_m1v.add_argument("-o", "--output", required=True, help="Wyjsciowy plik .m1v")
    p_m1v.set_defaults(func=cmd_to_m1v)

    p_exp = sub.add_parser("export-frame", help="Zdekoduj wybrana klatke I z .twv lub .m1v do PNG")
    p_exp.add_argument("input", help="Plik .twv lub .m1v")
    p_exp.add_argument("--frame", type=int, default=0, help="Indeks klatki (domyslnie 0)")
    p_exp.add_argument("-o", "--output", required=True, help="Wyjsciowy plik .png")
    p_exp.set_defaults(func=cmd_export_frame)

    args = ap.parse_args()
    return args.func(args)


if __name__ == "__main__":
    raise SystemExit(main())
