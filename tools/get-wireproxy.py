# -*- coding: utf-8 -*-
"""Lyra: gets wireproxy.exe (the VPN, src/browser/Vpn.cpp) into third_party\\ from its GitHub release.

The version and the SHA-256 of the archive and of the program are fixed here: anything else is refused.
    python tools\\get-wireproxy.py
"""
import hashlib, io, os, sys, tarfile, urllib.request

VERSION = "v1.1.3"
URL = "https://github.com/windtf/wireproxy/releases/download/" + VERSION + "/wireproxy_windows_amd64.tar.gz"
ARCHIVE = "bce041ea9fe0f8a3351301dcbe29cdf6a523bb25cf9c62f17ebb5699a8051d0f"
PROGRAM = "b176b561fd8bf15d828fcab484cfd5b4fb941cb9f61807901ca64b955af27e1f"
OUT = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "third_party", "wireproxy.exe")


def right(path):
    return os.path.isfile(path) and hashlib.sha256(open(path, "rb").read()).hexdigest() == PROGRAM


if __name__ == "__main__":
    if right(OUT):
        print("wireproxy.exe " + VERSION + " is there")
        sys.exit(0)
    data = urllib.request.urlopen(URL, timeout=60).read()
    if hashlib.sha256(data).hexdigest() != ARCHIVE:
        sys.exit("the archive is not the expected one")
    exe = tarfile.open(fileobj=io.BytesIO(data)).extractfile("wireproxy.exe").read()
    if hashlib.sha256(exe).hexdigest() != PROGRAM:
        sys.exit("the program is not the expected one")
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    open(OUT, "wb").write(exe)
    print("wireproxy.exe " + VERSION + " downloaded")
