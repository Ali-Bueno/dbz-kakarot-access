"""Minimal cooked-asset reader for DRAGON BALL Z: KAKAROT (Unreal 4.21, unversioned package
header, TAGGED properties). Stdlib only.

What it gives you: name table, imports, exports (class / outer / name / byte range) and a generic
tagged-property decoder that returns plain Python values. Anything it cannot decode is skipped
by the tag's Size and shown as ``Unparsed(type)``, so a new struct never aborts a dump.

FName convention: (index, number) with number = suffix + 1, 0 meaning no suffix.
"""
import struct

PACKAGE_TAG = 0x9E2A83C1


class Unparsed(object):
    def __init__(self, ptype, size=0):
        self.ptype, self.size = ptype, size

    def __repr__(self):
        return "<%s %dB>" % (self.ptype, self.size)


class Ref(object):
    """Object reference: package index (<0 import, >0 export, 0 null)."""
    __slots__ = ("idx",)

    def __init__(self, idx):
        self.idx = idx

    def __repr__(self):
        return "Ref(%d)" % self.idx


class Text(object):
    """FText. kind 'base' has namespace/key/source; others carry only what we could read."""

    def __init__(self, kind, ns=None, key=None, src=None):
        self.kind, self.ns, self.key, self.src = kind, ns, key, src

    def __repr__(self):
        return "Text(%s:%s=%r)" % (self.ns, self.key, self.src)


class Enum(str):
    pass


class Struct(object):
    def __init__(self, stype, value):
        self.stype, self.value = stype, value  # value: dict for tagged, tuple/other for atomic

    def __repr__(self):
        return "%s%r" % (self.stype, self.value)


class R(object):
    def __init__(self, buf, off=0):
        self.b, self.o = buf, off

    def i32(self):
        v = struct.unpack_from("<i", self.b, self.o)[0]; self.o += 4; return v

    def u32(self):
        v = struct.unpack_from("<I", self.b, self.o)[0]; self.o += 4; return v

    def i64(self):
        v = struct.unpack_from("<q", self.b, self.o)[0]; self.o += 8; return v

    def u8(self):
        v = self.b[self.o]; self.o += 1; return v

    def i8(self):
        v = struct.unpack_from("<b", self.b, self.o)[0]; self.o += 1; return v

    def f32(self):
        v = struct.unpack_from("<f", self.b, self.o)[0]; self.o += 4; return v

    def fstring(self):
        n = self.i32()
        if n == 0:
            return ""
        if n < 0:
            s = self.b[self.o:self.o - 2 * n - 2].decode("utf-16-le", "replace"); self.o += -2 * n
            return s
        s = self.b[self.o:self.o + n - 1].decode("utf-8", "replace"); self.o += n
        return s


ATOMIC = {"Vector": "<3f", "Rotator": "<3f", "Vector2D": "<2f", "Vector4": "<4f", "Quat": "<4f",
          "LinearColor": "<4f", "Color": "<4B", "IntPoint": "<2i", "Plane": "<4f"}


