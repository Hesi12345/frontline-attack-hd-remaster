#!/usr/bin/env python3
"""
inspect_level.py — Inspekcja i walidacja formatow poziomow .lnd (teren) i .mis (misja)
dla gry Frontline Attack: War Over Europe (FA.ex2).

Zrekonstruowane bezposrednio z funkcji FA.ex2:
  - 0x00582390 Level_DeserializeLnd
  - 0x0058E4A0 MissionHeader_Deserialize
  - 0x00584CA0 Level_InspectMisAndLnd
  - 0x00584240 Level_SerializeMission
  - 0x00587390 Level_LookupWaypoint
"""

from __future__ import annotations

import argparse
import json
import struct
import sys
import uuid
from pathlib import Path
from typing import Any, Optional

REPO_ROOT = Path(__file__).resolve().parents[2]
WDTOOL_DIR = REPO_ROOT / "tools" / "wdtool"
if str(WDTOOL_DIR) not in sys.path:
    sys.path.insert(0, str(WDTOOL_DIR))

import wdtool  # noqa: E402


LND_TAG_V3 = 0x0300444C  # "LD\0\x03"
LND_TAG_V4 = 0x0400444C  # "LD\0\x04"
MIS_TAG_V6 = 0x0600444D  # "MD\0\x06"
MIS_TAG_V7 = 0x0700444D  # "MD\0\x07"
MIS_TAG_V8 = 0x0800444D  # "MD\0\x08"
MIS_TAG_V9 = 0x0900444D  # "MD\0\x09"


class Reader:
    def __init__(self, data: bytes) -> None:
        self.data = data
        self.pos = 0

    def remaining(self) -> int:
        return len(self.data) - self.pos

    def read_bytes(self, n: int) -> bytes:
        if n < 0 or self.pos + n > len(self.data):
            raise ValueError(f"EOF przy odczycie {n} B @ 0x{self.pos:X} (len={len(self.data)})")
        out = self.data[self.pos : self.pos + n]
        self.pos += n
        return out

    def u8(self) -> int:
        return self.read_bytes(1)[0]

    def u16(self) -> int:
        return struct.unpack("<H", self.read_bytes(2))[0]

    def u32(self) -> int:
        return struct.unpack("<I", self.read_bytes(4))[0]

    def i32(self) -> int:
        return struct.unpack("<i", self.read_bytes(4))[0]

    def guid(self) -> str:
        raw = self.read_bytes(16)
        return str(uuid.UUID(bytes_le=raw))

    def cstr32(self) -> str:
        n = self.u32()
        if n > 0x100000:
            raise ValueError(f"Podejrzana dlugosc napisu {n} @ 0x{self.pos - 4:X}")
        raw = self.read_bytes(n)
        return raw.decode("cp1250", errors="replace")


def lookup_manifest_tag(file_path: Path) -> Optional[int]:
    """Szuka opcjonalnego wd_manifest.json w katalogach nadrzednych, by odczytac u32 tag."""
    resolved = file_path.resolve()
    for parent in resolved.parents:
        manifest_path = parent / "wd_manifest.json"
        if manifest_path.is_file():
            try:
                manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
                entries = manifest.get("entries", [])
                rel_win = str(resolved.relative_to(parent)).replace("/", "\\").lower()
                name_low = resolved.name.lower()
                for entry in entries:
                    if entry.get("name", "").lower() == rel_win:
                        return int(entry["u32"])
                for entry in entries:
                    if Path(entry.get("name", "")).name.lower() == name_low:
                        return int(entry["u32"])
            except Exception:
                return None
            return None
    return None


def detect_lnd_tag(raw: bytes, manifest_tag: Optional[int]) -> tuple[int, int]:
    """Zwraca (tag, start_offset_po_tagu) dla pliku .lnd."""
    if manifest_tag is not None:
        if (manifest_tag & 0xFFFF0000) == 0:
            tag = struct.unpack_from("<I", raw, 0)[0]
            if tag != LND_TAG_V3:
                raise ValueError(f"Nieoczekiwany naglowek LND v3: 0x{tag:08X}")
            return tag, 4
        return manifest_tag, 0

    if len(raw) >= 4 and struct.unpack_from("<I", raw, 0)[0] == LND_TAG_V3:
        return LND_TAG_V3, 4
    # Brak manifestu: domyslnie format LND v4 z WDFiles\Levels.wd
    return LND_TAG_V4, 0


