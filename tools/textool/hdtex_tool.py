#!/usr/bin/env python3
"""
hdtex_tool.py — Narzedzie CLI do przygotowywania HD Texture Packow (.dds)
dla modulu hdtex_reimpl w proxy_d3d8 (Frontline Attack: War Over Europe).

Podkomendy:
  export-wd <archive.wd> <out_dir> [--filter <wzorzec>] [--limit <N>]
      Eksportuje wylacznie unikalne sub-obrazy .tex (pomija aliasy) do PNG
      z konwencja nazw zgodna z hdtex_reimpl + generuje manifest.csv.

  export-remaster <wd_dir> <out_dir> [--limit <N>]
      Eksportuje kompletny zestaw pod remaster HD:
        - <out_dir>/terrain_src  z TerrainsEx.wd (TEREN1..5 + LAVA),
        - <out_dir>/textures_src z Textures.wd (unikalne POT, bez Banner.tex).

  png-to-dds <in_path> <out_path> [opcje]
      Wielowatkowo konwertuje plik PNG lub cale drzewo katalogow PNG do .dds
      (DX9 FourCC DXT1/DXT5 lub ARGB8888, z pelnym lancuchem mipmap).
      Obsluguje --manifest, --downscale (Lanczos), --max-size, --jobs, --skip-existing.
"""

from __future__ import annotations

import argparse
import concurrent.futures
import csv
import fnmatch
import math
import os
import pathlib
import shutil
import struct
import subprocess
import sys
import tempfile
import threading
import time
from typing import Dict, Iterable, List, Optional, Set, Tuple

try:
    from PIL import Image  # type: ignore
    _HAS_PIL = True
except ImportError:
    Image = None  # type: ignore
    _HAS_PIL = False

SCRIPT_DIR = pathlib.Path(__file__).resolve().parent
TOOLS_ROOT = SCRIPT_DIR.parent
sys.path.insert(0, str(TOOLS_ROOT / "wdtool"))
sys.path.insert(0, str(SCRIPT_DIR))

import textool  # noqa: E402
import wdtool   # noqa: E402


_BLACKLIST_VFS_NAMES = frozenset({"banner.tex", "textures\\banner.tex"})
_TERRAIN_PREFIXES = ("teren1", "teren2", "teren3", "teren4", "teren5", "lava")
_UI_SKIP_NAMES = frozenset({"interface\\sidecols.tex"})
_UI_SKIP_PREFIXES = ("textures\\interface\\interface_",)


def _is_pot(v: int) -> bool:
    return v > 0 and (v & (v - 1)) == 0


def _classify_alpha_rgba(rgba: bytes) -> Tuple[str, str]:
    alphas = set(rgba[3::4])
    if alphas == {255}:
        return "opaque", "DXT1"
    if alphas.issubset({0, 255}):
        return "1bit_alpha", "DXT5"
    return "smooth_alpha", "DXT5"


def _normalize_vfs_rel(path_str: str) -> str:
    return path_str.replace("/", "\\").lstrip("\\").lower()


def _build_rel_paths(vfs_name: str, unique_idx: int, total_unique: int) -> Tuple[str, str]:
    norm = vfs_name.replace("/", "\\").lstrip("\\")
    if norm.lower().endswith(".tex"):
        stem = norm[:-4]
    else:
        stem = norm
    if total_unique <= 1:
        return f"{stem}.png", f"{stem}.dds"
    return f"{stem}__{unique_idx:03d}.png", f"{stem}__{unique_idx:03d}.dds"


