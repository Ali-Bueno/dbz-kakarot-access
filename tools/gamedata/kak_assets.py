#!/usr/bin/env python3
"""Offline asset research toolkit for DRAGON BALL Z: KAKAROT (Original edition, UE 4.21).

    python tools/gamedata/kak_assets.py <command> ...      (see README.md)

Commands: find extract json widget table text key bp grep
"""
import argparse
import json
import os
import re
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import uasset  # noqa: E402
import locres  # noqa: E402

REPO = os.path.abspath(os.path.join(HERE, "..", ".."))
GAME = os.environ.get("KAK_GAME", r"D:\games\steam\steamapps\common\DRAGON BALL Z KAKAROT")
REPAK = os.environ.get("KAK_REPAK", r"D:\code\tools\repak\repak.exe")
INDEX = os.environ.get("KAK_INDEX", r"D:\code\tools\repak\pak_index.txt")
UAG = os.environ.get("KAK_UASSETGUI", r"D:\code\tools\uassetgui\UAssetGUI.exe")
ASSETS = os.environ.get("KAK_CACHE", os.path.join(REPO, "code", "assets"))
EDITIONS = {
    "original": dict(ver="VER_UE4_21", cache=os.path.join(ASSETS, "original"),
                     paks=[GAME + r"\AT\Content\Paks\pakchunk%d-WindowsNoEditor.pak" % i for i in (0, 1)]),
    "hd": dict(ver="VER_UE4_27", cache=os.path.join(ASSETS, "hd"),
               paks=[GAME + r"\dlc\Remaster\AT\Content\Paks\pakchunk%d-WindowsNoEditor.pak" % i for i in (0, 1)]),
}
ED = "original"
UE_VER = EDITIONS[ED]["ver"]
PAKS = EDITIONS[ED]["paks"]
CACHE = EDITIONS[ED]["cache"]


def use_edition(name):
    global ED, UE_VER, PAKS, CACHE, _index
    ED = name
    UE_VER, PAKS, CACHE = EDITIONS[name]["ver"], EDITIONS[name]["paks"], EDITIONS[name]["cache"]
    _index = None

LANG_DIRS = {"es": "es_MX", "en": "en_US", "fr": "fr_FR", "de": "de_DE", "it": "it_IT", "pt": "pt_BR",
             "ja": "ja_JP", "ko": "ko_KR", "pl": "pl_PL", "ru": "ru_RU", "ar": "ar_AE",
             "zh": "zh_CN"}


def out(s=""):
    sys.stdout.write(s + "\n")


# ---------------------------------------------------------------- index / extraction
_index = None


def index():
    global _index
    if _index is None:
        with open(INDEX, encoding="utf-8", errors="replace") as f:
            _index = [l.rstrip("\r\n") for l in f if l.strip()]
    return _index


def cpath(p):
    return os.path.join(CACHE, *p.split("/"))


def extract_paths(paths):
    """Extract exact index paths into CACHE (skips cached files). Returns count extracted."""
    todo = [p for p in paths if not os.path.exists(cpath(p))]
    if not todo:
        return 0
    os.makedirs(CACHE, exist_ok=True)
    from concurrent.futures import ThreadPoolExecutor

    def one(p):
        # `repak get` is ~0.2 s per file; `unpack -i` is far slower once there are many includes.
        for pak in PAKS:
            r = subprocess.run([REPAK, "get", pak, p], capture_output=True)
            if r.returncode == 0 and r.stdout:
                dst = cpath(p)
                os.makedirs(os.path.dirname(dst), exist_ok=True)
                with open(dst + ".part", "wb") as f:
                    f.write(r.stdout)
                os.replace(dst + ".part", dst)
                return
    with ThreadPoolExecutor(8) as ex:
        list(ex.map(one, todo))
    missing = [p for p in todo if not os.path.exists(cpath(p))]
    if missing:
        sys.stderr.write("not found in paks: %d (e.g. %s)\n" % (len(missing), missing[0]))
    return len(todo) - len(missing)


