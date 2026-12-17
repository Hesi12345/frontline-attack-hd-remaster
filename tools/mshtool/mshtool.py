#!/usr/bin/env python3
"""
mshtool.py — Narzedzie CLI do analizy, edycji normalnych i konwersji modeli 3D .msh
silnika Frontline Attack: War Over Europe (FA.ex2: 0x006CFCB0 / 0x006F2E80 / 0x006F2240 / 0x006C9930).

Podkomendy:
  info <file.msh>
  to-obj <file.msh> -o <out.obj> [--no-flip-v] [--with-mtl] [--tex-wd <Textures.wd|dir>]
  scan-wd <Meshes.wd>
  recompute-normals <in.msh> <out.msh> [--angle 42.0]
"""

from __future__ import annotations

import argparse
from dataclasses import dataclass, field
import math
import pathlib
import re
import struct
import sys
from typing import Any, Dict, List, Optional, Tuple


MSH_MAGIC = b"MESH"
HEADER_TOTAL_BYTES = 3240  # 0xCA8


@dataclass
class MshVertex:
    pos: Tuple[float, float, float]
    normal: Tuple[float, float, float]
    tangent: Tuple[float, float, float]
    binormal: Tuple[float, float, float]
    tbn3: Tuple[float, float, float]
    uv: Tuple[float, float]
    extra_u32: Tuple[int, int, int]


@dataclass
class MshPart:
    index: int
    vert_count_a: int
    vert_count_b: int
    vertices: List[MshVertex]
    part_flags: int
    tex_name: str
    triangles: List[Tuple[int, int, int, int]]
    anim_pos_cnt: int
    anim_rot_cnt: int
    anim_mat_cnt: int
    local_mat: Tuple[float, ...]
    arr5_cnt: int
    arr6_cnt: int
    part_id: int
    pivot: Tuple[float, float, float]
    flag_3c: int
    tex_name_raw: Optional[bytes] = None
    anim_pos_raw: bytes = b""
    anim_rot_raw: bytes = b""
    anim_mat_raw: bytes = b""
    local_mat_raw: Optional[bytes] = None
    arr5_raw: bytes = b""
    arr6_raw: bytes = b""
    pivot_raw: Optional[bytes] = None
    has_next: int = 0


@dataclass
class MshSpriteNode:
    msh_type: int
    flags: int
    str1: str
    tex_name: str
    children: List["MshSpriteNode"] = field(default_factory=list)
    tail: int = 0
    header_raw: bytes = b""
    params_raw: bytes = b""
    str1_raw: Optional[bytes] = None
    tex_name_raw: Optional[bytes] = None


@dataclass
class MshFile:
    path: str
    version: int
    msh_type: int
    field_10: int
    flags: int
    header_extra: int = 0
    parts: List[MshPart] = field(default_factory=list)
    extra_textures: List[str] = field(default_factory=list)
    extra_rec_cnt: int = 0
    sprite_root: Optional[MshSpriteNode] = None
    header_raw: bytes = b""
    extra_textures_raw: List[bytes] = field(default_factory=list)
    extra_rec_raw: bytes = b""


class _Reader:
    def __init__(self, data: bytes) -> None:
        self.data = data
        self.pos = 0

    def read(self, n: int) -> bytes:
        if self.pos + n > len(self.data):
            raise ValueError(
                f"Nieoczekiwany EOF przy offsecie 0x{self.pos:X} (chciano {n} B, zostalo {len(self.data) - self.pos} B)"
            )
        chunk = self.data[self.pos : self.pos + n]
        self.pos += n
        return chunk

    def u8(self) -> int:
        return self.read(1)[0]

    def u32(self) -> int:
        return struct.unpack("<I", self.read(4))[0]

    def i32(self) -> int:
        return struct.unpack("<i", self.read(4))[0]

    def read_str_with_raw(self) -> Tuple[str, bytes]:
        ln = self.u32()
        raw = self.read(ln)
        return raw.decode("cp1250", errors="replace"), raw

    def read_str(self) -> str:
        text, _ = self.read_str_with_raw()
        return text


def _parse_header(rd: _Reader) -> Tuple[int, int, int, int, bytes]:
    start = rd.pos
    magic = rd.read(4)
    if magic != MSH_MAGIC:
        raise ValueError(f"To nie jest plik .msh (magic={magic!r})")
    version = rd.u32()
    if version != 1:
        raise ValueError(f"Nieobslugiwana wersja .msh: {version}")
    msh_type = rd.u32()
    field_10 = rd.i32()
    flags = rd.u32()
    # Reszta 3240-bajtowego naglowka z 0x006CFCB0 (zawiera MeshSpots)
    rd.read(HEADER_TOTAL_BYTES - 20)
    header_raw = rd.data[start : start + HEADER_TOTAL_BYTES]
    return version, msh_type, field_10, flags, header_raw


def _parse_sprite_node(rd: _Reader, msh_type: int, flags: int, header_raw: bytes = b"") -> MshSpriteNode:
    params_raw = rd.read(164)  # 0x006C9930 parametry 0xCB0..0xD54
    str1, str1_raw = rd.read_str_with_raw()
    tex_name, tex_name_raw = rd.read_str_with_raw()
    child_cnt = rd.u32()
    children: List[MshSpriteNode] = []
    for _ in range(child_cnt):
        _, c_type, _, c_flags, c_hdr = _parse_header(rd)
        children.append(_parse_sprite_node(rd, c_type, c_flags, header_raw=c_hdr))
    tail = rd.u32()
    return MshSpriteNode(
        msh_type=msh_type,
        flags=flags,
        str1=str1,
        tex_name=tex_name,
        children=children,
        tail=tail,
        header_raw=header_raw,
        params_raw=params_raw,
        str1_raw=str1_raw,
        tex_name_raw=tex_name_raw,
    )


