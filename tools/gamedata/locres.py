"""Unreal .locres reader (Compact v1, Optimized v2, Optimized_CityHash64_UTF16 v3; legacy files
without the magic are rejected). Returns {namespace: {key: text}}."""
import struct

MAGIC = struct.pack("<4I", 0x7574140E, 0xFC034A67, 0x9D90154A, 0x1B7F37C3)


def _fstr(b, o):
    n = struct.unpack_from("<i", b, o)[0]; o += 4
    if n == 0:
        return "", o
    if n < 0:
        s = b[o:o - 2 * n - 2].decode("utf-16-le", "replace"); return s, o - 2 * n
    return b[o:o + n - 1].decode("utf-8", "replace"), o + n


def parse(path):
    b = open(path, "rb").read()
    if b[:16] != MAGIC:
        raise ValueError("legacy/unknown locres (no magic): " + path)
    ver = b[16]
    o = 17
    strings = None
    if ver >= 1:
        off = struct.unpack_from("<q", b, o)[0]; o += 8
        p = off
        n = struct.unpack_from("<i", b, p)[0]; p += 4
        strings = []
        for _ in range(n):
            s, p = _fstr(b, p)
            if ver >= 2:
                p += 4
            strings.append(s)
    if ver >= 3:
        o += 4  # total entries count
    nns = struct.unpack_from("<I", b, o)[0]; o += 4
    out = {}
    for _ in range(nns):
        if ver >= 2:
            o += 4
        ns, o = _fstr(b, o)
        nk = struct.unpack_from("<I", b, o)[0]; o += 4
        d = out.setdefault(ns, {})
        for _ in range(nk):
            if ver >= 2:
                o += 4
            key, o = _fstr(b, o)
            o += 4  # source string hash
            if strings is not None:
                idx = struct.unpack_from("<i", b, o)[0]; o += 4
                d[key] = strings[idx] if 0 <= idx < len(strings) else ""
            else:
                d[key], o = _fstr(b, o)
    return out
