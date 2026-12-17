#!/usr/bin/env python3
"""
inspect_eco.py — Inspektor binarnego formatu skryptow EarthC (`ECO\0`)
wykorzystywanego przez Frontline Attack: War Over Europe (FA.ex2).

Uklad binarny zweryfikowany na podstawie Eco_Deserialize (0x006B6CA0)
oraz Eco_Serialize (0x006B6A00):
  Header (12 B):
    uint32 magic        ("ECO\\0" = 0x004F4345)
    uint32 version      (0x00030000)
    uint32 flags_or_id  (pole obiektu +0xC0)
  Sekcja 1 (+0x4C): uint32 str_bytes  + uint8[str_bytes]        (blob stringow ASCIIZ)
  Sekcja 2 (+0x74): uint32 sec2_count + uint32[sec2_count]      (indeksy / deskryptory)
  Sekcja 3 (+0x60): uint32 sec3_count + (uint32, uint32)[N]     (8B rekordy zmiennych/pol)
  Sekcja 4 (+0xB0): uint32 sec4_count + uint32[sec4_count]      (4B wpisy funkcji/eventow)
  Sekcja 5 (+0x88): uint32 sec5_count + (5 * uint32)[sec5_count] (20B deskryptory stanow/metod)
  Sekcja 6 (+0x9C): uint32 sec6_count + uint32[sec6_count]      (4B wpisy pomocnicze)
  Sekcja 7 (+0x0C): uint32 code_bytes + uint8[code_bytes]       (bajt-kod maszyny wirtualnej EarthC)
"""

from __future__ import annotations

import argparse
import dataclasses
import pathlib
import struct
import sys
from typing import Dict, List, Optional, Tuple


ECO_MAGIC = 0x004F4345  # b"ECO\x00" LE


@dataclasses.dataclass
class EcoFile:
    path: pathlib.Path
    file_size: int
    magic: int
    version: int
    flags_or_id: int
    str_blob: bytes
    strings: List[Tuple[int, str]]
    string_map: Dict[int, str]
    sec2: List[int]
    sec3: List[Tuple[int, int]]
    sec4: List[int]
    sec5: List[Tuple[int, int, int, int, int]]
    sec6: List[int]
    bytecode: bytes
    trailing_bytes: int


def parse_cstring_blob(blob: bytes) -> Tuple[List[Tuple[int, str]], Dict[int, str]]:
    strings: List[Tuple[int, str]] = []
    str_map: Dict[int, str] = {}
    i = 0
    n = len(blob)
    while i < n:
        end = blob.find(b"\x00", i)
        if end == -1:
            end = n
        raw = blob[i:end]
        text = raw.decode("cp1250", errors="replace")
        strings.append((i, text))
        str_map[i] = text
        i = end + 1
    return strings, str_map


def parse_eco(path: pathlib.Path) -> EcoFile:
    data = path.read_bytes()
    if len(data) < 12:
        raise ValueError(f"{path}: plik za krotki na naglowek ECO ({len(data)} B)")

    off = 0
    magic, version, flags_or_id = struct.unpack_from("<III", data, off)
    off += 12
    if magic != ECO_MAGIC:
        raise ValueError(f"{path}: bledny magic 0x{magic:08X} (oczekiwano 0x{ECO_MAGIC:08X})")

    def read_u32() -> int:
        nonlocal off
        if off + 4 > len(data):
            raise ValueError(f"{path}: nieoczekiwany EOF przy off=0x{off:X}")
        (val,) = struct.unpack_from("<I", data, off)
        off += 4
        return val

    def read_bytes(n: int) -> bytes:
        nonlocal off
        if off + n > len(data):
            raise ValueError(f"{path}: nieoczekiwany EOF przy czytaniu {n} B @ off=0x{off:X}")
        chunk = data[off : off + n]
        off += n
        return chunk

    str_bytes = read_u32()
    str_blob = read_bytes(str_bytes)
    strings, string_map = parse_cstring_blob(str_blob)

    sec2_count = read_u32()
    sec2_raw = read_bytes(sec2_count * 4)
    sec2 = list(struct.unpack(f"<{sec2_count}I", sec2_raw)) if sec2_count else []

    sec3_count = read_u32()
    sec3_raw = read_bytes(sec3_count * 8)
    sec3 = [
        struct.unpack_from("<II", sec3_raw, idx * 8)
        for idx in range(sec3_count)
    ]

    sec4_count = read_u32()
    sec4_raw = read_bytes(sec4_count * 4)
    sec4 = list(struct.unpack(f"<{sec4_count}I", sec4_raw)) if sec4_count else []

    sec5_count = read_u32()
    sec5_raw = read_bytes(sec5_count * 20)
    sec5 = [
        struct.unpack_from("<5I", sec5_raw, idx * 20)
        for idx in range(sec5_count)
    ]

    sec6_count = read_u32()
    sec6_raw = read_bytes(sec6_count * 4)
    sec6 = list(struct.unpack(f"<{sec6_count}I", sec6_raw)) if sec6_count else []

    code_bytes = read_u32()
    bytecode = read_bytes(code_bytes)

    trailing = len(data) - off
    return EcoFile(
        path=path,
        file_size=len(data),
        magic=magic,
        version=version,
        flags_or_id=flags_or_id,
        str_blob=str_blob,
        strings=strings,
        string_map=string_map,
        sec2=sec2,
        sec3=sec3,
        sec4=sec4,
        sec5=sec5,
        sec6=sec6,
        bytecode=bytecode,
        trailing_bytes=trailing,
    )


