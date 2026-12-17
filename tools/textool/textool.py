#!/usr/bin/env python3
"""
textool.py — Narzedzie CLI do inspekcji, eksportu PNG i pakowania tekstur .tex
silnika Frontline Attack: War Over Europe (FA.ex2: 0x006F84D0 / 0x006F8BE0 / 0x006F94C0).

Czysty Python 3 (biblioteka standardowa: struct + zlib + binascii; bez wymaganego Pillow).
Dla strumieni JPEG 0x20000888 na Windows uzywa PIL jesli dostepny, lub wbudowanego GDI+ (ctypes).
"""

from __future__ import annotations

import argparse
import binascii
import ctypes
from dataclasses import dataclass, field
import pathlib
import struct
import sys
import zlib
from typing import Dict, List, Optional, Tuple


TEX_MAGIC = b"TEX\x00"

# Flagi naglowka pliku (0x006F84D0)
TEX_FLAG_HAS_DIM0 = 0x80000000
TEX_FLAG_HAS_DIM2 = 0x40000000
TEX_FLAG_HAS_DIM3 = 0x20000000
TEX_FLAG_HAS_DIM1 = 0x10000000
TEX_FLAG_ALIAS_REF = 0x08000000

# Flagi sub-obrazu (0x006F8BE0)
SUB_FLAG_VALID = 0x00000002
SUB_FLAG_HAS_MIPS = 0x00000004
SUB_FLAG_HAS_WIDTH = 0x01000000
SUB_FLAG_HAS_HEIGHT = 0x02000000
SUB_EXTRA_BITS = (0x10000, 0x20000, 0x40000, 0x80000, 0x100000)

# Formaty pikseli (pixel_format)
PF_GRAY8 = 0x00000008
PF_BGRA8888 = 0x00008888  # historyczna nazwa; w .tex 0x00008888 bajty to R,G,B,A
PF_RGBA8888 = PF_BGRA8888
PF_JPEG_20000888 = 0x20000888

PF_NAMES = {
    PF_GRAY8: "GRAY8 (0x00000008, 8-bit)",
    PF_BGRA8888: "RGBA8888 (0x00008888, R,G,B,A)",
    PF_JPEG_20000888: "JPEG_RGBA (0x20000888, IJL15)",
}


@dataclass
class TexSubImage:
    index: int
    version: int
    flags: int
    is_alias: bool = False
    alias_target: Optional[int] = None
    pixel_format: int = 0
    width: int = 1
    height: int = 1
    mip_count: int = 1
    extras: Dict[int, int] = field(default_factory=dict)
    total_pixels: int = 0
    raw_data: bytes = b""  # surowe BGRA8888, GRAY8 lub strumien JPEG dla 0x20000888


@dataclass
class TexFile:
    path: pathlib.Path
    version: int
    flags: int
    dim0: int
    dim1: int
    dim2: int
    dim3: int
    sub_images: List[TexSubImage]


class _Reader:
    def __init__(self, data: bytes) -> None:
        self.data = data
        self.pos = 0

    def read_bytes(self, count: int) -> bytes:
        if self.pos + count > len(self.data):
            raise ValueError(
                f"Nieoczekiwany EOF przy offsecie 0x{self.pos:X} (chciano {count} B, zostalo {len(self.data) - self.pos} B)"
            )
        chunk = self.data[self.pos : self.pos + count]
        self.pos += count
        return chunk

    def u32(self) -> int:
        return struct.unpack("<I", self.read_bytes(4))[0]


def _compute_total_pixels_fa(width: int, height: int, mip_count: int) -> int:
    """Dokladna formula z 0x006F8BE0 (cur = w * h; mips: cur >>= 2; sum += cur)."""
    cur = width * height
    total = cur
    for _ in range(max(0, mip_count - 1)):
        cur >>= 2
        total += cur
    return total