def companions(path):
    """.uasset -> also its .uexp (and .ubulk when indexed)."""
    base, ext = os.path.splitext(path)
    if ext.lower() == ".uasset":
        return [path, base + ".uexp"]
    return [path]


def cmd_find(a):
    rx = re.compile(a.regex, re.I)
    hits = [p for p in index() if rx.search(p) and (a.all or not p.endswith((".uexp", ".ubulk", ".uptnl")))]
    for p in hits[:a.limit]:
        out(p)
    if len(hits) > a.limit:
        out("... %d more (use --limit N)" % (len(hits) - a.limit))
    if not hits:
        out("no match")


def resolve_regex(arg, exts=(".uasset",)):
    rx = re.compile(arg, re.I)
    return [p for p in index() if p.lower().endswith(exts) and rx.search(p)]


def cmd_extract(a):
    hits = resolve_regex(a.target, (".uasset", ".locres", ".uexp", ".ubulk", ".ini", ".json", ".txt", ".bin"))
    paths = []
    for p in hits:
        paths += companions(p)
    paths = list(dict.fromkeys(paths))
    if len(paths) > a.max:
        out("%d files match; refusing above --max %d. Narrow the regex or raise --max." % (len(paths), a.max))
        return
    n = extract_paths(paths)
    out("matched %d files, extracted %d new, cache: %s" % (len(paths), n, CACHE))
    if len(hits) <= 5:
        for p in hits:
            out("  " + p)


def asset(arg, auto=True):
    """Resolve an asset argument to a cache path WITHOUT extension, extracting if needed.
    Accepts a full/partial path, a bare asset name, or a regex over index paths."""
    base = re.sub(r"\.(uasset|uexp|json)$", "", arg.replace("\\", "/"))
    if base.startswith("Content/"):
        base = "AT/" + base
    paths = set(index())
    cands = []
    if base + ".uasset" in paths:
        cands = [base + ".uasset"]
    else:
        stem = base.split("/")[-1] + ".uasset"
        cands = [p for p in index() if p.endswith("/" + stem) and p.endswith(base + ".uasset")]
        if not cands:
            try:
                rx = re.compile(base, re.I)
                cands = [p for p in index() if p.endswith(".uasset") and rx.search(p)]
            except re.error:
                pass
    if not cands:
        sys.exit("asset not found: %s (try: find <regex>)" % arg)
    if len(cands) > 1:
        sys.stderr.write("ambiguous (%d matches); first 15, give a longer path:\n" % len(cands))
        for p in cands[:15]:
            sys.stderr.write("  " + p + "\n")
        sys.exit(2)
    if auto:
        extract_paths(companions(cands[0]))
    return cpath(cands[0])[:-7]


def rel(cp):
    return os.path.relpath(cp, CACHE).replace("\\", "/")


# ---------------------------------------------------------------- UAssetGUI JSON
def make_json(base, quiet=False):
    jp = base + ".json"
    if os.path.exists(jp) and os.path.getsize(jp) > 0:
        return jp
    if not os.path.exists(UAG):
        sys.exit("UAssetGUI not found at %s (see README)" % UAG)
    if os.path.exists(jp):
        os.remove(jp)
    p = subprocess.Popen([UAG, "tojson", base + ".uasset", jp, UE_VER], stdout=subprocess.DEVNULL,
                         stderr=subprocess.DEVNULL)
    t0 = time.time()
    last = -1
    while time.time() - t0 < 600:
        time.sleep(0.5)
        if p.poll() is not None and os.path.exists(jp):
            sz = os.path.getsize(jp)
            if sz == last and sz > 0:
                break
            last = sz
        elif p.poll() is not None and time.time() - t0 > 5:
            sys.exit("UAssetGUI failed for " + rel(base))
    return jp


def cmd_json(a):
    base = asset(a.asset)
    jp = make_json(base)
    out("%s (%.1f MB)" % (jp, os.path.getsize(jp) / 1e6))


# ---------------------------------------------------------------- localization
_msgs = {}


def lang_dir(lang):
    return LANG_DIRS.get(lang.lower().split("-")[0], lang) if len(lang) <= 3 else lang


