# Builds resources/places.json: the cities a location can be changed to (browser/Location.cpp).
#   python tools/make-places.py <zone.tab> resources/places.json
# zone.tab (public domain) comes with the time zone database, for example /usr/share/zoneinfo in
# Linux. The names are Unicode's (CLDR), taken from Windows' icu.dll and from Node.
import sys, re, json, ctypes as c, subprocess, os
tab, out = sys.argv[1], sys.argv[2]
LANGS = "en ru uk de fr es pt it pl tr ja zh".split()
MANY = {"US": "New_York Chicago Denver Los_Angeles Phoenix Detroit Anchorage Honolulu", "CA": "Toronto Vancouver Winnipeg Edmonton Halifax",
 "BR": "Sao_Paulo Manaus Fortaleza Recife Belem", "AU": "Sydney Melbourne Brisbane Adelaide Darwin Perth Hobart",
 "RU": "Moscow Kaliningrad Samara Volgograd Yekaterinburg Omsk Novosibirsk Krasnoyarsk Irkutsk Yakutsk Vladivostok Kamchatka",
 "MX": "Mexico_City Monterrey Cancun Tijuana", "ES": "Madrid Canary", "PT": "Lisbon Azores", "ID": "Jakarta Makassar", "CN": "Shanghai",
 "KZ": "Almaty", "UA": "Kyiv", "AR": "Buenos_Aires", "CL": "Santiago", "NZ": "Auckland", "EC": "Guayaquil", "GL": "Nuuk", "CD": "Kinshasa",
 "MN": "Ulaanbaatar", "MY": "Kuala_Lumpur", "PS": "Gaza", "UZ": "Tashkent", "DE": "Berlin", "CY": "Nicosia", "VN": "Ho_Chi_Minh", "PF": "Tahiti", "PG": "Port_Moresby"}
SKIP = set("AQ BV HM IO GS TF UM SJ BL MF BQ SX PM PN TK NU NF CX CC WF AX EH KI FM MH".split())
LANGUAGE = {"IN": "en-IN", "PH": "en-PH", "PK": "en-PK", "KE": "en-KE", "GH": "en-GH", "UG": "en-UG", "TZ": "sw-TZ", "MT": "en-MT", "ZW": "en-ZW",
 "MU": "en-MU", "PG": "en-PG", "BI": "fr-BI", "CF": "fr-CF", "ML": "fr-ML", "NE": "fr-NE", "SN": "fr-SN", "HT": "fr-HT", "GN": "fr-GN", "SC": "en-SC",
 "PY": "es-PY", "AW": "nl-AW", "CW": "nl-CW", "NO": "nb-NO", "AF": "fa-AF", "LS": "en-LS", "NA": "en-NA", "WS": "en-WS", "AS": "en-AS", "PW": "en-PW",
 "TO": "en-TO", "TV": "en-TV", "VU": "en-VU", "TL": "pt-TL", "RW": "rw-RW"}
def deg(s):
    m = re.match(r"([+-])(\d+)$", s); d = m[2]
    n = len(d); h = {4: 2, 5: 3, 6: 2, 7: 3}[n]
    v = int(d[:h]) + int(d[h:h+2]) / 60 + (int(d[h+2:]) / 3600 if n > 5 else 0)
    return round(v * (-1 if m[1] == "-" else 1), 4)
rows, seen = [], set()
for l in open(tab, encoding="ascii"):
    if l.startswith("#") or not l.strip(): continue
    cc, pos, z = l.rstrip("\n").split("\t")[:3]
    if cc in SKIP: continue
    city = z.split("/")[-1]
    if cc in MANY:
        if city not in MANY[cc].split(): continue
    elif cc in seen: continue
    seen.add(cc)
    m = re.match(r"([+-]\d+)([+-]\d+)$", pos)
    rows.append({"z": z, "c": cc, "a": deg(m[1]), "o": deg(m[2])})
for cc, cs in MANY.items():
    got = {r["z"].split("/")[-1] for r in rows if r["c"] == cc}
    assert got == set(cs.split()), (cc, set(cs.split()) - got)
icu = c.WinDLL("icu.dll")
icu.udat_open.restype = c.c_void_p
icu.udat_open.argtypes = [c.c_int, c.c_int, c.c_char_p, c.c_wchar_p, c.c_int32, c.c_wchar_p, c.c_int32, c.POINTER(c.c_int)]
icu.udat_format.argtypes = [c.c_void_p, c.c_double, c.c_wchar_p, c.c_int32, c.c_void_p, c.POINTER(c.c_int)]
icu.udat_close.argtypes = [c.c_void_p]
def city(z, loc):
    e = c.c_int(0); f = icu.udat_open(-2, -2, loc.encode(), z, -1, "VVV", 3, c.byref(e))
    b = c.create_unicode_buffer(200); icu.udat_format(f, 1.7e12, b, 200, None, c.byref(e)); icu.udat_close(f)
    assert e.value <= 0, (z, loc, e.value)
    assert b.value != "Unknown City", z
    return b.value.replace("\u00ad", "")
js = "const cc=%s,l=%s,o={g:{},n:{}};for(const c of cc)o.g[c]=new Intl.Locale('und-'+c).maximize().language+'-'+c;for(const x of l){const d=new Intl.DisplayNames([x],{type:'region',style:'short'});o.n[x]=Object.fromEntries(cc.map(c=>[c,d.of(c)]))}process.stdout.write(JSON.stringify(o))" % (json.dumps(sorted(seen)), json.dumps(LANGS))
d = json.loads(subprocess.run(["node", "-e", js], capture_output=True, check=True).stdout.decode("utf-8"))
for r in rows:
    r["l"] = LANGUAGE.get(r["c"], d["g"][r["c"]])
    r["n"] = [city(r["z"], x) for x in LANGS]
countries = {cc: [d["n"][x][cc] for x in LANGS] for cc in sorted(seen)}
with open(out, "w", encoding="utf-8", newline="\n") as f:
    f.write('{"languages":' + json.dumps(LANGS) + ',\n"countries":{\n' + ",\n".join(json.dumps(k) + ":" + json.dumps(v, ensure_ascii=False) for k, v in countries.items()) + '},\n"places":[\n' + ",\n".join(json.dumps(r, ensure_ascii=False, separators=(",", ":")) for r in rows) + "]}\n")
print(len(rows), len(countries), os.path.getsize(out))
for x in ("ru", "de"):
    i = LANGS.index(x); print("; ".join(r["n"][i] + ", " + countries[r["c"]][i] for r in rows))
