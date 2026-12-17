#!/usr/bin/env python3
"""
disasm_eco.py — Disassembler i analizator relokowalnego kodu x86-32 w plikach EarthC (.eco).

Wykorzystuje `inspect_eco.parse_eco` oraz wyekstrahowana tabele `eco_api_table.json`:
  - Jesli w systemie zainstalowany jest pakiet `capstone`, uzywa go jako backendu.
  - W przeciwnym razie uzywa wbudowanego dekodera x86-32 pokrywajacego instrukcje
    generowane przez kompilator EarthC (w tym prologi, call rel32, jmp/jcc, ALU, x87).
  - Adnotuje:
      * Sekcje 2: relokacje wskaznikow na stringi / dane w Sekcji 1 (`str_blob`)
      * Sekcje 3: wywolania funkcji API silnika (`sym_id` -> `FA.ex2 fn_addr` + nazwa)
      * Sekcje 4/5/6: etykiety punktow wejscia / stanow / handlerow.
"""

from __future__ import annotations

import argparse
import collections
import json
import pathlib
import struct
import sys
from typing import Dict, List, Optional, Tuple

SCRIPT_DIR = pathlib.Path(__file__).resolve().parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))

import inspect_eco  # noqa: E402

try:
    import capstone  # type: ignore

    HAS_CAPSTONE = True
except ImportError:
    HAS_CAPSTONE = False


REG32 = ("eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi")
REG8 = ("al", "cl", "dl", "bl", "ah", "ch", "dh", "bh")
JCC_NAMES = (
    "jo", "jno", "jb", "jae", "je", "jne", "jbe", "ja",
    "js", "jns", "jp", "jnp", "jl", "jge", "jle", "jg",
)
SETCC_NAMES = tuple("set" + j[1:] for j in JCC_NAMES)
ALU_OPS = ("add", "or", "adc", "sbb", "and", "sub", "xor", "cmp")
SHIFT_OPS = ("rol", "ror", "rcl", "rcr", "shl", "shr", "sal", "sar")
FPU_ARITH = ("fadd", "fmul", "fcom", "fcomp", "fsub", "fsubr", "fdiv", "fdivr")


def fmt_s8(val: int) -> str:
    return f"+0x{val:x}" if val >= 0 else f"-0x{-val:x}"


def decode_modrm(code: bytes, pos: int, bit32: bool = True) -> Tuple[int, str, int]:
    if pos >= len(code):
        raise ValueError("EOF in ModR/M")
    modrm = code[pos]
    pos += 1
    mod = (modrm >> 6) & 3
    reg = (modrm >> 3) & 7
    rm = modrm & 7

    if mod == 3:
        return reg, REG32[rm] if bit32 else REG8[rm], pos

    if rm == 4:
        if pos >= len(code):
            raise ValueError("EOF in SIB")
        sib = code[pos]
        pos += 1
        scale = 1 << ((sib >> 6) & 3)
        index = (sib >> 3) & 7
        base = sib & 7
        parts: List[str] = []
        if base == 5 and mod == 0:
            if pos + 4 > len(code):
                raise ValueError("EOF in SIB disp32")
            disp = struct.unpack_from("<i", code, pos)[0]
            pos += 4
            if index != 4:
                parts.append(f"{REG32[index]}*{scale}" if scale > 1 else REG32[index])
            parts.append(f"0x{disp & 0xFFFFFFFF:x}")
            return reg, "[" + "+".join(parts) + "]", pos
        parts.append(REG32[base])
        if index != 4:
            parts.append(f"{REG32[index]}*{scale}" if scale > 1 else REG32[index])
        expr = "+".join(parts)
    elif mod == 0 and rm == 5:
        if pos + 4 > len(code):
            raise ValueError("EOF in disp32")
        disp = struct.unpack_from("<I", code, pos)[0]
        pos += 4
        return reg, f"[0x{disp:08x}]", pos
    else:
        expr = REG32[rm]

    if mod == 1:
        if pos + 1 > len(code):
            raise ValueError("EOF in disp8")
        disp8 = struct.unpack_from("<b", code, pos)[0]
        pos += 1
        if disp8 != 0:
            expr += fmt_s8(disp8)
    elif mod == 2:
        if pos + 4 > len(code):
            raise ValueError("EOF in disp32")
        disp32 = struct.unpack_from("<i", code, pos)[0]
        pos += 4
        if disp32 != 0:
            expr += f"+0x{disp32:x}" if disp32 > 0 else f"-0x{-disp32:x}"

    return reg, f"[{expr}]", pos