def detect_plat(ld):
    avail = set(m.group(1) for p in index() for m in [re.match(r"AT/Content/Message/(PLAT_[A-Z])/%s/messageData\.uasset$" % ld, p)] if m)
    for pl in ("PLAT_W", "PLAT_G", "PLAT_P", "PLAT_X"):
        if pl in avail:
            return pl
    return None


def messages(lang="es", plat=None):
    """{key: (speaker, text)} from the game's messageData DataTable of one language."""
    ld = lang_dir(lang)
    k = (ED, ld, plat)
    if k in _msgs:
        return _msgs[k]
    plat = plat or detect_plat(ld)
    if not plat:
        sys.exit("no messageData for language %s (dir %s)" % (lang, ld))
    p = "AT/Content/Message/%s/%s/messageData" % (plat, ld)
    extract_paths([p + ".uasset", p + ".uexp"])
    pkg = uasset.load(cpath(p))
    _, rows = pkg.datatable()
    d = {kk: (v.get("SpeakerID", ""), v.get("Message", "")) for kk, v in rows}
    _msgs[k] = d
    return d


def msg_langs():
    return sorted(set(m.group(1) for p in index() for m in [re.match(r"AT/Content/Message/PLAT_[WG]/([^/]+)/messageData\.uasset$", p)] if m))


_locres = {}


def locres_files(lang):
    ld = lang_dir(lang)
    short = ld.split("_")[0]
    rx = re.compile(r"/Localization/[^/]+/(%s|%s)/[^/]+\.locres$" % (re.escape(ld.replace("_", "-")), re.escape(short)))
    return [p for p in index() if p.endswith(".locres") and rx.search(p)]


def locres_all(lang):
    if lang in _locres:
        return _locres[lang]
    files = locres_files(lang)
    extract_paths(files)
    rows = []
    for p in files:
        try:
            for ns, kv in locres.parse(cpath(p)).items():
                for k, v in kv.items():
                    rows.append((ns, k, v, p))
        except Exception as ex:  # noqa
            sys.stderr.write("locres %s: %s\n" % (p, ex))
    _locres[lang] = rows
    return rows


def trunc(s, n):
    s = s.replace("\r", "").replace("\n", "\\n")
    return s if len(s) <= n else s[:n - 3] + "..."


def cmd_text(a):
    rx = re.compile(a.regex, re.I)
    lim = None if a.full else a.limit
    w = None if a.full else 160
    n = 0
    for k, (sp, t) in messages(a.lang).items():
        if (rx.search(k) if a.key else rx.search(t)):
            n += 1
            if lim is None or n <= lim:
                out("msg\t%s\t%s%s" % (k, ("[%s] " % sp) if sp else "", trunc(t, w) if w else t.replace("\n", "\\n")))
    if not a.nolocres:
        for ns, k, v, p in locres_all(a.lang):
            if (rx.search(k) if a.key else rx.search(v)):
                n += 1
                if lim is None or n <= lim:
                    out("loc\t%s:%s\t%s" % (ns, k, trunc(v, w) if w else v))
    if lim is not None and n > lim:
        out("... %d matches total (use --limit N / --full)" % n)
    if n == 0:
        out("no match")


def cmd_key(a):
    k = a.key.lower()
    found = False
    for ld in msg_langs():
        d = messages(ld)
        for kk, (sp, t) in d.items():
            if kk.lower() == k:
                out("%s\t%s%s" % (ld, ("[%s] " % sp) if sp else "", t.replace("\n", "\\n")))
                found = True
    for ld in sorted(set(LANG_DIRS.values())):
        for ns, kk, v, _ in locres_all(ld):
            if kk.lower() == k:
                out("loc %s\t%s:%s\t%s" % (ld, ns, kk, v))
                found = True
    if not found:
        out("key not found")


def msg_note(v, langs=("es",)):
    """If string v is a message key, return 'key->"text"' else None."""
    if not isinstance(v, str) or len(v) < 3:
        return None
    for l in langs:
        m = messages(l)
        t = m.get(v) or m.get(v + "_Name")
        if t is not None and t[1]:
            return '"%s"' % trunc(t[1], 70)
    return None