def parse_msh_bytes(data: bytes, name: str = "<memory>") -> MshFile:
    rd = _Reader(data)
    version, msh_type, field_10, flags, header_raw = _parse_header(rd)

    if msh_type == 1:
        root = _parse_sprite_node(rd, msh_type, flags, header_raw=header_raw)
        if rd.pos != len(data):
            raise ValueError(f"Nieprzeczytane bajty w type=1 ({name}): {rd.pos} != {len(data)}")
        return MshFile(
            path=name,
            version=version,
            msh_type=msh_type,
            field_10=field_10,
            flags=flags,
            sprite_root=root,
            header_raw=header_raw,
        )

    if msh_type != 0:
        raise ValueError(f"Nieznany typ .msh={msh_type} w {name}")

    header_extra = rd.u32()
    parts: List[MshPart] = []
    part_idx = 0
    while True:
        ca = rd.u32()
        cb = rd.u32()
        verts: List[MshVertex] = []
        vbuf = rd.read(cb * 0x50)
        for i in range(cb):
            vals = struct.unpack_from("<17f3I", vbuf, i * 0x50)
            verts.append(
                MshVertex(
                    pos=vals[0:3],
                    normal=vals[3:6],
                    tangent=vals[6:9],
                    binormal=vals[9:12],
                    tbn3=vals[12:15],
                    uv=vals[15:17],
                    extra_u32=vals[17:20],
                )
            )

        part_flags = rd.u32()
        tex_name, tex_name_raw = rd.read_str_with_raw()
        tri_cnt = rd.u32()
        tbuf = rd.read(tri_cnt * 8)
        tris: List[Tuple[int, int, int, int]] = []
        for i in range(tri_cnt):
            i0, i1, i2, tflg = struct.unpack_from("<4H", tbuf, i * 8)
            if max(i0, i1, i2) >= cb:
                raise ValueError(f"Indeks trojkata ({i0},{i1},{i2}) >= vert_count ({cb}) w submesh[{part_idx}]")
            tris.append((i0, i1, i2, tflg))

        anim_pos_cnt = rd.u32()
        anim_pos_raw = rd.read(anim_pos_cnt * 12)
        anim_rot_cnt = rd.u32()
        anim_rot_raw = rd.read(anim_rot_cnt * 12)
        anim_mat_cnt = rd.u32()
        anim_mat_raw = rd.read(anim_mat_cnt * 64)
        local_mat_raw = rd.read(64)
        local_mat = struct.unpack("<16f", local_mat_raw)
        arr5_cnt = rd.u32()
        arr5_raw = rd.read(arr5_cnt * 4)
        arr6_cnt = rd.u32()
        arr6_raw = rd.read(arr6_cnt * 4)
        part_id = rd.u32()
        pivot_raw = rd.read(12)
        pivot = struct.unpack("<3f", pivot_raw)
        flag_3c = rd.u8()
        has_next = rd.u32()

        parts.append(
            MshPart(
                index=part_idx,
                vert_count_a=ca,
                vert_count_b=cb,
                vertices=verts,
                part_flags=part_flags,
                tex_name=tex_name,
                triangles=tris,
                anim_pos_cnt=anim_pos_cnt,
                anim_rot_cnt=anim_rot_cnt,
                anim_mat_cnt=anim_mat_cnt,
                local_mat=local_mat,
                arr5_cnt=arr5_cnt,
                arr6_cnt=arr6_cnt,
                part_id=part_id,
                pivot=pivot,
                flag_3c=flag_3c,
                tex_name_raw=tex_name_raw,
                anim_pos_raw=anim_pos_raw,
                anim_rot_raw=anim_rot_raw,
                anim_mat_raw=anim_mat_raw,
                local_mat_raw=local_mat_raw,
                arr5_raw=arr5_raw,
                arr6_raw=arr6_raw,
                pivot_raw=pivot_raw,
                has_next=has_next,
            )
        )
        part_idx += 1
        if has_next == 0:
            break

    etex_cnt = rd.u32()
    etex: List[str] = []
    etex_raw: List[bytes] = []
    for _ in range(etex_cnt):
        s_txt, s_raw = rd.read_str_with_raw()
        etex.append(s_txt)
        etex_raw.append(s_raw)
    erec_cnt = rd.u32()
    erec_raw = rd.read(erec_cnt * 0x2C)

    if rd.pos != len(data):
        raise ValueError(f"Nieprzeczytane bajty w type=0 ({name}): {rd.pos} != {len(data)}")

    return MshFile(
        path=name,
        version=version,
        msh_type=msh_type,
        field_10=field_10,
        flags=flags,
        header_extra=header_extra,
        parts=parts,
        extra_textures=etex,
        extra_rec_cnt=erec_cnt,
        header_raw=header_raw,
        extra_textures_raw=etex_raw,
        extra_rec_raw=erec_raw,
    )


