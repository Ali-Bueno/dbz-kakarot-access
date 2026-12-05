"""Render UAssetAPI JSON (UAssetGUI tojson) Kismet bytecode as compact pseudo-code.

Readable rather than complete: calls, variable reads/writes, branches, switch, casts, text/string
constants. Jumps show byte offsets; each top-level statement is labelled with its offset when the
size model reproduces the function's ScriptBytecodeSize (otherwise labels are dropped).
"""
import json
import re
import sys


def short(t):
    return t.split(".")[-1].split(",")[0]


class Ctx(object):
    def __init__(self, j):
        self.j = j
        self.ex = j["Exports"]
        self.im = j["Imports"]

    def pidx(self, i):
        """FPackageIndex int -> readable name."""
        if i is None:
            return "?"
        if isinstance(i, dict):
            i = i.get("Index", i.get("Old", 0))
        if i == 0:
            return "null"
        if i > 0:
            return self.ex[i - 1]["ObjectName"]
        im = self.im[-i - 1]
        return im["ObjectName"]

    def pidx_full(self, i):
        if isinstance(i, int) and i < 0:
            im = self.im[-i - 1]
            o = im.get("OuterIndex", 0)
            if o < 0:
                oi = self.im[-o - 1]["ObjectName"]
                if oi.startswith("Default__"):
                    oi = oi[9:]
                if not oi.startswith("/"):
                    return "%s.%s" % (oi, im["ObjectName"])
            return im["ObjectName"]
        return self.pidx(i)

    def prop(self, p):
        if p is None:
            return "?"
        if "Old" in p and p["Old"] is not None:
            return self.pidx(p["Old"])
        n = p.get("New") or {}
        path = n.get("Path") or []
        return ".".join(path) if path else "?"


def text_const(v):
    if not isinstance(v, dict):
        return repr(v)
    t = v.get("TextLiteralType", "")
    if "LocalizedText" in str(t):
        return 'Text(ns=%r key=%r "%s")' % (_s(v.get("LocalizationNamespace")), _s(v.get("LocalizationKey")),
                                           _s(v.get("SourceString")))
    if "LiteralString" in str(t):
        return 'Text("%s")' % _s(v.get("SourceString"))
    if "StringTable" in str(t):
        return "Text(table=%s key=%s)" % (_s(v.get("TableId")), _s(v.get("TableKey")))
    return "Text(%s)" % t


def _s(x):
    if isinstance(x, dict):
        return _s(x.get("Value"))
    return "" if x is None else str(x)


