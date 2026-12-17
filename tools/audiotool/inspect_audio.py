#!/usr/bin/env python3
"""
inspect_audio.py — Narzedzie rozpoznawcze dla formatow audio gry Frontline Attack (FA.ex2):
  - .wpk (Sounds.wd)          : deskryptory wariantow dzwiekow WPK\\0 (wskazujace na .wav z Wave22kH.wd / Wave44kH)
  - .tws (Music.wd, SNDVideo*): czyste ramki MPEG-1 Layer II (.mp2) zakonczone 1 bajtem 0x00
  - .wav (Wave22kH.wd)        : standardowe strumienie RIFF/WAVE PCM (do weryfikacji przez --scan-wd)

Zrekonstruowane na podstawie FA.ex2:
  - 0x006A7120 Sound_LoadWpkDescriptor
  - 0x006A5C20 Sound_LoadOrGetWaveAsset
  - 0x006A5F80 Sound_LoadWavStream ("Wave22kH\\" / "Wave44kH\\")
  - 0x006A18C0 Audio_OpenMusicOrStream (.tws)
"""

from __future__ import annotations

import argparse
import os
import struct
import sys
import zlib
from pathlib import Path
from typing import Any, Optional

AUDIOTOOL_DIR = Path(__file__).resolve().parent
WDTOOL_DIR = AUDIOTOOL_DIR.parent / "wdtool"
if str(WDTOOL_DIR) not in sys.path:
    sys.path.insert(0, str(WDTOOL_DIR))

import wdtool  # noqa: E402


# Tablice naglowkow MPEG-1 / MPEG-2 Audio (ISO/IEC 11172-3)
MPEG_BITRATES_V1 = {
    1: [0, 32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448, 0],  # Layer I
    2: [0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384, 0],     # Layer II
    3: [0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0],      # Layer III
}
MPEG_BITRATES_V2 = {
    1: [0, 32, 48, 56, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 256, 0],
    2: [0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0],
    3: [0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0],
}
MPEG_SAMPLERATES = {
    3: [44100, 48000, 32000, 0],  # MPEG-1
    2: [22050, 24000, 16000, 0],  # MPEG-2
    0: [11025, 12000, 8000, 0],   # MPEG-2.5
}
MPEG_VERSIONS = {0: "MPEG-2.5", 2: "MPEG-2", 3: "MPEG-1"}
MPEG_LAYERS = {1: "Layer III", 2: "Layer II", 3: "Layer I"}
MPEG_MODES = {0: "Stereo", 1: "Joint Stereo", 2: "Dual Channel", 3: "Mono"}


def _fmt_u32_or_float(u32: int) -> str:
    fval = struct.unpack("<f", struct.pack("<I", u32))[0]
    if u32 == 0:
        return "0"
    if 1e-4 <= abs(fval) <= 1e6:
        return f"0x{u32:08X} ({fval:.4g}f)"
    return f"0x{u32:08X}"


