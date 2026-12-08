"""Known vulnerabilities in the libraries Lyra ships (vcpkg packages of the WebKit build).

Run before a release:  python tools\\check-deps.py [--build C:/WebKit/WebKit/WebKitBuild/ReleaseGst]

Reads the installed package versions from <build>/vcpkg_installed/vcpkg/info and asks the NVD
(services.nvd.nist.gov, CVE API 2.0) for CVEs whose affected-version ranges include each version.
Only package names and versions are sent. Without an API key NVD allows 5 requests per 30 s, so
a run takes a few minutes; with NVD_API_KEY set it is faster.

A package whose CPE name is unknown to NVD is reported as such: no CVEs then means "not checked",
not "clean". Exit code 1 if any CVE with CVSS >= 7 is found, else 0.
"""
import argparse
import json
import os
import sys
import time
import urllib.parse
import urllib.request

# vcpkg port -> NVD CPE vendor:product (several when one port ships several products).
CPE = {
    "brotli": ["google:brotli"],
    "curl": ["haxx:curl"],
    "dav1d": ["videolan:dav1d"],
    "expat": ["libexpat_project:libexpat"],
    "ffmpeg": ["ffmpeg:ffmpeg"],
    "gettext-libintl": ["gnu:gettext"],
    "glib": ["gnome:glib"],
    # NVD files most plugin CVEs under gstreamer_project:gstreamer; base, ugly and gst-libav have
    # no CPE of their own.
    "gstreamer": ["gstreamer_project:gstreamer", "gstreamer:gstreamer", "freedesktop:gst-plugins-good",
                  "freedesktop:gst-plugins-bad"],
    "harfbuzz": ["harfbuzz_project:harfbuzz"],
    "icu": ["icu-project:international_components_for_unicode"],
    "lcms": ["littlecms:little_cms_color_engine"],
    "libavif": ["aomedia:libavif"],
    "libffi": ["libffi_project:libffi"],
    "libjpeg-turbo": ["libjpeg-turbo:libjpeg-turbo"],
    "libjxl": ["libjxl_project:libjxl"],
    "libpng": ["libpng:libpng"],
    "libressl": ["openbsd:libressl"],
    "libvorbis": ["xiph:libvorbis"],
    "libvpx": ["webmproject:libvpx"],
    "libwebp": ["webmproject:libwebp"],
    "libxml2": ["xmlsoft:libxml2"],
    "libxslt": ["xmlsoft:libxslt"],
    "nghttp2": ["nghttp2:nghttp2"],
    "ngtcp2": ["tatsuhiro-t:ngtcp2"],
    "opus": ["opus-codec:opus"],
    "pcre2": ["pcre:pcre2"],
    "sqlite3": ["sqlite:sqlite"],
    "woff2": ["google:woff2"],
}
# Shipped, but NVD has no CPE for them (checked 2026-12): watch their release notes by hand.
NO_CPE = ("libiconv", "libogg", "libpsl", "nghttp3", "zlib-ng")
# Build-time only (tools, headers, registries): not shipped, not checked.
SKIP_PREFIXES = ("vcpkg-", "pkgconf", "egl-registry", "opengl", "dirent", "ffmpeg-bin2c", "sfparse",
                 "highway", "libyuv", "gettext_", "openssl", "zlib_")

API = "https://services.nvd.nist.gov/rest/json/"
KEY = os.environ.get("NVD_API_KEY", "")
_last = [0.0]


def nvd(path, params):
    wait = 0.7 if KEY else 6.5
    delay = _last[0] + wait - time.time()
    if delay > 0:
        time.sleep(delay)
    url = API + path + "?" + urllib.parse.urlencode(params)
    req = urllib.request.Request(url, headers={"User-Agent": "lyra-check-deps"})
    if KEY:
        req.add_header("apiKey", KEY)
    for attempt in range(4):
        try:
            with urllib.request.urlopen(req, timeout=60) as r:
                _last[0] = time.time()
                return json.load(r)
        except urllib.error.HTTPError as e:
            _last[0] = time.time()
            if e.code in (403, 429, 503) and attempt < 3:
                time.sleep(30)
                continue
            raise
    return {}


