#!/usr/bin/env python3
"""
leveltool.py — Bezstratny edytor i konwerter plikow misji (.mis) oraz terenu (.lnd)
dla gry Frontline Attack: War Over Europe (FA.ex2).

Zrekonstruowane na podstawie funkcji FA.ex2:
  - 0x00582390 Level_DeserializeLnd
  - 0x00583BD0 Level_DeserializeMisBody
  - 0x00584240 Level_SerializeMission
  - 0x0058E4A0 MissionHeader_Deserialize
  - 0x004840C0 Mission_ParseObjectRecord
  - 0x00484950 Mission_SerializeObjectRecord
"""

from __future__ import annotations

import argparse
import base64
import hashlib
import json
import re
import struct
import sys
import uuid
import zlib
from pathlib import Path
from typing import Any, Optional

LEVELTOOL_DIR = Path(__file__).resolve().parent
if str(LEVELTOOL_DIR) not in sys.path:
    sys.path.insert(0, str(LEVELTOOL_DIR))

import inspect_level  # noqa: E402


RE_OBJ_9COL = re.compile(
    r"^(-?\d+), (-?\d+), (-?\d+), (-?\d+), (-?\d+), (-?\d+), (-?\d+), (-?\d+), (-?\d+) (\S+)$"
)
RE_OBJ_13COL = re.compile(
    r"^(-?\d+), (-?\d+), (-?\d+), (-?\d+), (-?\d+), (-?\d+), (-?\d+), (-?\d+), (-?\d+), "
    r"(-?\d+), (-?\d+), (-?\d+), (-?\d+) (\S+)$"
)
RE_BRIDGE = re.compile(r"^bridge (\S+) (-?\d+), (-?\d+), (-?\d+), (-?\d+), (-?\d+)$")
RE_CORNER = re.compile(r"^CornerOrEdge (\S+) (-?\d+), (-?\d+), (-?\d+), (-?\d+), (-?\d+)$")
RE_TRAIN = re.compile(r"^train (\S+) (-?\d+(?:, -?\d+)*)$")
RE_RAILROAD = re.compile(r"^railroad (\S+) (-?\d+(?:, -?\d+)*)$")

SCHEMA_NOTES = {
    "object_9col": (
        "9 kolumn + par_id: x, y (kafelki wzgl. minX/minY), layer (0/1), "
        "direction (0..255; zapis kwantowany co 64), owner_player (0..15, 14=neutral), "
        "hp_percent (0..100), experience (0..1020), construction_percent (0..100), "
        "ammo_percent (-1 lub 0..100)"
    ),
    "object_13col": (
        "13 kolumn + par_id: te same 9 kolumn + extra[4] (dodatkowe koordynaty/flagi, -1=brak)"
    ),
    "corner_or_edge": "CornerOrEdge par_id x, y, layer, direction, variant",
    "bridge": "bridge par_id x, y, direction, link_id, extra",
    "railroad": "railroad par_id values[7] (x, y, layer, direction, link_id, p5, p6)",
    "train": "train par_id values[8|10] (x, y, layer, direction, owner_player, speed_or_len, ...)",
}


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest().upper()


def lookup_manifest_tag(mis_path: Path, explicit_manifest: Optional[Path]) -> Optional[int]:
    if explicit_manifest is not None:
        manifest = json.loads(explicit_manifest.read_text(encoding="utf-8"))
        entries = manifest.get("entries", [])
        name_low = mis_path.name.lower()
        for entry in entries:
            entry_name = entry.get("name", "")
            if entry_name.lower() == name_low or Path(entry_name).name.lower() == name_low:
                return int(entry["u32"])
        raise ValueError(f"Nie znaleziono wpisu {mis_path.name!r} w manifescie {explicit_manifest}")
    return inspect_level.lookup_manifest_tag(mis_path)