def parse_lnd(raw: bytes, tag_hint: Optional[int] = None) -> dict[str, Any]:
    tag, offset = detect_lnd_tag(raw, tag_hint)
    if tag not in (LND_TAG_V3, LND_TAG_V4):
        raise ValueError(f"Nieznany tag LND: 0x{tag:08X}")

    r = Reader(raw)
    r.pos = offset

    width = r.u32()
    height = r.u32()
    border = r.u32()
    if width == 0 or height == 0 or width > 512 or height > 512:
        raise ValueError(f"Nieprawidlowe wymiary mapy LND: {width}x{height}")
    if border < 0 or border >= width // 2 or border >= height // 2:
        raise ValueError(f"Nieprawidlowy margines border={border} dla {width}x{height}")

    map_name = r.cstr32()
    if (tag & 0xFFFF0000) == 0x04000000:
        terrain_ref = r.guid()
    else:
        terrain_ref = r.cstr32()

    cell_count = width * height
    height_bytes = r.read_bytes(cell_count * 2)
    layer1 = r.read_bytes(cell_count)
    layer2 = r.read_bytes(cell_count)
    layer3 = r.read_bytes(cell_count)
    layer_checksum = r.u32()
    water_bytes = r.read_bytes(cell_count * 2)

    heights = struct.unpack(f"<{cell_count}H", height_bytes)
    water = struct.unpack(f"<{cell_count}H", water_bytes)
    water_cells = sum(1 for w in water if (w & 0x1FFF) != 0)

    return {
        "kind": "lnd",
        "tag": tag,
        "version": (tag >> 24) & 0xFF,
        "width": width,
        "height": height,
        "border": border,
        "map_name": map_name,
        "terrain_ref": terrain_ref,
        "height_min": min(heights) if heights else 0,
        "height_max": max(heights) if heights else 0,
        "layer1_unique": len(set(layer1)),
        "layer2_unique": len(set(layer2)),
        "layer3_sum": sum(layer3),
        "layer_checksum": layer_checksum,
        "water_nonzero_cells": water_cells,
        "bytes_consumed": r.pos,
        "bytes_total": len(raw),
    }


def _try_parse_mis_with_tag(raw: bytes, tag: int) -> dict[str, Any]:
    if tag not in (MIS_TAG_V6, MIS_TAG_V7, MIS_TAG_V8, MIS_TAG_V9):
        raise ValueError(f"Nieznany tag MIS: 0x{tag:08X}")

    r = Reader(raw)
    if (tag & 0xFFFF0000) == 0:
        embedded_tag = r.u32()
        if embedded_tag != MIS_TAG_V6:
            raise ValueError(f"Nieoczekiwany naglowek MIS v6: 0x{embedded_tag:08X}")

    ver_hi = tag & 0xFFFF0000
    level_ref = r.cstr32()

    terrain_ref = ""
    if ver_hi == 0x06000000:
        terrain_ref = r.cstr32()
    else:
        terrain_ref = r.guid()

    header_flag_u8 = r.u8()
    header_field_18 = r.u32()
    width = r.u16()
    height = r.u16()
    header_field_20 = r.u32()
    if width == 0 or height == 0 or width > 512 or height > 512:
        raise ValueError(f"Nieprawidlowe wymiary mapy MIS: {width}x{height}")

    players: list[dict[str, int]] = []
    for idx in range(16):
        if ver_hi in (0x08000000, 0x09000000):
            flags = r.u32()
            b0 = r.u8()
            b1 = r.u8()
            b2 = r.u8()
            b3 = r.u8()
        else:
            flags = r.u32()
            b0 = r.u8()
            b1 = r.u8()
            b2 = 0xFF
            b3 = 0xFF
            flags = ((flags & 0xC) * 2 | (flags & 2)) * 2 | (flags & 1)
        players.append({
            "slot": idx,
            "flags": flags,
            "b0": b0,
            "b1": b1,
            "b2": b2,
            "b3": b3,
            "active": int((flags & 1) != 0 and b0 != 0xFF),
        })

    # Opcjonalna roznica terenu (has_td != 0)
    has_td = r.u16()
    td_bytes = 0
    if has_td != 0:
        # W 0x00584240 przy has_td != 0 zapisywany jest blok roznicy terenu (w*h komorek)
        cell_count = width * height
        td_start = r.pos
        # Spr. czy na poczatku jest v3 tag lub bezposrednio siatka roznic (2 + 1 + 1 + 1) + u32 + 2
        if r.remaining() >= 4 and struct.unpack_from("<I", r.data, r.pos)[0] == LND_TAG_V3:
            r.u32()
        r.read_bytes(cell_count * 5 + 4 + cell_count * 2)
        td_bytes = r.pos - td_start

    wp1_count = r.u16()
    waypoints_1: list[dict[str, int]] = []
    for _ in range(wp1_count):
        key_id = r.u32()
        packed = r.u32()
        waypoints_1.append({
            "id": key_id,
            "packed": packed,
            "x": packed & 0xFF,
            "y": (packed >> 8) & 0xFF,
            "b2": (packed >> 16) & 0xFF,
            "b3": (packed >> 24) & 0xFF,
        })

    wp2_count = r.u16()
    waypoints_2: list[dict[str, int]] = []
    for _ in range(wp2_count):
        key_id = r.u32()
        val = r.u32()
        waypoints_2.append({
            "id": key_id,
            "packed": val,
            "x": val & 0xFF,
            "y": (val >> 8) & 0xFF,
            "b2": (val >> 16) & 0xFF,
            "b3": (val >> 24) & 0xFF,
        })

    objects: list[str] = []
    while True:
        s = r.cstr32()
        if s == "":
            break
        objects.append(s)

    return {
        "kind": "mis",
        "tag": tag,
        "version": (tag >> 24) & 0xFF,
        "level_ref": level_ref,
        "terrain_ref": terrain_ref,
        "header_flag_u8": header_flag_u8,
        "header_field_18": header_field_18,
        "width": width,
        "height": height,
        "header_field_20": header_field_20,
        "players": players,
        "active_players": [p for p in players if p["active"]],
        "has_td": has_td,
        "td_bytes": td_bytes,
        "waypoints_1": waypoints_1,
        "waypoints_2": waypoints_2,
        "objects": objects,
        "bytes_consumed": r.pos,
        "bytes_total": len(raw),
    }


