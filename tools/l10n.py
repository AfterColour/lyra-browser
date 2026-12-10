"""Lyra's interface languages: the strings to translate and how far each language is.

    python tools\\l10n.py                 every language: strings missing and no longer used
    python tools\\l10n.py extract         l10n\\strings.json: every English/Russian pair, numbered
    python tools\\l10n.py missing de      the German ones still to translate, as "id<TAB>en<TAB>ru"
    python tools\\l10n.py merge de f.tsv  adds "id<TAB>translation" lines to resources\\lang\\de.js
    python tools\\l10n.py prune [de]     removes translations of strings the code no longer uses
    python tools\\l10n.py installer       installer\\Strings.inc from the catalogs (LyraSetup has no files)

English and Russian are written where the strings are used: Tr(L"English", L"Русский") in the C++
code, tables of both in the pages of resources\\. The other languages are resources\\lang\\<code>.js,
`window.LYRA_L10N = { "English": "translation", ... };` - read by Lyra (core/Localization.cpp) and
loaded by the pages. A key is the English text, or "English\\u001fRussian" where one English text
means two things. "#..." keys hold plural forms: { "one": "{n} ...", "few", "many", "other" }.
"""
import glob, json, os, re, subprocess, sys

LYRA = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LANG_DIR = os.path.join(LYRA, "resources", "lang")
STRINGS = os.path.join(LYRA, "l10n", "strings.json")
LANGS = ["uk", "de", "fr", "es", "pt", "it", "pl", "tr", "ja", "zh"]
CYR = re.compile("[\u0400-\u04FF]")

# ---- C++ ------------------------------------------------------------------------------------------
LIT = r'L"((?:[^"\\\n]|\\.)*)"'
GAP = r'(?:\s|//[^\n]*\n)*'
LIT_ = r'L"(?:[^"\\\n]|\\.)*"'
SEQ = LIT_ + r'(?:' + GAP + LIT_ + r')*'
PAIR = re.compile(r'(' + SEQ + r')' + GAP + ',' + GAP + r'(' + SEQ + r')')
PLURAL = re.compile(r'\b(?:Tr)?Plural\(\s*[^,]+,\s*' + r',\s*'.join([LIT] * 5) + r'\s*\)')

def cpp_unescape(body):
    out, i = [], 0
    while i < len(body):
        c = body[i]
        if c != "\\":
            out.append(c); i += 1; continue
        n = body[i + 1]
        if n == "x":
            j = i + 2
            while j < len(body) and body[j] in "0123456789abcdefABCDEF": j += 1
            out.append(chr(int(body[i + 2:j], 16))); i = j
        elif n in "uU":
            k = 4 if n == "u" else 8
            out.append(chr(int(body[i + 2:i + 2 + k], 16))); i += 2 + k
        else:
            out.append({"n": "\n", "t": "\t", "r": "\r", "0": "\0"}.get(n, n)); i += 2
    return "".join(out)

def seq_text(seq):
    return "".join(cpp_unescape(m) for m in re.findall(LIT, seq))

def cpp_pairs():
    files = glob.glob(os.path.join(LYRA, "src", "**", "*.cpp"), recursive=True) + \
            glob.glob(os.path.join(LYRA, "src", "**", "*.h"), recursive=True) + glob.glob(os.path.join(LYRA, "installer", "*.cpp"))
    pairs, plurals = [], []
    for f in sorted(files):
        s = open(f, encoding="utf-8").read()
        s = re.sub(r"^\s*//[^\n]*$", "", s, flags=re.M)          # comments that quote strings
        rel = os.path.relpath(f, LYRA).replace("\\", "/")
        for m in PAIR.finditer(s):
            en, ru = seq_text(m.group(1)), seq_text(m.group(2))
            if CYR.search(ru) and not CYR.search(en): pairs.append((en, ru, rel))
        for m in PLURAL.finditer(s):
            en1, enN, ru1, ru2, ru5 = (cpp_unescape(g) for g in m.groups())
            plurals.append(("#" + enN, {"one": en1, "other": enN}, {"one": ru1, "few": ru2, "many": ru5}, rel))
    return pairs, plurals

# ---- pages ----------------------------------------------------------------------------------------
# Each page's tables, read by evaluating the object literals with node (their functions are not
# called); `L("...")`, `L10N()["..."]` and l10nPlural(..., "#...", ...) name the other strings.
PAGES = {
    "start.html": ["const T = {"], "welcome.html": ["const T = {"], "settings.html": ["const STR = {"],
    "bookmarks.html": ["const S_ru = {", ", S_en = {"], "downloads.html": ["const S_ru = {", ", S_en = {"],
    "history.html": ["const S_ru = {", ", S_en = {"], "sidebar.html": ["const S_ru = {", ", S_en = {"],
    "reader.html": ["const T_ru = {", ", T_en = {"],
}

