#!/usr/bin/env python3
"""
extract_eco_api.py — Ekstraktor tablicy API silnika EarthC (`g_EcoApiTable` @ 0x00B685EC)
z binarnego pliku FA.ex2.

Mechanizm odtworzony na podstawie:
  - Eco_RegisterAllApiFunctions (0x00632DC0) oraz 5 pod-rejestratorow
    (0x00643790, 0x00646650, 0x00658670, 0x0066D700, 0x00641980)
  - Eco_RegisterApiFunc (0x006B7950) i Eco_RegisterApiFuncEx (0x006B7CA0)
  - Eco_RelocateApiCalls (0x006B69C0), ktora lata wywolania `call rel32`
    z Sekcji 3 plikow .eco za pomoca tablicy g_EcoApiTable[sym_id].
"""

from __future__ import annotations

import argparse
import csv
import json
import pathlib
import re
import struct
from typing import Dict, List, Optional, Set, Tuple


REGISTRAR_ADDRS = (
    0x00632DC0,
    0x00641980,
    0x00643790,
    0x00646650,
    0x00658670,
    0x0066D700,
)
FN_REG_API_1 = 0x006B7950
FN_REG_API_2 = 0x006B7CA0

# Funkcje logujace bledy w runtime EarthC (006B4020..006B42F0)
ECO_ERROR_LOGGERS: Set[int] = {
    0x006B4020,
    0x006B4040,
    0x006B4060,
    0x006B40B0,
    0x006B42F0,
}

# Zweryfikowane recznie w Ghidrze / kodzie maszynowym funkcje bez napisow bledow
CURATED_API_NAMES: Dict[int, Tuple[str, str, str]] = {
    0x0059C410: ("GetDifficulty", "high", "reads g_Difficulty @ 0x00B21274"),
    0x004D6240: ("Unit_GetPosX", "high", "reads *(uint8*)(unit+0x31)"),
    0x004D6260: ("Unit_GetPosY", "high", "reads *(uint8*)(unit+0x33)"),
    0x004D6280: ("Unit_GetPosZ", "high", "reads *(uint16*)(unit+0x34) >> 13"),
    0x004D61A0: ("Unit_IsAlive", "medium", "checks (*(uint32*)(unit+4) & 2) != 0"),
    0x0054CB50: ("Distance2D", "high", "Euclidean distance sqrt((x1-x2)^2+(y1-y2)^2)"),
    0x00632590: ("RemoveArtefact", "high", "wrapper calling 0x006325B0(..., 0)"),
    0x0042DC30: ("NoOp", "high", "3-byte ret stub"),
    0x00632D00: ("SerializeInt", "medium", "save/load int32 via 00467ea0/00467e20"),
    0x00632CC0: ("SerializeHandle", "medium", "save/load object handle via 00673130/00673150"),
    0x00632C20: ("ReleaseObject", "medium", "releases script object via 0x0042A830"),
    0x00632C40: ("ReleaseRef", "medium", "releases ref via 0x0054A6F0"),
    # Wrappery vtable jednostek z Tank.eco / misji
    0x004D56F0: ("Unit_VCall_0x1D8", "medium", "unit vtable call +0x1D8"),
    0x004D5FA0: ("Unit_VCall_0x204", "medium", "unit vtable call +0x204"),
    0x004D6130: ("Unit_VCall_0x220", "medium", "unit vtable call +0x220"),
    0x004E8C00: ("Unit_VCall_0x158", "medium", "unit vtable call +0x158"),
    0x004D9030: ("Unit_VCall_0x360", "medium", "unit vtable call +0x360"),
    0x004D6890: ("Unit_VCall_0x26C", "medium", "unit vtable call +0x26C"),
    0x004D7140: ("Unit_VCall_0x294", "medium", "unit vtable call +0x294"),
    0x004D70C0: ("Unit_VCall_0x28C", "medium", "unit vtable call +0x28C"),
    0x004D7890: ("Unit_VCall_0x2E0", "medium", "unit vtable call +0x2E0"),
    0x004D77F0: ("Unit_VCall_0x2D4", "medium", "unit vtable call +0x2D4"),
    0x004D6C90: ("Unit_VCall_0x27C", "medium", "unit vtable call +0x27C"),
    0x004D6ED0: ("Unit_VCall_0x284", "medium", "unit vtable call +0x284"),
    0x004D81C0: ("Unit_VCall_0x09C_0x120", "medium", "unit vtable call +0x09C/+0x120"),
    0x004D7870: ("Unit_VCall_0x2DC", "medium", "unit vtable call +0x2DC"),
    0x004D8DA0: ("Unit_CheckFlag_0x4000", "medium", "checks unit flag bit 0x4000"),
    0x004D8550: ("Unit_VCall_0x314", "medium", "unit vtable call +0x314"),
    0x0054CC00: ("Unit_VCall_0x094", "medium", "unit vtable call +0x094 -> 007419c0"),
}