def format_str_ref(eco: EcoFile, val: int) -> str:
    if val in eco.string_map:
        return repr(eco.string_map[val])
    return "-"


def print_summary(eco: EcoFile) -> None:
    print(f"=== {eco.path} ({eco.file_size} B) ===")
    print(
        f"Header   : magic=0x{eco.magic:08X} ('ECO\\0') version=0x{eco.version:08X} "
        f"flags_or_id={eco.flags_or_id} (0x{eco.flags_or_id:X})"
    )
    print(f"Sec 1 (+0x4C) String blob : {len(eco.str_blob):6d} B ({len(eco.strings)} stringow)")
    print(f"Sec 2 (+0x74) u32[]       : {len(eco.sec2):6d} wpisow ({len(eco.sec2)*4} B)")
    print(f"Sec 3 (+0x60) (u32,u32)[] : {len(eco.sec3):6d} wpisow ({len(eco.sec3)*8} B)")
    print(f"Sec 4 (+0xB0) u32[]       : {len(eco.sec4):6d} wpisow ({len(eco.sec4)*4} B)")
    print(f"Sec 5 (+0x88) u32[5][]    : {len(eco.sec5):6d} wpisow ({len(eco.sec5)*20} B)")
    print(f"Sec 6 (+0x9C) u32[]       : {len(eco.sec6):6d} wpisow ({len(eco.sec6)*4} B)")
    print(f"Sec 7 (+0x0C) Bytecode    : {len(eco.bytecode):6d} B (trailing={eco.trailing_bytes} B)")


def print_strings(eco: EcoFile, limit: int = 80) -> None:
    print(f"\n--- Sec 1 Strings ({len(eco.strings)} total) ---")
    for idx, (off, text) in enumerate(eco.strings[:limit]):
        print(f"  [{idx:3d}] +0x{off:04X}: {text!r}")
    if len(eco.strings) > limit:
        print(f"  ... ({len(eco.strings) - limit} wiecej)")


def print_symbols(eco: EcoFile, limit: int = 40) -> None:
    print(f"\n--- Sec 2 ({len(eco.sec2)} entries) ---")
    for idx, val in enumerate(eco.sec2[:limit]):
        print(f"  [{idx:3d}] 0x{val:08X} ({val})  str={format_str_ref(eco, val)}")
    if len(eco.sec2) > limit:
        print(f"  ... ({len(eco.sec2) - limit} wiecej)")

    print(f"\n--- Sec 3 ({len(eco.sec3)} 8B records) ---")
    for idx, (a, b) in enumerate(eco.sec3[:limit]):
        print(f"  [{idx:3d}] a=0x{a:08X} ({a}) [str={format_str_ref(eco, a)}], b=0x{b:08X} ({b})")
    if len(eco.sec3) > limit:
        print(f"  ... ({len(eco.sec3) - limit} wiecej)")

    print(f"\n--- Sec 4 ({len(eco.sec4)} entries) ---")
    for idx, val in enumerate(eco.sec4[:limit]):
        print(f"  [{idx:3d}] 0x{val:08X} ({val}) [str={format_str_ref(eco, val)}]")
    if len(eco.sec4) > limit:
        print(f"  ... ({len(eco.sec4) - limit} wiecej)")

    print(f"\n--- Sec 5 ({len(eco.sec5)} 20B records) ---")
    for idx, rec in enumerate(eco.sec5[:limit]):
        f0, f1, f2, f3, f4 = rec
        print(
            f"  [{idx:3d}] ({f0}, {f1}, {f2}, 0x{f3:X}, 0x{f4:X}) "
            f"[s0={format_str_ref(eco, f0)}]"
        )
    if len(eco.sec5) > limit:
        print(f"  ... ({len(eco.sec5) - limit} wiecej)")

    print(f"\n--- Sec 6 ({len(eco.sec6)} entries) ---")
    for idx, val in enumerate(eco.sec6[:limit]):
        print(f"  [{idx:3d}] 0x{val:08X} ({val})")
    if len(eco.sec6) > limit:
        print(f"  ... ({len(eco.sec6) - limit} wiecej)")