def parse_object_record(raw_str: str) -> dict[str, Any]:
    m = RE_OBJ_9COL.match(raw_str)
    if m:
        vals = [int(m.group(i)) for i in range(1, 10)]
        return {
            "kind": "object_9col",
            "x": vals[0],
            "y": vals[1],
            "layer": vals[2],
            "direction": vals[3],
            "owner_player": vals[4],
            "hp_percent": vals[5],
            "experience": vals[6],
            "construction_percent": vals[7],
            "ammo_percent": vals[8],
            "par_id": m.group(10),
        }

    m = RE_OBJ_13COL.match(raw_str)
    if m:
        vals = [int(m.group(i)) for i in range(1, 14)]
        return {
            "kind": "object_13col",
            "x": vals[0],
            "y": vals[1],
            "layer": vals[2],
            "direction": vals[3],
            "owner_player": vals[4],
            "hp_percent": vals[5],
            "experience": vals[6],
            "construction_percent": vals[7],
            "ammo_percent": vals[8],
            "extra": vals[9:13],
            "par_id": m.group(14),
        }

    m = RE_CORNER.match(raw_str)
    if m:
        vals = [int(m.group(i)) for i in range(2, 7)]
        return {
            "kind": "corner_or_edge",
            "par_id": m.group(1),
            "x": vals[0],
            "y": vals[1],
            "layer": vals[2],
            "direction": vals[3],
            "variant": vals[4],
        }

    m = RE_BRIDGE.match(raw_str)
    if m:
        vals = [int(m.group(i)) for i in range(2, 7)]
        return {
            "kind": "bridge",
            "par_id": m.group(1),
            "x": vals[0],
            "y": vals[1],
            "direction": vals[2],
            "link_id": vals[3],
            "extra": vals[4],
        }

    m = RE_RAILROAD.match(raw_str)
    if m:
        vals = [int(v.strip()) for v in m.group(2).split(",")]
        return {
            "kind": "railroad",
            "par_id": m.group(1),
            "values": vals,
        }

    m = RE_TRAIN.match(raw_str)
    if m:
        vals = [int(v.strip()) for v in m.group(2).split(",")]
        return {
            "kind": "train",
            "par_id": m.group(1),
            "values": vals,
        }

    return {"kind": "raw", "raw": raw_str}


def serialize_object_record(obj: dict[str, Any]) -> str:
    kind = obj.get("kind")
    if kind == "object_9col":
        return (
            f"{int(obj['x'])}, {int(obj['y'])}, {int(obj['layer'])}, {int(obj['direction'])}, "
            f"{int(obj['owner_player'])}, {int(obj['hp_percent'])}, {int(obj['experience'])}, "
            f"{int(obj['construction_percent'])}, {int(obj['ammo_percent'])} {obj['par_id']}"
        )
    if kind == "object_13col":
        extra = obj["extra"]
        if len(extra) != 4:
            raise ValueError(f"object_13col wymaga dokladnie 4 pol extra, jest {len(extra)}")
        return (
            f"{int(obj['x'])}, {int(obj['y'])}, {int(obj['layer'])}, {int(obj['direction'])}, "
            f"{int(obj['owner_player'])}, {int(obj['hp_percent'])}, {int(obj['experience'])}, "
            f"{int(obj['construction_percent'])}, {int(obj['ammo_percent'])}, "
            f"{int(extra[0])}, {int(extra[1])}, {int(extra[2])}, {int(extra[3])} {obj['par_id']}"
        )
    if kind == "corner_or_edge":
        return (
            f"CornerOrEdge {obj['par_id']} {int(obj['x'])}, {int(obj['y'])}, "
            f"{int(obj['layer'])}, {int(obj['direction'])}, {int(obj['variant'])}"
        )
    if kind == "bridge":
        return (
            f"bridge {obj['par_id']} {int(obj['x'])}, {int(obj['y'])}, "
            f"{int(obj['direction'])}, {int(obj['link_id'])}, {int(obj['extra'])}"
        )
    if kind == "railroad":
        vals = ", ".join(str(int(v)) for v in obj["values"])
        return f"railroad {obj['par_id']} {vals}"
    if kind == "train":
        vals = ", ".join(str(int(v)) for v in obj["values"])
        return f"train {obj['par_id']} {vals}"
    if kind == "raw":
        return str(obj["raw"])
    raise ValueError(f"Nieznany typ obiektu MIS: {kind!r}")