def installed(build):
    info = os.path.join(build, "vcpkg_installed", "vcpkg", "info")
    out = {}
    for name in os.listdir(info):
        if not name.endswith(".list"):
            continue
        port, version = name[:-len(".list")].split("_")[:2]
        if (port + "_").startswith(SKIP_PREFIXES) or port.startswith(SKIP_PREFIXES):
            continue
        out[port] = version
    return out


def load_ignore():
    """check-deps-ignore.txt: one CVE id per line, then the reason it does not affect Lyra."""
    path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "check-deps-ignore.txt")
    out = {}
    if os.path.exists(path):
        for line in open(path, encoding="utf-8"):
            line = line.strip()
            if line and not line.startswith("#"):
                cve_id, _, reason = line.partition(" ")
                out[cve_id] = reason.strip()
    return out


def affects(cve, product):
    """virtualMatchString also matches CPEs listed as the platform a product runs on (a PHP CVE
    "running on" SQLite); count only configurations that name this product as vulnerable."""
    for config in cve.get("configurations", []):
        for node in config.get("nodes", []):
            for match in node.get("cpeMatch", []):
                if match.get("vulnerable") and f":{product}:" in match.get("criteria", ""):
                    return True
    return False


def score(cve):
    metrics = cve.get("metrics", {})
    for key in ("cvssMetricV40", "cvssMetricV31", "cvssMetricV30", "cvssMetricV2"):
        for m in metrics.get(key, []):
            return float(m["cvssData"]["baseScore"])
    return None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--build", default="C:/WebKit/WebKit/WebKitBuild/ReleaseGst")
    args = ap.parse_args()
    packages = installed(args.build)
    worst = 0.0
    unknown, unmapped, nocpe = [], [], []
    ignored = load_ignore()
    for port, version in sorted(packages.items()):
        products = CPE.get(port)
        if port in NO_CPE:
            nocpe.append(f"{port} {version}")
            continue
        if not products:
            unmapped.append(f"{port} {version}")
            continue
        for product in products:
            known = nvd("cpes/2.0", {"cpeMatchString": f"cpe:2.3:a:{product}", "resultsPerPage": 1})
            if not known.get("totalResults"):
                unknown.append(f"{port} ({product})")
                continue
            data = nvd("cves/2.0", {"virtualMatchString": f"cpe:2.3:a:{product}:{version}"})
            vulns = [v for v in data.get("vulnerabilities", []) if affects(v["cve"], product)]
            skipped = [v for v in vulns if v["cve"]["id"] in ignored]
            vulns = [v for v in vulns if v["cve"]["id"] not in ignored]
            label = f"{port} {version}" + (f" [{product.split(':')[1]}]" if len(products) > 1 else "")
            for v in skipped:
                print(f"        ({v['cve']['id']} ignored: {ignored[v['cve']['id']]})")
            if not vulns:
                print(f"ok    {label}")
                continue
            print(f"CVE   {label}: {len(vulns)}")
            for v in vulns:
                c = v["cve"]
                s = score(c)
                worst = max(worst, s or 0)
                text = next((d["value"] for d in c.get("descriptions", []) if d["lang"] == "en"), "")
                print(f"        {c['id']}  {s if s is not None else '?':>4}  {c.get('published', '')[:10]}  {text[:110]}")
    if unmapped:
        print("\nnot checked (no CPE mapping in this script): " + ", ".join(unmapped))
    if nocpe:
        print("not checked (NVD has no CPE, check release notes): " + ", ".join(nocpe))
    if unknown:
        print("not checked (CPE name unknown to NVD, fix the mapping): " + ", ".join(unknown))
    print(f"\nhighest CVSS: {worst}")
    return 1 if worst >= 7 else 0


if __name__ == "__main__":
    sys.exit(main())