def match_brace(s, i):
    depth = 0
    while True:
        c = s[i]
        if c in "\"'`":
            q, i = c, i + 1
            while s[i] != q:
                if s[i] == "\\": i += 1
                elif q == "`" and s[i] == "$" and s[i + 1] == "{": i = match_brace(s, i + 1)
                i += 1
        elif c == "/" and s[i + 1] == "/": i = s.index("\n", i)
        elif c == "{": depth += 1
        elif c == "}":
            depth -= 1
            if depth == 0: return i
        i += 1

def literal(s, anchor):
    a = s.index(anchor) + len(anchor) - 1
    return s[a:match_brace(s, a) + 1]

NODE_WALK = r"""
const pairs = [];
const walk = (e, r, where) => {
  if (typeof e === "string") { if (r !== undefined && typeof r === "string") pairs.push([e, r, where]); return; }
  if (Array.isArray(e)) return e.forEach((x, i) => walk(x, r && r[i], where));
  if (e && typeof e === "object") for (const k of Object.keys(e)) walk(e[k], r && r[k], where);
};
for (const [en, ru, where] of TABLES) walk(en, ru, where);
console.log(JSON.stringify(pairs));
"""

def page_pairs():
    tables, extra, plurals = [], [], []
    for page, anchors in PAGES.items():
        s = open(os.path.join(LYRA, "resources", page), encoding="utf-8").read()
        if len(anchors) == 1:
            tables.append("(() => { const o = %s; return [o.en, o.ru, %s]; })()" % (literal(s, anchors[0]), json.dumps(page)))
        else:
            tables.append("[%s, %s, %s]" % (literal(s, anchors[1]), literal(s, anchors[0]), json.dumps(page)))
    for page in sorted(glob.glob(os.path.join(LYRA, "resources", "*.html"))):
        s = open(page, encoding="utf-8").read()
        name = os.path.basename(page)
        for m in re.finditer(r'"((?:[^"\\]|\\.)*)\|((?:[^"\\]|\\.)*)"', s):     # customize.html: "English|Russian"
            if CYR.search(m.group(2)) and not CYR.search(m.group(1)): extra.append((json.loads('"%s"' % m.group(1)), json.loads('"%s"' % m.group(2)), name))
        for m in re.finditer(r'\bL\("((?:[^"\\]|\\.)*)"\)|L10N\(\)\["((?:[^"\\]|\\.)*)"\]|\bL\("((?:[^"\\]|\\.)*)"\)', s):
            en = json.loads('"%s"' % (m.group(1) or m.group(2) or m.group(3)))
            extra.append((en, "", name))
        for m in re.finditer(r'l10nPlural\([^,]+,[^,]+,\s*"(#(?:[^"\\]|\\.)*)"', s):
            plurals.append((json.loads('"%s"' % m.group(1)), None, None, name))
    script = "const TABLES = [%s];\n%s" % (",\n".join(tables), NODE_WALK)
    out = subprocess.run(["node", "-e", script], capture_output=True, text=True, encoding="utf-8")
    if out.returncode: sys.exit("node: " + out.stderr)
    return [tuple(p) for p in json.loads(out.stdout)] + extra, plurals

# ---- the list -------------------------------------------------------------------------------------
def extract():
    cp, cpl = cpp_pairs()
    pp, ppl = page_pairs()
    pairs = [(en, ru, w) for en, ru, w in cp + pp if en.strip() and en != ru]
    meanings = {}
    for en, ru, w in pairs:
        if ru: meanings.setdefault(en, set()).add(ru)
    seen, out = set(), []
    for en, ru, w in pairs:
        key = en + "\u001f" + ru if len(meanings.get(en, ())) > 1 and ru else en
        if key in seen: continue
        seen.add(key)
        out.append({"key": key, "en": en, "ru": ru, "where": w})
    for key, en, ru, w in cpl + ppl:
        if key in seen: continue
        seen.add(key)
        out.append({"key": key, "en": en or key[1:], "ru": ru or "", "where": w, "plural": True})
    for i, e in enumerate(out): e["id"] = i + 1
    os.makedirs(os.path.dirname(STRINGS), exist_ok=True)
    with open(STRINGS, "w", encoding="utf-8", newline="\n") as f:
        f.write("[\n" + ",\n".join(json.dumps(e, ensure_ascii=False) for e in out) + "\n]\n")
    print("%d strings (%d plural) -> %s" % (len(out), sum(1 for e in out if e.get("plural")), os.path.relpath(STRINGS, LYRA)))
    return out

def strings():
    return json.load(open(STRINGS, encoding="utf-8"))

def load_lang(code):
    path = os.path.join(LANG_DIR, code + ".js")
    if not os.path.exists(path): return {}
    s = open(path, encoding="utf-8").read()
    return json.loads(s[s.index("{"):s.rindex("}") + 1])

