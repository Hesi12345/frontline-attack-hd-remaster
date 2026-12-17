#!/usr/bin/env python3
"""
audiotool.py — Narzedzie CLI do modowania zasobow audio Frontline Attack (FA.ex2):
  - export-wpk / import-wpk / verify-wpk : bezstratna konwersja .wpk (Sounds.wd) <-> JSON
  - to-mp2 / from-mp2 / verify-tws       : konwersja .tws <-> MPEG-1 Layer II (.mp2)
                                           z walidacja 44100 Hz Stereo 160 kbps i ogonem 0x00
"""

from __future__ import annotations

import argparse
import base64
import hashlib
import json
import struct
import sys
from pathlib import Path
from typing import Any

AUDIOTOOL_DIR = Path(__file__).resolve().parent
if str(AUDIOTOOL_DIR) not in sys.path:
    sys.path.insert(0, str(AUDIOTOOL_DIR))

import inspect_audio  # noqa: E402


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest().upper()


def decode_wpk_lossless(raw: bytes) -> dict[str, Any]:
    parsed = inspect_audio.parse_wpk(raw)
    tail_offset = 20 + parsed["parsed_payload"]
    trailing = raw[tail_offset:]

    doc: dict[str, Any] = {
        "format": "FA_WPK_JSON_V1",
        "source_size": len(raw),
        "source_sha256": sha256_bytes(raw),
        "version": parsed["version"],
        "cnt1": parsed["cnt1"],
        "cnt2": parsed["cnt2"],
        "entries": [
            {
                "section": e["section"],
                "wave_name": e["wave_name"],
                "f0": e["f0"],
                "f1": e["f1"],
                "f2": e["f2"],
                "b0": e["b0"],
                "b1": e["b1"],
                "u32_e": e["u32_e"],
                "flags": e["flags"],
                "u32_16": e["u32_16"],
            }
            for e in parsed["entries"]
        ],
    }
    if trailing:
        doc["trailing_b64"] = base64.b64encode(trailing).decode("ascii")
    return doc


def encode_wpk_lossless(doc: dict[str, Any]) -> bytes:
    if doc.get("format") != "FA_WPK_JSON_V1":
        raise ValueError(f"Nieobslugiwany format JSON WPK: {doc.get('format')!r}")

    version = int(doc["version"])
    if version not in (0, 1):
        raise ValueError(f"Nieobslugiwana wersja WPK: {version}")

    raw_entries = doc.get("entries", [])
    primary = [e for e in raw_entries if e.get("section", "primary") == "primary"]
    secondary = [e for e in raw_entries if e.get("section") == "secondary"]
    other = [e for e in raw_entries if e.get("section", "primary") not in ("primary", "secondary")]
    if other:
        raise ValueError(f"Nieznana sekcja wpisu WPK: {other[0].get('section')!r}")

    ordered = primary + secondary
    payload = bytearray()
    for e in ordered:
        f0 = int(e["f0"])
        f1 = int(e["f1"])
        f2 = int(e["f2"])
        b0 = int(e["b0"])
        b1 = int(e["b1"])
        u32_e = int(e["u32_e"])
        if version == 1:
            flags = int(e.get("flags", 0))
            u32_16 = int(e.get("u32_16", 0))
            payload += struct.pack("<IIIbbIII", f0, f1, f2, b0, b1, u32_e, flags, u32_16)
        else:
            payload += struct.pack("<IIIbbI", f0, f1, f2, b0, b1, u32_e)
        payload += str(e["wave_name"]).encode("cp1250") + b"\x00"

    header = struct.pack("<5I", 0x004B5057, version, len(primary), len(secondary), len(payload))
    out = bytearray(header)
    out += payload
    if doc.get("trailing_b64"):
        out += base64.b64decode(doc["trailing_b64"])
    return bytes(out)


def validate_and_pack_tws(mp2_raw: bytes, strict: bool = True) -> tuple[bytes, dict[str, Any]]:
    if len(mp2_raw) < 4:
        raise ValueError(f"Plik .mp2 zbyt krotki ({len(mp2_raw)} B)")

    pos = 0
    frames = 0
    total_samples = 0
    sample_rate = 0
    while pos + 4 <= len(mp2_raw):
        hdr_word = struct.unpack_from(">I", mp2_raw, pos)[0]
        info = inspect_audio._decode_mpeg_header(hdr_word)
        if info is None:
            raise ValueError(f"Nieprawidlowy naglowek ramki MPEG @ offset 0x{pos:X} (frame={frames})")
        if pos + info["frame_len"] > len(mp2_raw):
            raise ValueError(f"Ucieta ramka MPEG #{frames} @ offset 0x{pos:X}")

        if info["version"] != "MPEG-1" or info["layer"] != "Layer II":
            raise ValueError(
                f"Ramka #{frames} to {info['version']} {info['layer']} — silnik FA.ex2 wymaga MPEG-1 Layer II (.mp2)"
            )
        if strict:
            if info["sample_rate"] != 44100 or info["mode"] != "Stereo" or info["bitrate_kbps"] != 160:
                raise ValueError(
                    f"Ramka #{frames} ma parametry {info['bitrate_kbps']} kbps / {info['sample_rate']} Hz / {info['mode']}; "
                    f"oczekiwano 160 kbps / 44100 Hz / Stereo (uzyj --relaxed, aby zezwolic na inne)"
                )

        sample_rate = info["sample_rate"]
        total_samples += info["samples_per_frame"]
        frames += 1
        pos += info["frame_len"]

    if frames == 0 or pos != len(mp2_raw):
        raise ValueError(
            f"Plik .mp2 ma nieprzetworzone bajty koncowe ({pos}/{len(mp2_raw)} B)"
        )

    tws_bytes = mp2_raw + b"\x00"
    meta = {
        "frames": frames,
        "duration_sec": total_samples / float(sample_rate),
        "stream_bytes": len(mp2_raw),
        "tws_bytes": len(tws_bytes),
    }
    return tws_bytes, meta