def disasm_one_x86(code: bytes, off: int) -> Tuple[int, str, Optional[int]]:
    """Dekoduje pojedyncza instrukcje x86-32. Zwraca (dlugosc, tekst, opcjonalny_cel_skoku)."""
    n = len(code)
    op = code[off]
    p = off + 1

    try:
        # 0x00..0x3F ALU ops
        if (op & 0xC0) == 0x00 and (op & 7) < 6:
            alu = ALU_OPS[(op >> 3) & 7]
            low = op & 7
            if low in (0, 1, 2, 3):
                is32 = (low & 1) == 1
                reg, rm_s, p = decode_modrm(code, p, bit32=is32)
                rname = REG32[reg] if is32 else REG8[reg]
                if (low & 2) == 0:
                    return p - off, f"{alu} {rm_s}, {rname}", None
                return p - off, f"{alu} {rname}, {rm_s}", None
            elif low == 4:
                imm = code[p]
                return 2, f"{alu} al, 0x{imm:02x}", None
            else:
                imm = struct.unpack_from("<I", code, p)[0]
                return 5, f"{alu} eax, 0x{imm:x}", None

        # 0x40..0x5F inc/dec/push/pop reg32
        if 0x40 <= op <= 0x47:
            return 1, f"inc {REG32[op - 0x40]}", None
        if 0x48 <= op <= 0x4F:
            return 1, f"dec {REG32[op - 0x48]}", None
        if 0x50 <= op <= 0x57:
            return 1, f"push {REG32[op - 0x50]}", None
        if 0x58 <= op <= 0x5F:
            return 1, f"pop {REG32[op - 0x58]}", None

        # 0x68 / 0x6A push imm
        if op == 0x68:
            imm = struct.unpack_from("<I", code, p)[0]
            return 5, f"push 0x{imm:x}", None
        if op == 0x6A:
            imm = struct.unpack_from("<b", code, p)[0]
            return 2, f"push {imm}", None
        if op == 0x69:
            reg, rm_s, p = decode_modrm(code, p, True)
            imm = struct.unpack_from("<i", code, p)[0]
            return (p + 4) - off, f"imul {REG32[reg]}, {rm_s}, {imm}", None
        if op == 0x6B:
            reg, rm_s, p = decode_modrm(code, p, True)
            imm = struct.unpack_from("<b", code, p)[0]
            return (p + 1) - off, f"imul {REG32[reg]}, {rm_s}, {imm}", None

        # 0x70..0x7F jcc rel8
        if 0x70 <= op <= 0x7F:
            rel8 = struct.unpack_from("<b", code, p)[0]
            tgt = off + 2 + rel8
            return 2, f"{JCC_NAMES[op - 0x70]} 0x{tgt:04X}", tgt

        # 0x80..0x83 ALU imm
        if op in (0x80, 0x81, 0x83):
            is32 = op != 0x80
            reg, rm_s, p = decode_modrm(code, p, is32)
            alu = ALU_OPS[reg]
            if op == 0x81:
                imm = struct.unpack_from("<I", code, p)[0]
                p += 4
                imm_s = f"0x{imm:x}"
            elif op == 0x83:
                imm = struct.unpack_from("<b", code, p)[0]
                p += 1
                imm_s = f"0x{imm:x}" if imm >= 0 else f"-0x{-imm:x}"
            else:
                imm = code[p]
                p += 1
                imm_s = f"0x{imm:02x}"
            sz_prefix = "dword ptr " if (rm_s.startswith("[") and is32) else ("byte ptr " if rm_s.startswith("[") else "")
            return p - off, f"{alu} {sz_prefix}{rm_s}, {imm_s}", None

        # test / xchg
        if op in (0x84, 0x85):
            is32 = op == 0x85
            reg, rm_s, p = decode_modrm(code, p, is32)
            return p - off, f"test {rm_s}, {REG32[reg] if is32 else REG8[reg]}", None

        # 0x88..0x8B mov
        if op in (0x88, 0x89, 0x8A, 0x8B):
            is32 = (op & 1) == 1
            reg, rm_s, p = decode_modrm(code, p, is32)
            rname = REG32[reg] if is32 else REG8[reg]
            if (op & 2) == 0:
                return p - off, f"mov {rm_s}, {rname}", None
            return p - off, f"mov {rname}, {rm_s}", None

        # 0x8D lea
        if op == 0x8D:
            reg, rm_s, p = decode_modrm(code, p, True)
            return p - off, f"lea {REG32[reg]}, {rm_s}", None

        # 0x8F pop rm32
        if op == 0x8F:
            reg, rm_s, p = decode_modrm(code, p, True)
            if reg == 0:
                return p - off, f"pop dword ptr {rm_s}", None

        if op == 0x90:
            return 1, "nop", None
        if op == 0x99:
            return 1, "cdq", None

        # 0xA0..0xA3 mov eax/al, [moffs]
        if op in (0xA1, 0xA3):
            moff = struct.unpack_from("<I", code, p)[0]
            return 5, ("mov eax, [0x%08x]" if op == 0xA1 else "mov [0x%08x], eax") % moff, None

        # 0xA8 / 0xA9 test al/eax, imm
        if op == 0xA8:
            return 2, f"test al, 0x{code[p]:02x}", None
        if op == 0xA9:
            return 5, f"test eax, 0x{struct.unpack_from('<I', code, p)[0]:x}", None

        # 0xB0..0xBF mov reg, imm
        if 0xB0 <= op <= 0xB7:
            return 2, f"mov {REG8[op - 0xB0]}, 0x{code[p]:02x}", None
        if 0xB8 <= op <= 0xBF:
            imm = struct.unpack_from("<I", code, p)[0]
            return 5, f"mov {REG32[op - 0xB8]}, 0x{imm:x}", None

        # 0xC0 / 0xC1 / 0xD1 / 0xD3 shift
        if op in (0xC1, 0xD1, 0xD3):
            reg, rm_s, p = decode_modrm(code, p, True)
            sop = SHIFT_OPS[reg]
            if op == 0xC1:
                cnt = f"0x{code[p]:x}"
                p += 1
            elif op == 0xD1:
                cnt = "1"
            else:
                cnt = "cl"
            return p - off, f"{sop} {rm_s}, {cnt}", None

        # 0xC2 / 0xC3 ret
        if op == 0xC2:
            imm16 = struct.unpack_from("<H", code, p)[0]
            return 3, f"ret 0x{imm16:x}", None
        if op == 0xC3:
            return 1, "ret", None
        if op == 0xC9:
            return 1, "leave", None

        # 0xC6 / 0xC7 mov rm, imm
        if op == 0xC6:
            reg, rm_s, p = decode_modrm(code, p, False)
            if reg == 0:
                return (p + 1) - off, f"mov byte ptr {rm_s}, 0x{code[p]:02x}", None
        if op == 0xC7:
            reg, rm_s, p = decode_modrm(code, p, True)
            if reg == 0:
                imm = struct.unpack_from("<I", code, p)[0]
                return (p + 4) - off, f"mov dword ptr {rm_s}, 0x{imm:x}", None

        # x87 D8 / D9 / DC / DD / DE / DF basic instructions
        if op in (0xD8, 0xD9, 0xDB, 0xDC, 0xDD, 0xDF):
            modrm = code[p]
            mod = (modrm >> 6) & 3
            reg = (modrm >> 3) & 7
            rm = modrm & 7
            if op == 0xD9 and modrm == 0xE0:
                return 2, "fchs", None
            if op == 0xDF and modrm == 0xE0:
                return 2, "fnstsw ax", None
            if mod != 3:
                _, rm_s, p2 = decode_modrm(code, p, True)
                if op == 0xD8:
                    return p2 - off, f"{FPU_ARITH[reg]} dword ptr {rm_s}", None
                if op == 0xD9 and reg in (0, 2, 3, 5, 7):
                    mn = {0: "fld", 2: "fst", 3: "fstp", 5: "fldcw", 7: "fnstcw"}[reg]
                    return p2 - off, f"{mn} {rm_s}", None
                if op == 0xDB and reg in (0, 2, 3):
                    mn = {0: "fild", 2: "fist", 3: "fistp"}[reg]
                    return p2 - off, f"{mn} dword ptr {rm_s}", None
                if op == 0xDD and reg in (0, 2, 3):
                    mn = {0: "fld", 2: "fst", 3: "fstp"}[reg]
                    return p2 - off, f"{mn} qword ptr {rm_s}", None
                if op == 0xDF and reg in (5, 7):
                    mn = "fild" if reg == 5 else "fistp"
                    return p2 - off, f"{mn} qword ptr {rm_s}", None

        # 0xE8 call rel32, 0xE9 jmp rel32, 0xEB jmp rel8
        if op == 0xE8:
            rel = struct.unpack_from("<i", code, p)[0]
            tgt = off + 5 + rel
            return 5, f"call 0x{tgt:04X}", tgt
        if op == 0xE9:
            rel = struct.unpack_from("<i", code, p)[0]
            tgt = off + 5 + rel
            return 5, f"jmp 0x{tgt:04X}", tgt
        if op == 0xEB:
            rel = struct.unpack_from("<b", code, p)[0]
            tgt = off + 2 + rel
            return 2, f"jmp 0x{tgt:04X}", tgt

        # 0xF6 / 0xF7 test/not/neg/mul/imul/div/idiv
        if op in (0xF6, 0xF7):
            is32 = op == 0xF7
            reg, rm_s, p2 = decode_modrm(code, p, is32)
            if reg == 0:
                if is32:
                    imm = struct.unpack_from("<I", code, p2)[0]
                    return (p2 + 4) - off, f"test dword ptr {rm_s}, 0x{imm:x}", None
                return (p2 + 1) - off, f"test byte ptr {rm_s}, 0x{code[p2]:02x}", None
            mn = {2: "not", 3: "neg", 4: "mul", 5: "imul", 6: "div", 7: "idiv"}.get(reg)
            if mn:
                return p2 - off, f"{mn} {rm_s}", None

        # 0xFF inc/dec/call/jmp/push rm32
        if op == 0xFF:
            reg, rm_s, p2 = decode_modrm(code, p, True)
            mn = {0: "inc", 1: "dec", 2: "call", 4: "jmp", 6: "push"}.get(reg)
            if mn:
                return p2 - off, f"{mn} dword ptr {rm_s}", None

        # 0x0F two-byte opcodes
        if op == 0x0F and p < n:
            op2 = code[p]
            p += 1
            if 0x80 <= op2 <= 0x8F:
                rel = struct.unpack_from("<i", code, p)[0]
                tgt = off + 6 + rel
                return 6, f"{JCC_NAMES[op2 - 0x80]} 0x{tgt:04X}", tgt
            if 0x90 <= op2 <= 0x9F:
                _, rm_s, p2 = decode_modrm(code, p, False)
                return p2 - off, f"{SETCC_NAMES[op2 - 0x90]} {rm_s}", None
            if op2 == 0xAF:
                reg, rm_s, p2 = decode_modrm(code, p, True)
                return p2 - off, f"imul {REG32[reg]}, {rm_s}", None
            if op2 in (0xB6, 0xB7, 0xBE, 0xBF):
                reg, rm_s, p2 = decode_modrm(code, p, False)
                mn = {0xB6: "movzx", 0xB7: "movzx", 0xBE: "movsx", 0xBF: "movsx"}[op2]
                width = "byte ptr " if op2 in (0xB6, 0xBE) else "word ptr "
                return p2 - off, f"{mn} {REG32[reg]}, {width if rm_s.startswith('[') else ''}{rm_s}", None
    except (ValueError, struct.error, IndexError):
        pass

    return 1, f"db 0x{op:02x}", None


