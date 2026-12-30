# -*- coding: utf-8 -*-
"""Lyra: gets what Lyra needs of Microsoft's WebView2 SDK (sites with protected video, src/browser/EdgeTabs.cpp)
into third_party\\webview2 from nuget.org.

The version and the SHA-256 of the package are fixed here: anything else is refused.
    python tools\\get-webview2.py [<the package, already downloaded>]
"""
import hashlib, io, os, sys, urllib.request, zipfile

VERSION = "1.0.4443.33"
URL = "https://api.nuget.org/v3-flatcontainer/microsoft.web.webview2/" + VERSION + "/microsoft.web.webview2." + VERSION + ".nupkg"
PACKAGE = "a570cb0767db31c525040c4f889aa32cedbd71ff92d5fc2e0e98b85f9530d44b"
OUT = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "third_party", "webview2")
FILES = {
    "build/native/include/WebView2.h": "WebView2.h",
    "build/native/include/WebView2EnvironmentOptions.h": "WebView2EnvironmentOptions.h",
    "build/native/x64/WebView2LoaderStatic.lib": "WebView2LoaderStatic.lib",
    "LICENSE.txt": "LICENSE.txt",
}


if __name__ == "__main__":
    mark = os.path.join(OUT, "version.txt")
    if os.path.isfile(mark) and open(mark).read() == VERSION and all(os.path.isfile(os.path.join(OUT, f)) for f in FILES.values()):
        print("WebView2 " + VERSION + " is there")
        sys.exit(0)
    data = open(sys.argv[1], "rb").read() if len(sys.argv) > 1 else urllib.request.urlopen(URL, timeout=60).read()
    if hashlib.sha256(data).hexdigest() != PACKAGE:
        sys.exit("the package is not the expected one")
    os.makedirs(OUT, exist_ok=True)
    with zipfile.ZipFile(io.BytesIO(data)) as z:
        for name, out in FILES.items():
            open(os.path.join(OUT, out), "wb").write(z.read(name))
    open(mark, "w").write(VERSION)
    print("WebView2 " + VERSION + " is in " + OUT)