def cmd_export_wpk(args: argparse.Namespace) -> int:
    in_path = Path(args.input)
    out_path = Path(args.output)
    doc = decode_wpk_lossless(in_path.read_bytes())

    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(json.dumps(doc, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    print(
        f"[EXPORT-WPK] {in_path} -> {out_path} "
        f"(ver={doc['version']}, cnt1={doc['cnt1']}, cnt2={doc['cnt2']}, size={doc['source_size']} B)"
    )
    return 0


def cmd_import_wpk(args: argparse.Namespace) -> int:
    in_path = Path(args.input)
    out_path = Path(args.output)
    doc = json.loads(in_path.read_text(encoding="utf-8"))
    raw = encode_wpk_lossless(doc)

    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_bytes(raw)
    print(f"[IMPORT-WPK] {in_path} -> {out_path} ({len(raw)} B, SHA256={sha256_bytes(raw)})")
    return 0


def cmd_to_mp2(args: argparse.Namespace) -> int:
    in_path = Path(args.input)
    out_path = Path(args.output)
    raw = in_path.read_bytes()
    info = inspect_audio.parse_tws(raw)

    mp2_bytes = raw[: info["stream_bytes"]]
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_bytes(mp2_bytes)
    print(
        f"[TO-MP2] {in_path} -> {out_path} "
        f"(frames={info['frames']}, duration={info['duration_sec']:.2f}s, "
        f"{len(mp2_bytes)} B, pominieto {info['trailing_bytes']} B tail)"
    )
    return 0


def cmd_from_mp2(args: argparse.Namespace) -> int:
    in_path = Path(args.input)
    out_path = Path(args.output)
    mp2_raw = in_path.read_bytes()
    tws_bytes, meta = validate_and_pack_tws(mp2_raw, strict=not args.relaxed)

    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_bytes(tws_bytes)
    print(
        f"[FROM-MP2] {in_path} -> {out_path} "
        f"(frames={meta['frames']}, duration={meta['duration_sec']:.2f}s, "
        f"{meta['tws_bytes']} B, SHA256={sha256_bytes(tws_bytes)})"
    )
    return 0


def cmd_verify(args: argparse.Namespace) -> int:
    orig = Path(args.orig).read_bytes()
    rebuilt = Path(args.rebuilt).read_bytes()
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
        description="Narzedzie CLI do modowania audio .wpk i .tws (Frontline Attack FA.ex2)"
    )
    sub = ap.add_subparsers(dest="cmd", required=True)

    p_ew = sub.add_parser("export-wpk", help="Eksportuje plik .wpk do bezstratnego JSON")
    p_ew.add_argument("input", help="Wejsciowy plik .wpk")
    p_ew.add_argument("-o", "--output", required=True, help="Wyjsciowy plik .json")
    p_ew.set_defaults(func=cmd_export_wpk)

    p_iw = sub.add_parser("import-wpk", help="Kompiluje plik JSON z powrotem do binarnego .wpk")
    p_iw.add_argument("input", help="Wejsciowy plik .json")
    p_iw.add_argument("-o", "--output", required=True, help="Wyjsciowy plik .wpk")
    p_iw.set_defaults(func=cmd_import_wpk)

    p_vw = sub.add_parser("verify-wpk", help="Porownuje bajt po bajcie dwa pliki .wpk (SHA256)")
    p_vw.add_argument("orig", help="Oryginalny plik .wpk")
    p_vw.add_argument("rebuilt", help="Zrekonstruowany plik .wpk")
    p_vw.set_defaults(func=cmd_verify)

    p_tm = sub.add_parser("to-mp2", help="Konwertuje .tws do standardowego .mp2 (odcina ogon 0x00)")
    p_tm.add_argument("input", help="Wejsciowy plik .tws")
    p_tm.add_argument("-o", "--output", required=True, help="Wyjsciowy plik .mp2")
    p_tm.set_defaults(func=cmd_to_mp2)

    p_fm = sub.add_parser("from-mp2", help="Waliduje .mp2 i pakuje do .tws (dopisuje bajt 0x00)")
    p_fm.add_argument("input", help="Wejsciowy plik .mp2")
    p_fm.add_argument("-o", "--output", required=True, help="Wyjsciowy plik .tws")
    p_fm.add_argument(
        "--relaxed",
        action="store_true",
        help="Zezwala na inny bitrate/kanal niz domyslne 160 kbps Stereo 44100 Hz",
    )
    p_fm.set_defaults(func=cmd_from_mp2)

    p_vt = sub.add_parser("verify-tws", help="Porownuje bajt po bajcie dwa pliki .tws (SHA256)")
    p_vt.add_argument("orig", help="Oryginalny plik .tws")
    p_vt.add_argument("rebuilt", help="Zrekonstruowany plik .tws")
    p_vt.set_defaults(func=cmd_verify)

    return ap


def main() -> int:
    ap = build_parser()
    args = ap.parse_args()
    return args.func(args)


if __name__ == "__main__":
    raise SystemExit(main())