def _decode_jpeg_to_bgra(jpeg_bytes: bytes) -> Tuple[int, int, bytes]:
    """Dekoduje osadzony JPEG (0x20000888) do BGRA8888 (PIL lub natywny Windows GDI+)."""
    try:
        import io
        from PIL import Image  # type: ignore

        im = Image.open(io.BytesIO(jpeg_bytes)).convert("RGBA")
        w, h = im.size
        rgba = im.tobytes()
        bgra = bytearray(len(rgba))
        bgra[0::4] = rgba[2::4]
        bgra[1::4] = rgba[1::4]
        bgra[2::4] = rgba[0::4]
        bgra[3::4] = b"\xff" * (w * h)
        return w, h, bytes(bgra)
    except ImportError:
        pass

    if sys.platform != "win32":
        raise RuntimeError("Dekodowanie JPEG 0x20000888 bez Pillow jest obslugiwane tylko na Windows (GDI+).")

    # Fallback przez natywny Windows GDI+ + ole32!CreateStreamOnHGlobal
    kernel32 = ctypes.windll.kernel32
    ole32 = ctypes.windll.ole32
    gdiplus = ctypes.windll.gdiplus

    class GdiplusStartupInput(ctypes.Structure):
        _fields_ = [
            ("GdiplusVersion", ctypes.c_uint32),
            ("DebugEventCallback", ctypes.c_void_p),
            ("SuppressBackgroundThread", ctypes.c_int32),
            ("SuppressExternalCodecs", ctypes.c_int32),
        ]

    class GpRect(ctypes.Structure):
        _fields_ = [
            ("X", ctypes.c_int32),
            ("Y", ctypes.c_int32),
            ("Width", ctypes.c_int32),
            ("Height", ctypes.c_int32),
        ]

    class BitmapData(ctypes.Structure):
        _fields_ = [
            ("Width", ctypes.c_uint32),
            ("Height", ctypes.c_uint32),
            ("Stride", ctypes.c_int32),
            ("PixelFormat", ctypes.c_int32),
            ("Scan0", ctypes.c_void_p),
            ("Reserved", ctypes.c_void_p),
        ]

    token = ctypes.c_void_p()
    startup = GdiplusStartupInput(1, None, 0, 0)
    if gdiplus.GdiplusStartup(ctypes.byref(token), ctypes.byref(startup), None) != 0:
        raise RuntimeError("GdiplusStartup failed")

    hmem = None
    stream = ctypes.c_void_p()
    bitmap = ctypes.c_void_p()
    try:
        GMEM_MOVEABLE = 0x0002
        hmem = kernel32.GlobalAlloc(GMEM_MOVEABLE, len(jpeg_bytes))
        if not hmem:
            raise MemoryError("GlobalAlloc failed")
        kernel32.GlobalLock.restype = ctypes.c_void_p
        ptr = kernel32.GlobalLock(hmem)
        if not ptr:
            raise MemoryError("GlobalLock failed")
        ctypes.memmove(ptr, jpeg_bytes, len(jpeg_bytes))
        kernel32.GlobalUnlock(hmem)

        if ole32.CreateStreamOnHGlobal(hmem, True, ctypes.byref(stream)) != 0:
            raise RuntimeError("CreateStreamOnHGlobal failed")
        hmem = None  # stream przejal wlasnosc hmem

        if gdiplus.GdipCreateBitmapFromStream(stream, ctypes.byref(bitmap)) != 0:
            raise RuntimeError("GdipCreateBitmapFromStream failed dla strumienia 0x20000888")

        w = ctypes.c_uint32()
        h = ctypes.c_uint32()
        gdiplus.GdipGetImageWidth(bitmap, ctypes.byref(w))
        gdiplus.GdipGetImageHeight(bitmap, ctypes.byref(h))

        rect = GpRect(0, 0, w.value, h.value)
        bdata = BitmapData()
        PIXEL_FORMAT_32BPP_ARGB = 0x0026200A
        IMAGE_LOCK_MODE_READ = 1
        if gdiplus.GdipBitmapLockBits(
            bitmap, ctypes.byref(rect), IMAGE_LOCK_MODE_READ, PIXEL_FORMAT_32BPP_ARGB, ctypes.byref(bdata)
        ) != 0:
            raise RuntimeError("GdipBitmapLockBits failed")

        try:
            row_bytes = w.value * 4
            out = bytearray(row_bytes * h.value)
            for y in range(h.value):
                src_row = bdata.Scan0 + y * bdata.Stride
                row_buf = (ctypes.c_ubyte * row_bytes).from_address(src_row)
                out[y * row_bytes : (y + 1) * row_bytes] = bytes(row_buf)
            return int(w.value), int(h.value), bytes(out)
        finally:
            gdiplus.GdipBitmapUnlockBits(bitmap, ctypes.byref(bdata))
    finally:
        if bitmap:
            gdiplus.GdipDisposeImage(bitmap)
        if stream:
            # IUnknown::Release() znajduje sie pod vtable[2]
            vtbl = ctypes.cast(stream, ctypes.POINTER(ctypes.POINTER(ctypes.c_void_p))).contents
            release_fn = ctypes.WINFUNCTYPE(ctypes.c_uint32, ctypes.c_void_p)(vtbl[2])
            release_fn(stream)
        if hmem:
            kernel32.GlobalFree(hmem)
        gdiplus.GdiplusShutdown(token)