def val(c, e):
    """Expression -> string."""
    if e is None:
        return "null"
    if isinstance(e, list):
        return ", ".join(val(c, x) for x in e)
    t = short(e.get("$type", ""))
    g = e.get
    if t in ("EX_LocalVariable", "EX_InstanceVariable", "EX_DefaultVariable", "EX_LocalOutVariable",
             "EX_ClassSparseDataVariable"):
        pre = {"EX_InstanceVariable": "self.", "EX_LocalOutVariable": "out ", "EX_DefaultVariable": "default."}.get(t, "")
        return pre + c.prop(g("Variable"))
    if t == "EX_Self": return "self"
    if t == "EX_True": return "true"
    if t == "EX_False": return "false"
    if t in ("EX_Nothing", "EX_NoObject", "EX_NoInterface"): return "null"
    if t in ("EX_IntConst", "EX_FloatConst", "EX_ByteConst", "EX_Int64Const", "EX_UInt64Const", "EX_DoubleConst"):
        v = g("Value")
        return ("%.6g" % v) if isinstance(v, float) else str(v)
    if t in ("EX_IntZero",): return "0"
    if t in ("EX_IntOne",): return "1"
    if t in ("EX_StringConst", "EX_UnicodeStringConst"): return '"%s"' % g("Value")
    if t == "EX_NameConst": return "'%s'" % _s(g("Value"))
    if t == "EX_TextConst": return text_const(g("Value"))
    if t == "EX_ObjectConst": return "obj:" + c.pidx_full(g("Value"))
    if t == "EX_VectorConst":
        v = g("Value") or {}
        return "Vec(%s,%s,%s)" % (v.get("X"), v.get("Y"), v.get("Z"))
    if t == "EX_RotationConst":
        return "Rot(%s,%s,%s)" % (g("Pitch"), g("Yaw"), g("Roll"))
    if t in ("EX_Let",):
        return "%s = %s" % (val(c, g("Variable")), val(c, g("Expression")))
    if t in ("EX_LetBool", "EX_LetObj", "EX_LetWeakObjPtr", "EX_LetDelegate", "EX_LetMulticastDelegate", "EX_LetValueOnPersistentFrame"):
        return "%s = %s" % (val(c, g("VariableExpression")), val(c, g("AssignmentExpression")))
    if t in ("EX_Context", "EX_Context_FailSilent", "EX_ClassContext"):
        o = g("ObjectExpression") or {}
        if short(o.get("$type", "")) == "EX_ObjectConst" and c.pidx(o.get("Value")).startswith("Default__"):
            return val(c, g("ContextExpression"))      # static library call: drop the CDO prefix
        return "%s.%s" % (val(c, o), val(c, g("ContextExpression")))
    if t == "EX_InterfaceContext": return val(c, g("InterfaceValue"))
    if t == "EX_StructMemberContext":
        return "%s.%s" % (val(c, g("StructExpression")), c.prop(g("StructMemberExpression")))
    if t in ("EX_FinalFunction", "EX_LocalFinalFunction", "EX_CallMath"):
        return "%s(%s)" % (c.pidx_full(g("StackNode")), val(c, g("Parameters")))
    if t in ("EX_VirtualFunction", "EX_LocalVirtualFunction"):
        return "%s(%s)" % (_s(g("VirtualFunctionName")), val(c, g("Parameters")))
    if t == "EX_CallMulticastDelegate":
        return "broadcast %s(%s)" % (val(c, g("Delegate")), val(c, g("Parameters")))
    if t in ("EX_AddMulticastDelegate", "EX_RemoveMulticastDelegate"):
        return "%s %s %s" % (val(c, g("Delegate")), "+=" if "Add" in t else "-=", val(c, g("DelegateToAdd") or g("DelegateToRemove")))
    if t == "EX_ClearMulticastDelegate": return "clear %s" % val(c, g("DelegateToClear"))
    if t == "EX_BindDelegate": return "bind %s <- %s.%s" % (val(c, g("Delegate")), val(c, g("ObjectTerm")), _s(g("FunctionName")))
    if t == "EX_InstanceDelegate": return "delegate(%s)" % _s(g("FunctionName"))
    if t in ("EX_Return",): return "return %s" % val(c, g("ReturnExpression")) if g("ReturnExpression") and short(g("ReturnExpression").get("$type", "")) != "EX_Nothing" else "return"
    if t == "EX_Jump": return "goto @%s" % g("CodeOffset")
    if t == "EX_JumpIfNot": return "if !(%s) goto @%s" % (val(c, g("BooleanExpression")), g("CodeOffset"))
    if t == "EX_ComputedJump": return "goto *%s" % val(c, g("CodeOffsetExpression"))
    if t == "EX_PushExecutionFlow": return "push @%s" % g("PushingAddress")
    if t == "EX_PopExecutionFlow": return "pop"
    if t == "EX_PopExecutionFlowIfNot": return "if !(%s) pop" % val(c, g("BooleanExpression"))
    if t in ("EX_EndOfScript",): return "end"
    if t in ("EX_DynamicCast", "EX_MetaCast", "EX_ObjToInterfaceCast", "EX_CrossInterfaceCast", "EX_InterfaceToObjCast"):
        return "cast<%s>(%s)" % (c.pidx(g("ClassPtr")), val(c, g("Target")))
    if t == "EX_PrimitiveCast":
        return "(%s)%s" % (str(g("ConversionType")).replace("ECastToken::", ""), val(c, g("Target")))
    if t == "EX_StructConst":
        return "%s{%s}" % (c.pidx(g("Struct")), val(c, g("Value")))
    if t in ("EX_SetArray", "EX_SetSet", "EX_SetMap"):
        return "%s = [%s]" % (val(c, g("AssigningProperty")), val(c, g("Elements")))
    if t in ("EX_ArrayConst",):
        return "[%s]" % val(c, g("Elements"))
    if t == "EX_SwitchValue":
        cases = "; ".join("%s: %s" % (val(c, x.get("CaseIndexValueTerm")), val(c, x.get("CaseTerm"))) for x in (g("Cases") or []))
        return "switch(%s){%s; default: %s}" % (val(c, g("IndexTerm")), cases, val(c, g("DefaultTerm")))
    if t == "EX_ArrayGetByRef":
        return "%s[%s]" % (val(c, g("ArrayExpression")), val(c, g("ArrayIndex")))
    if t == "EX_Skip": return val(c, g("SkipExpression"))
    if t == "EX_SkipOffsetConst": return "skip+%s" % g("Value")
    if t in ("EX_Tracepoint", "EX_WireTracepoint", "EX_InstrumentationEvent", "EX_Breakpoint"): return ""
    if t == "EX_AssertingCastMarker": return ""
    # generic fallback
    args = []
    for k, v in e.items():
        if k in ("$type", "Token", "Inst"):
            continue
        if isinstance(v, dict) and "$type" in v:
            args.append(val(c, v))
        elif isinstance(v, list) and v and isinstance(v[0], dict) and "$type" in v[0]:
            args.append("[" + val(c, v) + "]")
        elif not isinstance(v, (dict, list)):
            args.append("%s=%s" % (k, v))
    return "%s(%s)" % (t.replace("EX_", ""), ", ".join(args))


