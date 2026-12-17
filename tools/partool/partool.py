#!/usr/bin/env python3
"""
partool.py — Narzędzie do bezstratnego eksportu, modowania i ponownego pakowania
binarnych plików parametrów .par (PAR\\0, np. Parameters\\WW2.par)
z gry Frontline Attack: War Over Europe.

Komendy:
  export <in.par> -o <out.json> [--annotate]
  import <in.json> -o <out.par>
  verify <orig.par> <rebuilt.par>
"""

from __future__ import annotations

import argparse
import hashlib
import json
import struct
import sys
from pathlib import Path
from typing import Any


class BinaryReader:
    def __init__(self, data: bytes) -> None:
        self.data = data
        self.off = 0
        self.size = len(data)

    def read_bytes(self, n: int) -> bytes:
        if self.off + n > self.size:
            raise EOFError(f"Unexpected EOF at {self.off} (need {n}, have {self.size - self.off})")
        chunk = self.data[self.off : self.off + n]
        self.off += n
        return chunk

    def read_u32(self) -> int:
        if self.off + 4 > self.size:
            raise EOFError(f"Unexpected EOF reading u32 at {self.off}")
        v = struct.unpack_from("<I", self.data, self.off)[0]
        self.off += 4
        return v

    def read_i32(self) -> int:
        if self.off + 4 > self.size:
            raise EOFError(f"Unexpected EOF reading i32 at {self.off}")
        v = struct.unpack_from("<i", self.data, self.off)[0]
        self.off += 4
        return v

    def read_len_bytes(self) -> bytes:
        n = self.read_u32()
        return b"" if n == 0 else self.read_bytes(n)


def encode_lossless_str(raw: bytes) -> Any:
    """Koduje bajty napisu jako czysty tekst CP1250 jesli jest w 100% odwracalny, lub {'hex': ...}."""
    try:
        text = raw.decode("cp1250")
        if text.encode("cp1250") == raw:
            return text
    except UnicodeError:
        pass
    return {"hex": raw.hex()}


def decode_lossless_str(val: Any) -> bytes:
    if isinstance(val, dict) and "hex" in val:
        return bytes.fromhex(val["hex"])
    if isinstance(val, str):
        return val.encode("cp1250")
    raise ValueError(f"Expected str or {{'hex': ...}}, got {type(val).__name__}")


def pack_len_bytes(raw: bytes) -> bytes:
    return struct.pack("<I", len(raw)) + raw


def load_schema() -> dict[str, Any]:
    schema_path = Path(__file__).with_name("par_schema.json")
    if schema_path.exists():
        return json.loads(schema_path.read_text(encoding="utf-8"))
    return {}


def parse_par_to_dict(par_path: Path, annotate: bool) -> dict[str, Any]:
    data = par_path.read_bytes()
    r = BinaryReader(data)

    magic = r.read_bytes(4)
    if magic != b"PAR\x00":
        raise ValueError(f"Invalid magic {magic!r}, expected b'PAR\\x00'")

    version = r.read_u32()
    if (version & 0xFFFF) != 0x0300:
        raise ValueError(f"Unsupported PAR version {version:#010x}")

    schema = load_schema() if annotate else {}
    gt_schemas = schema.get("group_types", {})

    group_count = r.read_i32()
    sec1_u32 = r.read_i32()
    groups = []

    for _ in range(group_count):
        faction_id = r.read_i32()
        group_type = r.read_i32()
        entry_count = r.read_i32()
        field_schema = gt_schemas.get(str(group_type), {}).get("fields", {})
        entries = []

        for _ in range(entry_count):
            name = encode_lossless_str(r.read_len_bytes())
            link_count = r.read_i32()
            links = [encode_lossless_str(r.read_len_bytes()) for _ in range(link_count)]

            field_count = r.read_i32()
            field_types = list(r.read_bytes(field_count))
            fields = []
            for idx, ft in enumerate(field_types):
                val = r.read_i32() if ft == 0 else encode_lossless_str(r.read_len_bytes())
                item: dict[str, Any] = {"t": ft, "v": val}
                if annotate and str(idx) in field_schema:
                    item["_idx"] = idx
                    item["_name"] = field_schema[str(idx)]["name"]
                fields.append(item)

            entries.append({"name": name, "links": links, "fields": fields})

        g_obj: dict[str, Any] = {
            "faction_id": faction_id,
            "group_type": group_type,
            "entries": entries,
        }
        if annotate and str(group_type) in gt_schemas:
            g_obj["_group_label"] = gt_schemas[str(group_type)].get("label", "")
        groups.append(g_obj)

    tech_count = r.read_i32()
    sec2_u32 = r.read_i32()
    techs = []
    for _ in range(tech_count):
        ints_head = [r.read_i32() for _ in range(5)]
        s1 = encode_lossless_str(r.read_len_bytes())
        s2 = encode_lossless_str(r.read_len_bytes())
        int_mid = r.read_i32()
        s3 = encode_lossless_str(r.read_len_bytes())
        int_tail = r.read_i32()
        req_count = r.read_i32()
        reqs = [encode_lossless_str(r.read_len_bytes()) for _ in range(req_count)]
        techs.append(
            {
                "ints_head": ints_head,
                "tech_id": s1,
                "s2": s2,
                "int_mid": int_mid,
                "mesh_or_param": s3,
                "int_tail": int_tail,
                "requirements": reqs,
            }
        )

    if r.off != len(data):
        raise ValueError(f"Unparsed trailing bytes: {len(data) - r.off} bytes at offset {r.off}")

    return {
        "format": "PAR0",
        "version": version,
        "sec1_u32": sec1_u32,
        "groups": groups,
        "sec2_u32": sec2_u32,
        "techs": techs,
    }