def parse_wpk(raw: bytes) -> dict[str, Any]:
    if len(raw) < 20:
        raise ValueError(f"Plik .wpk zbyt krotki ({len(raw)} B)")
    magic, version, cnt1, cnt2, payload_size = struct.unpack_from("<5I", raw, 0)
    if magic != 0x004B5057:  # "WPK\0"
        raise ValueError(f"Nieprawidlowa sygnatura WPK: 0x{magic:08X}")
    if version not in (0, 1):
        raise ValueError(f"Nieobslugiwana wersja WPK: {version}")

    expected_end = 20 + payload_size
    if expected_end > len(raw):
        raise ValueError(f"Ucina payload WPK: potrzeba {expected_end} B, jest {len(raw)} B")

    pos = 20
    total = cnt1 + cnt2
    entries: list[dict[str, Any]] = []
    for idx in range(total):
        if version == 1:
            if pos + 26 > expected_end:
                raise ValueError(f"Brak metadanych wpisu WPK v1 #{idx}")
            f0, f1, f2, b0, b1, u32_e, flags, u32_16 = struct.unpack_from("<IIIbbIII", raw, pos)
            pos += 26
        else:
            if pos + 18 > expected_end:
                raise ValueError(f"Brak metadanych wpisu WPK v0 #{idx}")
            f0, f1, f2, b0, b1, u32_e = struct.unpack_from("<IIIbbI", raw, pos)
            flags = 0
            u32_16 = 0
            pos += 18

        nul = raw.find(b"\x00", pos, expected_end)
        if nul < 0:
            raise ValueError(f"Brak terminatora NUL dla nazwy wpisu WPK #{idx}")
        wave_name = raw[pos:nul].decode("cp1250", errors="replace")
        pos = nul + 1

        entries.append({
            "index": idx,
            "section": "primary" if idx < cnt1 else "secondary",
            "f0": f0,
            "f1": f1,
            "f2": f2,
            "b0": b0,
            "b1": b1,
            "u32_e": u32_e,
            "flags": flags,
            "u32_16": u32_16,
            "wave_name": wave_name,
        })

    return {
        "kind": "wpk",
        "version": version,
        "cnt1": cnt1,
        "cnt2": cnt2,
        "payload_size": payload_size,
        "parsed_payload": pos - 20,
        "trailing_bytes": len(raw) - pos,
        "entries": entries,
    }