def decode_mis_lossless(raw: bytes, tag_hint: Optional[int] = None) -> dict[str, Any]:
    if tag_hint is not None:
        tag = tag_hint
    elif len(raw) >= 4 and struct.unpack_from("<I", raw, 0)[0] == inspect_level.MIS_TAG_V6:
        tag = inspect_level.MIS_TAG_V6
    else:
        parsed_probe = inspect_level.parse_mis(raw, tag_hint=None)
        tag = int(parsed_probe["tag"])

    r = inspect_level.Reader(raw)
    embedded_v6_tag = False
    if (tag & 0xFFFF0000) == 0:
        embedded = r.u32()
        if embedded != inspect_level.MIS_TAG_V6:
            raise ValueError(f"Nieoczekiwany naglowek MIS v6: 0x{embedded:08X}")
        embedded_v6_tag = True
        tag = embedded
    elif tag == inspect_level.MIS_TAG_V6 and len(raw) >= 4 and struct.unpack_from("<I", raw, 0)[0] == inspect_level.MIS_TAG_V6:
        r.u32()
        embedded_v6_tag = True

    ver_hi = tag & 0xFFFF0000
    version = (tag >> 24) & 0xFF
    level_ref = r.cstr32()
    terrain_ref = r.cstr32() if ver_hi == 0x06000000 else r.guid()

    header_flag_u8 = r.u8()
    header_field_18 = r.u32()
    width = r.u16()
    height = r.u16()
    header_field_20 = r.u32()
    if width == 0 or height == 0 or width > 512 or height > 512:
        raise ValueError(f"Nieprawidlowe wymiary mapy MIS: {width}x{height}")

    players: list[dict[str, Any]] = []
    for slot in range(16):
        if ver_hi in (0x08000000, 0x09000000):
            flags = r.u32()
            b0 = r.u8()
            b1 = r.u8()
            b2 = r.u8()
            b3 = r.u8()
            players.append({
                "slot": slot,
                "flags": flags,
                "b0": b0,
                "b1": b1,
                "b2": b2,
                "b3": b3,
            })
        else:
            raw_flags = r.u32()
            b0 = r.u8()
            b1 = r.u8()
            players.append({
                "slot": slot,
                "raw_flags": raw_flags,
                "flags": ((raw_flags & 0xC) * 2 | (raw_flags & 2)) * 2 | (raw_flags & 1),
                "b0": b0,
                "b1": b1,
                "b2": 0xFF,
                "b3": 0xFF,
            })

    has_td = r.u16()
    td_raw_b64: Optional[str] = None
    if has_td != 0:
        cell_count = width * height
        td_start = r.pos
        if r.remaining() >= 4 and struct.unpack_from("<I", r.data, r.pos)[0] == inspect_level.LND_TAG_V3:
            r.u32()
        r.read_bytes(cell_count * 5 + 4 + cell_count * 2)
        td_raw_b64 = base64.b64encode(r.data[td_start : r.pos]).decode("ascii")

    wp1_count = r.u16()
    waypoints_1: list[dict[str, int]] = []
    for _ in range(wp1_count):
        wp_id = r.u32()
        packed = r.u32()
        waypoints_1.append({
            "id": wp_id,
            "x": packed & 0xFF,
            "y": (packed >> 8) & 0xFF,
            "b2": (packed >> 16) & 0xFF,
            "b3": (packed >> 24) & 0xFF,
        })

    wp2_count = r.u16()
    waypoints_2: list[dict[str, int]] = []
    for _ in range(wp2_count):
        wp_id = r.u32()
        packed = r.u32()
        waypoints_2.append({
            "id": wp_id,
            "x": packed & 0xFF,
            "y": (packed >> 8) & 0xFF,
            "b2": (packed >> 16) & 0xFF,
            "b3": (packed >> 24) & 0xFF,
        })

    objects: list[dict[str, Any]] = []
    while True:
        s = r.cstr32()
        if s == "":
            break
        objects.append(parse_object_record(s))

    if r.remaining() != 0:
        raise ValueError(f"Nieoczekiwane nadmiarowe bajty na koncu .mis: {r.remaining()} B")

    return {
        "format": "FA_MIS_JSON_V1",
        "source_sha256": sha256_bytes(raw),
        "source_size": len(raw),
        "schema_notes": SCHEMA_NOTES,
        "header": {
            "tag": f"0x{tag:08X}",
            "version": version,
            "embedded_v6_tag": embedded_v6_tag,
            "level_ref": level_ref,
            "terrain_ref": terrain_ref,
            "header_flag_u8": header_flag_u8,
            "header_field_18": header_field_18,
            "width": width,
            "height": height,
            "header_field_20": header_field_20,
        },
        "players": players,
        "has_td": has_td,
        "td_raw_b64": td_raw_b64,
        "waypoints_1": waypoints_1,
        "waypoints_2": waypoints_2,
        "objects": objects,
    }