def build_par_from_dict(doc: dict[str, Any]) -> bytes:
    if doc.get("format") != "PAR0":
        raise ValueError(f"Unexpected JSON format tag {doc.get('format')!r}")

    out = bytearray()
    out += b"PAR\x00"
    out += struct.pack("<I", int(doc["version"]))

    groups = doc["groups"]
    out += struct.pack("<ii", len(groups), int(doc["sec1_u32"]))

    for g in groups:
        entries = g["entries"]
        out += struct.pack("<iii", int(g["faction_id"]), int(g["group_type"]), len(entries))
        for e in entries:
            out += pack_len_bytes(decode_lossless_str(e["name"]))
            links = e["links"]
            out += struct.pack("<i", len(links))
            for lnk in links:
                out += pack_len_bytes(decode_lossless_str(lnk))

            fields = e["fields"]
            out += struct.pack("<i", len(fields))
            out += bytes(int(f["t"]) & 0xFF for f in fields)
            for f in fields:
                if int(f["t"]) == 0:
                    out += struct.pack("<i", int(f["v"]))
                else:
                    out += pack_len_bytes(decode_lossless_str(f["v"]))

    techs = doc["techs"]
    out += struct.pack("<ii", len(techs), int(doc["sec2_u32"]))
    for t in techs:
        heads = t["ints_head"]
        if len(heads) != 5:
            raise ValueError("Tech ints_head must have 5 integers")
        out += struct.pack("<5i", *(int(x) for x in heads))
        out += pack_len_bytes(decode_lossless_str(t["tech_id"]))
        out += pack_len_bytes(decode_lossless_str(t["s2"]))
        out += struct.pack("<i", int(t["int_mid"]))
        out += pack_len_bytes(decode_lossless_str(t["mesh_or_param"]))
        out += struct.pack("<i", int(t["int_tail"]))
        reqs = t["requirements"]
        out += struct.pack("<i", len(reqs))
        for req in reqs:
            out += pack_len_bytes(decode_lossless_str(req))

    return bytes(out)


def cmd_export(args: argparse.Namespace) -> int:
    doc = parse_par_to_dict(args.par_file, annotate=args.annotate)
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(json.dumps(doc, ensure_ascii=False, indent=2), encoding="utf-8")
    total_entries = sum(len(g["entries"]) for g in doc["groups"])
    print(
        f"[EXPORT] {args.par_file} -> {args.out} "
        f"(groups={len(doc['groups'])}, entries={total_entries}, techs={len(doc['techs'])}, annotate={args.annotate})"
    )
    return 0


def cmd_import(args: argparse.Namespace) -> int:
    doc = json.loads(args.json_file.read_text(encoding="utf-8"))
    raw = build_par_from_dict(doc)
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_bytes(raw)
    print(f"[IMPORT] {args.json_file} -> {args.out} ({len(raw)} bytes)")
    return 0


def cmd_verify(args: argparse.Namespace) -> int:
    b1 = args.orig.read_bytes()
    b2 = args.rebuilt.read_bytes()
    h1 = hashlib.sha256(b1).hexdigest()
    h2 = hashlib.sha256(b2).hexdigest()
    print(f"Orig   : {args.orig} ({len(b1)} B) SHA256={h1}")
    print(f"Rebuilt: {args.rebuilt} ({len(b2)} B) SHA256={h2}")
    if b1 == b2 and h1 == h2:
        print("RESULT : SHA256 MATCH (100% byte-for-byte identical)")
        return 0
    limit = min(len(b1), len(b2))
    diff_off = next((i for i in range(limit) if b1[i] != b2[i]), limit)
    print(f"RESULT : MISMATCH! First difference at byte offset {diff_off}", file=sys.stderr)
    return 1


def main() -> int:
    ap = argparse.ArgumentParser(description="Export/Import/Verify Frontline Attack .par (PAR\\0) files.")
    sub = ap.add_subparsers(dest="cmd", required=True)

    p_exp = sub.add_parser("export", help="Lossless export .par to JSON")
    p_exp.add_argument("par_file", type=Path)
    p_exp.add_argument("-o", "--out", type=Path, required=True)
    p_exp.add_argument("--annotate", action="store_true", help="Add _name/_idx hints from par_schema.json")
    p_exp.set_defaults(func=cmd_export)

    p_imp = sub.add_parser("import", help="Compile JSON back to binary .par")
    p_imp.add_argument("json_file", type=Path)
    p_imp.add_argument("-o", "--out", type=Path, required=True)
    p_imp.set_defaults(func=cmd_import)

    p_ver = sub.add_parser("verify", help="Byte-for-byte + SHA256 comparison of two .par files")
    p_ver.add_argument("orig", type=Path)
    p_ver.add_argument("rebuilt", type=Path)
    p_ver.set_defaults(func=cmd_verify)

    args = ap.parse_args()
    return args.func(args)


if __name__ == "__main__":
    raise SystemExit(main())