def parse_msh_file(path: pathlib.Path) -> MshFile:
    return parse_msh_bytes(path.read_bytes(), name=str(path))


def _write_raw_str(buf: bytearray, raw: Optional[bytes], fallback: str) -> None:
    b = raw if raw is not None else fallback.encode("cp1250", errors="replace")
    buf.extend(struct.pack("<I", len(b)))
    buf.extend(b)


def _serialize_sprite_node(buf: bytearray, node: MshSpriteNode) -> None:
    if len(node.params_raw) != 164:
        raise ValueError(f"Nieprawidlowy rozmiar params_raw w MshSpriteNode: {len(node.params_raw)}")
    buf.extend(node.params_raw)
    _write_raw_str(buf, node.str1_raw, node.str1)
    _write_raw_str(buf, node.tex_name_raw, node.tex_name)
    buf.extend(struct.pack("<I", len(node.children)))
    for ch in node.children:
        if len(ch.header_raw) != HEADER_TOTAL_BYTES:
            raise ValueError(f"Nieprawidlowy rozmiar header_raw dziecka: {len(ch.header_raw)}")
        buf.extend(ch.header_raw)
        _serialize_sprite_node(buf, ch)
    buf.extend(struct.pack("<I", node.tail))


def serialize_msh_bytes(msh: MshFile) -> bytes:
    if len(msh.header_raw) != HEADER_TOTAL_BYTES:
        raise ValueError(f"Nieprawidlowy rozmiar header_raw: {len(msh.header_raw)} != {HEADER_TOTAL_BYTES}")
    buf = bytearray(msh.header_raw)

    if msh.msh_type == 1:
        if msh.sprite_root is None:
            raise ValueError("Brak sprite_root dla msh_type=1")
        _serialize_sprite_node(buf, msh.sprite_root)
        return bytes(buf)

    if msh.msh_type != 0:
        raise ValueError(f"Nieobslugiwany msh_type={msh.msh_type}")

    buf.extend(struct.pack("<I", msh.header_extra))
    for p_idx, part in enumerate(msh.parts):
        cb = len(part.vertices)
        buf.extend(struct.pack("<2I", part.vert_count_a, cb))
        for vx in part.vertices:
            buf.extend(
                struct.pack(
                    "<17f3I",
                    vx.pos[0], vx.pos[1], vx.pos[2],
                    vx.normal[0], vx.normal[1], vx.normal[2],
                    vx.tangent[0], vx.tangent[1], vx.tangent[2],
                    vx.binormal[0], vx.binormal[1], vx.binormal[2],
                    vx.tbn3[0], vx.tbn3[1], vx.tbn3[2],
                    vx.uv[0], vx.uv[1],
                    vx.extra_u32[0], vx.extra_u32[1], vx.extra_u32[2],
                )
            )
        buf.extend(struct.pack("<I", part.part_flags))
        _write_raw_str(buf, part.tex_name_raw, part.tex_name)
        buf.extend(struct.pack("<I", len(part.triangles)))
        for i0, i1, i2, tflg in part.triangles:
            buf.extend(struct.pack("<4H", i0, i1, i2, tflg))

        if len(part.anim_pos_raw) != part.anim_pos_cnt * 12:
            raise ValueError(f"anim_pos_raw mismatch w submesh[{p_idx}]")
        if len(part.anim_rot_raw) != part.anim_rot_cnt * 12:
            raise ValueError(f"anim_rot_raw mismatch w submesh[{p_idx}]")
        if len(part.anim_mat_raw) != part.anim_mat_cnt * 64:
            raise ValueError(f"anim_mat_raw mismatch w submesh[{p_idx}]")
        buf.extend(struct.pack("<I", part.anim_pos_cnt))
        buf.extend(part.anim_pos_raw)
        buf.extend(struct.pack("<I", part.anim_rot_cnt))
        buf.extend(part.anim_rot_raw)
        buf.extend(struct.pack("<I", part.anim_mat_cnt))
        buf.extend(part.anim_mat_raw)

        if part.local_mat_raw is not None and len(part.local_mat_raw) == 64:
            buf.extend(part.local_mat_raw)
        else:
            buf.extend(struct.pack("<16f", *part.local_mat))

        if len(part.arr5_raw) != part.arr5_cnt * 4:
            raise ValueError(f"arr5_raw mismatch w submesh[{p_idx}]")
        if len(part.arr6_raw) != part.arr6_cnt * 4:
            raise ValueError(f"arr6_raw mismatch w submesh[{p_idx}]")
        buf.extend(struct.pack("<I", part.arr5_cnt))
        buf.extend(part.arr5_raw)
        buf.extend(struct.pack("<I", part.arr6_cnt))
        buf.extend(part.arr6_raw)
        buf.extend(struct.pack("<I", part.part_id))

        if part.pivot_raw is not None and len(part.pivot_raw) == 12:
            buf.extend(part.pivot_raw)
        else:
            buf.extend(struct.pack("<3f", *part.pivot))

        has_next = part.has_next if p_idx < len(msh.parts) - 1 or part.has_next == 0 else 0
        buf.extend(struct.pack("<BI", part.flag_3c, has_next))

    buf.extend(struct.pack("<I", len(msh.extra_textures)))
    for idx_t, txt in enumerate(msh.extra_textures):
        raw_t = msh.extra_textures_raw[idx_t] if idx_t < len(msh.extra_textures_raw) else None
        _write_raw_str(buf, raw_t, txt)
    if len(msh.extra_rec_raw) != msh.extra_rec_cnt * 0x2C:
        raise ValueError("extra_rec_raw mismatch")
    buf.extend(struct.pack("<I", msh.extra_rec_cnt))
    buf.extend(msh.extra_rec_raw)
    return bytes(buf)