def validate_dds_bytes(data: bytes) -> Tuple[bool, str]:
    """Waliduje naglowek DX9 DDS (128 B) i rozmiar calego lancucha mipmap (zgodnie z hdtex_reimpl)."""
    if len(data) < 128:
        return False, "plik mniejszy niz 128 B"
    if data[0:4] != b"DDS ":
        return False, "brak magic 'DDS '"
    hdr_size, _flags, height, width, _pitch_lin, _depth, mips = struct.unpack_from("<IIIIIII", data, 4)
    if hdr_size != 124:
        return False, f"niepoprawny dwSize={hdr_size} != 124"
    if width == 0 or height == 0 or width > 8192 or height > 8192:
        return False, f"wymiary poza zakresem {width}x{height}"
    if not _is_pot(width) or not _is_pot(height):
        return False, f"wymiary NPOT {width}x{height}"
    if mips == 0:
        mips = 1
    if mips > 15:
        return False, f"zbyt wiele poziomow mip={mips}"

    pf_size, pf_flags, pf_fourcc, pf_bitcnt, pf_rmask, pf_gmask, pf_bmask, pf_amask = struct.unpack_from(
        "<II4sIIIII", data, 76
    )
    if pf_size != 32:
        return False, f"niepoprawny pf.dwSize={pf_size} != 32"

    is_comp = False
    block_bytes = 0
    pixel_bytes = 0
    if (pf_flags & 0x4) != 0:
        if pf_fourcc == b"DX10":
            return False, "niedozwolony naglowek DX10 (D3D8 wymaga DX9 FourCC)"
        if pf_fourcc == b"DXT1":
            is_comp, block_bytes, fmt_name = True, 8, "DXT1"
        elif pf_fourcc == b"DXT3":
            is_comp, block_bytes, fmt_name = True, 16, "DXT3"
        elif pf_fourcc == b"DXT5":
            is_comp, block_bytes, fmt_name = True, 16, "DXT5"
        else:
            return False, f"nieobslugiwany FourCC {pf_fourcc!r}"
    elif (
        (pf_flags & 0x40) != 0
        and pf_bitcnt == 32
        and pf_gmask == 0x0000FF00
        and (
            (pf_rmask == 0x00FF0000 and pf_bmask == 0x000000FF)
            or (pf_rmask == 0x000000FF and pf_bmask == 0x00FF0000)
        )
    ):
        if (pf_flags & 0x1) != 0 and pf_amask == 0xFF000000:
            fmt_name = "A8R8G8B8"
        elif pf_amask == 0 or (pf_flags & 0x1) == 0:
            fmt_name = "X8R8G8B8"
        else:
            return False, f"nieobslugiwana maska alfa 0x{pf_amask:08X}"
        is_comp = False
        pixel_bytes = 4
    else:
        return False, f"nieobslugiwany pixel format flags=0x{pf_flags:X} bpp={pf_bitcnt}"

    total_data = 0
    for lvl in range(mips):
        mw = max(1, width >> lvl)
        mh = max(1, height >> lvl)
        if is_comp:
            total_data += ((mw + 3) // 4) * ((mh + 3) // 4) * block_bytes
        else:
            total_data += mw * mh * pixel_bytes

    if 128 + total_data > len(data):
        return False, f"obciety plik DDS (wymagane {128 + total_data} B, jest {len(data)} B)"
    return True, fmt_name


def _export_wd_internal(
    wd_path: pathlib.Path,
    out_dir: pathlib.Path,
    filter_pat: Optional[str] = None,
    limit: Optional[int] = None,
    prefix_allowlist: Optional[Tuple[str, ...]] = None,
    skip_names_lower: Optional[Set[str]] = None,
    skip_prefixes_lower: Optional[Tuple[str, ...]] = None,
    skip_npot: bool = False,
    append_manifest: bool = False,
    force_recommended_format: Optional[str] = None,
    exported_dims: Optional[List[Tuple[int, int]]] = None,
) -> Dict[str, int]:
    _hdr, _dmeta, entries, _ok, _issues = wdtool.read_archive(str(wd_path))
    tex_entries = [e for e in entries if e["name"].lower().endswith(".tex")]

    if filter_pat:
        pat = filter_pat.replace("/", "\\").lower()
        tex_entries = [
            e for e in tex_entries
            if fnmatch.fnmatchcase(e["name"].replace("/", "\\").lower(), pat)
        ]

    if prefix_allowlist:
        allowed: List[dict] = []
        for e in tex_entries:
            base = _normalize_vfs_rel(e["name"]).split("\\")[-1]
            if any(base.startswith(pfx) for pfx in prefix_allowlist):
                allowed.append(e)
        tex_entries = allowed

    skipped_blacklist = 0
    if skip_names_lower or skip_prefixes_lower:
        filtered: List[dict] = []
        for e in tex_entries:
            norm = _normalize_vfs_rel(e["name"])
            base = norm.split("\\")[-1]
            hit_name = bool(skip_names_lower and (norm in skip_names_lower or base in skip_names_lower))
            hit_prefix = bool(skip_prefixes_lower and any(norm.startswith(pfx) for pfx in skip_prefixes_lower))
            if hit_name or hit_prefix:
                skipped_blacklist += 1
                continue
            filtered.append(e)
        tex_entries = filtered

    if limit is not None and limit > 0:
        tex_entries = tex_entries[:limit]

    out_dir.mkdir(parents=True, exist_ok=True)
    manifest_path = out_dir / "manifest.csv"
    write_header = not (append_manifest and manifest_path.is_file() and manifest_path.stat().st_size > 0)
    manifest_mode = "a" if (append_manifest and not write_header) else "w"

    exported_files = 0
    exported_subs = 0
    skipped_aliases = 0
    skipped_npot = 0
    dxt1_count = 0
    dxt5_count = 0

    with open(wd_path, "rb") as f, open(manifest_path, manifest_mode, newline="", encoding="utf-8") as mf:
        writer = csv.writer(mf)
        if write_header:
            writer.writerow([
                "vfs_path",
                "unique_idx",
                "total_unique",
                "width",
                "height",
                "mip_count",
                "alpha_class",
                "recommended_format",
                "png_rel_path",
                "dds_rel_path",
            ])

        for e in tex_entries:
            raw = wdtool.read_entry_bytes(f, e)
            tex = textool.parse_tex_bytes(raw, pathlib.Path(e["name"]))
            unique_subs = [s for s in tex.sub_images if not s.is_alias]
            skipped_aliases += len(tex.sub_images) - len(unique_subs)
            total_u = len(unique_subs)
            if total_u == 0:
                continue

            file_had_sub = False
            for uidx, sub in enumerate(unique_subs):
                w, h, rgba = textool._extract_mip_rgba(sub, 0)
                if skip_npot and (not _is_pot(w) or not _is_pot(h)):
                    skipped_npot += 1
                    continue
                alpha_cls, rec_fmt = _classify_alpha_rgba(rgba)
                if force_recommended_format:
                    rec_fmt = force_recommended_format
                elif rec_fmt == "DXT1":
                    dxt1_count += 1
                else:
                    dxt5_count += 1
                png_rel, dds_rel = _build_rel_paths(e["name"], uidx, total_u)

                out_png = out_dir / png_rel
                textool.write_png_rgba(out_png, w, h, rgba)
                writer.writerow([
                    e["name"],
                    uidx,
                    total_u,
                    w,
                    h,
                    sub.mip_count,
                    alpha_cls,
                    rec_fmt,
                    png_rel,
                    dds_rel,
                ])
                if exported_dims is not None:
                    exported_dims.append((w, h))
                exported_subs += 1
                file_had_sub = True
            if file_had_sub:
                exported_files += 1

    return {
        "exported_files": exported_files,
        "exported_subs": exported_subs,
        "skipped_aliases": skipped_aliases,
        "skipped_blacklist": skipped_blacklist,
        "skipped_npot": skipped_npot,
        "dxt1_count": dxt1_count,
        "dxt5_count": dxt5_count,
    }


def cmd_export_wd(args: argparse.Namespace) -> int:
    wd_path = pathlib.Path(args.archive)
    out_dir = pathlib.Path(args.out_dir)
    if not wd_path.is_file():
        print(f"BLAD: Nie znaleziono archiwum: {wd_path}", file=sys.stderr)
        return 1

    stats = _export_wd_internal(
        wd_path=wd_path,
        out_dir=out_dir,
        filter_pat=args.filter,
        limit=args.limit,
    )
    print(
        f"Wyeksportowano {stats['exported_subs']} unikalnych sub-obrazow z {stats['exported_files']} plikow .tex "
        f"(pominieto aliasow: {stats['skipped_aliases']}) -> {out_dir}"
    )
    print(f"Manifest: {out_dir / 'manifest.csv'}")
    return 0


def cmd_export_remaster(args: argparse.Namespace) -> int:
    wd_dir = pathlib.Path(args.wd_dir)
    out_dir = pathlib.Path(args.out_dir)
    terrains_wd = wd_dir / "TerrainsEx.wd"
    textures_wd = wd_dir / "Textures.wd"
    if not terrains_wd.is_file():
        print(f"BLAD: Nie znaleziono archiwum: {terrains_wd}", file=sys.stderr)
        return 1
    if not textures_wd.is_file():
        print(f"BLAD: Nie znaleziono archiwum: {textures_wd}", file=sys.stderr)
        return 1

    ter_out = out_dir / "terrain_src"
    tex_out = out_dir / "textures_src"

    t0 = time.perf_counter()
    ter_stats = _export_wd_internal(
        wd_path=terrains_wd,
        out_dir=ter_out,
        limit=args.limit,
        prefix_allowlist=_TERRAIN_PREFIXES,
        skip_npot=True,
    )
    tex_stats = _export_wd_internal(
        wd_path=textures_wd,
        out_dir=tex_out,
        limit=args.limit,
        skip_names_lower=set(_BLACKLIST_VFS_NAMES),
        skip_npot=True,
    )
    dt = time.perf_counter() - t0

    print(
        f"[terrain_src]  pliki={ter_stats['exported_files']}, sub={ter_stats['exported_subs']} "
        f"(DXT1={ter_stats['dxt1_count']}, DXT5={ter_stats['dxt5_count']}, "
        f"aliasy={ter_stats['skipped_aliases']}, npot={ter_stats['skipped_npot']}) -> {ter_out}"
    )
    print(
        f"[textures_src] pliki={tex_stats['exported_files']}, sub={tex_stats['exported_subs']} "
        f"(DXT1={tex_stats['dxt1_count']}, DXT5={tex_stats['dxt5_count']}, "
        f"aliasy={tex_stats['skipped_aliases']}, blacklist={tex_stats['skipped_blacklist']}, "
        f"npot={tex_stats['skipped_npot']}) -> {tex_out}"
    )
    print(f"Zakonczono export-remaster w {dt:.2f} s.")
    return 0


def cmd_export_ui(args: argparse.Namespace) -> int:
    wd_dir = pathlib.Path(args.wd_dir)
    out_dir = pathlib.Path(args.out_dir)
    iface_wd = wd_dir / "Interface.wd"
    iface_ex_wd = wd_dir / "InterfaceEx.wd"
    textures_wd = wd_dir / "Textures.wd"
    for p in (iface_wd, iface_ex_wd, textures_wd):
        if not p.is_file():
            print(f"BLAD: Nie znaleziono archiwum: {p}", file=sys.stderr)
            return 1

    dims: List[Tuple[int, int]] = []
    t0 = time.perf_counter()

    # Grupa 1: Interface.wd (bez NPOT SIDECOLS.tex oraz bez 3 duplikatow TEXTURES\Interface\Interface_*.tex)
    g1_stats = _export_wd_internal(
        wd_path=iface_wd,
        out_dir=out_dir,
        limit=args.limit,
        skip_names_lower=set(_UI_SKIP_NAMES),
        skip_prefixes_lower=_UI_SKIP_PREFIXES,
        skip_npot=True,
        append_manifest=False,
        force_recommended_format="ARGB8888",
        exported_dims=dims,
    )
    # Grupa 2: InterfaceEx.wd (Interface\Bkg*.tex, Icons\*.tex)
    g2_stats = _export_wd_internal(
        wd_path=iface_ex_wd,
        out_dir=out_dir,
        limit=args.limit,
        skip_npot=True,
        append_manifest=True,
        force_recommended_format="ARGB8888",
        exported_dims=dims,
    )
    # Grupa 3: Textures.wd -> wylacznie Textures\Interface\Interface_*.tex (130 plikow)
    g3_stats = _export_wd_internal(
        wd_path=textures_wd,
        out_dir=out_dir,
        filter_pat="Textures\\Interface\\Interface_*.tex",
        limit=args.limit,
        skip_npot=True,
        append_manifest=True,
        force_recommended_format="ARGB8888",
        exported_dims=dims,
    )
    dt = time.perf_counter() - t0

    tot_files = g1_stats["exported_files"] + g2_stats["exported_files"] + g3_stats["exported_files"]
    tot_subs = g1_stats["exported_subs"] + g2_stats["exported_subs"] + g3_stats["exported_subs"]
    tot_aliases = g1_stats["skipped_aliases"] + g2_stats["skipped_aliases"] + g3_stats["skipped_aliases"]
    tot_npot = g1_stats["skipped_npot"] + g2_stats["skipped_npot"] + g3_stats["skipped_npot"]
    tot_skip = g1_stats["skipped_blacklist"] + g2_stats["skipped_blacklist"] + g3_stats["skipped_blacklist"]

    bytes_1x = sum(w * h * 4 + 128 for w, h in dims)
    bytes_2x_512 = 0
    for w, h in dims:
        tw, th = _compute_target_dims(w * 4, h * 4, 1, 0.5, 512, "argb8888")
        bytes_2x_512 += tw * th * 4 + 128
    bytes_4x = sum((w * 4) * (h * 4) * 4 + 128 for w, h in dims)

    print(
        f"[Interface.wd]   pliki={g1_stats['exported_files']}, sub={g1_stats['exported_subs']} "
        f"(aliasy={g1_stats['skipped_aliases']}, pominiete={g1_stats['skipped_blacklist']}, npot={g1_stats['skipped_npot']})"
    )
    print(
        f"[InterfaceEx.wd] pliki={g2_stats['exported_files']}, sub={g2_stats['exported_subs']} "
        f"(aliasy={g2_stats['skipped_aliases']}, npot={g2_stats['skipped_npot']})"
    )
    print(
        f"[Textures.wd]    pliki={g3_stats['exported_files']}, sub={g3_stats['exported_subs']} "
        f"(aliasy={g3_stats['skipped_aliases']}, npot={g3_stats['skipped_npot']})"
    )
    print(
        f"[UI SUMA]        pliki={tot_files}, sub={tot_subs} PNG (ARGB8888), "
        f"aliasy={tot_aliases}, blacklist/duplikaty={tot_skip}, npot={tot_npot} -> {out_dir}"
    )
    print(
        f"[Szacunek ARGB8888 1 mip] 1x={bytes_1x / (1024.0 * 1024.0):.2f} MiB, "
        f"2x (--downscale 0.5 --max-size 512 z 4x)={bytes_2x_512 / (1024.0 * 1024.0):.2f} MiB, "
        f"4x={bytes_4x / (1024.0 * 1024.0):.2f} MiB"
    )
    print(f"Manifest: {out_dir / 'manifest.csv'} (czas={dt:.2f} s)")
    return 0


# -----------------------------------------------------------------------------
# Operacje na obrazach RGBA: Lanczos-3, upscale, mipmapy, enkoder DDS
# -----------------------------------------------------------------------------
def _lanczos3(x: float) -> float:
    if x == 0.0:
        return 1.0
    ax = abs(x)
    if ax >= 3.0:
        return 0.0
    pix = math.pi * x
    return (3.0 * math.sin(pix) * math.sin(pix / 3.0)) / (pix * pix)


def _build_lanczos_taps_1d(src_len: int, dst_len: int) -> List[List[Tuple[int, float]]]:
    ratio = dst_len / float(src_len)
    if ratio < 1.0:
        support = 3.0 / ratio
        kscale = ratio
    else:
        support = 3.0
        kscale = 1.0

    taps_all: List[List[Tuple[int, float]]] = []
    for d in range(dst_len):
        center = (d + 0.5) / ratio - 0.5
        start = max(0, int(math.floor(center - support)) + 1)
        end = min(src_len - 1, int(math.floor(center + support)))
        taps: List[Tuple[int, float]] = []
        wsum = 0.0
        for s in range(start, end + 1):
            w = _lanczos3((s - center) * kscale)
            if w != 0.0:
                taps.append((s, w))
                wsum += w
        if wsum == 0.0:
            clamped = max(0, min(src_len - 1, int(round(center))))
            taps = [(clamped, 1.0)]
        else:
            inv = 1.0 / wsum
            taps = [(s, w * inv) for s, w in taps]
        taps_all.append(taps)
    return taps_all


def _resize_lanczos_rgba(width: int, height: int, rgba: bytes, target_w: int, target_h: int) -> bytes:
    if width == target_w and height == target_h:
        return rgba
    if _HAS_PIL:
        im = Image.frombytes("RGBA", (width, height), rgba)
        return im.resize((target_w, target_h), Image.Resampling.LANCZOS).tobytes()

    xtaps = _build_lanczos_taps_1d(width, target_w)
    ytaps = _build_lanczos_taps_1d(height, target_h)
    src = memoryview(rgba)

    horiz = [0.0] * (target_w * height * 4)
    for y in range(height):
        srow = y * width * 4
        drow = y * target_w * 4
        for dx, taps in enumerate(xtaps):
            r = g = b = a = 0.0
            for sx, w in taps:
                idx = srow + sx * 4
                r += src[idx] * w
                g += src[idx + 1] * w
                b += src[idx + 2] * w
                a += src[idx + 3] * w
            di = drow + dx * 4
            horiz[di] = r
            horiz[di + 1] = g
            horiz[di + 2] = b
            horiz[di + 3] = a

    out = bytearray(target_w * target_h * 4)
    row_stride = target_w * 4
    for dy, taps in enumerate(ytaps):
        drow = dy * row_stride
        for dx in range(target_w):
            r = g = b = a = 0.0
            col_off = dx * 4
            for sy, w in taps:
                idx = sy * row_stride + col_off
                r += horiz[idx] * w
                g += horiz[idx + 1] * w
                b += horiz[idx + 2] * w
                a += horiz[idx + 3] * w
            di = drow + col_off
            ir = int(r + 0.5)
            ig = int(g + 0.5)
            ib = int(b + 0.5)
            ia = int(a + 0.5)
            out[di] = 0 if ir < 0 else (255 if ir > 255 else ir)
            out[di + 1] = 0 if ig < 0 else (255 if ig > 255 else ig)
            out[di + 2] = 0 if ib < 0 else (255 if ib > 255 else ib)
            out[di + 3] = 0 if ia < 0 else (255 if ia > 255 else ia)
    return bytes(out)


def _snap_pot(val: float, min_dim: int) -> int:
    iv = max(min_dim, int(round(val)))
    if _is_pot(iv):
        return iv
    low = 1 << (iv.bit_length() - 1)
    high = low << 1
    cand = low if (iv - low) <= (high - iv) else high
    return max(min_dim, cand)


def _compute_target_dims(
    w: int,
    h: int,
    scale: int,
    downscale: float,
    max_size: int,
    fmt_hint: str,
) -> Tuple[int, int]:
    if downscale <= 0.0:
        raise ValueError(f"--downscale musi byc > 0, otrzymano {downscale}")
    if max_size < 0 or (max_size > 0 and not _is_pot(max_size)):
        raise ValueError(f"--max-size musi byc 0 lub potega dwojki, otrzymano {max_size}")

    if scale == 1 and abs(downscale - 1.0) < 1e-6 and (max_size == 0 or max(w, h) <= max_size):
        return w, h

    fmt_norm = fmt_hint.lower()
    if fmt_norm == "bgra":
        fmt_norm = "argb8888"
    min_dim = 4 if fmt_norm in ("dxt1", "dxt5", "auto", "manifest") else 1
    if min(w, h) < min_dim:
        min_dim = 1

    tw = _snap_pot(w * scale * downscale, min_dim)
    th = _snap_pot(h * scale * downscale, min_dim)
    if max_size > 0:
        while max(tw, th) > max_size and (tw > min_dim or th > min_dim):
            tw = max(min_dim, tw >> 1)
            th = max(min_dim, th >> 1)
    return tw, th


def _downsample_2x_rgba(width: int, height: int, rgba: bytes) -> Tuple[int, int, bytes]:
    nw = max(1, width >> 1)
    nh = max(1, height >> 1)
    out = bytearray(nw * nh * 4)
    src = memoryview(rgba)
    for y in range(nh):
        sy0 = min(height - 1, y * 2)
        sy1 = min(height - 1, sy0 + 1)
        for x in range(nw):
            sx0 = min(width - 1, x * 2)
            sx1 = min(width - 1, sx0 + 1)
            p00 = (sy0 * width + sx0) * 4
            p10 = (sy0 * width + sx1) * 4
            p01 = (sy1 * width + sx0) * 4
            p11 = (sy1 * width + sx1) * 4
            di = (y * nw + x) * 4
            for c in range(4):
                out[di + c] = (src[p00 + c] + src[p10 + c] + src[p01 + c] + src[p11 + c] + 2) >> 2
    return nw, nh, bytes(out)


def _build_mip_chain(
    width: int,
    height: int,
    rgba: bytes,
    with_mips: bool,
    max_mips: int = 0,
) -> List[Tuple[int, int, bytes]]:
    mips: List[Tuple[int, int, bytes]] = [(width, height, rgba)]
    eff_limit = 1 if not with_mips else max_mips
    if eff_limit == 1:
        return mips
    cw, ch, cur = width, height, rgba
    while cw > 1 or ch > 1:
        if eff_limit > 0 and len(mips) >= eff_limit:
            break
        cw, ch, cur = _downsample_2x_rgba(cw, ch, cur)
        mips.append((cw, ch, cur))
    return mips


def _rgb888_to_565(r: int, g: int, b: int) -> int:
    return ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)