# ---- size model (UE 4.21, 64-bit script pointers) ---------------------------------
class Unsized(Exception):
    pass


def size(e):
    if e is None:
        return 1
    if isinstance(e, list):
        return sum(size(x) for x in e)
    t = short(e.get("$type", ""))
    g = e.get
    P = 8
    if t in ("EX_LocalVariable", "EX_InstanceVariable", "EX_DefaultVariable", "EX_LocalOutVariable",
             "EX_ClassSparseDataVariable"): return 1 + P
    if t in ("EX_Self", "EX_True", "EX_False", "EX_Nothing", "EX_NoObject", "EX_NoInterface", "EX_IntZero",
             "EX_IntOne", "EX_EndOfScript", "EX_PopExecutionFlow", "EX_EndFunctionParms", "EX_EndArray",
             "EX_EndStructConst", "EX_EndSet", "EX_EndMap", "EX_EndArrayConst", "EX_EndSetConst",
             "EX_EndMapConst", "EX_Breakpoint", "EX_WireTracepoint", "EX_Tracepoint", "EX_DeprecatedOp4A"): return 1
    if t in ("EX_IntConst", "EX_FloatConst"): return 5
    if t in ("EX_Int64Const", "EX_UInt64Const", "EX_DoubleConst"): return 9
    if t == "EX_ByteConst": return 2
    if t == "EX_StringConst": return 2 + len(g("Value").encode("utf-8"))
    if t == "EX_UnicodeStringConst": return 3 + 2 * len(g("Value"))
    if t == "EX_NameConst": return 13
    if t == "EX_ObjectConst": return 1 + P
    if t == "EX_VectorConst": return 13
    if t == "EX_RotationConst": return 13
    if t == "EX_TextConst":
        v = g("Value") or {}
        ty = str(v.get("TextLiteralType", ""))
        n = 2
        def ss(x):
            return size(x) if isinstance(x, dict) and "$type" in x else 0
        if "Empty" in ty: return n
        if "LocalizedText" in ty:
            return n + ss(v.get("LocalizedSource")) + ss(v.get("LocalizedKey")) + ss(v.get("LocalizedNamespace"))
        if "LiteralString" in ty: return n + ss(v.get("LiteralValue"))
        if "InvariantText" in ty: return n + ss(v.get("LiteralValue") or v.get("InvariantLiteralString"))
        raise Unsized(t)
    if t == "EX_Let": return 1 + P + size(g("Variable")) + size(g("Expression"))
    if t in ("EX_LetBool", "EX_LetObj", "EX_LetWeakObjPtr", "EX_LetDelegate", "EX_LetMulticastDelegate"):
        return 1 + size(g("VariableExpression")) + size(g("AssignmentExpression"))
    if t in ("EX_Context", "EX_Context_FailSilent", "EX_ClassContext"):
        return 1 + size(g("ObjectExpression")) + 4 + P + size(g("ContextExpression"))
    if t == "EX_InterfaceContext": return 1 + size(g("InterfaceValue"))
    if t == "EX_StructMemberContext": return 1 + P + size(g("StructExpression"))
    if t in ("EX_FinalFunction", "EX_LocalFinalFunction", "EX_CallMath"):
        return 1 + P + size(g("Parameters")) + 1
    if t in ("EX_VirtualFunction", "EX_LocalVirtualFunction"):
        return 1 + 12 + size(g("Parameters")) + 1
    if t == "EX_CallMulticastDelegate": return 1 + P + size(g("Delegate")) + size(g("Parameters")) + 1
    if t == "EX_Return": return 1 + size(g("ReturnExpression"))
    if t == "EX_Jump": return 5
    if t == "EX_JumpIfNot": return 5 + size(g("BooleanExpression"))
    if t == "EX_ComputedJump": return 1 + size(g("CodeOffsetExpression"))
    if t == "EX_PushExecutionFlow": return 5
    if t == "EX_PopExecutionFlowIfNot": return 1 + size(g("BooleanExpression"))
    if t in ("EX_DynamicCast", "EX_MetaCast", "EX_ObjToInterfaceCast", "EX_CrossInterfaceCast", "EX_InterfaceToObjCast"):
        return 1 + P + size(g("Target"))
    if t == "EX_PrimitiveCast": return 2 + size(g("Target"))
    if t == "EX_StructConst": return 1 + P + 4 + size(g("Value")) + 1
    if t == "EX_SetArray": return 1 + size(g("AssigningProperty")) + size(g("Elements")) + 1
    if t == "EX_ArrayConst": return 1 + P + 4 + size(g("Elements")) + 1
    if t == "EX_SwitchValue":
        s = 1 + 2 + 4 + size(g("IndexTerm"))
        for x in g("Cases") or []:
            s += size(x.get("CaseIndexValueTerm")) + 4 + size(x.get("CaseTerm"))
        return s + size(g("DefaultTerm"))
    if t == "EX_SkipOffsetConst": return 5
    if t == "EX_InstanceDelegate": return 9
    if t == "EX_BindDelegate": return 1 + 12 + size(g("Delegate")) + size(g("ObjectTerm"))
    if t in ("EX_AddMulticastDelegate", "EX_RemoveMulticastDelegate"):
        return 1 + size(g("Delegate")) + size(g("DelegateToAdd") or g("DelegateToRemove"))
    if t == "EX_ClearMulticastDelegate": return 1 + size(g("DelegateToClear"))
    if t == "EX_ArrayGetByRef": return 1 + size(g("ArrayExpression")) + size(g("ArrayIndex"))
    if t == "EX_Skip": return 5 + size(g("SkipExpression"))
    if t == "EX_InstrumentationEvent": raise Unsized(t)
    raise Unsized(t)