def write_msh_file(msh: MshFile, out_path: pathlib.Path) -> int:
    data = serialize_msh_bytes(msh)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_bytes(data)
    return len(data)


def _vsub(a: Tuple[float, float, float], b: Tuple[float, float, float]) -> Tuple[float, float, float]:
    return (a[0] - b[0], a[1] - b[1], a[2] - b[2])


def _vmul(a: Tuple[float, float, float], s: float) -> Tuple[float, float, float]:
    return (a[0] * s, a[1] * s, a[2] * s)


def _vdot(a: Tuple[float, float, float], b: Tuple[float, float, float]) -> float:
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]


def _vcross(a: Tuple[float, float, float], b: Tuple[float, float, float]) -> Tuple[float, float, float]:
    return (
        a[1] * b[2] - a[2] * b[1],
        a[2] * b[0] - a[0] * b[2],
        a[0] * b[1] - a[1] * b[0],
    )


def _vlen(a: Tuple[float, float, float]) -> float:
    return math.sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2])


def _vnorm(a: Tuple[float, float, float]) -> Tuple[float, float, float]:
    ln = _vlen(a)
    if ln <= 1e-12:
        return (0.0, 0.0, 0.0)
    inv = 1.0 / ln
    return (a[0] * inv, a[1] * inv, a[2] * inv)


def _quantize_pos(pos: Tuple[float, float, float]) -> Tuple[int, int, int]:
    return (round(pos[0] * 10000.0), round(pos[1] * 10000.0), round(pos[2] * 10000.0))