def load_api_table(api_path: pathlib.Path) -> Dict[int, Dict[str, object]]:
    data = json.loads(api_path.read_text(encoding="utf-8"))
    return {int(e["sym_id"]): e for e in data["entries"]}


def format_api_comment(api_entry: Optional[Dict[str, object]], sym_id: int) -> str:
    if not api_entry:
        return f"; API sym_id={sym_id} (UNKNOWN)"
    fn_addr = api_entry.get("fn_addr") or "?"
    api_name = str(api_entry.get("api_name") or "")
    confidence = str(api_entry.get("confidence") or "")
    ghidra_sym = str(api_entry.get("ghidra_symbol") or "")
    script_name = str(api_entry.get("script_name") or "")
    label = api_name or ghidra_sym or script_name or str(fn_addr)
    if label != fn_addr:
        conf_tag = f" [{confidence}]" if confidence else ""
        return f"; API[{sym_id}] -> {fn_addr} {label}{conf_tag}"
    return f"; API[{sym_id}] -> FA.ex2:{fn_addr} (reg@{api_entry.get('registrar')})"


def disassemble_eco(
    eco: inspect_eco.EcoFile,
    api_map: Dict[int, Dict[str, object]],
    start_off: int,
    max_insns: int,
) -> List[str]:
    code = eco.bytecode
    # Mapy relokacji
    sec3_map: Dict[int, int] = {code_off: sym_id for code_off, sym_id in eco.sec3}
    sec2_set = set(eco.sec2)
    labels: Dict[int, List[str]] = collections.defaultdict(list)
    for idx, (f0, f1, f2, f3, f4) in enumerate(eco.sec5):
        if f0 != 0 and f0 < len(code):
            labels[f0].append(f"sec5_handler[{idx}] (f1=0x{f1:X})")
    for idx, off in enumerate(eco.sec4):
        if off < len(code):
            labels[off].append(f"sec4_entry[{idx}]")
    for idx, off in enumerate(eco.sec6):
        if off != 0 and off < len(code):
            labels[off].append(f"sec6_entry[{idx}]")

    lines: List[str] = []
    pos = max(0, min(start_off, len(code)))
    count = 0

    if HAS_CAPSTONE:
        md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
        insns = list(md.disasm(code[pos:], pos))
        selected = insns if max_insns <= 0 else insns[:max_insns]
        for insn in selected:
            off = insn.address
            for lbl in labels.get(off, ()):
                lines.append(f"; --- {lbl} ---")
            comment_parts = []
            for delta in range(insn.size):
                if (off + delta) in sec3_map:
                    sid = sec3_map[off + delta]
                    comment_parts.append(format_api_comment(api_map.get(sid), sid))
                if (off + delta) in sec2_set and (off + delta + 4) <= len(code):
                    str_off = struct.unpack_from("<I", code, off + delta)[0]
                    s = eco.string_map.get(str_off)
                    if s is not None:
                        comment_parts.append(f"; STR[+0x{str_off:X}] = {s!r}")
                    else:
                        comment_parts.append(f"; SEC2[+0x{str_off:X}]")
            hex_b = " ".join(f"{b:02X}" for b in insn.bytes)
            cmt = "  " + " ".join(comment_parts) if comment_parts else ""
            lines.append(f"  {off:04X}:  {hex_b:<22}  {insn.mnemonic} {insn.op_str}{cmt}")
        return lines

    while pos < len(code) and (max_insns <= 0 or count < max_insns):
        for lbl in labels.get(pos, ()):
            lines.append(f"; --- {lbl} ---")
        size, text, _ = disasm_one_x86(code, pos)
        raw = code[pos : pos + size]
        comment_parts: List[str] = []
        for delta in range(size):
            if (pos + delta) in sec3_map:
                sid = sec3_map[pos + delta]
                comment_parts.append(format_api_comment(api_map.get(sid), sid))
            if (pos + delta) in sec2_set and (pos + delta + 4) <= len(code):
                str_off = struct.unpack_from("<I", code, pos + delta)[0]
                s = eco.string_map.get(str_off)
                if s is not None:
                    comment_parts.append(f"; STR[+0x{str_off:X}] = {s!r}")
                else:
                    comment_parts.append(f"; SEC2[+0x{str_off:X}]")

        hex_b = " ".join(f"{b:02X}" for b in raw)
        cmt = "  " + " ".join(comment_parts) if comment_parts else ""
        lines.append(f"  {pos:04X}:  {hex_b:<22}  {text}{cmt}")
        pos += size
        count += 1

    return lines