IDENT_RE = re.compile(r"^[A-Za-z][A-Za-z0-9_]{2,47}(?:[\s:\-].*)?$")


class PeView:
    def __init__(self, path: pathlib.Path) -> None:
        self.data = path.read_bytes()
        pe_off = struct.unpack_from("<I", self.data, 0x3C)[0]
        num_sec = struct.unpack_from("<H", self.data, pe_off + 6)[0]
        opt_size = struct.unpack_from("<H", self.data, pe_off + 20)[0]
        self.image_base = struct.unpack_from("<I", self.data, pe_off + 24 + 28)[0]
        sec_off = pe_off + 24 + opt_size

        self.sections: List[Tuple[str, int, int, int, int]] = []
        for i in range(num_sec):
            raw_name, vsz, rva, rsz, raw = struct.unpack_from("<8sIIII", self.data, sec_off + i * 40)
            name = raw_name.split(b"\x00", 1)[0].decode("ascii", errors="replace")
            va_start = self.image_base + rva
            va_end = va_start + max(vsz, rsz)
            self.sections.append((name, va_start, va_end, raw, rsz))

    def va_to_offset(self, va: int) -> Optional[int]:
        for _, va_start, va_end, raw, rsz in self.sections:
            if va_start <= va < va_end:
                off = raw + (va - va_start)
                if off < len(self.data):
                    return off
        return None

    def is_in_text(self, va: int) -> bool:
        if not self.sections:
            return False
        _, va_start, va_end, _, _ = self.sections[0]
        return va_start <= va < va_end

    def read_cstr(self, va: int, max_len: int = 128) -> str:
        off = self.va_to_offset(va)
        if off is None:
            return ""
        end = self.data.find(b"\x00", off, off + max_len)
        if end == -1:
            return ""
        return self.data[off:end].decode("cp1250", errors="replace")


def load_function_sizes(functions_txt: pathlib.Path) -> Dict[int, int]:
    sizes: Dict[int, int] = {}
    if functions_txt.exists():
        for line in functions_txt.read_text(encoding="utf-8", errors="replace").splitlines():
            parts = line.split()
            if len(parts) >= 2:
                try:
                    addr = int(parts[0], 16)
                    sizes[addr] = int(parts[1])
                except ValueError:
                    pass
    defaults = {
        0x00632DC0: 59323,
        0x00641980: 7688,
        0x00643790: 11956,
        0x00646650: 73755,
        0x00658670: 86159,
        0x0066D700: 17315,
    }
    for addr, sz in defaults.items():
        sizes.setdefault(addr, sz)
    return sizes


def _clean_api_name(raw_str: str) -> Optional[str]:
    if not raw_str or len(raw_str) < 3 or len(raw_str) > 64:
        return None
    if "%" in raw_str or "\\" in raw_str or "/" in raw_str or "." in raw_str:
        return None
    if not all(32 <= ord(ch) < 127 for ch in raw_str):
        return None
    if not IDENT_RE.match(raw_str):
        return None
    # Obcina opisy/komunikaty bledow (np. "CreateUnit - Bad ID", "AddBriefing: ...")
    base = re.split(r"[\s:\-]+", raw_str, maxsplit=1)[0].strip()
    if len(base) < 3 or not re.match(r"^[A-Za-z][A-Za-z0-9_]{2,47}$", base):
        return None
    return base