def recompute_msh_normals(msh: MshFile, angle_deg: float = 42.0) -> Dict[str, Any]:
    """
    Przelicza gladkie normalne (wazone katem naroznika) z progiem zalamania `angle_deg`
    oraz baze TBN wedlug konwencji silnika Frontline Attack:
      - front-facing CW -> normalna zewnetrzna = normalize(cross(p2 - p0, p1 - p0))
      - tangent  (+0x18, shader v5) = zortogonalizowany +dP/du
      - binormal (+0x24)            = zortogonalizowany -dP/dv
      - tbn3     (+0x30)            = normalize(cross(T, B)) zorientowany zgodnie z N
    """
    if msh.msh_type != 0:
        raise ValueError(f"Plik {msh.path} ma msh_type={msh.msh_type}; recompute-normals obsluguje tylko msh_type=0.")

    cos_thresh = math.cos(math.radians(angle_deg))
    total_verts = 0
    total_gt_001 = 0
    total_gt_1 = 0
    total_gt_5 = 0
    total_sum_delta = 0.0
    total_max_delta = 0.0
    part_stats: List[Dict[str, Any]] = []

    for part in msh.parts:
        n_verts = len(part.vertices)
        n_tris = len(part.triangles)
        tri_fn: List[Tuple[float, float, float]] = [(0.0, 0.0, 0.0)] * n_tris
        tri_area: List[float] = [0.0] * n_tris
        tri_dpdu: List[Optional[Tuple[float, float, float]]] = [None] * n_tris
        tri_neg_dpdv: List[Optional[Tuple[float, float, float]]] = [None] * n_tris

        own_tris: List[List[Tuple[int, float]]] = [[] for _ in range(n_verts)]
        pos_tris: Dict[Tuple[int, int, int], List[Tuple[int, float]]] = {}

        for ti, (i0, i1, i2, _tflg) in enumerate(part.triangles):
            v0, v1, v2 = part.vertices[i0], part.vertices[i1], part.vertices[i2]
            p0, p1, p2 = v0.pos, v1.pos, v2.pos
            e1 = _vsub(p1, p0)
            e2 = _vsub(p2, p0)
            # Winding CW w Frontline Attack: zewnetrzna normalna to cross(p2 - p0, p1 - p0)
            cr = _vcross(e2, e1)
            cr_len = _vlen(cr)
            if cr_len <= 1e-12:
                continue
            area = 0.5 * cr_len
            tri_area[ti] = area
            tri_fn[ti] = (cr[0] / cr_len, cr[1] / cr_len, cr[2] / cr_len)

            # Katy naroznikow trojkata jako wagi wygładzania
            edges = (
                (_vsub(p1, p0), _vsub(p2, p0)),
                (_vsub(p2, p1), _vsub(p0, p1)),
                (_vsub(p0, p2), _vsub(p1, p2)),
            )
            corner_angs: List[float] = []
            for ua, ub in edges:
                nua = _vnorm(ua)
                nub = _vnorm(ub)
                ang = math.acos(max(-1.0, min(1.0, _vdot(nua, nub))))
                corner_angs.append(max(ang, 1e-6))

            du1 = v1.uv[0] - v0.uv[0]
            dv1 = v1.uv[1] - v0.uv[1]
            du2 = v2.uv[0] - v0.uv[0]
            dv2 = v2.uv[1] - v0.uv[1]
            det = du1 * dv2 - du2 * dv1
            if abs(det) > 1e-10:
                inv = 1.0 / det
                raw_dpdu = _vmul(_vsub(_vmul(e1, dv2), _vmul(e2, dv1)), inv)
                raw_dpdv = _vmul(_vsub(_vmul(e2, du1), _vmul(e1, du2)), inv)
                ndu = _vnorm(raw_dpdu)
                ndv = _vnorm(raw_dpdv)
                if _vlen(ndu) > 0.5:
                    tri_dpdu[ti] = ndu
                if _vlen(ndv) > 0.5:
                    tri_neg_dpdv[ti] = (-ndv[0], -ndv[1], -ndv[2])

            for slot, vi in enumerate((i0, i1, i2)):
                cang = corner_angs[slot]
                own_tris[vi].append((ti, cang))
                pk = _quantize_pos(part.vertices[vi].pos)
                pos_tris.setdefault(pk, []).append((ti, cang))

        p_gt_001 = 0
        p_gt_1 = 0
        p_gt_5 = 0
        p_sum_delta = 0.0
        p_max_delta = 0.0

        for vi, vx in enumerate(part.vertices):
            inc = own_tris[vi]
            if not inc:
                continue

            # Kierunek referencyjny z wlasnych trojkatow wierzcholka (ochrona szwow/pancerza)
            rx = ry = rz = 0.0
            for ti, cang in inc:
                if tri_area[ti] <= 1e-12:
                    continue
                fn = tri_fn[ti]
                rx += fn[0] * cang
                ry += fn[1] * cang
                rz += fn[2] * cang
            ref_n = _vnorm((rx, ry, rz))
            if _vlen(ref_n) < 0.5:
                ref_n = _vnorm(vx.normal)
                if _vlen(ref_n) < 0.5:
                    ref_n = (0.0, 0.0, 1.0)

            # Wygladzanie po wspolnej pozycji w obrebie progu kata --angle
            pk = _quantize_pos(vx.pos)
            ax = ay = az = 0.0
            for ti, cang in pos_tris.get(pk, inc):
                if tri_area[ti] <= 1e-12:
                    continue
                fn = tri_fn[ti]
                if _vdot(fn, ref_n) >= cos_thresh:
                    ax += fn[0] * cang
                    ay += fn[1] * cang
                    az += fn[2] * cang
            new_n = _vnorm((ax, ay, az))
            if _vlen(new_n) < 0.5:
                new_n = ref_n

            # Baza TBN akumulowana wylacznie z own_tris[vi] (aby lustrzane UV sie nie znosily)
            tx = ty = tz = 0.0
            bx = by = bz = 0.0
            for ti, cang in inc:
                dpdu = tri_dpdu[ti]
                if dpdu is not None:
                    tx += dpdu[0] * cang
                    ty += dpdu[1] * cang
                    tz += dpdu[2] * cang
                ndpdv = tri_neg_dpdv[ti]
                if ndpdv is not None:
                    bx += ndpdv[0] * cang
                    by += ndpdv[1] * cang
                    bz += ndpdv[2] * cang

            t_raw = (tx, ty, tz)
            t_dot = _vdot(t_raw, new_n)
            t_proj = _vsub(t_raw, _vmul(new_n, t_dot))
            if _vlen(t_proj) > 1e-7:
                new_t = _vnorm(t_proj)
            else:
                up = (0.0, 0.0, 1.0) if abs(new_n[2]) < 0.9 else (1.0, 0.0, 0.0)
                new_t = _vnorm(_vcross(up, new_n))

            b_raw = (bx, by, bz)
            b_dot = _vdot(b_raw, new_n)
            b_proj = _vsub(b_raw, _vmul(new_n, b_dot))
            if _vlen(b_proj) > 1e-7:
                new_b = _vnorm(b_proj)
            else:
                new_b = _vnorm(_vcross(new_n, new_t))

            cr_tb = _vcross(new_t, new_b)
            if _vlen(cr_tb) > 1e-7:
                new_tbn3 = _vnorm(cr_tb)
                if _vdot(new_tbn3, new_n) < 0.0:
                    new_tbn3 = (-new_tbn3[0], -new_tbn3[1], -new_tbn3[2])
            else:
                new_tbn3 = new_n

            old_n = _vnorm(vx.normal)
            delta_deg = 0.0
            if _vlen(old_n) > 0.5:
                delta_deg = math.degrees(math.acos(max(-1.0, min(1.0, _vdot(new_n, old_n)))))

            if delta_deg > 0.01:
                p_gt_001 += 1
            if delta_deg > 1.0:
                p_gt_1 += 1
            if delta_deg > 5.0:
                p_gt_5 += 1
            p_sum_delta += delta_deg
            if delta_deg > p_max_delta:
                p_max_delta = delta_deg

            vx.normal = new_n
            vx.tangent = new_t
            vx.binormal = new_b
            vx.tbn3 = new_tbn3

        total_verts += n_verts
        total_gt_001 += p_gt_001
        total_gt_1 += p_gt_1
        total_gt_5 += p_gt_5
        total_sum_delta += p_sum_delta
        if p_max_delta > total_max_delta:
            total_max_delta = p_max_delta

        part_stats.append({
            "index": part.index,
            "tex": part.tex_name,
            "verts": n_verts,
            "tris": n_tris,
            "changed_gt_001": p_gt_001,
            "changed_gt_1": p_gt_1,
            "changed_gt_5": p_gt_5,
            "avg_delta_deg": (p_sum_delta / n_verts) if n_verts > 0 else 0.0,
            "max_delta_deg": p_max_delta,
        })

    return {
        "angle_deg": angle_deg,
        "total_verts": total_verts,
        "changed_gt_001": total_gt_001,
        "changed_gt_1": total_gt_1,
        "changed_gt_5": total_gt_5,
        "avg_delta_deg": (total_sum_delta / total_verts) if total_verts > 0 else 0.0,
        "max_delta_deg": total_max_delta,
        "parts": part_stats,
    }