def print_code_preview(eco: EcoFile, max_bytes: int = 128) -> None:
    preview = eco.bytecode[:max_bytes]
    print(f"\n--- Sec 7 Bytecode preview ({len(preview)}/{len(eco.bytecode)} B) ---")
    for off in range(0, len(preview), 16):
        chunk = preview[off : off + 16]
        hex_part = " ".join(f"{b:02X}" for b in chunk)
        asc_part = "".join(chr(b) if 32 <= b < 127 else "." for b in chunk)
        print(f"  {off:04X}: {hex_part:<47}  {asc_part}")


def run_all_stats(root: pathlib.Path) -> int:
    eco_files = sorted(root.rglob("*.eco"))
    if not eco_files:
        print(f"Brak plikow .eco w {root}", file=sys.stderr)
        return 1

    parsed: List[EcoFile] = []
    errors: List[str] = []
    for p in eco_files:
        try:
            eco = parse_eco(p)
            if eco.trailing_bytes != 0:
                errors.append(f"{p}: trailing_bytes={eco.trailing_bytes}")
            parsed.append(eco)
        except Exception as exc:
            errors.append(str(exc))

    print(f"Przeskanowano {len(eco_files)} plikow .eco w {root}:")
    print(f"  Poprawnie sparsowane (trailing=0): {len(parsed)}/{len(eco_files)}")
    if errors:
        print(f"  Bledy ({len(errors)}):")
        for e in errors[:10]:
            print(f"    - {e}")

    versions = sorted({f"0x{e.version:08X}" for e in parsed})
    total_size = sum(e.file_size for e in parsed)
    total_code = sum(len(e.bytecode) for e in parsed)
    total_str  = sum(len(e.str_blob) for e in parsed)
    print(f"  Wersje naglowka : {versions}")
    print(f"  Laczny rozmiar  : {total_size} B (strings={total_str} B, bytecode={total_code} B)")

    largest = sorted(parsed, key=lambda e: len(e.bytecode), reverse=True)[:10]
    print("\nTop 10 najwiekszych skryptow wg rozmiaru bajtkodu (Sec 7):")
    print(f"  {'Plik':<48} {'Size':>7} {'Str':>6} {'S2':>4} {'S3':>4} {'S4':>4} {'S5':>4} {'S6':>4} {'Code':>7}")
    for e in largest:
        rel = str(e.path.relative_to(root))
        print(
            f"  {rel:<48} {e.file_size:7d} {len(e.str_blob):6d} "
            f"{len(e.sec2):4d} {len(e.sec3):4d} {len(e.sec4):4d} {len(e.sec5):4d} {len(e.sec6):4d} {len(e.bytecode):7d}"
        )
    return 0 if not errors else 2


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Inspektor plikow binarnych EarthC (.eco / ECO\\0) dla Frontline Attack"
    )
    parser.add_argument("target", type=pathlib.Path, help="Plik .eco lub katalog z .eco (z --all-stats)")
    parser.add_argument("--summary", action="store_true", help="Pokaz podsumowanie naglowka i sekcji")
    parser.add_argument("--strings", action="store_true", help="Wypisz stringi z Sekcji 1")
    parser.add_argument("--symbols", action="store_true", help="Wypisz rekordy z Sekcji 2..6")
    parser.add_argument("--code-preview", type=int, default=0, metavar="N", help="Podglad N bajtow bajtkodu Sekcji 7")
    parser.add_argument("--all-stats", action="store_true", help="Zbiorcza statystyka wszystkich .eco w katalogu")
    args = parser.parse_args()

    if args.all_stats:
        return run_all_stats(args.target)

    eco = parse_eco(args.target)
    show_default = not (args.summary or args.strings or args.symbols or args.code_preview > 0)
    if args.summary or show_default:
        print_summary(eco)
    if args.strings:
        print_strings(eco)
    if args.symbols:
        print_symbols(eco)
    if args.code_preview > 0:
        print_code_preview(eco, args.code_preview)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