def is_uber_name(n):
    return n.startswith("ExecuteUbergraph")


def render(jp, a):
    j = json.load(open(jp, encoding="utf-8"))
    c = Ctx(j)
    funcs = [e for e in c.ex if e["$type"].endswith("FunctionExport, UAssetAPI")]
    rx = re.compile(a.func, re.I) if a.func else None
    if a.func and a.func.lower() in ("uber", "ubergraph"):
        rx = re.compile(r"^ExecuteUbergraph", re.I)
    shown = [f for f in funcs if rx is None or rx.search(f["ObjectName"])]
    names = ", ".join(f["ObjectName"] for f in funcs)
    sys.stdout.write("# %s: %d functions: %s\n" % (re.sub(r"^.*?[/\\](original|hd)[/\\]", "", jp).replace("\\", "/"), len(funcs), names if len(names) < 600 else names[:600] + "..."))
    if not a.func and len(funcs) > 8 and not a.full:
        sys.stdout.write("# (many functions: use --func <regex> to render selected ones, --full for all)\n")
        return
    # event stubs: name -> ubergraph entry offset
    entries = {}
    for f in funcs:
        for ex in f.get("ScriptBytecode") or []:
            t = short(ex.get("$type", ""))
            if t in ("EX_LocalFinalFunction", "EX_FinalFunction") and c.pidx(ex.get("StackNode")).startswith("ExecuteUbergraph"):
                ps = ex.get("Parameters") or []
                if ps and short(ps[0].get("$type", "")) == "EX_IntConst":
                    entries.setdefault(ps[0]["Value"], []).append(f["ObjectName"])
    shown_count = 0
    for f in shown:
        bc = f.get("ScriptBytecode") or []
        total = f.get("ScriptBytecodeSize")
        labels = None
        why = ""
        try:
            off = 0
            labels = []
            for ex in bc:
                labels.append(off)
                off += size(ex)
            why = ""
            if total is not None and off != total:
                labels = None
                why = "size model %d != %d" % (off, total)
        except Unsized as ex:
            labels = None
            why = "unsized " + str(ex)
        fl = str(f.get("FunctionFlags", "")).replace("FUNC_", "")
        st = [x for x in bc if short(x.get("$type", "")) not in ("EX_Return", "EX_Nothing", "EX_EndOfScript")]
        if (len(st) == 1 and short(st[0].get("$type", "")) in ("EX_LocalFinalFunction", "EX_FinalFunction")
                and c.pidx(st[0].get("StackNode")).startswith("ExecuteUbergraph") and not is_uber_name(f["ObjectName"])):
            ps = st[0].get("Parameters") or []
            sys.stdout.write("\nfunc %s  [%s]  => ubergraph entry @%s\n" % (f["ObjectName"], fl, ps[0].get("Value") if ps else "?"))
            shown_count += 1
            continue
        sys.stdout.write("\nfunc %s  [%s]%s\n" % (f["ObjectName"], fl, "" if labels else "  (offsets unavailable: %s)" % why))
        is_uber = f["ObjectName"].startswith("ExecuteUbergraph")
        n = 0
        for k, ex in enumerate(bc):
            s = val(c, ex)
            if not s or s == "end":
                continue
            lab = ("@%d" % labels[k]) if labels else ""
            ev = ""
            if labels and is_uber and labels[k] in entries:
                ev = "   <== event " + "/".join(entries[labels[k]])
            n += 1
            if not a.full and n > a.limit:
                sys.stdout.write("  ... (%d statements total; --limit N / --full)\n" % len([1 for x in bc]))
                break
            sys.stdout.write("  %-6s %s%s\n" % (lab, s, ev))
        shown_count += 1
    if shown_count == 0:
        sys.stdout.write("no function matches\n")