def _sanitize_group_name(name: str) -> str:
    stem = pathlib.Path(name).stem if name else "default"
    cleaned = re.sub(r"[^A-Za-z0-9_]+", "_", stem).strip("_")
    return cleaned or "default"


def export_msh_to_obj(
    msh: MshFile,
    out_path: pathlib.Path,
    flip_v: bool = True,
    mtl_filename: Optional[str] = None,
) -> Tuple[int, int, int]:
    if msh.msh_type != 0:
        raise ValueError(
            f"Plik {msh.path} jest typu msh_type={msh.msh_type} (sprite/UI bez geometrii 3D); eksport .obj dotyczy msh_type=0."
        )

    total_v = sum(len(p.vertices) for p in msh.parts)
    total_f = sum(len(p.triangles) for p in msh.parts)
    lines: List[str] = [
        "# Frontline Attack MSH -> Wavefront OBJ",
        f"# Source: {pathlib.Path(msh.path).name}",
        f"# Sub-meshes: {len(msh.parts)}, Vertices: {total_v}, Triangles: {total_f}",
    ]
    if mtl_filename:
        lines.append(f"mtllib {mtl_filename}")
    lines.append("")

    v_offset = 1
    for part in msh.parts:
        tex_tag = _sanitize_group_name(part.tex_name)
        grp_name = f"submesh_{part.index}_{tex_tag}"
        lines.append(f"g {grp_name}")
        if part.tex_name:
            lines.append(f"# texture: {part.tex_name}")
            lines.append(f"usemtl {tex_tag}")
        for vx in part.vertices:
            x, y, z = vx.pos
            nx, ny, nz = vx.normal
            u, v = vx.uv
            if any(math.isnan(val) or math.isinf(val) for val in (x, y, z, nx, ny, nz, u, v)):
                raise ValueError(f"Wykryto NaN/Inf w geometrii submesh[{part.index}]")
            v_out = (1.0 - v) if flip_v else v
            lines.append(f"v {x:.6f} {y:.6f} {z:.6f}")
            lines.append(f"vt {u:.6f} {v_out:.6f}")
            lines.append(f"vn {nx:.6f} {ny:.6f} {nz:.6f}")
        for i0, i1, i2, _ in part.triangles:
            a = v_offset + i0
            b = v_offset + i1
            c = v_offset + i2
            lines.append(f"f {a}/{a}/{a} {b}/{b}/{b} {c}/{c}/{c}")
        lines.append("")
        v_offset += len(part.vertices)

    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text("\n".join(lines), encoding="utf-8")
    return len(msh.parts), total_v, total_f


class _TextureSourceIndex:
    """Indeksuje pliki .tex z archiwow .wd oraz katalogow rozpakowanych tekstur."""

    def __init__(self, sources: List[pathlib.Path]) -> None:
        tools_dir = pathlib.Path(__file__).resolve().parent.parent
        for sub in ("wdtool", "textool"):
            p = str(tools_dir / sub)
            if p not in sys.path:
                sys.path.insert(0, p)
        import wdtool  # noqa: E402
        import textool  # noqa: E402

        self._wdtool = wdtool
        self._textool = textool
        self._by_stem: Dict[str, List[Tuple[str, Any]]] = {}

        for src in sources:
            if src.is_dir():
                for fp in sorted(src.rglob("*")):
                    if fp.is_file() and fp.suffix.lower() == ".tex":
                        rel = str(fp.relative_to(src)).replace("/", "\\")
                        self._by_stem.setdefault(fp.stem.lower(), []).append((rel, fp))
            elif src.is_file():
                _, _, entries, _, _ = wdtool.read_archive(str(src))
                for entry in entries:
                    ename = entry["name"]
                    if ename.lower().endswith(".tex"):
                        stem = pathlib.PureWindowsPath(ename).stem.lower()
                        self._by_stem.setdefault(stem, []).append((ename, (src, entry)))
            else:
                raise FileNotFoundError(f"Zrodlo tekstur nie istnieje: {src}")

    @staticmethod
    def _candidate_score(cand_rel: str, q_low: str) -> Tuple[int, int, str]:
        parts = [p for p in cand_rel.lower().split("\\") if p]
        non_diffuse_penalty = 100 if any(p in ("bump", "bumps", "shadow", "shadows") for p in parts) else 0
        cand_no_ext = str(pathlib.PureWindowsPath(cand_rel.lower()).with_suffix(""))
        q_no_ext = str(pathlib.PureWindowsPath(q_low).with_suffix(""))
        if cand_no_ext == q_no_ext:
            match_rank = 0
        elif cand_no_ext.endswith("\\" + q_no_ext.lstrip("\\")):
            match_rank = 5
        else:
            match_rank = 20
        return (non_diffuse_penalty + match_rank, len(cand_rel), cand_rel.lower())

    def resolve_and_export_png(self, tex_name: str, out_dir: pathlib.Path, png_name: str) -> Optional[Tuple[pathlib.Path, int, int, str]]:
        q_norm = tex_name.strip().replace("/", "\\").lower()
        q_stem = pathlib.PureWindowsPath(q_norm).stem.lower()
        candidates = self._by_stem.get(q_stem)
        if not candidates:
            return None

        best_rel, best_src = min(candidates, key=lambda item: self._candidate_score(item[0], q_norm))
        if isinstance(best_src, pathlib.Path):
            raw = best_src.read_bytes()
        else:
            wd_path, entry = best_src
            with wd_path.open("rb") as f:
                raw = self._wdtool.read_entry_bytes(f, entry)

        tex = self._textool.parse_tex_bytes(raw, pathlib.Path(best_rel.replace("\\", "/")))
        sub = self._textool._resolve_sub_image(tex, 0)
        w, h, rgba = self._textool._extract_mip_rgba(sub, 0)
        png_path = out_dir / png_name
        self._textool.write_png_rgba(png_path, w, h, rgba)
        return png_path, w, h, best_rel