def _decode_mpeg_header(hdr: int) -> Optional[dict[str, Any]]:
    if (hdr & 0xFFE00000) != 0xFFE00000:
        return None
    ver_id = (hdr >> 19) & 3
    layer_bits = (hdr >> 17) & 3
    crc_bit = (hdr >> 16) & 1
    br_idx = (hdr >> 12) & 0xF
    sr_idx = (hdr >> 10) & 3
    pad = (hdr >> 9) & 1
    mode = (hdr >> 6) & 3

    if ver_id == 1 or layer_bits == 0 or br_idx in (0, 15) or sr_idx == 3:
        return None

    layer_num = 4 - layer_bits  # 1, 2, 3
    sr = MPEG_SAMPLERATES[ver_id][sr_idx]
    if ver_id == 3:
        kbps = MPEG_BITRATES_V1[layer_num][br_idx]
    else:
        kbps = MPEG_BITRATES_V2[layer_num][br_idx]

    if kbps <= 0 or sr <= 0:
        return None

    if layer_num == 1:
        samples = 384
        frame_len = (12 * kbps * 1000 // sr + pad) * 4
    elif layer_num == 2:
        samples = 1152
        frame_len = 144 * kbps * 1000 // sr + pad
    else:
        samples = 1152 if ver_id == 3 else 576
        coef = 144 if ver_id == 3 else 72
        frame_len = coef * kbps * 1000 // sr + pad

    return {
        "version": MPEG_VERSIONS[ver_id],
        "layer": MPEG_LAYERS[layer_bits],
        "layer_num": layer_num,
        "crc_protected": (crc_bit == 0),
        "bitrate_kbps": kbps,
        "sample_rate": sr,
        "padding": pad,
        "mode": MPEG_MODES[mode],
        "samples_per_frame": samples,
        "frame_len": frame_len,
    }


def parse_tws(raw: bytes) -> dict[str, Any]:
    if len(raw) < 4:
        raise ValueError(f"Plik .tws zbyt krotki ({len(raw)} B)")

    pos = 0
    frames = 0
    first_hdr: Optional[dict[str, Any]] = None
    bitrates = set()
    sample_rates = set()
    total_samples = 0

    while pos + 4 <= len(raw):
        hdr_word = struct.unpack_from(">I", raw, pos)[0]
        info = _decode_mpeg_header(hdr_word)
        if info is None:
            break
        if pos + info["frame_len"] > len(raw):
            break
        if first_hdr is None:
            first_hdr = info
        bitrates.add(info["bitrate_kbps"])
        sample_rates.add(info["sample_rate"])
        total_samples += info["samples_per_frame"]
        frames += 1
        pos += info["frame_len"]

    if frames == 0 or first_hdr is None:
        raise ValueError(f"Nie znaleziono poprawnych ramek MPEG w .tws (pierwsze bajty: {raw[:16].hex(' ')})")

    trailing = raw[pos:]
    duration_s = total_samples / float(first_hdr["sample_rate"])
    return {
        "kind": "tws",
        "codec": f"{first_hdr['version']} {first_hdr['layer']}",
        "bitrate_kbps": sorted(bitrates),
        "sample_rate": sorted(sample_rates),
        "mode": first_hdr["mode"],
        "crc_protected": first_hdr["crc_protected"],
        "frames": frames,
        "stream_bytes": pos,
        "total_bytes": len(raw),
        "trailing_bytes": len(trailing),
        "trailing_hex": trailing.hex(" "),
        "duration_sec": duration_s,
    }


def parse_wav(raw: bytes) -> dict[str, Any]:
    if len(raw) < 44 or raw[:4] != b"RIFF" or raw[8:12] != b"WAVE":
        raise ValueError("Nieprawidlowy naglowek RIFF/WAVE")
    pos = 12
    fmt_info: Optional[dict[str, Any]] = None
    data_size = 0
    while pos + 8 <= len(raw):
        cid = raw[pos : pos + 4]
        clen = struct.unpack_from("<I", raw, pos + 4)[0]
        pos += 8
        if cid == b"fmt " and clen >= 16 and pos + 16 <= len(raw):
            afmt, ch, sr, br, ba, bps = struct.unpack_from("<HHIIHH", raw, pos)
            fmt_info = {
                "audio_format": afmt,
                "channels": ch,
                "sample_rate": sr,
                "byte_rate": br,
                "block_align": ba,
                "bits_per_sample": bps,
            }
        elif cid == b"data":
            data_size = clen
        pos += clen + (clen & 1)
    if fmt_info is None:
        raise ValueError("Brak chunka fmt w pliku WAV")
    fmt_info["kind"] = "wav"
    fmt_info["data_bytes"] = data_size
    return fmt_info


def print_file_report(path: Path, raw: bytes) -> None:
    ext = path.suffix.lower()
    if ext == ".wpk" or raw[:4] == b"WPK\x00":
        info = parse_wpk(raw)
        print(
            f"[WPK] {path} | ver={info['version']} cnt1={info['cnt1']} cnt2={info['cnt2']} "
            f"payload={info['payload_size']} B (parsed={info['parsed_payload']} B, tail={info['trailing_bytes']} B)"
        )
        for e in info["entries"]:
            print(
                f"  [{e['index']}:{e['section']}] wave={e['wave_name']!r} "
                f"f0={_fmt_u32_or_float(e['f0'])} f1={_fmt_u32_or_float(e['f1'])} f2={_fmt_u32_or_float(e['f2'])} "
                f"b=({e['b0']},{e['b1']}) u32e=0x{e['u32_e']:08X} flags=0x{e['flags']:X} u32_16=0x{e['u32_16']:X}"
            )
    elif ext == ".tws" or (len(raw) >= 2 and raw[0] == 0xFF and (raw[1] & 0xE0) == 0xE0):
        info = parse_tws(raw)
        print(
            f"[TWS] {path} | codec={info['codec']} bitrate={info['bitrate_kbps']} kbps "
            f"rate={info['sample_rate']} Hz mode={info['mode']} crc={info['crc_protected']} "
            f"frames={info['frames']} duration={info['duration_sec']:.2f}s "
            f"stream={info['stream_bytes']}/{info['total_bytes']} B tail={info['trailing_bytes']} B ({info['trailing_hex']})"
        )
        print(
            "      PCM WAV note: .tws zawiera surowy strumien MPEG-1 Layer II (.mp2) bez dekodera w stdlib; "
            "uzyj --to-mp2 do bezstratnego wyodrebnienia .mp2."
        )
    elif ext == ".wav" or raw[:4] == b"RIFF":
        info = parse_wav(raw)
        print(
            f"[WAV] {path} | format={info['audio_format']} ch={info['channels']} "
            f"rate={info['sample_rate']} Hz bits={info['bits_per_sample']} data={info['data_bytes']} B"
        )
    else:
        raise ValueError(f"Nieznany format audio: {path} (poczatek: {raw[:16].hex(' ')})")


def scan_wd_archive(wd_path: Path) -> int:
    fsize = os.path.getsize(wd_path)
    counts = {"wpk": 0, "tws": 0, "wav": 0, "other": 0}
    errors: list[str] = []
    wpk_versions = set()
    tws_codecs = set()
    wav_formats = set()
    tws_tails = set()

    with open(wd_path, "rb") as f:
        hdr, _ = wdtool.parse_header(f)
        _, entries = wdtool.parse_directory(f, fsize, hdr["header_flags"])
        for e in entries:
            name = e["name"]
            ext = Path(name.replace("\\", "/")).suffix.lower()
            f.seek(e["offset"])
            data = f.read(e["packed"])
            raw = zlib.decompress(data) if (e["flags"] & wdtool.FLAG_ZLIB) else data
            try:
                if ext == ".wpk":
                    counts["wpk"] += 1
                    res = parse_wpk(raw)
                    wpk_versions.add(res["version"])
                elif ext == ".tws":
                    counts["tws"] += 1
                    res = parse_tws(raw)
                    tws_codecs.add((res["codec"], tuple(res["bitrate_kbps"]), tuple(res["sample_rate"]), res["mode"]))
                    tws_tails.add(res["trailing_hex"])
                elif ext == ".wav":
                    counts["wav"] += 1
                    res = parse_wav(raw)
                    wav_formats.add((res["audio_format"], res["channels"], res["sample_rate"], res["bits_per_sample"]))
                else:
                    counts["other"] += 1
            except Exception as exc:
                errors.append(f"{name}: {exc}")

    print(f"[SCAN-WD] {wd_path} | total={len(entries)} wpk={counts['wpk']} tws={counts['tws']} wav={counts['wav']} other={counts['other']} errors={len(errors)}")
    if wpk_versions:
        print(f"  WPK versions: {sorted(wpk_versions)}")
    if tws_codecs:
        print(f"  TWS codecs  : {sorted(tws_codecs)}, trailing={sorted(tws_tails)}")
    if wav_formats:
        print(f"  WAV formats : {sorted(wav_formats)}")
    for err in errors[:10]:
        print(f"  ERR: {err}", file=sys.stderr)
    return 1 if errors else 0


def build_parser() -> argparse.ArgumentParser:
    ap = argparse.ArgumentParser(
        description="Inspektor formatow audio .wpk / .tws / .wav (Frontline Attack FA.ex2)"
    )
    ap.add_argument("input", nargs="?", help="Plik .wpk, .tws lub .wav")
    ap.add_argument("--to-mp2", help="Zapisuje czysty strumien MPEG-1 Layer II (.mp2) z pliku .tws")
    ap.add_argument("--scan-wd", help="Skanuje wszystkie wpisy audio w archiwum .wd")
    return ap


def main() -> int:
    ap = build_parser()
    args = ap.parse_args()

    if args.scan_wd:
        return scan_wd_archive(Path(args.scan_wd))

    if not args.input:
        ap.print_help()
        return 2

    in_path = Path(args.input)
    raw = in_path.read_bytes()
    print_file_report(in_path, raw)

    if args.to_mp2:
        info = parse_tws(raw)
        out_path = Path(args.to_mp2)
        out_path.parent.mkdir(parents=True, exist_ok=True)
        out_path.write_bytes(raw[: info["stream_bytes"]])
        print(f"[TO-MP2] {in_path} -> {out_path} ({info['stream_bytes']} B, pominieto {info['trailing_bytes']} B tail)")

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
