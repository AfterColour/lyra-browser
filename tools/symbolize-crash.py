"""Function names for a crash saved by Lyra (app/CrashDump.cpp).

    python tools\symbolize-crash.py <file.dmp>           the crashed thread, and the main one
    python tools\symbolize-crash.py <file.txt|report>    the module+offset lines of a crash's text
                                                          file or of a problem report
    --version 0.6.8                                       if the file does not say it
    --current                                             this build's symbols (run\, WebKit's bin)

Symbols of a released version come from C:\WebKit\symbols\lyra-<version>.zip (release.py saves
them), Windows' own from Microsoft's symbol server. Needs cdb.exe (Debugging Tools for Windows).
"""
import os, re, subprocess, sys, zipfile

LYRA = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ROOT = os.path.dirname(LYRA)
SYMBOLS = os.path.join(ROOT, "symbols")
WEBKIT_BIN = os.path.join(ROOT, "WebKit", "WebKitBuild", "ReleaseGst", "bin")
SERVER = r"srv*%s*https://msdl.microsoft.com/download/symbols" % os.path.join(ROOT, "symcache")


def find_cdb():
    for base in (os.environ.get("ProgramFiles(x86)", ""), os.environ.get("ProgramFiles", "")):
        p = os.path.join(base, "Windows Kits", "10", "Debuggers", "x64", "cdb.exe")
        if os.path.isfile(p): return p
    sys.exit("cdb.exe not found: install Debugging Tools for Windows")


def folders(ver, current):
    if current: return [os.path.join(LYRA, "run"), WEBKIT_BIN]
    if not ver: sys.exit("which version? --version X, or --current")
    out, archive = os.path.join(SYMBOLS, ver), os.path.join(SYMBOLS, "lyra-%s.zip" % ver)
    if not os.path.isdir(out):
        if not os.path.exists(archive): sys.exit("no symbols of %s: %s" % (ver, archive))
        print("unpacking " + archive)
        zipfile.ZipFile(archive).extractall(out)
    return [out]


def cdb(args, paths):
    r = subprocess.run([find_cdb(), "-y", ";".join(paths + [SERVER]), "-i", ";".join(paths), "-lines"] + args,
                       capture_output=True, text=True, errors="replace")
    return r.stdout


def main():
    args = sys.argv[1:]
    current = "--current" in args
    if current: args.remove("--current")
    ver = None
    if "--version" in args:
        i = args.index("--version"); ver = args[i + 1]; del args[i:i + 2]
    if not args: sys.exit(__doc__)
    path = args[0]
    text = path[:-4] + ".txt" if path.lower().endswith(".dmp") else path
    body = open(text, encoding="utf-8-sig", errors="replace").read() if os.path.exists(text) else ""
    if not ver and not current:
        m = re.search(r"^Lyra (\d[\d.]*),", body, re.M)
        ver = m.group(1) if m else None
    paths = folders(ver, current)

    if path.lower().endswith(".dmp"):
        out = cdb(["-z", path, "-c", ".symopt+0x40;.ecxr;kn 60;.echo ===== MAIN THREAD =====;~0kn 60;q"], paths)
        # From the crash's registers on: cdb's banner and the symbol options are noise.
        at = out.find("rax=")
        print(out[at:] if at >= 0 else out)
        return

    # Text: each module is opened as a "dump" by cdb, which knows its functions.
    wanted = {}
    for mod, off in re.findall(r"([\w.-]+\.(?:dll|exe))\+0x([0-9a-f]+)", body, re.I):
        wanted.setdefault(mod, set()).add(off)
    names = {}
    for mod, offs in wanted.items():
        file = next((os.path.join(d, mod) for d in paths + [os.path.join(os.environ["SystemRoot"], "System32")]
                     if os.path.isfile(os.path.join(d, mod))), None)
        if not file: continue
        base = os.path.splitext(mod)[0].replace("-", "_").replace(".", "_")
        cmds = [".symopt+0x40"] + [".echo @%s;ln %s+0x%s" % (o, base, o) for o in sorted(offs)] + ["q"]
        cur = None
        for line in cdb(["-z", file, "-c", ";".join(cmds)], paths).splitlines():
            if line.startswith("@"): cur = line[1:].strip()
            elif cur and line.startswith("("):
                m = re.search(r"\)\s+(\S.*?)(?:\s+\||$)", line)
                if m: names[(mod, cur)] = m.group(1)
                cur = None
    print(re.sub(r"([\w.-]+\.(?:dll|exe))\+0x([0-9a-f]+)",
                 lambda m: m.group(0) + ("  " + names[(m.group(1), m.group(2))] if (m.group(1), m.group(2)) in names else ""),
                 body, flags=re.I))


if __name__ == "__main__":
    main()