def _pack_cstr32(text: str) -> bytes:
    raw = text.encode("cp1250")
    return struct.pack("<I", len(raw)) + raw


def encode_mis_lossless(doc: dict[str, Any]) -> bytes:
    if doc.get("format") != "FA_MIS_JSON_V1":
        raise ValueError(f"Nieobslugiwany format JSON: {doc.get('format')!r}")

    hdr = doc["header"]
    tag_val = hdr["tag"]
    tag = int(tag_val, 16) if isinstance(tag_val, str) else int(tag_val)
    ver_hi = tag & 0xFFFF0000

    out = bytearray()
    if hdr.get("embedded_v6_tag"):
        out += struct.pack("<I", tag)

    out += _pack_cstr32(hdr["level_ref"])
    if ver_hi == 0x06000000:
        out += _pack_cstr32(hdr["terrain_ref"])
    else:
        out += uuid.UUID(hdr["terrain_ref"]).bytes_le

    out += struct.pack(
        "<BIHHI",
        int(hdr["header_flag_u8"]),
        int(hdr["header_field_18"]),
        int(hdr["width"]),
        int(hdr["height"]),
        int(hdr["header_field_20"]),
    )

    players = doc["players"]
    if len(players) != 16:
        raise ValueError(f"Oczekiwano dokladnie 16 slotow graczy, jest {len(players)}")
    for p in players:
        if ver_hi in (0x08000000, 0x09000000):
            out += struct.pack(
                "<IBBBB",
                int(p["flags"]),
                int(p["b0"]),
                int(p["b1"]),
                int(p["b2"]),
                int(p["b3"]),
            )
        else:
            raw_flags = int(p.get("raw_flags", p["flags"]))
            out += struct.pack("<IBB", raw_flags, int(p["b0"]), int(p["b1"]))

    has_td = int(doc.get("has_td", 0))
    out += struct.pack("<H", has_td)
    if has_td != 0:
        td_b64 = doc.get("td_raw_b64")
        if not td_b64:
            raise ValueError("has_td != 0 wymaga pola td_raw_b64")
        out += base64.b64decode(td_b64)

    for key in ("waypoints_1", "waypoints_2"):
        wps = doc.get(key, [])
        out += struct.pack("<H", len(wps))
        for wp in wps:
            packed = (
                (int(wp["x"]) & 0xFF)
                | ((int(wp["y"]) & 0xFF) << 8)
                | ((int(wp.get("b2", 0)) & 0xFF) << 16)
                | ((int(wp.get("b3", 0)) & 0xFF) << 24)
            )
            out += struct.pack("<II", int(wp["id"]), packed)

    for obj in doc.get("objects", []):
        s = serialize_object_record(obj)
        if s == "":
            raise ValueError("Obiekt MIS nie moze serializowac sie do pustego napisu")
        out += _pack_cstr32(s)

    # Pusty napis konczacy liste obiektow (len=0)
    out += struct.pack("<I", 0)
    return bytes(out)


def _png_chunk(chunk_type: bytes, data: bytes) -> bytes:
    crc = zlib.crc32(chunk_type + data) & 0xFFFFFFFF
    return struct.pack(">I", len(data)) + chunk_type + data + struct.pack(">I", crc)