def _parse_sub_image(rd: _Reader, idx: int, version: int, flags: int) -> TexSubImage:
    if (flags & SUB_FLAG_VALID) == 0:
        raise ValueError(f"Sub-obraz #{idx} nie ma ustawionej flagi 0x02 (flags=0x{flags:08X})")

    pf = rd.u32()
    width = rd.u32() if (flags & SUB_FLAG_HAS_WIDTH) else 1
    height = rd.u32() if (flags & SUB_FLAG_HAS_HEIGHT) else 1
    mip_count = rd.u32() if (flags & SUB_FLAG_HAS_MIPS) else 1
    extras: Dict[int, int] = {}
    for bit in SUB_EXTRA_BITS:
        if flags & bit:
            extras[bit] = rd.u32()

    total_px = _compute_total_pixels_fa(width, height, mip_count)
    if pf == PF_GRAY8:
        raw_data = rd.read_bytes(total_px)
    elif pf == PF_BGRA8888:
        raw_data = rd.read_bytes(total_px * 4)
    elif pf == PF_JPEG_20000888:
        comp_size = rd.u32()
        raw_data = rd.read_bytes(comp_size)
    else:
        raise ValueError(f"Nieznany pixel_format 0x{pf:08X} w sub-obrazie #{idx}")

    return TexSubImage(
        index=idx,
        version=version,
        flags=flags,
        is_alias=False,
        pixel_format=pf,
        width=width,
        height=height,
        mip_count=mip_count,
        extras=extras,
        total_pixels=total_px,
        raw_data=raw_data,
    )


def parse_tex_bytes(data: bytes, path: pathlib.Path = pathlib.Path("<memory>")) -> TexFile:
    rd = _Reader(data)
    magic = rd.read_bytes(4)
    if magic != TEX_MAGIC:
        raise ValueError(f"To nie jest plik .tex (magic={magic!r})")
    version = rd.u32()
    flags = rd.u32()

    dim0 = rd.u32() if (flags & TEX_FLAG_HAS_DIM0) else 1
    dim2 = rd.u32() if (flags & TEX_FLAG_HAS_DIM2) else 1
    dim3 = rd.u32() if (flags & TEX_FLAG_HAS_DIM3) else 1
    dim1 = rd.u32() if (flags & TEX_FLAG_HAS_DIM1) else 1
    total = dim0 * dim1 * dim2 * dim3

    subs: List[TexSubImage] = []
    if total <= 1:
        subs.append(_parse_sub_image(rd, 0, version, flags))
    else:
        for idx in range(total):
            sub_magic = rd.read_bytes(4)
            if sub_magic != TEX_MAGIC:
                raise ValueError(f"Nieprawidlowy naglowek sub-obrazu #{idx}: {sub_magic!r}")
            sub_ver = rd.u32()
            sub_flags = rd.u32()
            if sub_flags & TEX_FLAG_ALIAS_REF:
                ref_idx = rd.u32()
                subs.append(
                    TexSubImage(
                        index=idx,
                        version=sub_ver,
                        flags=sub_flags,
                        is_alias=True,
                        alias_target=ref_idx,
                    )
                )
            else:
                subs.append(_parse_sub_image(rd, idx, sub_ver, sub_flags))

    if rd.pos != len(data):
        raise ValueError(
            f"Nieprzeczytane bajty na koncu {path.name}: pos={rd.pos} != size={len(data)}"
        )

    return TexFile(
        path=path,
        version=version,
        flags=flags,
        dim0=dim0,
        dim1=dim1,
        dim2=dim2,
        dim3=dim3,
        sub_images=subs,
    )