def extract_embedded_api_name(pe: PeView, fn_va: int, fn_size: int) -> Optional[Tuple[str, str]]:
    """Skanuje cialo funkcji API pod katem wbudowanego napisu EarthC loggera bledow."""
    off = pe.va_to_offset(fn_va)
    if off is None:
        return None
    sz = max(16, min(fn_size, 4096))
    chunk = pe.data[off : off + sz]

    logger_call_offsets: List[int] = []
    push_candidates: List[Tuple[int, str, str]] = []

    for idx in range(len(chunk) - 5):
        op = chunk[idx]
        if op == 0xE8:
            rel = struct.unpack_from("<i", chunk, idx + 1)[0]
            dst = fn_va + idx + 5 + rel
            if dst in ECO_ERROR_LOGGERS:
                logger_call_offsets.append(idx)
        elif op == 0x68:
            imm = struct.unpack_from("<I", chunk, idx + 1)[0]
            if not pe.is_in_text(imm) and pe.va_to_offset(imm) is not None:
                raw_str = pe.read_cstr(imm, max_len=80)
                cleaned = _clean_api_name(raw_str)
                if cleaned:
                    push_candidates.append((idx, cleaned, raw_str))

    if not push_candidates:
        return None

    # Preferuj napisy wypychane bezposrednio przed wywolaniem loggera EarthC
    if logger_call_offsets:
        best: Optional[Tuple[int, str, str]] = None
        for call_idx in logger_call_offsets:
            for p_idx, cleaned, raw_str in push_candidates:
                dist = call_idx - p_idx
                if 0 < dist <= 64:
                    if best is None or dist < best[0]:
                        best = (dist, cleaned, raw_str)
        if best is not None:
            return best[1], best[2]

    # Jesli funkcja ma tylko jeden czysty identyfikator przed skokiem/inlined loggerem
    for _, cleaned, raw_str in push_candidates:
        return cleaned, raw_str
    return None


def load_known_symbols(csv_path: pathlib.Path) -> Dict[int, str]:
    symbols: Dict[int, str] = {}
    if not csv_path.exists():
        return symbols
    with csv_path.open("r", encoding="utf-8", newline="") as f:
        reader = csv.reader(f)
        for row in reader:
            if not row or row[0].strip().lower() == "address" or row[0].strip().startswith("#"):
                continue
            try:
                addr = int(row[0].strip(), 16)
                symbols[addr] = row[1].strip()
            except (ValueError, IndexError):
                continue
    return symbols