def export_msh_mtl_and_textures(
    msh: MshFile,
    obj_path: pathlib.Path,
    tex_sources: List[pathlib.Path],
) -> Tuple[pathlib.Path, int, int]:
    mtl_path = obj_path.with_suffix(".mtl")
    idx = _TextureSourceIndex(tex_sources) if tex_sources else None

    mtl_lines: List[str] = [
        f"# Frontline Attack MTL for {pathlib.Path(msh.path).name}",
        "",
    ]
    seen_tags: Dict[str, str] = {}
    exported_pngs = 0

    for part in msh.parts:
        if not part.tex_name:
            continue
        tex_tag = _sanitize_group_name(part.tex_name)
        if tex_tag in seen_tags:
            continue
        seen_tags[tex_tag] = part.tex_name

        mtl_lines.extend([
            f"newmtl {tex_tag}",
            f"# source_tex: {part.tex_name}",
            "Ka 0.2000 0.2000 0.2000",
            "Kd 1.0000 1.0000 1.0000",
            "Ks 0.0000 0.0000 0.0000",
            "d 1.0",
            "illum 2",
        ])

        if idx is not None:
            png_filename = f"{tex_tag}.png"
            res = idx.resolve_and_export_png(part.tex_name, obj_path.parent, png_filename)
            if res is not None:
                _, w, h, matched_rel = res
                exported_pngs += 1
                mtl_lines.append(f"# resolved: {matched_rel} ({w}x{h})")
                mtl_lines.append(f"map_Kd {png_filename}")
            else:
                mtl_lines.append(f"# WARNING: nie znaleziono tekstury {part.tex_name!r}")
        mtl_lines.append("")

    mtl_path.parent.mkdir(parents=True, exist_ok=True)
    mtl_path.write_text("\n".join(mtl_lines), encoding="utf-8")
    return mtl_path, len(seen_tags), exported_pngs


def cmd_info(args: argparse.Namespace) -> int:
    msh = parse_msh_file(args.msh_file)
    size = args.msh_file.stat().st_size
    print(f"File       : {msh.path} ({size} B)")
    print(f"Header     : magic=MESH, ver={msh.version}, type={msh.msh_type}, field_10={msh.field_10}, flags=0x{msh.flags:08X}")
    if msh.msh_type == 1 and msh.sprite_root is not None:
        def _dump_sprite(node: MshSpriteNode, depth: int = 0) -> None:
            pad = "  " * depth
            print(f"  {pad}- SpriteNode(type={node.msh_type}, flg=0x{node.flags:X}, tex={node.tex_name!r}, str1={node.str1!r}, children={len(node.children)}, tail={node.tail})")
            for ch in node.children:
                _dump_sprite(ch, depth + 1)

        _dump_sprite(msh.sprite_root)
        return 0

    tot_v = sum(len(p.vertices) for p in msh.parts)
    tot_t = sum(len(p.triangles) for p in msh.parts)
    print(f"3D Geometry: sub_meshes={len(msh.parts)}, total_verts={tot_v}, total_tris={tot_t}, extra_tex={msh.extra_textures}, extra_recs={msh.extra_rec_cnt}")
    print()
    for p in msh.parts:
        print(
            f"  [sub {p.index}] verts={len(p.vertices):4d} (ca={p.vert_count_a}), tris={len(p.triangles):4d}, "
            f"tex={p.tex_name!r}, flags=0x{p.part_flags:X}, anim=({p.anim_pos_cnt},{p.anim_rot_cnt},{p.anim_mat_cnt}), "
            f"pivot=({p.pivot[0]:.3f}, {p.pivot[1]:.3f}, {p.pivot[2]:.3f})"
        )
    return 0


def cmd_to_obj(args: argparse.Namespace) -> int:
    msh = parse_msh_file(args.msh_file)
    mtl_name = args.output.with_suffix(".mtl").name if args.with_mtl else None
    parts_cnt, tot_v, tot_t = export_msh_to_obj(
        msh, args.output, flip_v=not args.no_flip_v, mtl_filename=mtl_name
    )
    print(f"Wyeksportowano {msh.path} -> {args.output} (groups={parts_cnt}, verts={tot_v}, tris={tot_t})")
    if args.with_mtl:
        mtl_path, mat_cnt, png_cnt = export_msh_mtl_and_textures(
            msh, args.output, args.tex_wd or []
        )
        print(f"Wyeksportowano MTL -> {mtl_path} (materials={mat_cnt}, png_textures={png_cnt})")
    return 0