def format_calls_summary_lines(
    eco: inspect_eco.EcoFile, api_map: Dict[int, Dict[str, object]], limit: int = 30
) -> List[str]:
    counts = collections.Counter(sym_id for _, sym_id in eco.sec3)
    resolved = sum(1 for _, sid in eco.sec3 if sid in api_map and api_map[sid].get("fn_addr"))
    named = sum(
        1
        for _, sid in eco.sec3
        if sid in api_map and (api_map[sid].get("api_name") or api_map[sid].get("ghidra_symbol"))
    )
    out: List[str] = [
        f"=== Podsumowanie wywolan API i stringow: {eco.path} ===",
        (
            f"Wywolania Sekcji 3 : {len(eco.sec3)} "
            f"(rozwiazane w FA.ex2: {resolved}/{len(eco.sec3)}, nazwane: {named}/{len(eco.sec3)}), "
            f"unikalnych API: {len(counts)}"
        ),
        "Najczestsze funkcje API silnika wywolywane przez skrypt:",
    ]
    for sid, cnt in counts.most_common(limit):
        info = api_map.get(sid)
        fn_addr = info.get("fn_addr") if info else "?"
        reg = info.get("registrar") if info else "?"
        name = (info.get("api_name") or info.get("ghidra_symbol")) if info else ""
        conf = info.get("confidence") if info else ""
        extra = f" {name}" + (f" [{conf}]" if conf else "") if name else ""
        out.append(f"  sym_id={sid:4d}  x{cnt:3d}  FA.ex2={fn_addr}{extra}  (reg={reg})")

    resolved_strings: List[Tuple[int, int, str]] = []
    for c_off in eco.sec2:
        if c_off + 4 <= len(eco.bytecode):
            s_off = struct.unpack_from("<I", eco.bytecode, c_off)[0]
            s = eco.string_map.get(s_off)
            if s is not None:
                resolved_strings.append((c_off, s_off, s))

    out.append(f"\nRelokacje stringow (Sekcja 2): {len(eco.sec2)} ogolem, dopasowane do Sekcji 1: {len(resolved_strings)}")
    shown = 0
    seen_s = set()
    for c_off, s_off, s in resolved_strings:
        if not s or s in seen_s:
            continue
        seen_s.add(s)
        out.append(f"  code+0x{c_off:04X} -> str+0x{s_off:04X}: {s!r}")
        shown += 1
        if shown >= 40:
            break
    return out