def parse_mis(raw: bytes, tag_hint: Optional[int] = None) -> dict[str, Any]:
    if tag_hint is not None:
        return _try_parse_mis_with_tag(raw, tag_hint)

    if len(raw) >= 4 and struct.unpack_from("<I", raw, 0)[0] == MIS_TAG_V6:
        return _try_parse_mis_with_tag(raw, MIS_TAG_V6)

    # Heurystyka dla luznych plikow .mis: probujemy v9, potem v8 i v7 oczekujac pos == len(raw)
    last_err: Optional[Exception] = None
    for candidate in (MIS_TAG_V9, MIS_TAG_V8, MIS_TAG_V7):
        try:
            parsed = _try_parse_mis_with_tag(raw, candidate)
            if parsed["bytes_consumed"] == parsed["bytes_total"]:
                return parsed
        except Exception as exc:
            last_err = exc
    raise ValueError(f"Nie udalo sie rozpoznac wersji luznego pliku .mis: {last_err}")


def inspect_single_file(path: Path, list_waypoints: bool, list_objects: int) -> int:
    raw = path.read_bytes()
    tag_hint = lookup_manifest_tag(path)
    ext = path.suffix.lower()

    if ext == ".lnd":
        info = parse_lnd(raw, tag_hint=tag_hint)
        ok = info["bytes_consumed"] == info["bytes_total"]
        print(f"[LND] {path}")
        print(
            f"  tag=0x{info['tag']:08X} (ver={info['version']}, "
            f"tag_source={'manifest' if tag_hint is not None else 'auto'})"
        )
        print(f"  dimensions={info['width']}x{info['height']}, border={info['border']}")
        print(f"  map_name={info['map_name']!r}")
        print(f"  terrain_ref={info['terrain_ref']}")
        print(
            f"  height_range=[{info['height_min']}..{info['height_max']}], "
            f"water_nonzero_cells={info['water_nonzero_cells']}, "
            f"layer_checksum=0x{info['layer_checksum']:08X}"
        )
        print(f"  consumed={info['bytes_consumed']}/{info['bytes_total']} B ({'OK' if ok else 'TRAILING DATA'})")
        return 0 if ok else 1

    if ext == ".mis":
        info = parse_mis(raw, tag_hint=tag_hint)
        ok = info["bytes_consumed"] == info["bytes_total"]
        active_desc = ", ".join(
            f"slot={p['slot']}(flags=0x{p['flags']:X},b0={p['b0']},b1={p['b1']})"
            for p in info["active_players"]
        )
        print(f"[MIS] {path}")
        print(
            f"  tag=0x{info['tag']:08X} (ver={info['version']}, "
            f"tag_source={'manifest' if tag_hint is not None else 'auto'})"
        )
        print(f"  dimensions={info['width']}x{info['height']}, level_ref={info['level_ref']!r}")
        print(f"  terrain_ref={info['terrain_ref']}")
        print(f"  active_players ({len(info['active_players'])}): {active_desc}")
        print(
            f"  has_td={info['has_td']}, wp1={len(info['waypoints_1'])}, "
            f"wp2={len(info['waypoints_2'])}, objects={len(info['objects'])}"
        )
        print(f"  consumed={info['bytes_consumed']}/{info['bytes_total']} B ({'OK' if ok else 'TRAILING DATA'})")

        if list_waypoints:
            print(f"  --- Waypoints Table 1 ({len(info['waypoints_1'])}) ---")
            for wp in info["waypoints_1"]:
                print(
                    f"    id=0x{wp['id']:04X} ({wp['id']:4d}) -> "
                    f"x={wp['x']:3d}, y={wp['y']:3d}, b2={wp['b2']}, b3={wp['b3']}"
                )
            if info["waypoints_2"]:
                print(f"  --- Waypoints Table 2 ({len(info['waypoints_2'])}) ---")
                for wp in info["waypoints_2"]:
                    print(
                        f"    id=0x{wp['id']:04X} ({wp['id']:4d}) -> "
                        f"x={wp['x']:3d}, y={wp['y']:3d}, b2={wp['b2']}, b3={wp['b3']}"
                    )

        if list_objects > 0:
            shown = info["objects"][:list_objects]
            print(f"  --- Objects (first {len(shown)} of {len(info['objects'])}) ---")
            for i, obj in enumerate(shown):
                print(f"    [{i:4d}] {obj}")
        return 0 if ok else 1

    print(f"Nieobslugiwane rozszerzenie pliku: {path.suffix} (oczekiwano .lnd lub .mis)", file=sys.stderr)
    return 2


