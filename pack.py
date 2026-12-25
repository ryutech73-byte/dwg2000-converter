import os, struct, subprocess, zlib, urllib.request

names = sorted(os.listdir("engine"))
have = {n.lower() for n in names}
imports = []
for n in names:
    out = subprocess.check_output(["i686-w64-mingw32-objdump", "-p", "engine/" + n]).decode("latin-1")
    dlls = [l.split("DLL Name:")[1].strip() for l in out.splitlines() if "DLL Name:" in l]
    imports.append(n + ": " + ", ".join(dlls))
    for d in dlls:
        if (d.lower().startswith("lib") or d.lower().startswith("zlib")) and d.lower() not in have:
            raise SystemExit("missing DLL " + d + " needed by " + n)

os.makedirs("res", exist_ok=True)
rc = []
for i, n in enumerate(names):
    data = open("engine/" + n, "rb").read()
    open("res/%d.bin" % i, "wb").write(struct.pack("<II", len(data), zlib.crc32(data)) + zlib.compress(data, 9))
    rc.append('%d RCDATA "res/%d.bin"' % (200 + i, i))

lic = urllib.request.urlopen("https://raw.githubusercontent.com/LibreDWG/libredwg/0.15/COPYING").read()
open("res/gpl.txt", "wb").write(lic.replace(b"\r\n", b"\n").replace(b"\n", b"\r\n"))
rc.append('300 RCDATA "res/gpl.txt"')
open("app.rc", "w").write("\n".join(rc) + "\n")
open("names.h", "w").write("#define ENGINE_COUNT %d\nstatic const wchar_t *engineNames[] = {%s};\n" % (len(names), ", ".join('L"%s"' % n for n in names)))
open("notes.txt", "w").write("Embedded files:\n" + "\n".join(imports) + "\n")
