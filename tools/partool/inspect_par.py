#!/usr/bin/env python3
"""
inspect_par.py — Narzędzie do inspekcji binarnych plików parametrów .par (PAR\\0)
z gry Frontline Attack: War Over Europe.

Struktura odtworzona na podstawie funkcji FA.ex2:
  - 0x004DD720 (Par_DeserializeFile): magic "PAR\\0", version (0x00000300)
  - 0x004DE200 (Par_DeserializeGroupList): Sekcja 1 (grupy jednostek, broni, budynków, dźwięków, ras)
  - 0x004903B0 (Par_DeserializeGroup): group_id, group_type, entry_count, tablica wpisów
  - 0x005773B0 (Par_DeserializeEntry): nazwa, tablica powiązanych nazw, pola typowane (0=int32, !=0=string)
  - 0x004DE360 + 0x00546460 (Par_DeserializeTechList/Tech): Sekcja 2 (badania/ulepszenia)
"""

from __future__ import annotations

import argparse
import collections
import struct
import sys
from dataclasses import dataclass
from pathlib import Path
from typing import Any

FACTION_NAMES = {
    0: "NEU/ALL",
    1: "USA",
    2: "RUS",
    3: "GER",
}

GROUP_TYPE_NAMES = {
    1: "Vehicles/Units",
    2: "Weapons/Turrets",
    3: "Ammo/Projectiles",
    4: "Buildings/Structures",
    5: "Props/Spawners/Terrain",
    6: "Camo/Banners",
    8: "Audio/MiscPacks",
    9: "SpecialUpdates",
    10: "Races/Factions",
}


class BinaryReader:
    def __init__(self, data: bytes) -> None:
        self.data = data
        self.off = 0
        self.size = len(data)

    def read_bytes(self, n: int) -> bytes:
        if self.off + n > self.size:
            raise EOFError(f"Unexpected EOF at offset {self.off} (need {n}, have {self.size - self.off})")
        chunk = self.data[self.off : self.off + n]
        self.off += n
        return chunk

    def read_u32(self) -> int:
        val = struct.unpack_from("<I", self.data, self.off)[0] if self.off + 4 <= self.size else None
        if val is None:
            raise EOFError(f"Unexpected EOF reading u32 at {self.off}")
        self.off += 4
        return val

    def read_i32(self) -> int:
        val = struct.unpack_from("<i", self.data, self.off)[0] if self.off + 4 <= self.size else None
        if val is None:
            raise EOFError(f"Unexpected EOF reading i32 at {self.off}")
        self.off += 4
        return val

    def read_len_str(self) -> str:
        n = self.read_u32()
        if n == 0:
            return ""
        raw = self.read_bytes(n)
        return raw.decode("cp1250", errors="replace")


@dataclass
class ParEntry:
    name: str
    links: list[str]
    field_types: list[int]
    fields: list[Any]


@dataclass
class ParGroup:
    index: int
    faction_id: int
    group_type: int
    entries: list[ParEntry]


@dataclass
class ParTech:
    index: int
    ints_head: tuple[int, int, int, int, int]
    tech_id: str
    icon_or_extra: str
    int_mid: int
    mesh_or_param: str
    int_tail: int
    requirements: list[str]


@dataclass
class ParFile:
    magic: bytes
    version: int
    sec1_u32: int
    groups: list[ParGroup]
    sec2_u32: int
    techs: list[ParTech]
    bytes_parsed: int
    total_bytes: int


def parse_par(path: Path) -> ParFile:
    data = path.read_bytes()
    r = BinaryReader(data)

    magic = r.read_bytes(4)
    if magic != b"PAR\x00":
        raise ValueError(f"Invalid magic {magic!r}, expected b'PAR\\x00'")

    version = r.read_u32()
    if (version & 0xFFFF) != 0x0300:
        raise ValueError(f"Unsupported PAR version {version:#010x} (expected low word 0x0300)")

    group_count = r.read_i32()
    sec1_u32 = r.read_i32()
    groups: list[ParGroup] = []

    for gi in range(group_count):
        faction_id = r.read_i32()
        group_type = r.read_i32()
        entry_count = r.read_i32()
        entries: list[ParEntry] = []

        for _ in range(entry_count):
            name = r.read_len_str()
            link_count = r.read_i32()
            links = [r.read_len_str() for _ in range(link_count)]

            field_count = r.read_i32()
            field_types = list(r.read_bytes(field_count))
            fields: list[Any] = []
            for ft in field_types:
                if ft == 0:
                    fields.append(r.read_i32())
                else:
                    fields.append(r.read_len_str())

            entries.append(ParEntry(name=name, links=links, field_types=field_types, fields=fields))

        groups.append(ParGroup(index=gi, faction_id=faction_id, group_type=group_type, entries=entries))

    tech_count = r.read_i32()
    sec2_u32 = r.read_i32()
    techs: list[ParTech] = []

    for ti in range(tech_count):
        i1, i2, i3, i4, i5 = (r.read_i32() for _ in range(5))
        s1 = r.read_len_str()
        s2 = r.read_len_str()
        i6 = r.read_i32()
        s3 = r.read_len_str()
        i7 = r.read_i32()
        req_count = r.read_i32()
        reqs = [r.read_len_str() for _ in range(req_count)]
        techs.append(
            ParTech(
                index=ti,
                ints_head=(i1, i2, i3, i4, i5),
                tech_id=s1,
                icon_or_extra=s2,
                int_mid=i6,
                mesh_or_param=s3,
                int_tail=i7,
                requirements=reqs,
            )
        )

    return ParFile(
        magic=magic,
        version=version,
        sec1_u32=sec1_u32,
        groups=groups,
        sec2_u32=sec2_u32,
        techs=techs,
        bytes_parsed=r.off,
        total_bytes=len(data),
    )