def export_ghidra_meta(eco: inspect_eco.EcoFile, api_map: Dict[int, Dict[str, object]], out_path: pathlib.Path) -> None:
    payload = {
        "file": str(eco.path),
        "version": f"0x{eco.version:08X}",
        "flags_or_id": eco.flags_or_id,
        "code_size": len(eco.bytecode),
        "api_calls": [
            {
                "code_offset": f"0x{c_off:04X}",
                "sym_id": sid,
                "fn_addr": api_map.get(sid, {}).get("fn_addr"),
                "symbol": api_map.get(sid, {}).get("ghidra_symbol") or "",
            }
            for c_off, sid in eco.sec3
        ],
        "string_relocs": [
            {
                "code_offset": f"0x{c_off:04X}",
                "str_offset": f"0x{struct.unpack_from('<I', eco.bytecode, c_off)[0]:04X}",
                "value": eco.string_map.get(struct.unpack_from("<I", eco.bytecode, c_off)[0]),
            }
            for c_off in eco.sec2
            if c_off + 4 <= len(eco.bytecode)
        ],
        "sec4_entries": [f"0x{x:04X}" for x in eco.sec4],
        "sec5_handlers": [
            {"index": i, "code_offset": f"0x{rec[0]:04X}", "f1": f"0x{rec[1]:X}"}
            for i, rec in enumerate(eco.sec5)
            if rec[0] != 0
        ],
    }
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(json.dumps(payload, indent=2, ensure_ascii=False), encoding="utf-8")
    print(f"Zapisano metadane dla Ghidry -> {out_path}")


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Disassembler skryptow .eco (x86-32 + relokacje EarthC API/stringow)"
    )
    parser.add_argument("eco_file", type=pathlib.Path, help="Plik .eco do analizy")
    parser.add_argument(
        "--api-table",
        type=pathlib.Path,
        default=SCRIPT_DIR / "eco_api_table.json",
        help="Sciezka do eco_api_table.json",
    )
    parser.add_argument("--entry", type=lambda x: int(x, 0), default=0, help="Startowy offset w Sekcji 7")
    parser.add_argument("--max-insns", type=int, default=80, help="Maksymalna liczba instrukcji do wypisania")
    parser.add_argument("--all", action="store_true", help="Dezasembluj cala Sekcje 7 bez limitu instrukcji")
    parser.add_argument("--calls-summary", action="store_true", help="Pokaz tabele wywolan API i stringow")
    parser.add_argument("--out", type=pathlib.Path, default=None, help="Zapisz caly wynik do pliku tekstowego UTF-8")
    parser.add_argument("--ghidra-meta", type=pathlib.Path, default=None, help="Eksportuj metadane relokacji do JSON")
    args = parser.parse_args()

    eco = inspect_eco.parse_eco(args.eco_file)
    api_map = load_api_table(args.api_table)

    out_lines: List[str] = []
    if args.calls_summary:
        out_lines.extend(format_calls_summary_lines(eco, api_map, limit=50))
        out_lines.append("")

    backend = "capstone" if HAS_CAPSTONE else "builtin-x86-32"
    limit = 0 if args.all else args.max_insns
    out_lines.append(
        f"=== Disassembly ({backend}) {args.eco_file} @ 0x{args.entry:04X} (code={len(eco.bytecode)} B) ==="
    )
    out_lines.extend(disassemble_eco(eco, api_map, args.entry, limit))

    if args.out is not None:
        args.out.parent.mkdir(parents=True, exist_ok=True)
        args.out.write_text("\n".join(out_lines) + "\n", encoding="utf-8")
        print(f"Zapisano czytelny zrzut ({len(out_lines)} linii) -> {args.out}")
    else:
        for line in out_lines:
            print(line)

    if args.ghidra_meta is not None:
        export_ghidra_meta(eco, api_map, args.ghidra_meta)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
