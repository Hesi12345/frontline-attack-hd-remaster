import struct
import sys


def rsrc_strings(path):
    with open(path, 'rb') as f:
        b = f.read()
    pe = struct.unpack_from('<I', b, 0x3C)[0]
    ns = struct.unpack_from('<H', b, pe + 6)[0]
    osz = struct.unpack_from('<H', b, pe + 20)[0]
    opt = pe + 24
    rsrc_rva = struct.unpack_from('<I', b, opt + 96 + 2 * 8)[0]
    secs = []
    for i in range(ns):
        o = opt + osz + 40 * i
        vs, va, rs, rp = struct.unpack_from('<IIII', b, o + 8)
        secs.append((va, max(vs, rs), rp))

    def off(rva):
        for va, sz, rp in secs:
            if va <= rva < va + sz:
                return rva - va + rp
        raise ValueError(hex(rva))

    base = off(rsrc_rva)

    def entries(d):
        nn, ni = struct.unpack_from('<HH', b, base + d + 12)
        for k in range(nn + ni):
            yield struct.unpack_from('<II', b, base + d + 16 + 8 * k)

    res = []
    for tid, p in entries(0):
        if tid != 6:
            continue
        for bid, p2 in entries(p & 0x7FFFFFFF):
            for lang, p3 in entries(p2 & 0x7FFFFFFF):
                drva, _dsz = struct.unpack_from('<II', b, base + p3)
                o = off(drva)
                for idx in range(16):
                    n = struct.unpack_from('<H', b, o)[0]
                    s = b[o + 2 : o + 2 + 2 * n].decode('utf-16le', errors='replace')
                    o += 2 + 2 * n
                    if n:
                        res.append(((bid - 1) * 16 + idx, lang, s))
    return sorted(res)


def main():
    if len(sys.argv) < 2:
        print("usage: pe_rsrc_strings.py <pe> [<pe>...]", file=sys.stderr)
        sys.exit(1)
    for path in sys.argv[1:]:
        if len(sys.argv) > 2:
            print(f"# === {path} ===")
        for sid, lang, s in rsrc_strings(path):
            s_clean = s.replace('\r', '\\r').replace('\n', '\\n').replace('\t', '\\t')
            print(f"{sid}\t0x{lang:04x}\t{s_clean}")


if __name__ == '__main__':
    main()
