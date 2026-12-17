import argparse
import collections
import datetime
import glob
import os
import struct
import sys
import uuid
import zlib


FILETIME_EPOCH = datetime.datetime(1601, 1, 1, tzinfo=datetime.timezone.utc)
TEXT_ALLOWED = set(range(32, 256)) | {9, 10, 13}


def filetime_to_str(ft):
    if ft == 0:
        return "0"
    try:
        dt = FILETIME_EPOCH + datetime.timedelta(microseconds=ft // 10)
        return dt.strftime("%Y-%m-%d %H:%M:%S UTC")
    except Exception:
        return f"invalid({ft})"


def classify_bytes(data):
    if not data:
        return "TEXT", "empty"
    sample = data[:4096]
    is_text = (0 not in sample) and (sum(1 for b in sample if b in TEXT_ALLOWED) / len(sample) >= 0.97)
    kind = "TEXT" if is_text else "BINARY"
    head = data[:4]
    hex_m = head.hex()
    asc_m = "".join(chr(b) if 32 <= b <= 126 else "." for b in head)
    return kind, f"{hex_m}({asc_m})"


def read_header(f):
    f.seek(0)
    chunk = f.read(256)
    if not chunk.startswith(b"\x78"):
        return None, f"not a WD archive (first bytes: {chunk[:16].hex(' ')})"
    d = zlib.decompressobj()
    try:
        hdr = d.decompress(chunk)
    except zlib.error as e:
        return None, f"not a WD archive (zlib header error: {e}; first bytes: {chunk[:16].hex(' ')})"
    if not d.eof:
        return None, "header zlib stream exceeded 256 bytes"
    packed_len = len(chunk) - len(d.unused_data)
    if len(hdr) < 24 or hdr[:6] != b"\xff\xa1\xd0\x31WD":
        return None, f"not a WD archive (unpacked header: {hdr[:16].hex(' ')})"
    ver = hdr[6:8]
    guid = uuid.UUID(bytes_le=hdr[8:24])
    return {
        "packed_len": packed_len,
        "version_hex": ver.hex(),
        "guid": str(guid),
        "raw_len": len(hdr),
    }, None


def read_directory(f, file_size):
    if file_size < 4:
        raise ValueError("file smaller than 4 bytes")
    f.seek(file_size - 4)
    footer = struct.unpack("<I", f.read(4))[0]
    if footer < 4 or footer > file_size:
        raise ValueError(f"invalid footer={footer} for size={file_size}")
    dstart = file_size - footer
    f.seek(dstart)
    packed_dir = f.read(footer - 4)
    raw_dir = zlib.decompress(packed_dir)
    return dstart, footer, raw_dir


def parse_directory(raw):
    pos = 0
    if len(raw) < 10:
        raise ValueError("directory too short")
    ft, count = struct.unpack_from("<QH", raw, pos)
    pos += 10
    entries = []
    for _ in range(count):
        if pos >= len(raw):
            raise ValueError("unexpected end of directory before name")
        nlen = raw[pos]
        pos += 1
        name = raw[pos : pos + nlen].decode("cp1250", errors="replace")
        pos += nlen
        flags = raw[pos]
        pos += 1
        offset, packed, unpacked = struct.unpack_from("<III", raw, pos)
        pos += 12
        desc = ""
        u32_val = None
        guid = ""
        if flags & 0x08:
            dlen = raw[pos]
            pos += 1
            desc = raw[pos : pos + dlen].decode("cp1250", errors="replace")
            pos += dlen
        if flags & 0x10:
            u32_val = struct.unpack_from("<I", raw, pos)[0]
            pos += 4
        if flags & 0x20:
            guid = str(uuid.UUID(bytes_le=raw[pos : pos + 16]))
            pos += 16
        entries.append({
            "name": name,
            "flags": flags,
            "offset": offset,
            "packed": packed,
            "unpacked": unpacked,
            "desc": desc,
            "u32": u32_val,
            "guid": guid,
        })
    tail = len(raw) - pos
    return ft, count, entries, tail


def validate_entries(entries, hdr_packed_len, dstart):
    if not entries:
        return hdr_packed_len == dstart, []
    s = sorted(entries, key=lambda e: e["offset"])
    issues = []
    if s[0]["offset"] != hdr_packed_len:
        issues.append(f"first offset {s[0]['offset']} != header_packed_len {hdr_packed_len}")
    for i in range(len(s) - 1):
        end = s[i]["offset"] + s[i]["packed"]
        if end != s[i + 1]["offset"]:
            issues.append(f"gap/overlap after {s[i]['name']}: end={end} != next={s[i+1]['offset']}")
    last_end = s[-1]["offset"] + s[-1]["packed"]
    if last_end != dstart:
        issues.append(f"last_end {last_end} != dstart {dstart}")
    return len(issues) == 0, issues


def inspect_archive(path, list_only=False, extract_dir=None, force=False, out_dir=None):
    size = os.path.getsize(path)
    base = os.path.basename(path)
    stem = os.path.splitext(base)[0]
    with open(path, "rb") as f:
        hdr, err = read_header(f)
        if err:
            print(f"[SKIP] {base} ({size} B): {err}")
            return
        dstart, footer, raw_dir = read_directory(f, size)
        ft, count, entries, tail = parse_directory(raw_dir)
        ok, issues = validate_entries(entries, hdr["packed_len"], dstart)

        flags_hist = collections.Counter(e["flags"] for e in entries)
        ext_stats = collections.defaultdict(lambda: [0, 0, 0])  # total, text, bin

        do_extract = extract_dir is not None
        if do_extract and size > 10 * 1024 * 1024 and not force:
            print(f"[WARN] {base}: size {size} B > 10 MB; skipping extraction without --force")
            do_extract = False

        extract_root = os.path.abspath(os.path.join(extract_dir, stem)) if do_extract else None

        rows = []
        for e in entries:
            ext = os.path.splitext(e["name"])[1].lower() or "(none)"
            ext_stats[ext][0] += 1
            ftype = "-"
            magic = "-"
            note = ""
            if not list_only or do_extract:
                f.seek(e["offset"])
                pdata = f.read(e["packed"])
                try:
                    udata = zlib.decompress(pdata)
                except zlib.error as ze:
                    if e["packed"] == e["unpacked"]:
                        udata = pdata
                        note = "raw"
                    else:
                        udata = b""
                        note = f"zlib-err:{ze}"
                if udata and len(udata) != e["unpacked"]:
                    note += f" len({len(udata)}!={e['unpacked']})"
                if udata:
                    ftype, magic = classify_bytes(udata)
                    if ftype == "TEXT":
                        ext_stats[ext][1] += 1
                    else:
                        ext_stats[ext][2] += 1
                    if do_extract:
                        rel = e["name"].replace("\\", os.sep)
                        if os.path.isabs(rel) or ".." in rel.split(os.sep):
                            raise ValueError(f"unsafe path in archive: {e['name']}")
                        dest = os.path.abspath(os.path.join(extract_root, rel))
                        if os.path.commonpath([extract_root, dest]) != extract_root:
                            raise ValueError(f"path traversal blocked: {e['name']}")
                        os.makedirs(os.path.dirname(dest), exist_ok=True)
                        with open(dest, "wb") as out_f:
                            out_f.write(udata)
            rows.append((e, ftype, magic, note))

    lines = [
        f"# Archive: {base} (size={size} B)",
        f"# Magic: FF A1 D0 31 57 44 ('WD') | Version bytes: {hdr['version_hex']} | Header packed: {hdr['packed_len']} B | Header raw: {hdr['raw_len']} B",
        f"# Archive GUID: {hdr['guid']}",
        f"# Directory offset: {dstart} (0x{dstart:X}) | Footer: {footer} | Raw dir size: {len(raw_dir)} B",
        f"# Timestamp (FILETIME): {ft} ({filetime_to_str(ft)})",
        f"# Entries: {count} | Unparsed dir tail: {tail} B",
        f"# Offset validation: {'OK' if ok else 'FAIL: ' + '; '.join(issues)}",
        "# Flags histogram: " + ", ".join(f"0x{k:02X}:{v}" for k, v in sorted(flags_hist.items())),
        "# Extensions (count | TEXT | BINARY):",
    ]
    for ext, (tot, tx, bn) in sorted(ext_stats.items()):
        lines.append(f"#   {ext:<10} total={tot:<5} text={tx:<5} bin={bn}")
    lines.append("")
    lines.append(f"{'OFFSET':>10} {'PACKED':>9} {'UNPACKED':>9} {'FLG':>4} {'TYPE':<6} {'MAGIC':<16} {'NAME'} [EXTRA]")
    for e, ftype, magic, note in rows:
        extra = []
        if e["desc"]:
            extra.append(f"desc={e['desc']}")
        if e["u32"] is not None:
            extra.append(f"u32=0x{e['u32']:08X}")
        if e["guid"]:
            extra.append(f"guid={e['guid']}")
        if note:
            extra.append(note.strip())
        extra_s = (" | " + ", ".join(extra)) if extra else ""
        lines.append(
            f"{e['offset']:10d} {e['packed']:9d} {e['unpacked']:9d} 0x{e['flags']:02X} {ftype:<6} {magic:<16} {e['name']}{extra_s}"
        )

    if out_dir:
        os.makedirs(out_dir, exist_ok=True)
        out_path = os.path.join(out_dir, f"{base}.txt")
        with open(out_path, "w", encoding="utf-8") as wf:
            wf.write("\n".join(lines) + "\n")

    ext_summary = ", ".join(f"{ext}:{v[0]}" for ext, v in sorted(ext_stats.items()))
    flags_summary = ", ".join(f"0x{k:02X}:{v}" for k, v in sorted(flags_hist.items()))
    print(f"[WD] {base}: size={size} B, entries={count}, valid={'OK' if ok else 'FAIL'}, tail={tail} B")
    print(f"     GUID={hdr['guid']}, ver={hdr['version_hex']}, time={filetime_to_str(ft)}")
    print(f"     flags=[{flags_summary}] | exts=[{ext_summary}]")
    if not ok:
        print(f"     VALIDATION ISSUES: {issues}")


def main():
    ap = argparse.ArgumentParser(description="Read-only inspector/extractor for Frontline Attack .wd archives")
    ap.add_argument("patterns", nargs="+", help="File paths or glob patterns")
    ap.add_argument("--list-only", action="store_true", help="Parse header and directory only")
    ap.add_argument("--extract", metavar="DIR", help="Extract entries into DIR/<stem>/...")
    ap.add_argument("--force", action="store_true", help="Allow extracting archives > 10 MB")
    ap.add_argument("--out", metavar="LISTDIR", help="Write detailed listing files per archive")
    args = ap.parse_args()

    files = []
    for pat in args.patterns:
        matched = sorted(glob.glob(pat))
        if not matched:
            print(f"[WARN] pattern matched nothing: {pat}", file=sys.stderr)
        files.extend(matched)

    for p in files:
        if os.path.isfile(p):
            inspect_archive(p, list_only=args.list_only, extract_dir=args.extract, force=args.force, out_dir=args.out)


if __name__ == "__main__":
    main()