# ---------------------------------------------------------------- DataTable
def fmt_val(v, resolve=True):
    if isinstance(v, uasset.Ref):
        return "ref%d" % v.idx
    if isinstance(v, uasset.Text):
        return repr(v.src) if v.src else "Text(%s)" % v.key
    if isinstance(v, uasset.Struct):
        if isinstance(v.value, dict):
            return "{" + " ".join("%s=%s" % (k, fmt_val(x, False)) for k, x in v.value.items()) + "}"
        return "%s%s" % (v.stype, v.value)
    if isinstance(v, list):
        return "[" + ", ".join(fmt_val(x, False) for x in v) + "]"
    if isinstance(v, str):
        s = v.split("::")[-1] if "::" in v and " " not in v else v
        if resolve:
            n = msg_note(v)
            if n:
                return "%s=>%s" % (s, n)
        return s
    return str(v)


def cmd_table(a):
    base = asset(a.asset)
    pkg = uasset.load(base)
    rs, rows = pkg.datatable()
    rx = re.compile(a.rows, re.I) if a.rows else None
    sel = [(k, v) for k, v in rows if rx is None or rx.search(k) or any(
        isinstance(x, str) and rx.search(x) for x in v.values())]
    out("# %s  rowstruct=%s  rows=%d%s" % (rel(base), rs, len(rows), "  matched=%d" % len(sel) if rx else ""))
    if rows:
        out("# columns: " + ", ".join(rows[0][1].keys()))
    lim = len(sel) if a.full else a.limit
    for k, v in sel[:lim]:
        items = []
        for f, x in v.items():
            if not a.full and (x in ("", "None", 0, 0.0, False) or (isinstance(x, str) and x.endswith("::None"))
                               or x == "None/"):
                continue
            items.append("%s=%s" % (f, fmt_val(x, not a.raw)))
        out("%s: %s" % (k, " ".join(items)))
    if len(sel) > lim:
        out("... %d more rows (use --limit N / --full)" % (len(sel) - lim))


# ---------------------------------------------------------------- widgets
LAYOUT_SKIP = {"Slots", "Slot", "Content", "Font", "RenderTransform", "RenderTransformPivot", "Brush",
               "WidgetTree", "bCookedWidgetTree", "Decorators", "ColorAndOpacity"}