def scan_wd_archive(wd_path: Path) -> int:
    lnd_total = 0
    lnd_ok = 0
    mis_total = 0
    mis_ok = 0
    errors: list[str] = []

    file_size = wd_path.stat().st_size
    with wd_path.open("rb") as f:
        hdr, _ = wdtool.parse_header(f)
        _, entries = wdtool.parse_directory(f, file_size, hdr["header_flags"])
        for entry in entries:
            raw = wdtool.read_entry_bytes(f, entry)
            name = entry["name"]
            u32_tag = entry.get("u32")
            ext = Path(name).suffix.lower()
            try:
                if ext == ".lnd":
                    lnd_total += 1
                    res = parse_lnd(raw, tag_hint=u32_tag)
                    if res["bytes_consumed"] == res["bytes_total"]:
                        lnd_ok += 1
                    else:
                        errors.append(
                            f"{name}: consumed {res['bytes_consumed']}/{res['bytes_total']}"
                        )
                elif ext == ".mis":
                    mis_total += 1
                    res = parse_mis(raw, tag_hint=u32_tag)
                    if res["bytes_consumed"] == res["bytes_total"]:
                        mis_ok += 1
                    else:
                        errors.append(
                            f"{name}: consumed {res['bytes_consumed']}/{res['bytes_total']}"
                        )
                else:
                    errors.append(f"{name}: nieznane rozszerzenie")
            except Exception as exc:
                errors.append(f"{name}: {exc}")

    compressed = bool(hdr["header_flags"] & wdtool.FLAG_ZLIB)
    print(f"[SCAN-WD] {wd_path} (entries={len(entries)}, compressed={compressed})")
    print(f"  .lnd: {lnd_ok}/{lnd_total} OK")
    print(f"  .mis: {mis_ok}/{mis_total} OK")
    print(f"  errors: {len(errors)}")
    for err in errors:
        print(f"  [ERR] {err}", file=sys.stderr)
    return 0 if not errors and (lnd_ok == lnd_total) and (mis_ok == mis_total) else 1


def main() -> int:
    ap = argparse.ArgumentParser(description="Inspektor binarnych formatow .lnd i .mis dla Frontline Attack")
    ap.add_argument("file", nargs="?", help="Sciezka do wypakowanego pliku .lnd lub .mis")
    ap.add_argument("--list-waypoints", action="store_true", help="Wypisz wszystkie waypointy z pliku .mis")
    ap.add_argument("--list-objects", type=int, default=0, metavar="N", help="Wypisz pierwszych N obiektow z pliku .mis")
    ap.add_argument("--scan-wd", metavar="Levels.wd", help="Przeskanuj i zwaliduj wszystkie pliki .lnd i .mis w archiwum .wd")
    args = ap.parse_args()

    if args.scan_wd:
        return scan_wd_archive(Path(args.scan_wd))
    if args.file:
        return inspect_single_file(Path(args.file), args.list_waypoints, args.list_objects)

    ap.print_help()
    return 2


if __name__ == "__main__":
    raise SystemExit(main())