def encode_heightmap_grayscale_png(width: int, height: int, height_bytes: bytes) -> bytes:
    cell_count = width * height
    heights = struct.unpack(f"<{cell_count}H", height_bytes)
    hmin = min(heights) if heights else 0
    hmax = max(heights) if heights else 0
    span = hmax - hmin

    if span > 0:
        pixels = bytes(((v - hmin) * 255) // span for v in heights)
    else:
        pixels = bytes(cell_count)

    scanlines = bytearray()
    for y in range(height):
        start = y * width
        scanlines.append(0)  # filter type 0 (None)
        scanlines += pixels[start : start + width]

    ihdr = struct.pack(">IIBBBBB", width, height, 8, 0, 0, 0, 0)
    idat = zlib.compress(bytes(scanlines), level=6)
    return (
        b"\x89PNG\r\n\x1a\n"
        + _png_chunk(b"IHDR", ihdr)
        + _png_chunk(b"IDAT", idat)
        + _png_chunk(b"IEND", b"")
    )


def decode_lnd_lossless(
    raw: bytes, tag_hint: Optional[int] = None
) -> tuple[dict[str, Any], dict[str, bytes]]:
    tag, offset = inspect_level.detect_lnd_tag(raw, tag_hint)
    if tag not in (inspect_level.LND_TAG_V3, inspect_level.LND_TAG_V4):
        raise ValueError(f"Nieznany tag LND: 0x{tag:08X}")

    r = inspect_level.Reader(raw)
    r.pos = offset

    width = r.u32()
    height = r.u32()
    border = r.u32()
    if width == 0 or height == 0 or width > 512 or height > 512:
        raise ValueError(f"Nieprawidlowe wymiary mapy LND: {width}x{height}")
    if border < 0 or border >= width // 2 or border >= height // 2:
        raise ValueError(f"Nieprawidlowy margines border={border} dla {width}x{height}")

    map_name = r.cstr32()
    ver_hi = tag & 0xFFFF0000
    terrain_ref = r.guid() if ver_hi == 0x04000000 else r.cstr32()

    cell_count = width * height
    heightmap = r.read_bytes(cell_count * 2)
    layer1 = r.read_bytes(cell_count)
    layer2 = r.read_bytes(cell_count)
    layer3 = r.read_bytes(cell_count)
    layer_checksum = r.u32()
    water_map = r.read_bytes(cell_count * 2)
    trailing = raw[r.pos :]

    heights = struct.unpack(f"<{cell_count}H", heightmap)
    water = struct.unpack(f"<{cell_count}H", water_map)
    water_cells = sum(1 for w in water if (w & 0x1FFF) != 0)

    meta: dict[str, Any] = {
        "format": "FA_LND_JSON_V1",
        "source_size": len(raw),
        "source_sha256": sha256_bytes(raw),
        "notes": (
            "layer_checksum (np. 2048) jest polem zapisywanym przez silnik przed water_map "
            "w 0x00582390; edytuj heightmap.raw (uint16 LE), layer1..3.raw (uint8) i water_map.raw (uint16 LE)."
        ),
        "header": {
            "tag": f"0x{tag:08X}",
            "version": (tag >> 24) & 0xFF,
            "embedded_tag": (offset == 4),
            "width": width,
            "height": height,
            "border": border,
            "map_name": map_name,
            "terrain_ref": terrain_ref,
            "layer_checksum": layer_checksum,
            "height_min": min(heights) if heights else 0,
            "height_max": max(heights) if heights else 0,
            "water_nonzero_cells": water_cells,
            "trailing_bytes": len(trailing),
        },
        "files": {
            "heightmap": "heightmap.raw",
            "layer1": "layer1.raw",
            "layer2": "layer2.raw",
            "layer3": "layer3.raw",
            "water_map": "water_map.raw",
            "heightmap_preview": "heightmap_preview.png",
        },
    }
    if trailing:
        meta["trailing_b64"] = base64.b64encode(trailing).decode("ascii")

    raw_layers = {
        "heightmap.raw": heightmap,
        "layer1.raw": layer1,
        "layer2.raw": layer2,
        "layer3.raw": layer3,
        "water_map.raw": water_map,
    }
    return meta, raw_layers


def encode_lnd_lossless(meta: dict[str, Any], raw_layers: dict[str, bytes]) -> bytes:
    if meta.get("format") != "FA_LND_JSON_V1":
        raise ValueError(f"Nieobslugiwany format JSON LND: {meta.get('format')!r}")

    hdr = meta["header"]
    tag_val = hdr["tag"]
    tag = int(tag_val, 16) if isinstance(tag_val, str) else int(tag_val)
    ver_hi = tag & 0xFFFF0000
    width = int(hdr["width"])
    height = int(hdr["height"])
    border = int(hdr["border"])
    cell_count = width * height

    files = meta.get("files", {})
    heightmap = raw_layers[files.get("heightmap", "heightmap.raw")]
    layer1 = raw_layers[files.get("layer1", "layer1.raw")]
    layer2 = raw_layers[files.get("layer2", "layer2.raw")]
    layer3 = raw_layers[files.get("layer3", "layer3.raw")]
    water_map = raw_layers[files.get("water_map", "water_map.raw")]

    if len(heightmap) != cell_count * 2:
        raise ValueError(f"heightmap.raw ma {len(heightmap)} B, oczekiwano {cell_count * 2} B")
    for lname, lbytes in (("layer1", layer1), ("layer2", layer2), ("layer3", layer3)):
        if len(lbytes) != cell_count:
            raise ValueError(f"{lname}.raw ma {len(lbytes)} B, oczekiwano {cell_count} B")
    if len(water_map) != cell_count * 2:
        raise ValueError(f"water_map.raw ma {len(water_map)} B, oczekiwano {cell_count * 2} B")

    out = bytearray()
    if hdr.get("embedded_tag"):
        out += struct.pack("<I", tag)

    out += struct.pack("<III", width, height, border)
    out += _pack_cstr32(hdr["map_name"])
    if ver_hi == 0x04000000:
        out += uuid.UUID(hdr["terrain_ref"]).bytes_le
    else:
        out += _pack_cstr32(hdr["terrain_ref"])

    out += heightmap
    out += layer1
    out += layer2
    out += layer3
    out += struct.pack("<I", int(hdr["layer_checksum"]))
    out += water_map

    if meta.get("trailing_b64"):
        out += base64.b64decode(meta["trailing_b64"])

    return bytes(out)


def export_lnd_to_dir(
    in_path: Path, out_dir: Path, manifest_path: Optional[Path] = None
) -> dict[str, Any]:
    raw = in_path.read_bytes()
    tag_hint = lookup_manifest_tag(in_path, manifest_path)
    meta, raw_layers = decode_lnd_lossless(raw, tag_hint=tag_hint)

    out_dir.mkdir(parents=True, exist_ok=True)
    for fname, data in raw_layers.items():
        (out_dir / fname).write_bytes(data)

    hdr = meta["header"]
    png_bytes = encode_heightmap_grayscale_png(
        int(hdr["width"]), int(hdr["height"]), raw_layers["heightmap.raw"]
    )
    (out_dir / "heightmap_preview.png").write_bytes(png_bytes)
    (out_dir / "lnd_meta.json").write_text(
        json.dumps(meta, indent=2, ensure_ascii=False) + "\n", encoding="utf-8"
    )
    return meta


def import_lnd_from_dir(in_dir: Path) -> bytes:
    meta = json.loads((in_dir / "lnd_meta.json").read_text(encoding="utf-8"))
    files = meta.get("files", {})
    raw_layers: dict[str, bytes] = {}
    for key, default_name in (
        ("heightmap", "heightmap.raw"),
        ("layer1", "layer1.raw"),
        ("layer2", "layer2.raw"),
        ("layer3", "layer3.raw"),
        ("water_map", "water_map.raw"),
    ):
        fname = files.get(key, default_name)
        raw_layers[fname] = (in_dir / fname).read_bytes()
    return encode_lnd_lossless(meta, raw_layers)


def cmd_export_mis(args: argparse.Namespace) -> int:
    in_path = Path(args.input)
    out_path = Path(args.output)
    manifest_path = Path(args.manifest) if args.manifest else None

    raw = in_path.read_bytes()
    tag_hint = lookup_manifest_tag(in_path, manifest_path)
    doc = decode_mis_lossless(raw, tag_hint=tag_hint)

    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(json.dumps(doc, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")

    print(
        f"[EXPORT-MIS] {in_path} -> {out_path} "
        f"(ver={doc['header']['version']}, wp1={len(doc['waypoints_1'])}, "
        f"wp2={len(doc['waypoints_2'])}, objects={len(doc['objects'])}, "
        f"size={doc['source_size']} B)"
    )
    return 0


def cmd_import_mis(args: argparse.Namespace) -> int:
    in_path = Path(args.input)
    out_path = Path(args.output)
    doc = json.loads(in_path.read_text(encoding="utf-8"))
    raw = encode_mis_lossless(doc)

    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_bytes(raw)
    print(f"[IMPORT-MIS] {in_path} -> {out_path} ({len(raw)} B, SHA256={sha256_bytes(raw)})")
    return 0


def cmd_export_lnd(args: argparse.Namespace) -> int:
    in_path = Path(args.input)
    out_dir = Path(args.output)
    manifest_path = Path(args.manifest) if args.manifest else None

    meta = export_lnd_to_dir(in_path, out_dir, manifest_path)
    hdr = meta["header"]
    print(
        f"[EXPORT-LND] {in_path} -> {out_dir} "
        f"(ver={hdr['version']}, {hdr['width']}x{hdr['height']}, border={hdr['border']}, "
        f"name={hdr['map_name']!r}, height=[{hdr['height_min']}..{hdr['height_max']}], "
        f"water={hdr['water_nonzero_cells']}, size={meta['source_size']} B)"
    )
    return 0


def cmd_import_lnd(args: argparse.Namespace) -> int:
    in_dir = Path(args.input)
    out_path = Path(args.output)
    raw = import_lnd_from_dir(in_dir)

    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_bytes(raw)
    print(f"[IMPORT-LND] {in_dir} -> {out_path} ({len(raw)} B, SHA256={sha256_bytes(raw)})")
    return 0


def cmd_verify(args: argparse.Namespace) -> int:
    orig_path = Path(args.orig)
    rebuilt_path = Path(args.rebuilt)
    orig = orig_path.read_bytes()
    rebuilt = rebuilt_path.read_bytes()
    h1 = sha256_bytes(orig)
    h2 = sha256_bytes(rebuilt)

    if orig == rebuilt:
        print(f"[VERIFY] SHA256 MATCH ({len(orig)} B, {h1})")
        return 0

    limit = min(len(orig), len(rebuilt))
    diff_off = next((i for i in range(limit) if orig[i] != rebuilt[i]), limit)
    print(
        f"[VERIFY] MISMATCH: orig={len(orig)} B ({h1}) vs rebuilt={len(rebuilt)} B ({h2}), "
        f"first diff @ 0x{diff_off:X}",
        file=sys.stderr,
    )
    return 1


def build_parser() -> argparse.ArgumentParser:
    ap = argparse.ArgumentParser(
        description="Bezstratny edytor i konwerter plikow misji .mis <-> JSON (Frontline Attack FA.ex2)"
    )
    sub = ap.add_subparsers(dest="cmd", required=True)

    p_exp = sub.add_parser("export-mis", help="Eksportuje plik .mis do bezstratnego JSON")
    p_exp.add_argument("input", help="Wejsciowy plik .mis")
    p_exp.add_argument("-o", "--output", required=True, help="Wyjsciowy plik .json")
    p_exp.add_argument("--manifest", help="Opcjonalny plik wd_manifest.json z tagiem u32")
    p_exp.set_defaults(func=cmd_export_mis)

    p_imp = sub.add_parser("import-mis", help="Kompiluje plik JSON z powrotem do binarnego .mis")
    p_imp.add_argument("input", help="Wejsciowy plik .json")
    p_imp.add_argument("-o", "--output", required=True, help="Wyjsciowy plik .mis")
    p_imp.set_defaults(func=cmd_import_mis)

    p_ver = sub.add_parser("verify", help="Porownuje bajt po bajcie dwa pliki .mis (SHA256)")
    p_ver.add_argument("orig", help="Oryginalny plik .mis")
    p_ver.add_argument("rebuilt", help="Zrekonstruowany plik .mis")
    p_ver.set_defaults(func=cmd_verify)

    p_exp_l = sub.add_parser("export-lnd", help="Eksportuje plik .lnd do katalogu (JSON + raw + PNG)")
    p_exp_l.add_argument("input", help="Wejsciowy plik .lnd")
    p_exp_l.add_argument("-o", "--output", required=True, help="Katalog wyjsciowy")
    p_exp_l.add_argument("--manifest", help="Opcjonalny plik wd_manifest.json z tagiem u32")
    p_exp_l.set_defaults(func=cmd_export_lnd)

    p_imp_l = sub.add_parser("import-lnd", help="Kompiluje katalog z lnd_meta.json i siatkami .raw do .lnd")
    p_imp_l.add_argument("input", help="Katalog wejsciowy z lnd_meta.json i .raw")
    p_imp_l.add_argument("-o", "--output", required=True, help="Wyjsciowy plik .lnd")
    p_imp_l.set_defaults(func=cmd_import_lnd)

    p_ver_l = sub.add_parser("verify-lnd", help="Porownuje bajt po bajcie dwa pliki .lnd (SHA256)")
    p_ver_l.add_argument("orig", help="Oryginalny plik .lnd")
    p_ver_l.add_argument("rebuilt", help="Zrekonstruowany plik .lnd")
    p_ver_l.set_defaults(func=cmd_verify)

    return ap


def main() -> int:
    ap = build_parser()
    args = ap.parse_args()
    return args.func(args)


if __name__ == "__main__":
    raise SystemExit(main())