def parse_tex(path: pathlib.Path) -> TexFile:
    return parse_tex_bytes(path.read_bytes(), path=path)


def _resolve_sub_image(tex: TexFile, index: int) -> TexSubImage:
    if index < 0 or index >= len(tex.sub_images):
        raise IndexError(f"sub-index {index} poza zakresem (0..{len(tex.sub_images) - 1})")
    seen = set()
    cur = tex.sub_images[index]
    while cur.is_alias:
        if cur.index in seen or cur.alias_target is None:
            raise ValueError(f"Cykl aliasow od sub-obrazu #{index}")
        seen.add(cur.index)
        cur = tex.sub_images[cur.alias_target]
    return cur


def _extract_mip_rgba(sub: TexSubImage, mip: int) -> Tuple[int, int, bytes]:
    if mip < 0 or mip >= sub.mip_count:
        raise ValueError(f"Poziom mip={mip} poza zakresem (0..{sub.mip_count - 1})")

    if sub.pixel_format == PF_JPEG_20000888:
        if mip != 0:
            raise ValueError("Strumien JPEG 0x20000888 przechowuje tylko warstwe glowna (mip=0)")
        w, h, bgra = _decode_jpeg_to_bgra(sub.raw_data)
        rgba = bytearray(len(bgra))
        rgba[0::4] = bgra[2::4]
        rgba[1::4] = bgra[1::4]
        rgba[2::4] = bgra[0::4]
        rgba[3::4] = bgra[3::4]
        return w, h, bytes(rgba)

    px_offset = 0
    cur_px = sub.width * sub.height
    mw, mh = sub.width, sub.height
    for level in range(mip):
        px_offset += cur_px
        cur_px >>= 2
        mw = max(1, mw >> 1)
        mh = max(1, mh >> 1)
    level_px = cur_px if (mw * mh == cur_px) else (mw * mh)

    if sub.pixel_format == PF_BGRA8888:
        start = px_offset * 4
        end = start + level_px * 4
        # W .tex 0x00008888 bajty sa juz w ukladzie R, G, B, A (potwierdzone w 0x006C1340 i LAVA.TEX).
        return mw, mh, bytes(sub.raw_data[start:end])

    if sub.pixel_format == PF_GRAY8:
        gray = sub.raw_data[px_offset : px_offset + level_px]
        rgba = bytearray(level_px * 4)
        for i, val in enumerate(gray):
            j = i * 4
            rgba[j] = val
            rgba[j + 1] = val
            rgba[j + 2] = val
            rgba[j + 3] = 255
        return mw, mh, bytes(rgba)

    raise ValueError(f"Nieobslugiwany format pikseli: 0x{sub.pixel_format:08X}")


# -----------------------------------------------------------------------------
# Pure-Python PNG encoder/decoder (stdlib struct + zlib)
# -----------------------------------------------------------------------------
def _png_chunk(tag: bytes, payload: bytes) -> bytes:
    crc = binascii.crc32(tag + payload) & 0xFFFFFFFF
    return struct.pack(">I", len(payload)) + tag + payload + struct.pack(">I", crc)


def write_png_rgba(path: pathlib.Path, width: int, height: int, rgba: bytes) -> None:
    expected = width * height * 4
    if len(rgba) != expected:
        raise ValueError(f"Rozmiar bufora RGBA {len(rgba)} != {expected} ({width}x{height}x4)")

    stride = width * 4
    raw_rows = bytearray()
    for y in range(height):
        raw_rows.append(0)  # filter type 0 (None)
        raw_rows.extend(rgba[y * stride : (y + 1) * stride])

    ihdr = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    idat = zlib.compress(bytes(raw_rows), level=6)
    png_bytes = b"\x89PNG\r\n\x1a\n" + _png_chunk(b"IHDR", ihdr) + _png_chunk(b"IDAT", idat) + _png_chunk(b"IEND", b"")
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(png_bytes)