def cmd_widget(a):
    base = asset(a.asset)
    pkg = uasset.load(base)
    ex = pkg.exports
    # root widget tree: the WidgetTree whose outer is the Blueprint class export
    trees = [(i, e) for i, e in enumerate(ex, 1) if pkg.class_name(e) == "WidgetTree"]
    top = [t for t in trees if pkg.exports[t[1]["outer"] - 1]["class"] != 0 and
           pkg.class_name(pkg.exports[t[1]["outer"] - 1]) == "WidgetBlueprintGeneratedClass"
           or (t[1]["outer"] > 0 and pkg.exports[t[1]["outer"] - 1]["name"].endswith("_C"))]
    if not top:
        top = [t for t in trees if t[1]["outer"] > 0 and not pkg.class_name(ex[t[1]["outer"] - 1]).endswith("Widget")][:1]
    if not top:
        sys.exit("no WidgetTree in %s (not a widget blueprint?)" % rel(base))
    langs = ("es", "en")
    seen_text = []

    def class_label(e):
        c = e["class"]
        nm = pkg.obj_name(c) or "?"
        if c < 0 and nm.endswith("_C"):
            pk = pkg.import_package(c)
            return "%s{%s}" % (nm, pk.replace("/Game/", "") if pk else "?")
        return nm

    def describe(i, e, indent):
        p = pkg.props(i)
        bits = []
        vis = p.get("Visibility")
        if vis:
            bits.append("vis=" + str(vis).split("::")[-1])
        if p.get("bIsEnabled") is False:
            bits.append("disabled")
        for k, v in p.items():
            if isinstance(v, uasset.Text):
                bits.append(text_desc(k, v))
            elif k not in LAYOUT_SKIP and isinstance(v, str) and not isinstance(v, uasset.Enum) and len(v) > 2 \
                    and not k.startswith("b"):
                n = msg_note(v, langs)
                bits.append("%s=%s" % (k, repr(v)) + (("=>" + n) if n else ""))
        return bits

    def text_desc(k, v):
        if v.kind == "base":
            res = []
            for l in langs:
                t = None
                for ns, kk, tx, _ in locres_lookup(l, v.ns, v.key):
                    t = tx
                if t is None:
                    m = messages(l).get(v.key)
                    t = m[1] if m else None
                if t is not None:
                    res.append("%s:%r" % (l, trunc(t, 80)))
            return "%s[%s:%s]=%r %s" % (k, v.ns or "", v.key, trunc(v.src or "", 60), " ".join(res))
        return "%s=%s" % (k, v.kind)

    lines = []
    allowed_inline = a.inline

    def walk(i, indent, depth):
        e = ex[i - 1]
        p = pkg.props(i)
        bits = describe(i, e, indent)
        lines.append("%s%s [%s] %s" % ("  " * indent, e["name"], class_label(e), " ".join(bits)))
        # children
        kids = []
        for s in p.get("Slots", []) if isinstance(p.get("Slots"), list) else []:
            if isinstance(s, uasset.Ref) and s.idx > 0:
                sp = pkg.props(s.idx)
                c = sp.get("Content")
                if isinstance(c, uasset.Ref) and c.idx > 0:
                    kids.append(c.idx)
        sl = p.get("Content")
        if isinstance(sl, uasset.Ref) and sl.idx > 0:
            kids.append(sl.idx)
        for c in kids:
            walk(c, indent + 1, depth + 1)
        nt = p.get("WidgetTree")
        if isinstance(nt, uasset.Ref) and nt.idx > 0 and allowed_inline:
            r = pkg.props(nt.idx).get("RootWidget")
            if isinstance(r, uasset.Ref) and r.idx > 0:
                lines.append("%s  (inline tree)" % ("  " * indent))
                walk(r.idx, indent + 2, depth + 1)

    for i, e in top:
        root = pkg.props(i).get("RootWidget")
        if isinstance(root, uasset.Ref) and root.idx > 0:
            walk(root.idx, 0, 0)
    # class defaults (variables set on the blueprint's CDO) and animations
    cdo = [(i, e) for i, e in enumerate(ex, 1) if e["name"].startswith("Default__")]
    if a.defaults or a.full:
        for i, e in cdo:
            p = pkg.props(i)
            vals = ["%s=%s" % (k, fmt_val(v)) for k, v in p.items() if not isinstance(v, (uasset.Ref, uasset.Unparsed))]
            if vals:
                lines.append("defaults: " + " ".join(vals))
    anims = [e["name"] for e in ex if pkg.class_name(e) == "WidgetAnimation"]
    funcs = [e["name"] for e in ex if pkg.class_name(e) == "Function"]
    out("# %s  widgets=%d  anims=%s  functions=%s" % (rel(base), len(lines), ",".join(anims) or "-", ",".join(funcs) or "-"))
    cap = len(lines) if a.full else a.limit
    for l in lines[:cap]:
        out(l)
    if len(lines) > cap:
        out("... %d more lines (use --limit N / --full)" % (len(lines) - cap))


_lr_idx = {}


def locres_lookup(lang, ns, key):
    if lang not in _lr_idx:
        d = {}
        try:
            for n, k, v, p in locres_all(lang):
                d.setdefault((n, k), []).append((n, k, v, p))
        except SystemExit:
            pass
        _lr_idx[lang] = d
    return _lr_idx[lang].get((ns or "", key), [])