def cmd_scan_wd(args: argparse.Namespace) -> int:
    wdtool_dir = pathlib.Path(__file__).resolve().parent.parent / "wdtool"
    if str(wdtool_dir) not in sys.path:
        sys.path.insert(0, str(wdtool_dir))
    import wdtool  # noqa: E402

    _, _, entries, _, _ = wdtool.read_archive(str(args.wd_file))
    msh_entries = [e for e in entries if e["name"].lower().endswith(".msh")]

    t0_ok = t1_ok = errors = 0
    sum_verts = sum_tris = sum_parts = 0
    with args.wd_file.open("rb") as f:
        for e in msh_entries:
            raw = wdtool.read_entry_bytes(f, e)
            try:
                msh = parse_msh_bytes(raw, name=e["name"])
                if msh.msh_type == 0:
                    t0_ok += 1
                    sum_parts += len(msh.parts)
                    sum_verts += sum(len(p.vertices) for p in msh.parts)
                    sum_tris += sum(len(p.triangles) for p in msh.parts)
                else:
                    t1_ok += 1
            except Exception as ex:
                errors += 1
                print(f"[ERR] {e['name']}: {ex}", file=sys.stderr)

    print(
        f"Scan {args.wd_file.name}: total_msh={len(msh_entries)}, parsed_ok={t0_ok + t1_ok}/{len(msh_entries)} "
        f"(type0_3d={t0_ok}, type1_sprite={t1_ok}), errors={errors}"
    )
    print(f"Total 3D geometry across type0: sub_meshes={sum_parts}, verts={sum_verts}, tris={sum_tris}")
    return 0 if errors == 0 else 1


def cmd_recompute_normals(args: argparse.Namespace) -> int:
    msh = parse_msh_file(args.in_msh)
    stats = recompute_msh_normals(msh, angle_deg=args.angle)
    out_bytes = write_msh_file(msh, args.out_msh)
    # Walidacja strukturalna zapisanego pliku
    _ = parse_msh_file(args.out_msh)

    print(
        f"recompute-normals: {args.in_msh} -> {args.out_msh} ({out_bytes} B, angle={args.angle:.1f} deg)"
    )
    print(
        f"  SUMA: verts={stats['total_verts']}, changed(>0.01)={stats['changed_gt_001']}, "
        f"changed(>1)={stats['changed_gt_1']}, changed(>5)={stats['changed_gt_5']}, "
        f"avg_delta={stats['avg_delta_deg']:.2f} deg, max_delta={stats['max_delta_deg']:.2f} deg"
    )
    for ps in stats["parts"]:
        print(
            f"  [sub {ps['index']}] verts={ps['verts']:4d}, tris={ps['tris']:4d}, "
            f"changed(>0.01)={ps['changed_gt_001']:4d}, changed(>1)={ps['changed_gt_1']:4d}, "
            f"changed(>5)={ps['changed_gt_5']:4d}, avg={ps['avg_delta_deg']:.2f} deg, max={ps['max_delta_deg']:.2f} deg"
        )
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description="Narzedzie CLI do modeli .msh (Frontline Attack)")
    sub = parser.add_subparsers(dest="cmd", required=True)

    p_info = sub.add_parser("info", help="Wyswietla strukture i statystyki modelu .msh")
    p_info.add_argument("msh_file", type=pathlib.Path)
    p_info.set_defaults(func=cmd_info)

    p_obj = sub.add_parser("to-obj", help="Eksportuje model 3D .msh (type=0) do Wavefront .obj")
    p_obj.add_argument("msh_file", type=pathlib.Path)
    p_obj.add_argument("-o", "--output", type=pathlib.Path, required=True)
    p_obj.add_argument("--no-flip-v", action="store_true", help="Nie odwracaj wspolrzednej V (1 - v)")
    p_obj.add_argument("--with-mtl", action="store_true", help="Zapisz material .mtl obok .obj")
    p_obj.add_argument(
        "--tex-wd",
        action="append",
        type=pathlib.Path,
        default=[],
        help="Archiwum .wd (np. WDFiles\\Textures.wd) lub katalog z teksturami .tex (mozna powtarzac)",
    )
    p_obj.set_defaults(func=cmd_to_obj)

    p_scan = sub.add_parser("scan-wd", help="Weryfikuje parsowanie wszystkich .msh z archiwum .wd (read-only)")
    p_scan.add_argument("wd_file", type=pathlib.Path)
    p_scan.set_defaults(func=cmd_scan_wd)

    p_norm = sub.add_parser(
        "recompute-normals",
        help="Przelicza gladkie normalne oraz baze TBN dla modelu .msh (msh_type=0)",
    )
    p_norm.add_argument("in_msh", type=pathlib.Path)
    p_norm.add_argument("out_msh", type=pathlib.Path)
    p_norm.add_argument("--angle", type=float, default=42.0, help="Prog kata zalamania w stopniach (domyslnie 42.0)")
    p_norm.set_defaults(func=cmd_recompute_normals)

    args = parser.parse_args()
    return args.func(args)


if __name__ == "__main__":
    raise SystemExit(main())