def extract_api_table(
    exe_path: pathlib.Path,
    functions_txt: pathlib.Path,
    symbols_csv: pathlib.Path,
) -> Dict[str, object]:
    pe = PeView(exe_path)
    sizes = load_function_sizes(functions_txt)
    known_syms = load_known_symbols(symbols_csv)

    entries: List[Dict[str, object]] = []
    registrar_set = set(REGISTRAR_ADDRS)
    embedded_cache: Dict[int, Optional[Tuple[str, str]]] = {}

    def scan_registrar(fn_va: int) -> None:
        off = pe.va_to_offset(fn_va)
        if off is None:
            raise RuntimeError(f"Brak offsetu dla rejestratora 0x{fn_va:08X}")
        sz = sizes[fn_va]
        chunk = pe.data[off : off + sz]

        for j in range(len(chunk) - 5):
            if chunk[j] != 0xE8:
                continue
            rel = struct.unpack_from("<i", chunk, j + 1)[0]
            dst = fn_va + j + 5 + rel
            if dst in registrar_set and dst != fn_va:
                scan_registrar(dst)
            elif dst in (FN_REG_API_1, FN_REG_API_2):
                pre = chunk[max(0, j - 32) : j]
                # Wzorzec wywolania:
                # ... push <name_ptr> ; push <arg_types/ret> ; push <fn_addr> ; push <this_reg> ; call 0x006B7950/CA0
                fn_addr: Optional[int] = None
                name_ptr: Optional[int] = None
                if len(pre) >= 6 and pre[-6] == 0x68:
                    cand_fn = struct.unpack_from("<I", pre, len(pre) - 5)[0]
                    if pe.is_in_text(cand_fn):
                        fn_addr = cand_fn
                    for back in range(len(pre) - 11, -1, -1):
                        if pre[back] == 0x68:
                            cand_str = struct.unpack_from("<I", pre, back + 1)[0]
                            if not pe.is_in_text(cand_str) and pe.va_to_offset(cand_str) is not None:
                                name_ptr = cand_str
                                break

                sym_id = len(entries)
                script_name = pe.read_cstr(name_ptr) if name_ptr is not None else ""
                ghidra_name = known_syms.get(fn_addr, "") if fn_addr is not None else ""

                api_name = ""
                confidence = ""
                name_source = ""
                raw_error_string = ""

                if fn_addr is not None:
                    if fn_addr not in embedded_cache:
                        fn_sz = sizes.get(fn_addr, 128)
                        embedded_cache[fn_addr] = extract_embedded_api_name(pe, fn_addr, fn_sz)
                    emb = embedded_cache[fn_addr]

                    if fn_addr in CURATED_API_NAMES:
                        api_name, confidence, _ = CURATED_API_NAMES[fn_addr]
                        name_source = "curated_ghidra"
                    elif emb is not None:
                        api_name, raw_error_string = emb
                        confidence = "high"
                        name_source = "embedded_error_string"
                    elif ghidra_name:
                        api_name = ghidra_name
                        confidence = "medium"
                        name_source = "ghidra_symbol"

                entry: Dict[str, object] = {
                    "sym_id": sym_id,
                    "fn_addr": f"0x{fn_addr:08X}" if fn_addr is not None else None,
                    "fn_int": fn_addr,
                    "kind": "Reg1" if dst == FN_REG_API_1 else "Reg2",
                    "registrar": f"0x{fn_va:08X}",
                    "call_site": f"0x{fn_va + j:08X}",
                    "script_name": script_name,
                    "ghidra_symbol": ghidra_name,
                    "api_name": api_name,
                    "confidence": confidence,
                    "name_source": name_source,
                }
                if raw_error_string:
                    entry["raw_error_string"] = raw_error_string

                entries.append(entry)

    scan_registrar(0x00632DC0)

    valid_count = sum(1 for e in entries if e["fn_int"] is not None)
    named_count = sum(1 for e in entries if e["api_name"])
    high_count = sum(1 for e in entries if e["confidence"] == "high")
    med_count = sum(1 for e in entries if e["confidence"] == "medium")
    return {
        "source_binary": str(exe_path),
        "api_table_global": "0x00B685EC",
        "api_count_global": "0x00B685F0",
        "relocator_func": "0x006B69C0",
        "root_registrar": "0x00632DC0",
        "total_entries": len(entries),
        "valid_fn_entries": valid_count,
        "named_entries": named_count,
        "high_confidence_entries": high_count,
        "medium_confidence_entries": med_count,
        "entries": entries,
    }


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Ekstraktor tablicy sym_id -> FA.ex2 API dla skryptow .eco"
    )
    parser.add_argument(
        "--exe",
        type=pathlib.Path,
        default=pathlib.Path("bin/FA.ex2"),
        help="Sciezka do kopii binarnej FA.ex2",
    )
    parser.add_argument(
        "--functions",
        type=pathlib.Path,
        default=pathlib.Path("analysis/FA.ex2/functions.txt"),
        help="Lista funkcji Ghidry z rozmiarami",
    )
    parser.add_argument(
        "--symbols",
        type=pathlib.Path,
        default=pathlib.Path("analysis/symbols_FA.ex2.csv"),
        help="Plik CSV ze znanymi symbolami FA.ex2",
    )
    parser.add_argument(
        "-o",
        "--output",
        type=pathlib.Path,
        default=pathlib.Path("tools/ecotool/eco_api_table.json"),
        help="Wyjsciowy plik JSON",
    )
    args = parser.parse_args()

    result = extract_api_table(args.exe, args.functions, args.symbols)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(result, indent=2), encoding="utf-8")

    print(
        f"Wyeksportowano {result['total_entries']} wpisow EarthC API "
        f"(poprawne adresy .text: {result['valid_fn_entries']}/{result['total_entries']}, "
        f"nazwane: {result['named_entries']} [high={result['high_confidence_entries']}, "
        f"medium={result['medium_confidence_entries']}]) -> {args.output}"
    )
    return 0 if result["valid_fn_entries"] == result["total_entries"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