def _paeth(a: int, b: int, c: int) -> int:
    p = a + b - c
    pa = abs(p - a)
    pb = abs(p - b)
    pc = abs(p - c)
    if pa <= pb and pa <= pc:
        return a
    if pb <= pc:
        return b
    return c


def read_png_rgba(path: pathlib.Path) -> Tuple[int, int, bytes]:
    data = path.read_bytes()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError(f"To nie jest plik PNG: {path}")

    pos = 8
    width = height = bit_depth = color_type = interlace = 0
    idat_parts: List[bytes] = []
    palette: bytes = b""
    trns: bytes = b""

    while pos + 8 <= len(data):
        clen, tag = struct.unpack_from(">I4s", data, pos)
        pos += 8
        payload = data[pos : pos + clen]
        pos += clen
        (crc_got,) = struct.unpack_from(">I", data, pos)
        pos += 4
        if (binascii.crc32(tag + payload) & 0xFFFFFFFF) != crc_got:
            raise ValueError(f"Bledna suma CRC w chunku {tag!r}")

        if tag == b"IHDR":
            width, height, bit_depth, color_type, comp, flt, interlace = struct.unpack(">IIBBBBB", payload)
            if bit_depth != 8 or comp != 0 or flt != 0 or interlace != 0:
                raise ValueError(
                    f"Obslugiwane sa wylacznie niesplecione PNG 8-bit (dostano depth={bit_depth}, interlace={interlace})"
                )
        elif tag == b"PLTE":
            palette = payload
        elif tag == b"tRNS":
            trns = payload
        elif tag == b"IDAT":
            idat_parts.append(payload)
        elif tag == b"IEND":
            break

    bpp_map = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}
    if color_type not in bpp_map:
        raise ValueError(f"Nieobslugiwany PNG color_type={color_type}")
    bpp = bpp_map[color_type]

    raw = zlib.decompress(b"".join(idat_parts))
    stride = width * bpp
    expected_raw = (stride + 1) * height
    if len(raw) != expected_raw:
        raise ValueError(f"Zly rozmiar zdekompresowanych danych PNG: {len(raw)} != {expected_raw}")

    recon = bytearray(width * height * bpp)
    prev_row = bytearray(stride)
    in_pos = 0
    for y in range(height):
        flt_type = raw[in_pos]
        in_pos += 1
        row = bytearray(raw[in_pos : in_pos + stride])
        in_pos += stride
        if flt_type == 1:
            for i in range(bpp, stride):
                row[i] = (row[i] + row[i - bpp]) & 0xFF
        elif flt_type == 2:
            for i in range(stride):
                row[i] = (row[i] + prev_row[i]) & 0xFF
        elif flt_type == 3:
            for i in range(stride):
                a = row[i - bpp] if i >= bpp else 0
                row[i] = (row[i] + ((a + prev_row[i]) >> 1)) & 0xFF
        elif flt_type == 4:
            for i in range(stride):
                a = row[i - bpp] if i >= bpp else 0
                b = prev_row[i]
                c = prev_row[i - bpp] if i >= bpp else 0
                row[i] = (row[i] + _paeth(a, b, c)) & 0xFF
        elif flt_type != 0:
            raise ValueError(f"Nieznany filtr wiersza PNG: {flt_type}")
        recon[y * stride : (y + 1) * stride] = row
        prev_row = row

    if color_type == 6:
        return width, height, bytes(recon)

    rgba = bytearray(width * height * 4)
    if color_type == 2:
        for i in range(width * height):
            s = i * 3
            d = i * 4
            rgba[d : d + 3] = recon[s : s + 3]
            rgba[d + 3] = 255
    elif color_type == 0:
        for i, v in enumerate(recon):
            d = i * 4
            rgba[d] = rgba[d + 1] = rgba[d + 2] = v
            rgba[d + 3] = 255
    elif color_type == 4:
        for i in range(width * height):
            v, a = recon[i * 2], recon[i * 2 + 1]
            d = i * 4
            rgba[d] = rgba[d + 1] = rgba[d + 2] = v
            rgba[d + 3] = a
    elif color_type == 3:
        for i, idx in enumerate(recon):
            p = idx * 3
            d = i * 4
            rgba[d : d + 3] = palette[p : p + 3]
            rgba[d + 3] = trns[idx] if idx < len(trns) else 255
    return width, height, bytes(rgba)


