#!/usr/bin/env python3
"""
Narzędzie CLI do obsługi archiwów .wd gry Frontline Attack: War Over Europe (silnik Reality Pump).
Podkomendy: list, extract, pack, verify.
Otwiera oryginalne archiwa wyłącznie w trybie tylko do odczytu ('rb').
"""

import argparse
import collections
import datetime
import hashlib
import json
import os
import struct
import sys
import uuid
import zlib


FILETIME_EPOCH = datetime.datetime(1601, 1, 1, tzinfo=datetime.timezone.utc)
MAGIC_24 = b"\xff\xa1\xd0"
ARCHIVE_TAG_V2 = b"WD\x00\x02"

FLAG_ZLIB = 0x01
FLAG_HAS_DESC = 0x08
FLAG_HAS_U32 = 0x10
FLAG_HAS_GUID = 0x20
FLAG_REDIRECT = 0x40


def filetime_to_str(ft: int) -> str:
    if ft == 0:
        return "0"
    try:
        dt = FILETIME_EPOCH + datetime.timedelta(microseconds=ft // 10)
        return dt.strftime("%Y-%m-%dT%H:%M:%SZ")
    except Exception:
        return f"invalid({ft})"


def sha256_hex(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def parse_header(f) -> tuple[dict, int]:
    f.seek(0)
    chunk = f.read(256)
    if not chunk:
        raise ValueError("Pusty plik")

    if chunk.startswith(b"\x78"):
        d = zlib.decompressobj()
        try:
            hdr = d.decompress(chunk)
        except zlib.error as e:
            raise ValueError(f"Błąd dekompresji nagłówka zlib: {e}") from e
        if not d.eof:
            raise ValueError("Strumień nagłówka zlib przekracza 256 bajtów")
        packed_len = len(chunk) - len(d.unused_data)
    elif chunk[:3] == MAGIC_24:
        hdr = chunk[:24]
        packed_len = 24
    else:
        raise ValueError(f"To nie jest archiwum WD (początek: {chunk[:16].hex(' ')})")

    if len(hdr) < 24 or hdr[:3] != MAGIC_24 or hdr[4:8] != ARCHIVE_TAG_V2:
        raise ValueError(f"Nieprawidłowy nagłówek WD: {hdr[:24].hex(' ')}")

    hdr_flags = hdr[3]
    version_hex = hdr[6:8].hex()
    archive_guid = str(uuid.UUID(bytes_le=hdr[8:24]))
    return {
        "header_flags": hdr_flags,
        "version_hex": version_hex,
        "archive_guid": archive_guid,
        "header_packed_len": packed_len,
        "header_raw_len": len(hdr),
    }, packed_len


def parse_directory(f, file_size: int, header_flags: int) -> tuple[dict, list[dict]]:
    if file_size < 4:
        raise ValueError("Plik mniejszy niż 4 bajty")
    f.seek(file_size - 4)
    footer = struct.unpack("<I", f.read(4))[0]
    if footer < 4 or footer > file_size:
        raise ValueError(f"Nieprawidłowy footer={footer} dla rozmiaru={file_size}")

    dir_offset = file_size - footer
    f.seek(dir_offset)
    packed_dir = f.read(footer - 4)
    if header_flags & FLAG_ZLIB:
        raw_dir = zlib.decompress(packed_dir)
    else:
        raw_dir = packed_dir

    if len(raw_dir) < 10:
        raise ValueError("Zbyt krótki katalog")

    pos = 0
    filetime, count = struct.unpack_from("<QH", raw_dir, pos)
    pos += 10

    entries = []
    for _ in range(count):
        if pos >= len(raw_dir):
            raise ValueError("Nieoczekiwany koniec katalogu przed nazwą wpisu")
        nlen = raw_dir[pos]
        pos += 1
        name = raw_dir[pos : pos + nlen].decode("cp1250", errors="strict")
        pos += nlen
        flags = raw_dir[pos]
        pos += 1
        offset, packed_size, unpacked_size = struct.unpack_from("<III", raw_dir, pos)
        pos += 12

        desc = None
        u32_val = None
        guid = None
        redirect = None

        if flags & FLAG_HAS_DESC:
            dlen = raw_dir[pos]
            pos += 1
            desc = raw_dir[pos : pos + dlen].decode("cp1250", errors="strict")
            pos += dlen
        if flags & FLAG_HAS_U32:
            u32_val = struct.unpack_from("<I", raw_dir, pos)[0]
            pos += 4
        if flags & FLAG_HAS_GUID:
            guid = str(uuid.UUID(bytes_le=raw_dir[pos : pos + 16]))
            pos += 16
        if flags & FLAG_REDIRECT:
            tlen = raw_dir[pos]
            pos += 1
            redirect = raw_dir[pos : pos + tlen].decode("cp1250", errors="strict")
            pos += tlen

        entries.append({
            "name": name,
            "flags": flags,
            "offset": offset,
            "packed": packed_size,
            "unpacked": unpacked_size,
            "desc": desc,
            "u32": u32_val,
            "guid": guid,
            "redirect": redirect,
        })

    tail = len(raw_dir) - pos
    dir_meta = {
        "dir_offset": dir_offset,
        "footer": footer,
        "raw_dir_len": len(raw_dir),
        "filetime": filetime,
        "filetime_utc": filetime_to_str(filetime),
        "count": count,
        "unparsed_tail": tail,
    }
    return dir_meta, entries


def validate_layout(entries: list[dict], hdr_packed_len: int, dir_offset: int, tail: int) -> tuple[bool, list[str]]:
    issues = []
    if tail != 0:
        issues.append(f"unparsed_tail={tail} B")
    if not entries:
        if hdr_packed_len != dir_offset:
            issues.append(f"puste archiwum: hdr_end={hdr_packed_len} != dir_offset={dir_offset}")
        return len(issues) == 0, issues

    by_off = sorted(entries, key=lambda e: e["offset"])
    if by_off[0]["offset"] != hdr_packed_len:
        issues.append(f"pierwszy offset {by_off[0]['offset']} != header_packed_len {hdr_packed_len}")
    for i in range(len(by_off) - 1):
        end = by_off[i]["offset"] + by_off[i]["packed"]
        if end != by_off[i + 1]["offset"]:
            issues.append(f"luka/kolizja po {by_off[i]['name']}: end={end} != next={by_off[i+1]['offset']}")
    last_end = by_off[-1]["offset"] + by_off[-1]["packed"]
    if last_end != dir_offset:
        issues.append(f"last_end {last_end} != dir_offset {dir_offset}")
    return len(issues) == 0, issues


def read_entry_bytes(f, entry: dict) -> bytes:
    if entry["packed"] == 0 and entry["unpacked"] == 0:
        return b""
    f.seek(entry["offset"])
    raw = f.read(entry["packed"])
    if len(raw) != entry["packed"]:
        raise IOError(f"Niepełny odczyt wpisu {entry['name']}: {len(raw)} != {entry['packed']}")
    if entry["flags"] & FLAG_ZLIB:
        data = zlib.decompress(raw)
    else:
        data = raw
    if len(data) != entry["unpacked"]:
        raise ValueError(f"Niezgodny rozmiar po dekompresji {entry['name']}: {len(data)} != {entry['unpacked']}")
    return data


def read_archive(path: str) -> tuple[dict, dict, list[dict], bool, list[str]]:
    size = os.path.getsize(path)
    with open(path, "rb") as f:
        hdr, hdr_packed_len = parse_header(f)
        dir_meta, entries = parse_directory(f, size, hdr["header_flags"])
    ok, issues = validate_layout(entries, hdr_packed_len, dir_meta["dir_offset"], dir_meta["unparsed_tail"])
    hdr["file_size"] = size
    return hdr, dir_meta, entries, ok, issues


def safe_rel_path(out_dir: str, entry_name: str) -> tuple[str, str]:
    rel_norm = entry_name.replace("\\", "/").lstrip("/")
    if not rel_norm:
        raise ValueError(f"Pusta ścieżka wpisu: {entry_name!r}")
    parts = rel_norm.split("/")
    if any(p in ("", ".", "..") for p in parts) or (len(parts[0]) >= 2 and parts[0][1] == ":"):
        raise ValueError(f"Niebezpieczna ścieżka wpisu: {entry_name!r}")
    out_root = os.path.abspath(out_dir)
    dest = os.path.abspath(os.path.join(out_root, *parts))
    if os.path.commonpath([out_root, dest]) != out_root:
        raise ValueError(f"Path traversal zablokowany dla: {entry_name!r}")
    return dest, "/".join(parts)


def cmd_list(args) -> int:
    hdr, dir_meta, entries, ok, issues = read_archive(args.archive)
    print(f"Archive      : {os.path.basename(args.archive)} ({hdr['file_size']} B)")
    print(f"Header       : flags=0x{hdr['header_flags']:02X}, version=0x{hdr['version_hex']}, packed={hdr['header_packed_len']} B, GUID={hdr['archive_guid']}")
    print(f"Directory    : offset={dir_meta['dir_offset']} (0x{dir_meta['dir_offset']:X}), footer={dir_meta['footer']}, raw={dir_meta['raw_dir_len']} B, tail={dir_meta['unparsed_tail']} B")
    print(f"Timestamp    : {dir_meta['filetime']} ({dir_meta['filetime_utc']})")
    print(f"Entries      : {dir_meta['count']} | Layout validation: {'OK' if ok else 'FAIL: ' + '; '.join(issues)}")
    flags_hist = collections.Counter(e["flags"] for e in entries)
    print("Flags hist   :", ", ".join(f"0x{k:02X}:{v}" for k, v in sorted(flags_hist.items())))
    print()
    print(f"{'OFFSET':>10} {'PACKED':>9} {'UNPACKED':>9} {'FLG':>4}  NAME [EXTRA]")
    for e in entries:
        extra = []
        if e["desc"] is not None:
            extra.append(f"desc={e['desc']}")
        if e["u32"] is not None:
            extra.append(f"u32=0x{e['u32']:08X}")
        if e["guid"] is not None:
            extra.append(f"guid={e['guid']}")
        if e["redirect"] is not None:
            extra.append(f"redirect={e['redirect']}")
        es = (" | " + ", ".join(extra)) if extra else ""
        print(f"{e['offset']:10d} {e['packed']:9d} {e['unpacked']:9d} 0x{e['flags']:02X}  {e['name']}{es}")
    return 0 if ok else 1


def cmd_extract(args) -> int:
    hdr, dir_meta, entries, ok, issues = read_archive(args.archive)
    if not ok:
        print(f"[WARN] Walidacja archiwum wykazała problemy: {issues}", file=sys.stderr)

    os.makedirs(args.out, exist_ok=True)
    manifest_entries = []

    with open(args.archive, "rb") as f:
        for e in entries:
            data = read_entry_bytes(f, e)
            has_file = not ((e["flags"] & FLAG_REDIRECT) and e["unpacked"] == 0 and e["packed"] == 0)
            rel_file = None
            if has_file:
                dest, rel_file = safe_rel_path(args.out, e["name"])
                os.makedirs(os.path.dirname(dest), exist_ok=True)
                with open(dest, "wb") as wf:
                    wf.write(data)
            manifest_entries.append({
                "name": e["name"],
                "file": rel_file,
                "flags": e["flags"],
                "flags_hex": f"0x{e['flags']:02X}",
                "orig_offset": e["offset"],
                "orig_packed": e["packed"],
                "orig_unpacked": e["unpacked"],
                "sha256": sha256_hex(data),
                "desc": e["desc"],
                "u32": e["u32"],
                "guid": e["guid"],
                "redirect": e["redirect"],
            })

    manifest = {
        "format": "RealityPump-WD",
        "source_archive": os.path.basename(args.archive),
        "header_flags": hdr["header_flags"],
        "header_flags_hex": f"0x{hdr['header_flags']:02X}",
        "version_hex": hdr["version_hex"],
        "archive_guid": hdr["archive_guid"],
        "filetime": dir_meta["filetime"],
        "filetime_utc": dir_meta["filetime_utc"],
        "zlib_level": 6,
        "entries": manifest_entries,
    }
    manifest_path = args.manifest or os.path.join(args.out, "wd_manifest.json")
    os.makedirs(os.path.dirname(os.path.abspath(manifest_path)), exist_ok=True)
    with open(manifest_path, "w", encoding="utf-8") as mf:
        json.dump(manifest, mf, indent=2, ensure_ascii=False)

    print(f"[EXTRACT] {os.path.basename(args.archive)} -> {args.out} ({len(manifest_entries)} entries, manifest: {manifest_path})")
    return 0


def cmd_pack(args) -> int:
    manifest_path = args.manifest or os.path.join(args.indir, "wd_manifest.json")
    with open(manifest_path, "r", encoding="utf-8") as mf:
        manifest = json.load(mf)

    header_flags = int(manifest["header_flags"])
    version_bytes = bytes.fromhex(manifest["version_hex"])
    if len(version_bytes) != 2:
        raise ValueError(f"Nieprawidłowa wersja: {manifest['version_hex']}")
    archive_guid_bytes = uuid.UUID(manifest["archive_guid"]).bytes_le
    filetime = int(manifest["filetime"])
    level = args.level if args.level is not None else int(manifest.get("zlib_level", 6))

    raw_hdr = MAGIC_24 + bytes([header_flags]) + b"WD" + version_bytes + archive_guid_bytes
    assert len(raw_hdr) == 24
    packed_hdr = zlib.compress(raw_hdr, level) if (header_flags & FLAG_ZLIB) else raw_hdr

    out_dir = os.path.dirname(os.path.abspath(args.out))
    if out_dir:
        os.makedirs(out_dir, exist_ok=True)

    packed_records = []
    cur_offset = len(packed_hdr)

    with open(args.out, "wb") as wf:
        wf.write(packed_hdr)

        for item in manifest["entries"]:
            flags = int(item["flags"])
            if item.get("file") is None:
                data = b""
            else:
                src_path = os.path.abspath(os.path.join(args.indir, *item["file"].split("/")))
                if os.path.commonpath([os.path.abspath(args.indir), src_path]) != os.path.abspath(args.indir):
                    raise ValueError(f"Niebezpieczna ścieżka pliku w manifeście: {item['file']}")
                with open(src_path, "rb") as rf:
                    data = rf.read()

            unpacked_size = len(data)
            if (flags & FLAG_REDIRECT) and unpacked_size == 0 and int(item.get("orig_packed", 0)) == 0:
                blob = b""
            elif flags & FLAG_ZLIB:
                blob = zlib.compress(data, level)
            else:
                blob = data

            packed_size = len(blob)
            wf.write(blob)

            packed_records.append({
                "name": item["name"],
                "flags": flags,
                "offset": cur_offset,
                "packed": packed_size,
                "unpacked": unpacked_size,
                "desc": item.get("desc"),
                "u32": item.get("u32"),
                "guid": item.get("guid"),
                "redirect": item.get("redirect"),
            })
            cur_offset += packed_size

        dir_buf = bytearray()
        dir_buf += struct.pack("<QH", filetime, len(packed_records))
        for rec in packed_records:
            name_b = rec["name"].encode("cp1250", errors="strict")
            if len(name_b) > 255:
                raise ValueError(f"Nazwa dłuższa niż 255 B: {rec['name']}")
            dir_buf.append(len(name_b))
            dir_buf += name_b
            dir_buf.append(rec["flags"])
            dir_buf += struct.pack("<III", rec["offset"], rec["packed"], rec["unpacked"])

            if rec["flags"] & FLAG_HAS_DESC:
                desc_b = (rec["desc"] or "").encode("cp1250", errors="strict")
                dir_buf.append(len(desc_b))
                dir_buf += desc_b
            if rec["flags"] & FLAG_HAS_U32:
                dir_buf += struct.pack("<I", int(rec["u32"]))
            if rec["flags"] & FLAG_HAS_GUID:
                dir_buf += uuid.UUID(rec["guid"]).bytes_le
            if rec["flags"] & FLAG_REDIRECT:
                red_b = (rec["redirect"] or "").encode("cp1250", errors="strict")
                dir_buf.append(len(red_b))
                dir_buf += red_b

        packed_dir = zlib.compress(bytes(dir_buf), level) if (header_flags & FLAG_ZLIB) else bytes(dir_buf)
        footer = len(packed_dir) + 4
        wf.write(packed_dir)
        wf.write(struct.pack("<I", footer))

    total_size = os.path.getsize(args.out)
    print(f"[PACK] {len(packed_records)} entries -> {args.out} ({total_size} B, zlib_level={level})")
    return 0


def cmd_verify(args) -> int:
    hdr1, dir1, ent1, ok1, iss1 = read_archive(args.orig)
    hdr2, dir2, ent2, ok2, iss2 = read_archive(args.repacked)

    errs = []
    if not ok1:
        errs.append(f"orig layout invalid: {iss1}")
    if not ok2:
        errs.append(f"repacked layout invalid: {iss2}")

    for k in ("header_flags", "version_hex", "archive_guid"):
        if hdr1[k] != hdr2[k]:
            errs.append(f"header mismatch {k}: {hdr1[k]} != {hdr2[k]}")

    for k in ("filetime", "count"):
        if dir1[k] != dir2[k]:
            errs.append(f"directory mismatch {k}: {dir1[k]} != {dir2[k]}")

    if len(ent1) == len(ent2):
        with open(args.orig, "rb") as f1, open(args.repacked, "rb") as f2:
            for idx, (e1, e2) in enumerate(zip(ent1, ent2)):
                for fld in ("name", "flags", "unpacked", "desc", "u32", "guid", "redirect"):
                    if e1[fld] != e2[fld]:
                        errs.append(f"entry[{idx}] {e1['name']} field {fld}: {e1[fld]!r} != {e2[fld]!r}")
                b1 = read_entry_bytes(f1, e1)
                b2 = read_entry_bytes(f2, e2)
                if b1 != b2:
                    errs.append(f"entry[{idx}] {e1['name']} decompressed payload mismatch ({sha256_hex(b1)} != {sha256_hex(b2)})")

    if errs:
        print(f"[FAIL] {os.path.basename(args.orig)} vs {os.path.basename(args.repacked)}:")
        for er in errs[:20]:
            print(f"  - {er}")
        return 1

    print(
        f"[PASS] {os.path.basename(args.orig)} ({hdr1['file_size']} B) == {os.path.basename(args.repacked)} ({hdr2['file_size']} B) "
        f"| entries={len(ent1)}, GUID={hdr1['archive_guid']}, FILETIME={dir1['filetime']}, payload 100% identical"
    )
    return 0


def build_parser() -> argparse.ArgumentParser:
    ap = argparse.ArgumentParser(description="Narzędzie do archiwów .wd gry Frontline Attack (list / extract / pack / verify)")
    sub = ap.add_subparsers(dest="cmd", required=True)

    p_list = sub.add_parser("list", help="Wypisz zawartość i nagłówek archiwum .wd")
    p_list.add_argument("archive", help="Ścieżka do pliku .wd")
    p_list.set_defaults(func=cmd_list)

    p_ext = sub.add_parser("extract", help="Rozpakuj archiwum .wd do katalogu wraz z manifestem JSON")
    p_ext.add_argument("archive", help="Ścieżka do pliku .wd")
    p_ext.add_argument("-o", "--out", required=True, help="Katalog docelowy")
    p_ext.add_argument("--manifest", help="Opcjonalna ścieżka do pliku manifestu JSON")
    p_ext.set_defaults(func=cmd_extract)

    p_pack = sub.add_parser("pack", help="Złóż archiwum .wd z katalogu i manifestu JSON")
    p_pack.add_argument("indir", help="Katalog z wypakowanymi plikami i wd_manifest.json")
    p_pack.add_argument("-o", "--out", required=True, help="Docelowy plik .wd")
    p_pack.add_argument("--manifest", help="Opcjonalna ścieżka do manifestu JSON")
    p_pack.add_argument("--level", type=int, default=None, help="Poziom kompresji zlib (0-9, domyślnie z manifestu/6)")
    p_pack.set_defaults(func=cmd_pack)

    p_ver = sub.add_parser("verify", help="Porównaj oryginalne i przepakowane archiwum .wd (metadane + bajty po dekompresji)")
    p_ver.add_argument("orig", help="Oryginalne archiwum .wd (kopia)")
    p_ver.add_argument("repacked", help="Przepakowane archiwum .wd")
    p_ver.set_defaults(func=cmd_verify)

    return ap


def main() -> int:
    ap = build_parser()
    args = ap.parse_args()
    return args.func(args)


if __name__ == "__main__":
    sys.exit(main())
