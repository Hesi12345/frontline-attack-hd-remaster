#!/usr/bin/env python3
"""
lantool.py — Narzedzie CLI do bezstratnej obslugi plikow lokalizacyjnych .lan
gry Frontline Attack: War Over Europe (FA.ex2: 0x006B8A50 / 0x006B8D20).

Podkomendy:
  export <in.lan> -o <out.json>
  import <in.json> -o <out.lan>
  verify <orig.lan> <rebuilt.lan>
"""

from __future__ import annotations

import argparse
import hashlib
import json
import pathlib
import struct
from typing import Any, Dict, List


LAN_MAGIC = b"LAN\x00"


def sha256_file(path: pathlib.Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        while True:
            chunk = f.read(65536)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()


def parse_lan(path: pathlib.Path) -> Dict[str, Any]:
    data = path.read_bytes()
    if len(data) < 12 or data[:4] != LAN_MAGIC:
        raise ValueError(f"To nie jest plik .lan (magic={data[:4]!r})")

    version, count = struct.unpack_from("<II", data, 4)
    pos = 12
    entries: List[Dict[str, Any]] = []

    for idx in range(count):
        if pos + 4 > len(data):
            raise ValueError(f"Nieoczekiwany EOF przed dlugoscia klucza #{idx}")
        key_len = struct.unpack_from("<I", data, pos)[0]
        pos += 4
        if pos + key_len + 4 > len(data):
            raise ValueError(f"Nieoczekiwany EOF w kluczu #{idx}")
        key_bytes = data[pos : pos + key_len]
        pos += key_len

        val_chars = struct.unpack_from("<I", data, pos)[0]
        pos += 4
        val_byte_len = val_chars * 2
        if pos + val_byte_len > len(data):
            raise ValueError(f"Nieoczekiwany EOF w wartosci #{idx}")
        val_bytes = data[pos : pos + val_byte_len]
        pos += val_byte_len

        try:
            key_str = key_bytes.decode("cp1250", errors="strict")
            key_encoding = "cp1250"
        except UnicodeDecodeError:
            key_str = key_bytes.decode("latin1")
            key_encoding = "latin1"

        val_str = val_bytes.decode("utf-16-le", errors="surrogatepass")
        item: Dict[str, Any] = {"key": key_str, "value": val_str}
        if key_encoding != "cp1250":
            item["key_encoding"] = key_encoding
        entries.append(item)

    if pos != len(data):
        raise ValueError(f"Nieprzeczytane bajty na koncu {path.name}: pos={pos} != size={len(data)}")

    return {
        "format": "LAN0",
        "source_file": str(path.name),
        "version": version,
        "count": count,
        "entries": entries,
    }


def build_lan(payload: Dict[str, Any]) -> bytes:
    version = int(payload["version"])
    entries = payload["entries"]
    out = [LAN_MAGIC, struct.pack("<II", version, len(entries))]

    for item in entries:
        key_enc = item.get("key_encoding", "cp1250")
        key_bytes = str(item["key"]).encode(key_enc, errors="strict")
        val_bytes = str(item["value"]).encode("utf-16-le", errors="surrogatepass")
        if len(val_bytes) % 2 != 0:
            raise ValueError(f"Nieparzysta dlugosc UTF-16LE dla klucza {item['key']!r}")
        out.append(struct.pack("<I", len(key_bytes)))
        out.append(key_bytes)
        out.append(struct.pack("<I", len(val_bytes) // 2))
        out.append(val_bytes)

    return b"".join(out)


def cmd_export(args: argparse.Namespace) -> int:
    parsed = parse_lan(args.lan_file)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(parsed, indent=2, ensure_ascii=False), encoding="utf-8", errors="surrogatepass")
    print(
        f"Wyeksportowano {parsed['count']} wpisow (ver={parsed['version']}) "
        f"z {args.lan_file.name} -> {args.output}"
    )
    return 0


def cmd_import(args: argparse.Namespace) -> int:
    payload = json.loads(args.json_file.read_text(encoding="utf-8", errors="surrogatepass"))
    raw = build_lan(payload)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_bytes(raw)
    print(
        f"Skompilowano {len(payload['entries'])} wpisow (ver={payload['version']}, {len(raw)} B) "
        f"-> {args.output}"
    )
    return 0


def cmd_verify(args: argparse.Namespace) -> int:
    orig_bytes = args.orig.read_bytes()
    rebuilt_bytes = args.rebuilt.read_bytes()
    h1 = sha256_file(args.orig)
    h2 = sha256_file(args.rebuilt)
    print(f"orig   : {args.orig} ({len(orig_bytes)} B) sha256={h1}")
    print(f"rebuilt: {args.rebuilt} ({len(rebuilt_bytes)} B) sha256={h2}")
    if h1 == h2 and len(orig_bytes) == len(rebuilt_bytes):
        print("SHA256 MATCH")
        return 0
    min_len = min(len(orig_bytes), len(rebuilt_bytes))
    diff_off = next((i for i in range(min_len) if orig_bytes[i] != rebuilt_bytes[i]), min_len)
    print(f"MISMATCH! First difference at offset 0x{diff_off:X} ({diff_off})")
    return 1


def main() -> int:
    parser = argparse.ArgumentParser(description="Narzedzie CLI do plikow lokalizacyjnych .lan (Frontline Attack)")
    sub = parser.add_subparsers(dest="cmd", required=True)

    p_exp = sub.add_parser("export", help="Eksportuje .lan do bezstratnego JSON")
    p_exp.add_argument("lan_file", type=pathlib.Path)
    p_exp.add_argument("-o", "--output", type=pathlib.Path, required=True)
    p_exp.set_defaults(func=cmd_export)

    p_imp = sub.add_parser("import", help="Kompiluje JSON z powrotem do binarnego .lan")
    p_imp.add_argument("json_file", type=pathlib.Path)
    p_imp.add_argument("-o", "--output", type=pathlib.Path, required=True)
    p_imp.set_defaults(func=cmd_import)

    p_ver = sub.add_parser("verify", help="Porownuje bajt po bajcie (SHA256) dwa pliki .lan")
    p_ver.add_argument("orig", type=pathlib.Path)
    p_ver.add_argument("rebuilt", type=pathlib.Path)
    p_ver.set_defaults(func=cmd_verify)

    args = parser.parse_args()
    return args.func(args)


if __name__ == "__main__":
    raise SystemExit(main())