# -----------------------------------------------------------------------------
# Zapis .tex z PNG (from-png)
# -----------------------------------------------------------------------------
def _downsample_box_rgba(w: int, h: int, rgba: bytes) -> Tuple[int, int, bytes]:
    nw = max(1, w >> 1)
    nh = max(1, h >> 1)
    out = bytearray(nw * nh * 4)
    for y in range(nh):
        sy0 = min(h - 1, y * 2)
        sy1 = min(h - 1, sy0 + 1)
        for x in range(nw):
            sx0 = min(w - 1, x * 2)
            sx1 = min(w - 1, sx0 + 1)
            pts = (sy0 * w + sx0, sy0 * w + sx1, sy1 * w + sx0, sy1 * w + sx1)
            d = (y * nw + x) * 4
            for ch in range(4):
                out[d + ch] = sum(rgba[p * 4 + ch] for p in pts) // 4
    return nw, nh, bytes(out)


def build_single_tex_from_rgba(width: int, height: int, rgba: bytes, fmt: str = "8888", mips: int = 1) -> bytes:
    if mips < 1:
        mips = 1

    levels: List[bytes] = []
    cw, ch, cur_rgba = width, height, rgba
    for m in range(mips):
        if fmt == "8888":
            # Silnik w 0x006C1340 oczekuje bajtow w kolejnosci R, G, B, A.
            levels.append(bytes(cur_rgba))
        elif fmt == "8":
            gray = bytes((cur_rgba[i] * 77 + cur_rgba[i + 1] * 150 + cur_rgba[i + 2] * 29) >> 8 for i in range(0, len(cur_rgba), 4))
            levels.append(gray)
        else:
            raise ValueError(f"Nieobslugiwany format wyjsciowy: {fmt}")
        if m + 1 < mips:
            cw, ch, cur_rgba = _downsample_box_rgba(cw, ch, cur_rgba)

    flags = SUB_FLAG_VALID | SUB_FLAG_HAS_WIDTH | SUB_FLAG_HAS_HEIGHT
    if mips > 1:
        flags |= SUB_FLAG_HAS_MIPS
    pf = PF_BGRA8888 if fmt == "8888" else PF_GRAY8

    parts = [TEX_MAGIC, struct.pack("<IIIII", 2, flags, pf, width, height)]
    if mips > 1:
        parts.append(struct.pack("<I", mips))
    parts.extend(levels)
    return b"".join(parts)


# -----------------------------------------------------------------------------
# Podkomendy CLI
# -----------------------------------------------------------------------------
def cmd_info(args: argparse.Namespace) -> int:
    tex = parse_tex(args.tex_file)
    print(f"File       : {tex.path} ({tex.path.stat().st_size} B)")
    print(f"Header     : magic=TEX\\0, version={tex.version}, flags=0x{tex.flags:08X}")
    print(f"Grid dims  : dim0={tex.dim0}, dim1={tex.dim1}, dim2={tex.dim2}, dim3={tex.dim3} (sub_images={len(tex.sub_images)})")
    print()
    for sub in tex.sub_images:
        if sub.is_alias:
            print(f"  [{sub.index:2d}] ver={sub.version} flg=0x{sub.flags:08X} ALIAS -> sub[{sub.alias_target}]")
            continue
        pf_desc = PF_NAMES.get(sub.pixel_format, f"0x{sub.pixel_format:08X}")
        extra_str = ""
        if sub.extras:
            extra_str = " extras={" + ", ".join(f"0x{k:X}:{v}" for k, v in sorted(sub.extras.items())) + "}"
        print(
            f"  [{sub.index:2d}] ver={sub.version} flg=0x{sub.flags:08X} "
            f"{sub.width:4d}x{sub.height:<4d} mips={sub.mip_count:2d} fmt={pf_desc} "
            f"raw={len(sub.raw_data)} B{extra_str}"
        )
    return 0