def save_lang(code, cat, order):
    keys = [k for k in order if k in cat] + sorted(k for k in cat if k not in order)
    body = ",\n".join(json.dumps(k, ensure_ascii=False) + ": " + json.dumps(cat[k], ensure_ascii=False) for k in keys)
    os.makedirs(LANG_DIR, exist_ok=True)
    with open(os.path.join(LANG_DIR, code + ".js"), "w", encoding="utf-8", newline="\n") as f:
        f.write("// Lyra in %s: the interface strings by their English text (tools/l10n.py).\nwindow.LYRA_L10N = {\n%s\n};\n" % (code, body))

def status():
    ss = strings()
    keys = {e["key"] for e in ss}
    for code in LANGS:
        cat = load_lang(code)
        missing = [e for e in ss if e["key"] not in cat]
        unused = [k for k in cat if k not in keys]
        print("%s: %d of %d translated, %d missing, %d no longer used" % (code, len(ss) - len(missing), len(ss), len(missing), len(unused)))

def missing(code, start=0, count=10 ** 6):
    cat = load_lang(code)
    rows = [e for e in strings() if e["key"] not in cat][start:start + count]
    esc = lambda t: json.dumps(t, ensure_ascii=False) if not isinstance(t, str) else t.replace("\\", "\\\\").replace("\n", "\\n").replace("\t", "\\t")
    for e in rows:
        print("%d\t%s\t%s%s" % (e["id"], esc(e["en"]), esc(e["ru"]), "\t(plural forms as JSON)" if e.get("plural") else ""))

def merge(code, tsv):
    ss = strings()
    by_id = {e["id"]: e for e in ss}
    cat = load_lang(code)
    n = 0
    for line in open(tsv, encoding="utf-8").read().split("\n"):
        if not line.strip() or line.startswith("#!"): continue
        i, text = line.split("\t", 1)
        e = by_id[int(i)]
        if e.get("plural"): value = json.loads(text)
        elif len(text) > 1 and text[0] == text[-1] == '"': value = json.loads(text)    # "  with spaces at the ends "
        else: value = text.replace("\\n", "\n").replace("\\t", "\t").replace("\\\\", "\\")
        cat[e["key"]] = value
        n += 1
    save_lang(code, cat, [e["key"] for e in ss])
    print("%s: %d strings merged" % (code, n))

def prune(code):
    """Drops translations whose English text the code no longer uses."""
    ss = strings()
    keys = {e["key"] for e in ss}
    cat = load_lang(code)
    gone = [k for k in cat if k not in keys]
    for k in gone: del cat[k]
    save_lang(code, cat, [e["key"] for e in ss])
    print("%s: %d no longer used, removed" % (code, len(gone)))

def check(code):
    """Placeholders and markup a translation must keep: {n}, {b}, <b>, \\n, %s-like."""
    bad = 0
    cat = load_lang(code)
    for e in strings():
        t = cat.get(e["key"])
        if not isinstance(t, str): continue
        for pat in (r"\{\w+\}", r"</?\w+>", r"%[a-z]+", r"\n"):
            if sorted(re.findall(pat, e["en"])) != sorted(re.findall(pat, t)):
                print("%s %d: %r -> %r" % (code, e["id"], e["en"][:60], t[:60])); bad += 1; break
    return bad

def installer():
    """installer\\Strings.inc: the installer's strings in every language, as C++."""
    def lit(t): return 'L"' + "".join(c if c.isascii() and c.isprintable() and c not in '"\\' else
                                      ("\\" + c if c in '"\\' else "\\n" if c == "\n" else '" L"\\x%04X" L"' % ord(c)) for c in t) + '"'
    cats = [load_lang(c) for c in LANGS]
    rows = []
    for e in strings():
        if not e["where"].startswith("installer/") or e.get("plural"): continue
        ru = lit(e["ru"]) if "\u001f" in e["key"] else "nullptr"
        rows.append("    { %s, %s, { %s } }," % (lit(e["en"]), ru, ", ".join(lit(c.get(e["key"], "")) for c in cats)))
    with open(os.path.join(LYRA, "installer", "Strings.inc"), "w", encoding="utf-8", newline="\n") as f:
        f.write("// Made by tools\\l10n.py installer from resources\\lang: columns %s.\n" % " ".join(LANGS))
        f.write("const Translated kTranslated[] = {\n%s\n    { L\"\", nullptr, {} },\n};\n" % "\n".join(rows))
    print("installer\\Strings.inc: %d strings" % len(rows))

if __name__ == "__main__":
    a = sys.argv[1:]
    if not a: status()
    elif a[0] == "extract": extract()
    elif a[0] == "missing": missing(a[1], *(int(x) for x in a[2:4]))
    elif a[0] == "merge": merge(a[1], a[2])
    elif a[0] == "installer": installer()
    elif a[0] == "prune": [prune(c) for c in (a[1:] or LANGS)]
    elif a[0] == "check": sys.exit(1 if sum(check(c) for c in (a[1:] or LANGS)) else 0)
    else: sys.exit(__doc__)