class Package(object):
    def __init__(self, uasset, uexp=None):
        self.uasset, self.uexp = uasset, uexp
        r = R(uasset)
        if r.u32() != PACKAGE_TAG:
            raise ValueError("not a UE package")
        legacy = r.i32()
        if legacy != -4:
            r.i32()
        self.ue4ver = r.i32()
        r.i32()
        ncv = r.i32()
        r.o += ncv * 20              # custom versions
        self.header_size = r.i32()
        r.fstring()
        r.u32()
        nc, no = r.i32(), r.i32()
        r.i32(); r.i32()
        ec, eo = r.i32(), r.i32()
        ic, io = r.i32(), r.i32()
        r.o = no
        self.names = []
        for _ in range(nc):
            self.names.append(r.fstring()); r.o += 4
        r.o = io
        self.imports = []
        for _ in range(ic):
            pkg, cls = self.fname(r), self.fname(r)
            outer = r.i32()
            self.imports.append({"package": pkg, "class": cls, "outer": outer, "name": self.fname(r)})
        r.o = eo
        self.exports = []
        for _ in range(ec):
            cls, sup, tmpl, outer = r.i32(), r.i32(), r.i32(), r.i32()
            name = self.fname(r)
            r.u32()
            size, off = r.i64(), r.i64()
            r.o += 12 + 16 + 4 + 8 + 20
            self.exports.append({"class": cls, "super": sup, "outer": outer, "name": name,
                                 "size": size, "start": off - self.header_size})
        self._cache = {}

    def fname(self, r):
        i, n = r.i32(), r.i32()
        base = self.names[i] if 0 <= i < len(self.names) else "?%d" % i
        return base if n == 0 else "%s_%d" % (base, n - 1)

    # ---- index helpers -------------------------------------------------
    def obj_name(self, idx):
        if idx > 0:
            return self.exports[idx - 1]["name"]
        if idx < 0:
            return self.imports[-idx - 1]["name"]
        return None

    def class_name(self, exp):
        return self.obj_name(exp["class"]) or "?"

    def import_package(self, idx):
        """Package path of an import (walk outers to the top)."""
        seen = 0
        while idx < 0 and seen < 20:
            imp = self.imports[-idx - 1]
            if imp["outer"] == 0:
                return imp["name"]
            idx = imp["outer"]; seen += 1
        return None

    # ---- properties ----------------------------------------------------
    def props(self, i):
        """Decoded property dict of export i (1-based package index)."""
        if i in self._cache:
            return self._cache[i]
        e = self.exports[i - 1]
        r = R(self.uexp, e["start"])
        try:
            d = self.read_props(r, e["start"] + e["size"])
        except Exception as ex:  # noqa
            d = {"<error>": repr(ex)}
        self._cache[i] = d
        return d

    def read_props(self, r, limit=None):
        out = {}
        while True:
            name = self.fname(r)
            if name == "None":
                break
            ptype = self.fname(r)
            size, aidx = r.i32(), r.i32()
            extra = None
            if ptype == "StructProperty":
                extra = self.fname(r); r.o += 16
            elif ptype == "BoolProperty":
                bval = r.u8()
            elif ptype in ("ByteProperty", "EnumProperty", "ArrayProperty", "SetProperty", "MapProperty"):
                extra = self.fname(r)
                if ptype == "MapProperty":
                    extra = (extra, self.fname(r))
            if r.u8():
                r.o += 16
            start = r.o
            try:
                v = bval if ptype == "BoolProperty" else self.read_value(r, ptype, extra, size)
            except Exception:
                v = Unparsed(ptype, size)
            r.o = start + size
            key = name if aidx == 0 else "%s[%d]" % (name, aidx)
            out[key] = v
        return out

    def read_value(self, r, ptype, extra, size):
        if ptype == "IntProperty": return r.i32()
        if ptype == "UInt32Property": return r.u32()
        if ptype == "Int64Property": return r.i64()
        if ptype == "Int16Property": return struct.unpack_from("<h", r.b, r.o)[0]
        if ptype == "UInt16Property": return struct.unpack_from("<H", r.b, r.o)[0]
        if ptype == "Int8Property": return r.i8()
        if ptype == "FloatProperty": return round(r.f32(), 4)
        if ptype == "DoubleProperty": return struct.unpack_from("<d", r.b, r.o)[0]
        if ptype in ("StrProperty",): return r.fstring()
        if ptype == "NameProperty": return self.fname(r)
        if ptype in ("ObjectProperty", "InterfaceProperty"): return Ref(r.i32())
        if ptype in ("SoftObjectProperty", "AssetObjectProperty"):
            return Enum(self.fname(r) + "/" + (r.fstring() or "")) if size >= 12 else Unparsed(ptype, size)
        if ptype == "ByteProperty":
            if extra and extra != "None":
                return Enum(self.fname(r)) if size == 8 else r.u8()
            return r.u8()
        if ptype == "EnumProperty": return Enum(self.fname(r))
        if ptype == "TextProperty": return self.read_text(r, size)
        if ptype == "StructProperty": return self.read_struct(r, extra, size)
        if ptype == "ArrayProperty": return self.read_array(r, extra, size)
        return Unparsed(ptype, size)

    def read_text(self, r, size):
        end = r.o + size
        flags = r.u32()
        hist = r.i8()
        if hist == 0:
            return Text("base", r.fstring(), r.fstring(), r.fstring())
        if hist == -1:
            has = r.i32()
            return Text("none", src=r.fstring() if has else None)
        if hist == 11:  # string table entry
            tbl = self.fname(r)
            return Text("table", ns=tbl, key=r.fstring())
        return Text("hist%d" % hist)

    def read_struct(self, r, stype, size):
        if stype in ATOMIC and size == struct.calcsize(ATOMIC[stype]):
            v = struct.unpack_from(ATOMIC[stype], r.b, r.o)
            return Struct(stype, tuple(round(x, 3) if isinstance(x, float) else x for x in v))
        if stype == "Guid":
            return Struct(stype, r.b[r.o:r.o + 16].hex())
        if stype in ("SoftObjectPath", "SoftClassPath") and size > 8:
            return Struct(stype, (self.fname(r), r.fstring()))
        return Struct(stype, self.read_props(r))

    def read_array(self, r, inner, size):
        n = r.i32()
        if n < 0 or n > 1000000:
            raise ValueError("bad array")
        out = []
        if inner == "StructProperty":
            if n == 0:
                return out
            self.fname(r); self.fname(r)
            ssize = r.i32(); r.i32()
            stype = self.fname(r); r.o += 16
            r.u8()
            for _ in range(n):
                s0 = r.o
                out.append(self.read_struct(r, stype, ssize // n if stype in ATOMIC else 0))
                if stype not in ATOMIC and stype != "Guid":
                    pass
            return out
        for _ in range(n):
            if inner == "ObjectProperty": out.append(Ref(r.i32()))
            elif inner == "NameProperty": out.append(self.fname(r))
            elif inner == "IntProperty": out.append(r.i32())
            elif inner == "FloatProperty": out.append(round(r.f32(), 4))
            elif inner == "StrProperty": out.append(r.fstring())
            elif inner == "BoolProperty": out.append(bool(r.u8()))
            elif inner == "ByteProperty": out.append(r.u8())
            elif inner == "TextProperty": out.append(self.read_text(r, 0))
            else:
                raise ValueError("array of " + inner)
        return out

    # ---- data tables ---------------------------------------------------
    def datatable(self):
        """-> (row_struct_name, [(row_key, props_dict)...]) for the first DataTable export."""
        for i, e in enumerate(self.exports, 1):
            if self.class_name(e) == "DataTable":
                r = R(self.uexp, e["start"])
                head = self.read_props(r)
                rs = head.get("RowStruct")
                rsn = self.obj_name(rs.idx) if isinstance(rs, Ref) else None
                r.i32()
                n = r.i32()
                rows = []
                for _ in range(n):
                    key = self.fname(r)
                    rows.append((key, self.read_props(r)))
                return rsn, rows
        raise ValueError("no DataTable export")


def load(path_no_ext):
    a = open(path_no_ext + ".uasset", "rb").read()
    try:
        x = open(path_no_ext + ".uexp", "rb").read()
    except FileNotFoundError:
        x = None
    return Package(a, x)