def print_summary(par: ParFile, path: Path) -> None:
    total_entries = sum(len(g.entries) for g in par.groups)
    print(f"File        : {path}")
    print(f"Magic/Ver   : {par.magic!r}, version={par.version:#010x}")
    print(f"Parsed      : {par.bytes_parsed} / {par.total_bytes} bytes (remaining={par.total_bytes - par.bytes_parsed})")
    print(f"Section 1   : {len(par.groups)} groups, {total_entries} total entries (u32={par.sec1_u32})")
    print(f"Section 2   : {len(par.techs)} techs/research items (u32={par.sec2_u32})")

    by_type = collections.Counter(g.group_type for g in par.groups)
    entries_by_type = collections.Counter()
    by_faction = collections.Counter(g.faction_id for g in par.groups)
    for g in par.groups:
        entries_by_type[g.group_type] += len(g.entries)

    print("\nBreakdown by group_type:")
    for gt in sorted(by_type):
        label = GROUP_TYPE_NAMES.get(gt, "Unknown")
        print(f"  type={gt:2d} ({label:23s}): {by_type[gt]:4d} groups, {entries_by_type[gt]:4d} entries")

    print("\nBreakdown by faction_id:")
    for fid in sorted(by_faction):
        flabel = FACTION_NAMES.get(fid, f"ID_{fid}")
        print(f"  faction={fid:2d} ({flabel:7s}): {by_faction[fid]:4d} groups")


def field_str(entry: ParEntry, idx: int, default: Any = "-") -> Any:
    if idx < len(entry.fields):
        return entry.fields[idx]
    return default


def print_units(par: ParFile, group_type: int, limit: int, filter_sub: str | None) -> None:
    rows = []
    for g in par.groups:
        if group_type >= 0 and g.group_type != group_type:
            continue
        for e in g.entries:
            if filter_sub and filter_sub.lower() not in e.name.lower():
                continue
            rows.append((g, e))

    print(f"\nShowing up to {limit} entries (matched={len(rows)}, group_type={group_type}, filter={filter_sub!r}):")
    header = (
        f"{'Name':22s} | {'Fac':3s} | {'Cost':>6s} | {'HP':>5s} | {'F17':>5s} | "
        f"{'Wreck':16s} | {'Turret/Weapon[44]':20s} | {'Model[1]'}"
    )
    print(header)
    print("-" * len(header))
    for g, e in rows[:limit]:
        fac = FACTION_NAMES.get(g.faction_id, str(g.faction_id))
        cost = str(field_str(e, 7))
        hp = str(field_str(e, 8))
        f17 = str(field_str(e, 17))
        wreck = str(field_str(e, 15))[:16]
        weapon = str(field_str(e, 44))[:20]
        model = str(field_str(e, 1))
        print(
            f"{e.name[:22]:22s} | {fac:3s} | {cost:>6s} | {hp:>5s} | {f17:>5s} | "
            f"{wreck:16s} | {weapon:20s} | {model}"
        )


def print_techs(par: ParFile) -> None:
    print(f"\nSection 2 Techs ({len(par.techs)}):")
    for t in par.techs:
        print(
            f"  [{t.index}] id={t.tech_id!r} ints_head={t.ints_head} "
            f"mid={t.int_mid} mesh={t.mesh_or_param!r} tail={t.int_tail} reqs={t.requirements}"
        )


def print_entry_fields(par: ParFile, target_name: str) -> int:
    found = 0
    for g in par.groups:
        for e in g.entries:
            if e.name.lower() == target_name.lower():
                found += 1
                fac = FACTION_NAMES.get(g.faction_id, str(g.faction_id))
                print(
                    f"\nEntry {e.name!r} (group={g.index}, faction={fac}, "
                    f"group_type={g.group_type}, links={e.links}, fields={len(e.fields)}):"
                )
                for idx, (ft, val) in enumerate(zip(e.field_types, e.fields)):
                    kind = "i32" if ft == 0 else "str"
                    print(f"  [{idx:3d}] ({kind}) {val!r}")
    if found == 0:
        print(f"Entry {target_name!r} not found.", file=sys.stderr)
        return 1
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description="Inspect Frontline Attack .par (PAR\\0) parameter files.")
    ap.add_argument("par_file", type=Path, help="Path to WW2.par (or another .par file)")
    ap.add_argument("--summary", action="store_true", help="Print file header and section breakdown")
    ap.add_argument("--units", type=int, default=20, metavar="N", help="List up to N entries (default: 20, 0 to skip)")
    ap.add_argument(
        "--group-type",
        type=int,
        default=1,
        help="Filter by group_type (-1 for all, 1=units/vehicles, 2=weapons, 3=ammo, 4=buildings; default: 1)",
    )
    ap.add_argument("--filter", type=str, default=None, help="Case-insensitive substring filter on entry name")
    ap.add_argument("--techs", action="store_true", help="Print Section 2 tech/research entries")
    ap.add_argument("--show-fields", type=str, default=None, metavar="NAME", help="Dump all typed fields of an exact entry")

    args = ap.parse_args()
    par = parse_par(args.par_file)

    if args.show_fields:
        return print_entry_fields(par, args.show_fields)

    if args.summary or (not args.techs and args.units == 0):
        print_summary(par, args.par_file)
    if args.units > 0:
        print_units(par, args.group_type, args.units, args.filter)
    if args.techs:
        print_techs(par)

    return 0 if par.bytes_parsed == par.total_bytes else 2


if __name__ == "__main__":
    raise SystemExit(main())