# ---------------------------------------------------------------- grep
def cmd_grep(a):
    needle = a.text.encode("utf-8")
    needle16 = a.text.encode("utf-16-le")
    if a.extract:
        hits = resolve_regex(a.extract)
        paths = []
        for p in hits:
            paths += companions(p)
        if len(paths) > a.max:
            sys.exit("%d files match --extract; raise --max to proceed" % len(paths))
        out("extracting %d files..." % len(paths))
        extract_paths(paths)
    n = 0
    scope = re.compile(a.scope, re.I) if a.scope else None
    for root, _, files in os.walk(CACHE):
        for f in files:
            if not f.endswith((".uasset",) + ((".uexp",) if a.deep else ())):
                continue
            fp = os.path.join(root, f)
            r = os.path.relpath(fp, CACHE).replace("\\", "/")
            if scope and not scope.search(r):
                continue
            try:
                b = open(fp, "rb").read()
            except OSError:
                continue
            if needle in b or needle16 in b:
                n += 1
                if n <= a.limit:
                    out(r)
    out("%d asset(s) mention %r%s" % (n, a.text, "" if a.deep else " (names only; --deep adds .uexp string data)"))


# ---------------------------------------------------------------- blueprint bytecode
def cmd_bp(a):
    import kismet
    base = asset(a.asset)
    jp = make_json(base)
    kismet.render(jp, a)


def main():
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--hd", action="store_true", help="HD edition (dlc/Remaster, UE 4.27) instead of Original")
    sp = ap.add_subparsers(dest="cmd", required=True)

    p = sp.add_parser("find", help="search asset paths in the pak index")
    p.add_argument("regex"); p.add_argument("--limit", type=int, default=60)
    p.add_argument("--all", action="store_true", help="include .uexp/.ubulk"); p.set_defaults(f=cmd_find)

    p = sp.add_parser("extract", help="extract matching assets into the cache")
    p.add_argument("target"); p.add_argument("--max", type=int, default=3000); p.set_defaults(f=cmd_extract)

    p = sp.add_parser("json", help="UAssetGUI JSON, cached beside the asset")
    p.add_argument("asset"); p.set_defaults(f=cmd_json)

    p = sp.add_parser("widget", help="widget blueprint tree")
    p.add_argument("asset"); p.add_argument("--limit", type=int, default=150)
    p.add_argument("--full", action="store_true"); p.add_argument("--inline", action="store_true",
                                                                  help="expand nested user-widget trees")
    p.add_argument("--defaults", action="store_true", help="show class default values"); p.set_defaults(f=cmd_widget)

    p = sp.add_parser("table", help="DataTable rows")
    p.add_argument("asset"); p.add_argument("rows", nargs="?")
    p.add_argument("--limit", type=int, default=30); p.add_argument("--full", action="store_true")
    p.add_argument("--raw", action="store_true", help="do not resolve message ids"); p.set_defaults(f=cmd_table)

    p = sp.add_parser("text", help="search game text (messageData + locres)")
    p.add_argument("regex"); p.add_argument("--lang", default="es"); p.add_argument("--key", action="store_true",
                                                                                       help="match keys instead of text")
    p.add_argument("--limit", type=int, default=40); p.add_argument("--full", action="store_true")
    p.add_argument("--nolocres", action="store_true"); p.set_defaults(f=cmd_text)

    p = sp.add_parser("key", help="a text key in every language")
    p.add_argument("key"); p.set_defaults(f=cmd_key)

    p = sp.add_parser("bp", help="Blueprint functions + Kismet bytecode")
    p.add_argument("asset"); p.add_argument("--func", help="regex of function names")
    p.add_argument("--full", action="store_true"); p.add_argument("--limit", type=int, default=120)
    p.set_defaults(f=cmd_bp)

    p = sp.add_parser("grep", help="which cached assets mention a string")
    p.add_argument("text"); p.add_argument("--extract", help="regex of asset paths to extract first")
    p.add_argument("--scope", help="regex limiting cached paths searched"); p.add_argument("--deep", action="store_true")
    p.add_argument("--limit", type=int, default=60); p.add_argument("--max", type=int, default=3000)
    p.set_defaults(f=cmd_grep)

    a = ap.parse_args()
    if a.hd:
        use_edition("hd")
    a.f(a)


if __name__ == "__main__":
    main()