def cmd_to_png(args: argparse.Namespace) -> int:
    tex = parse_tex(args.tex_file)
    sub = _resolve_sub_image(tex, args.sub_index)
    if args.dump_jpeg is not None:
        if sub.pixel_format != PF_JPEG_20000888:
            raise ValueError(f"--dump-jpeg wymaga formatu 0x20000888, a sub[{sub.index}] ma 0x{sub.pixel_format:08X}")
        args.dump_jpeg.parent.mkdir(parents=True, exist_ok=True)
        args.dump_jpeg.write_bytes(sub.raw_data)
        print(f"Zapisano surowy JPEG ({len(sub.raw_data)} B) -> {args.dump_jpeg}")

    w, h, rgba = _extract_mip_rgba(sub, args.mip)
    write_png_rgba(args.output, w, h, rgba)
    print(
        f"Wyeksportowano {tex.path.name}[sub={args.sub_index}, mip={args.mip}] "
        f"({w}x{h}, fmt=0x{sub.pixel_format:X}) -> {args.output}"
    )
    return 0


def cmd_from_png(args: argparse.Namespace) -> int:
    w, h, rgba = read_png_rgba(args.png_file)
    if args.mips > 1 and ((w & (w - 1)) != 0 or (h & (h - 1)) != 0 or w != h):
        # W 0x006F8BE0 silnik liczy total_px jako (w*h) >> 2 co poziom; dla pelnej zgodnosci
        # przy mips>1 bezpieczniej stosowac tekstury kwadratowe o boku potegi 2.
        print(
            f"UWAGA: przy mips={args.mips} tekstura {w}x{h} nie jest kwadratem 2^N; upewnij sie, ze FA.ex2 tego oczekuje.",
            file=sys.stderr,
        )
    tex_bytes = build_single_tex_from_rgba(w, h, rgba, fmt=args.format, mips=args.mips)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_bytes(tex_bytes)
    print(
        f"Spakowano {args.png_file.name} ({w}x{h}, fmt=0x{PF_BGRA8888 if args.format == '8888' else PF_GRAY8:X}, "
        f"mips={args.mips}, {len(tex_bytes)} B) -> {args.output}"
    )
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description="Narzedzie CLI do tekstur .tex gry Frontline Attack")
    subparsers = parser.add_subparsers(dest="cmd", required=True)

    p_info = subparsers.add_parser("info", help="Wyswietla naglowek i liste sub-obrazow pliku .tex")
    p_info.add_argument("tex_file", type=pathlib.Path)
    p_info.set_defaults(func=cmd_info)

    p_exp = subparsers.add_parser("to-png", help="Eksportuje wybrany sub-obraz z .tex do PNG")
    p_exp.add_argument("tex_file", type=pathlib.Path)
    p_exp.add_argument("-o", "--output", type=pathlib.Path, required=True)
    p_exp.add_argument("--sub-index", type=int, default=0, help="Indeks sub-obrazu (domyslnie 0)")
    p_exp.add_argument("--mip", type=int, default=0, help="Poziom mipmapy (domyslnie 0 = bazowa)")
    p_exp.add_argument("--dump-jpeg", type=pathlib.Path, default=None, help="Opcjonalnie zrzuc surowy strumien JPEG dla 0x20000888")
    p_exp.set_defaults(func=cmd_to_png)

    p_imp = subparsers.add_parser("from-png", help="Pakuje PNG do pojedynczego nieskompresowanego pliku .tex")
    p_imp.add_argument("png_file", type=pathlib.Path)
    p_imp.add_argument("-o", "--output", type=pathlib.Path, required=True)
    p_imp.add_argument("--format", choices=("8888", "8"), default="8888", help="Format pikseli .tex (domyslnie 8888 = BGRA)")
    p_imp.add_argument("--mips", type=int, default=1, help="Liczba poziomow mipmap (domyslnie 1)")
    p_imp.set_defaults(func=cmd_from_png)

    args = parser.parse_args()
    return args.func(args)


if __name__ == "__main__":
    raise SystemExit(main())