def _rgb565_to_888(c: int) -> Tuple[int, int, int]:
    r5 = (c >> 11) & 0x1F
    g6 = (c >> 5) & 0x3F
    b5 = c & 0x1F
    return (r5 << 3) | (r5 >> 2), (g6 << 2) | (g6 >> 4), (b5 << 3) | (b5 >> 2)


def _encode_dxt_color_block(block_rgba: List[Tuple[int, int, int, int]]) -> bytes:
    rs = [p[0] for p in block_rgba]
    gs = [p[1] for p in block_rgba]
    bs = [p[2] for p in block_rgba]
    min_r, max_r = min(rs), max(rs)
    min_g, max_g = min(gs), max(gs)
    min_b, max_b = min(bs), max(bs)

    ir = (max_r - min_r) >> 4
    ig = (max_g - min_g) >> 4
    ib = (max_b - min_b) >> 4
    c0 = _rgb888_to_565(max(0, max_r - ir), max(0, max_g - ig), max(0, max_b - ib))
    c1 = _rgb888_to_565(min(255, min_r + ir), min(255, min_g + ig), min(255, min_b + ib))

    if c0 < c1:
        c0, c1 = c1, c0
    if c0 == c1:
        return struct.pack("<HHI", c0, c1, 0)

    r0, g0, b0 = _rgb565_to_888(c0)
    r1, g1, b1 = _rgb565_to_888(c1)
    pal = (
        (r0, g0, b0),
        (r1, g1, b1),
        ((2 * r0 + r1) // 3, (2 * g0 + g1) // 3, (2 * b0 + b1) // 3),
        ((r0 + 2 * r1) // 3, (g0 + 2 * g1) // 3, (b0 + 2 * b1) // 3),
    )

    indices = 0
    for i, (pr, pg, pb, _pa) in enumerate(block_rgba):
        best_idx = 0
        best_d = 1 << 30
        for pi, (qr, qg, qb) in enumerate(pal):
            dr = pr - qr
            dg = pg - qg
            db = pb - qb
            d = dr * dr + dg * dg + db * db
            if d < best_d:
                best_d = d
                best_idx = pi
        indices |= best_idx << (i * 2)

    return struct.pack("<HHI", c0, c1, indices)


def _encode_dxt5_alpha_block(block_rgba: List[Tuple[int, int, int, int]]) -> bytes:
    alphas = [p[3] for p in block_rgba]
    a_min = min(alphas)
    a_max = max(alphas)
    if a_min == a_max:
        return struct.pack("<BB6s", a_max, a_min, b"\x00" * 6)

    a0, a1 = a_max, a_min
    pal = (
        a0,
        a1,
        (6 * a0 + 1 * a1) // 7,
        (5 * a0 + 2 * a1) // 7,
        (4 * a0 + 3 * a1) // 7,
        (3 * a0 + 4 * a1) // 7,
        (2 * a0 + 5 * a1) // 7,
        (1 * a0 + 6 * a1) // 7,
    )
    bits = 0
    for i, a in enumerate(alphas):
        best_idx = 0
        best_d = 999999
        for pi, qa in enumerate(pal):
            d = abs(a - qa)
            if d < best_d:
                best_d = d
                best_idx = pi
        bits |= best_idx << (i * 3)
    return bytes((a0, a1)) + bits.to_bytes(6, "little")


def _encode_mip_dxt(width: int, height: int, rgba: bytes, is_dxt5: bool) -> bytes:
    bw = (width + 3) // 4
    bh = (height + 3) // 4
    out = bytearray()
    for by in range(bh):
        for bx in range(bw):
            block: List[Tuple[int, int, int, int]] = []
            for py in range(4):
                sy = min(height - 1, by * 4 + py)
                row_off = sy * width * 4
                for px in range(4):
                    sx = min(width - 1, bx * 4 + px)
                    i = row_off + sx * 4
                    block.append((rgba[i], rgba[i + 1], rgba[i + 2], rgba[i + 3]))
            if is_dxt5:
                out.extend(_encode_dxt5_alpha_block(block))
            out.extend(_encode_dxt_color_block(block))
    return bytes(out)


def _write_dds_bytes(width: int, height: int, fmt: str, mips: List[Tuple[int, int, bytes]]) -> bytes:
    mip_count = len(mips)
    flags = 0x00001007  # CAPS | HEIGHT | WIDTH | PIXELFORMAT
    if mip_count > 1:
        flags |= 0x00020000  # MIPMAPCOUNT

    caps1 = 0x00001000  # TEXTURE
    if mip_count > 1:
        caps1 |= 0x00400008  # COMPLEX | MIPMAP

    payload = bytearray()
    if fmt == "argb8888":
        flags |= 0x00000008  # PITCH
        pitch_or_linear = width * 4
        pf = struct.pack("<IIIIIIII", 32, 0x00000041, 0, 32, 0x00FF0000, 0x0000FF00, 0x000000FF, 0xFF000000)
        for _mw, _mh, mrgba in mips:
            bgra = bytearray(len(mrgba))
            bgra[0::4] = mrgba[2::4]
            bgra[1::4] = mrgba[1::4]
            bgra[2::4] = mrgba[0::4]
            bgra[3::4] = mrgba[3::4]
            payload.extend(bgra)
    elif fmt in ("dxt1", "dxt5"):
        flags |= 0x00080000  # LINEARSIZE
        block_bytes = 8 if fmt == "dxt1" else 16
        pitch_or_linear = ((width + 3) // 4) * ((height + 3) // 4) * block_bytes
        fourcc = b"DXT1" if fmt == "dxt1" else b"DXT5"
        pf = struct.pack("<II4sIIIII", 32, 0x00000004, fourcc, 0, 0, 0, 0, 0)
        for mw, mh, mrgba in mips:
            payload.extend(_encode_mip_dxt(mw, mh, mrgba, is_dxt5=(fmt == "dxt5")))
    else:
        raise ValueError(f"Nieobslugiwany format DDS: {fmt}")

    header = bytearray(128)
    header[0:4] = b"DDS "
    struct.pack_into("<IIIIIII", header, 4, 124, flags, height, width, pitch_or_linear, 0, mip_count)
    header[76:108] = pf
    struct.pack_into("<IIIII", header, 108, caps1, 0, 0, 0, 0)
    return bytes(header) + bytes(payload)


def _find_texconv() -> Optional[str]:
    for cand in (
        TOOLS_ROOT / "texconv.exe",
        SCRIPT_DIR / "texconv.exe",
        TOOLS_ROOT / "bin" / "texconv.exe",
    ):
        if cand.is_file():
            return str(cand)
    found = shutil.which("texconv") or shutil.which("texconv.exe")
    if found:
        return found
    return None


def _load_manifest_map(manifest_path: pathlib.Path) -> Dict[str, str]:
    mapping: Dict[str, str] = {}
    with open(manifest_path, "r", newline="", encoding="utf-8") as mf:
        reader = csv.DictReader(mf)
        for row in reader:
            rel = (row.get("png_rel_path") or "").strip()
            fmt = (row.get("recommended_format") or "").strip().lower()
            if not rel or fmt not in ("dxt1", "dxt5", "argb8888"):
                continue
            mapping[_normalize_vfs_rel(rel)] = fmt
    return mapping


def _resolve_target_format(
    req_fmt: str,
    rel_png: str,
    rgba: bytes,
    manifest_map: Optional[Dict[str, str]],
) -> str:
    fmt = req_fmt.lower()
    if fmt == "bgra":
        fmt = "argb8888"
    norm_rel = _normalize_vfs_rel(rel_png)
    if fmt == "manifest":
        if not manifest_map:
            raise ValueError(f"Tryb --format manifest wymaga pliku manifest.csv (brak dla '{rel_png}')")
        found = manifest_map.get(norm_rel)
        if not found:
            raise ValueError(f"Brak wpisu '{rel_png}' w manifest.csv")
        return "argb8888" if found == "bgra" else found
    if fmt == "auto":
        if manifest_map:
            found = manifest_map.get(norm_rel)
            if found:
                return "argb8888" if found == "bgra" else found
        _acls, rec = _classify_alpha_rgba(rgba)
        return rec.lower()
    return fmt


def _convert_single_png(
    in_png: pathlib.Path,
    out_dds: pathlib.Path,
    rel_png: str,
    req_fmt: str,
    manifest_map: Optional[Dict[str, str]],
    scale: int,
    downscale: float,
    max_size: int,
    with_mips: bool,
    texconv_exe: Optional[str],
    max_mips: int = 0,
) -> Tuple[int, int, str, int, int]:
    w, h, rgba = textool.read_png_rgba(in_png)
    tw, th = _compute_target_dims(w, h, scale, downscale, max_size, req_fmt)
    if not _is_pot(tw) or not _is_pot(th):
        raise ValueError(f"Wymiary po skalowaniu musza byc POT, otrzymano {tw}x{th} dla {in_png}")

    fmt = _resolve_target_format(req_fmt, rel_png, rgba, manifest_map)
    need_resize = (tw != w or th != h)
    eff_max_mips = 1 if not with_mips else max_mips

    out_dds.parent.mkdir(parents=True, exist_ok=True)

    if texconv_exe and fmt in ("dxt1", "dxt5"):
        tc_fmt = "DXT1" if fmt == "dxt1" else "DXT5"
        mip_arg = str(eff_max_mips) if eff_max_mips > 0 else "0"
        with tempfile.TemporaryDirectory() as tmpd:
            tmp_dir = pathlib.Path(tmpd)
            tmp_png = tmp_dir / (out_dds.stem + ".png")
            cmd = [texconv_exe, "-nologo", "-y", "-f", tc_fmt, "-m", mip_arg, "-if", "CUBIC"]
            if need_resize and _HAS_PIL:
                rgba = _resize_lanczos_rgba(w, h, rgba, tw, th)
                textool.write_png_rgba(tmp_png, tw, th, rgba)
            elif need_resize:
                shutil.copy2(in_png, tmp_png)
                cmd.extend(["-w", str(tw), "-h", str(th)])
            else:
                shutil.copy2(in_png, tmp_png)
            cmd.extend(["-o", str(tmp_dir), str(tmp_png)])

            res = subprocess.run(cmd, capture_output=True, text=True)
            gen_dds = tmp_dir / (out_dds.stem + ".dds")
            if res.returncode == 0 and gen_dds.is_file():
                gen_bytes = gen_dds.read_bytes()
                valid, vmsg = validate_dds_bytes(gen_bytes)
                if valid:
                    out_dds.write_bytes(gen_bytes)
                    full_cnt = max(tw, th).bit_length()
                    mips_cnt = min(full_cnt, eff_max_mips) if eff_max_mips > 0 else full_cnt
                    return tw, th, tc_fmt, mips_cnt, len(gen_bytes)
                print(
                    f"UWAGA: texconv wygenerowal niepoprawny DDS dla {rel_png} ({vmsg}); fallback pure-Python.",
                    file=sys.stderr,
                )

    if need_resize:
        rgba = _resize_lanczos_rgba(w, h, rgba, tw, th)

    mips = _build_mip_chain(tw, th, rgba, with_mips=(eff_max_mips != 1), max_mips=eff_max_mips)
    dds_bytes = _write_dds_bytes(tw, th, fmt, mips)
    valid, vmsg = validate_dds_bytes(dds_bytes)
    if not valid:
        raise ValueError(f"Walidacja wygenerowanego DDS nie powiodla sie ({rel_png}): {vmsg}")
    out_dds.write_bytes(dds_bytes)
    return tw, th, fmt.upper(), len(mips), len(dds_bytes)


def _should_skip_existing(src_png: pathlib.Path, dst_dds: pathlib.Path) -> bool:
    if not dst_dds.is_file():
        return False
    dst_st = dst_dds.stat()
    if dst_st.st_size < 128:
        return False
    src_st = src_png.stat()
    return dst_st.st_mtime >= src_st.st_mtime


def cmd_png_to_dds(args: argparse.Namespace) -> int:
    in_path = pathlib.Path(args.in_path)
    out_path = pathlib.Path(args.out_path)
    if not in_path.exists():
        print(f"BLAD: Nie znaleziono sciezki wejsciowej: {in_path}", file=sys.stderr)
        return 1
    if args.downscale <= 0.0:
        print(f"BLAD: --downscale musi byc > 0, otrzymano {args.downscale}", file=sys.stderr)
        return 1
    if args.max_size < 0 or (args.max_size > 0 and not _is_pot(args.max_size)):
        print(f"BLAD: --max-size musi byc 0 lub potega dwojki, otrzymano {args.max_size}", file=sys.stderr)
        return 1
    if args.mipmaps < 0:
        print(f"BLAD: --mipmaps musi byc >= 0, otrzymano {args.mipmaps}", file=sys.stderr)
        return 1

    manifest_map: Optional[Dict[str, str]] = None
    manifest_file: Optional[pathlib.Path] = None
    if args.manifest:
        manifest_file = pathlib.Path(args.manifest)
        if not manifest_file.is_file():
            print(f"BLAD: Nie znaleziono pliku manifestu: {manifest_file}", file=sys.stderr)
            return 1
    elif in_path.is_dir():
        auto_manifest = in_path / "manifest.csv"
        if auto_manifest.is_file():
            manifest_file = auto_manifest

    if manifest_file is not None:
        manifest_map = _load_manifest_map(manifest_file)
    elif args.format == "manifest":
        print("BLAD: --format manifest wymaga obecnego pliku manifest.csv lub parametru --manifest", file=sys.stderr)
        return 1

    texconv_exe = _find_texconv()
    eff_mipmaps = 1 if (args.no_mips or args.no_mipmaps) else args.mipmaps
    with_mips = (eff_mipmaps != 1)

    if in_path.is_file():
        target = out_path / (in_path.stem + ".dds") if out_path.is_dir() else out_path
        if args.skip_existing and _should_skip_existing(in_path, target):
            print(f"SKIP (existing): {in_path.name} -> {target}")
            return 0
        w, h, used_fmt, mips_cnt, out_bytes = _convert_single_png(
            in_path,
            target,
            in_path.name,
            args.format,
            manifest_map,
            args.scale,
            args.downscale,
            args.max_size,
            with_mips,
            texconv_exe,
            max_mips=eff_mipmaps,
        )
        print(f"OK: {in_path.name} -> {target} ({w}x{h} {used_fmt}, mips={mips_cnt}, {out_bytes} B)")
        return 0

    png_files = sorted(p for p in in_path.rglob("*.png") if p.is_file())
    if not png_files:
        print(f"Brak plikow .png w katalogu: {in_path}", file=sys.stderr)
        return 1

    jobs = max(1, args.jobs if args.jobs > 0 else (os.cpu_count() or 4))
    t0 = time.perf_counter()

    counts = {"DXT1": 0, "DXT5": 0, "ARGB8888": 0}
    converted = 0
    skipped = 0
    failed = 0
    total_bytes = 0
    to_process: List[Tuple[pathlib.Path, pathlib.Path, str]] = []

    for p in png_files:
        rel_png = str(p.relative_to(in_path))
        dst = out_path / p.relative_to(in_path).with_suffix(".dds")
        if args.skip_existing and _should_skip_existing(p, dst):
            skipped += 1
            total_bytes += dst.stat().st_size
            continue
        to_process.append((p, dst, rel_png))

    lock = threading.Lock()
    done_idx = 0
    total_jobs = len(to_process)

    def _worker(item: Tuple[pathlib.Path, pathlib.Path, str]) -> None:
        nonlocal converted, failed, total_bytes, done_idx
        src_p, dst_p, rel_p = item
        try:
            w, h, used_fmt, mips_cnt, out_b = _convert_single_png(
                src_p,
                dst_p,
                rel_p,
                args.format,
                manifest_map,
                args.scale,
                args.downscale,
                args.max_size,
                with_mips,
                texconv_exe,
                max_mips=eff_mipmaps,
            )
            with lock:
                converted += 1
                done_idx += 1
                total_bytes += out_b
                if used_fmt in counts:
                    counts[used_fmt] += 1
                if args.verbose or done_idx <= 10 or (done_idx % 100 == 0) or done_idx == total_jobs:
                    print(f"  [{done_idx}/{total_jobs}] {rel_p} -> {w}x{h} {used_fmt} mips={mips_cnt}")
        except Exception as exc:
            with lock:
                failed += 1
                done_idx += 1
                print(f"  BLAD [{done_idx}/{total_jobs}] {rel_p}: {exc}", file=sys.stderr)

    if to_process:
        with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
            list(pool.map(_worker, to_process))

    dt = time.perf_counter() - t0
    total_mib = total_bytes / (1024.0 * 1024.0)
    backend = f"texconv ({texconv_exe})" if texconv_exe else "pure-Python"
    print(
        f"Podsumowanie ({backend}, jobs={jobs}): "
        f"przekonwertowano={converted} (DXT1={counts['DXT1']}, DXT5={counts['DXT5']}, ARGB8888={counts['ARGB8888']}), "
        f"pominieto={skipped}, bledy={failed}, rozmiar={total_mib:.2f} MiB, czas={dt:.2f} s"
    )
    return 1 if failed > 0 else 0


def build_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(description="Narzedzie HD Texture Pack (.tex/.png/.dds) dla Frontline Attack")
    sub = p.add_subparsers(dest="cmd", required=True)

    p_exp = sub.add_parser("export-wd", help="Eksportuje unikalne sub-obrazy .tex z archiwum .wd do PNG + manifest.csv")
    p_exp.add_argument("archive", help="Sciezka do archiwum .wd (tylko odczyt)")
    p_exp.add_argument("out_dir", help="Katalog wyjsciowy na pliki PNG i manifest.csv")
    p_exp.add_argument("--filter", default=None, help="Opcjonalny wzorzec glob (np. '*Ger_Tiger*')")
    p_exp.add_argument("--limit", type=int, default=None, help="Maksymalna liczba eksportowanych plikow .tex")
    p_exp.set_defaults(func=cmd_export_wd)

    p_rem = sub.add_parser("export-remaster", help="Eksportuje terrain_src (TerrainsEx.wd) i textures_src (Textures.wd)")
    p_rem.add_argument("wd_dir", help="Katalog zawierajacy TerrainsEx.wd i Textures.wd")
    p_rem.add_argument("out_dir", help="Katalog wyjsciowy na terrain_src i textures_src")
    p_rem.add_argument("--limit", type=int, default=None, help="Opcjonalny limit plikow .tex na archiwum")
    p_rem.set_defaults(func=cmd_export_remaster)

    p_ui = sub.add_parser(
        "export-ui",
        help="Eksportuje UI (Interface.wd, InterfaceEx.wd, Textures\\Interface\\Interface_*.tex) do PNG + manifest.csv",
    )
    p_ui.add_argument("wd_dir", help="Katalog zawierajacy Interface.wd, InterfaceEx.wd i Textures.wd")
    p_ui.add_argument("out_dir", help="Katalog wyjsciowy na zrodlowe PNG interfejsu i manifest.csv")
    p_ui.add_argument("--limit", type=int, default=None, help="Opcjonalny limit plikow .tex na archiwum")
    p_ui.set_defaults(func=cmd_export_ui)

    p_dds = sub.add_parser("png-to-dds", help="Wielowatkowo konwertuje PNG (plik lub folder) do .dds z mipmapami")
    p_dds.add_argument("in_path", help="Plik .png lub katalog z plikami .png")
    p_dds.add_argument("out_path", help="Plik wyjsciowy .dds lub katalog wyjsciowy")
    p_dds.add_argument(
        "--format",
        choices=("auto", "manifest", "dxt1", "dxt5", "argb8888", "bgra"),
        default="auto",
        help="Tryb wyboru formatu DDS (argb8888/bgra -> A8R8G8B8, domyslnie auto)",
    )
    p_dds.add_argument("--manifest", default=None, help="Opcjonalna sciezka do manifest.csv")
    p_dds.add_argument("--scale", type=int, choices=(1, 2, 4), default=1, help="Opcjonalne powiekszenie testowe (1/2/4x)")
    p_dds.add_argument("--downscale", type=float, default=1.0, help="Skala wynikowa Lanczos (np. 0.5 dla 4x->2x)")
    p_dds.add_argument("--max-size", type=int, default=0, help="Maksymalny wymiar POT (np. 512 lub 256, 0=brak)")
    p_dds.add_argument("--jobs", type=int, default=0, help="Liczba watkow roboczych (0 = os.cpu_count())")
    p_dds.add_argument("--skip-existing", action="store_true", help="Pomija istniejace .dds nowsze od zrodla .png")
    p_dds.add_argument("--mipmaps", type=int, default=0, help="Liczba poziomow mipmap (0 = pelny lancuch, 1 = tylko warstwa bazowa)")
    p_dds.add_argument("--no-mips", action="store_true", help="Zapisz tylko warstwe bazowa bez lancucha mipmap")
    p_dds.add_argument("--no-mipmaps", action="store_true", help="Alias dla --no-mips (1 poziom mipmapy)")
    p_dds.add_argument("-v", "--verbose", action="store_true", help="Wypisz wszystkie konwertowane pliki")
    p_dds.set_defaults(func=cmd_png_to_dds)
    return p


def main(argv: Optional[List[str]] = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    return args.func(args)


if __name__ == "__main__":
    raise SystemExit(main())
