#!/usr/bin/env python3
"""Makes the PortMaster zip: package.py --game BIN --installer BIN --vulkan-driver SO [--out DIR]

Takes ports/r36s/package (launcher, port.json, licences...) and adds the three binaries, which are not in the repository.
Stops if anything is missing, or if a file that looks like game data would go in."""
import argparse, json, os, re, sys, zipfile

R = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
P = os.path.join(R, "ports", "r36s", "package")
N = "burnout3takedown"
GAME = re.compile(r"\.(iso|xiso|xbe|xmv|xwb|xsb|bgd|bgv|btv|rws|dat|bin)$|/gamedata/", re.I)

a = argparse.ArgumentParser()
a.add_argument("--game", required=True); a.add_argument("--installer", required=True)
a.add_argument("--vulkan-driver", required=True); a.add_argument("--out", default=".")
a = a.parse_args()

files = {N + "/burnout3.aarch64": a.game, N + "/tools/xiso_install.aarch64": a.installer,
         N + "/vulkan/libvulkan_malisx2.so": a.vulkan_driver,
         N + "/licenses/LICENSE.third-party-notices.txt": os.path.join(R, "THIRD_PARTY_NOTICES.txt")}
for d, _, fs in os.walk(P):
    for f in fs:
        rel = os.path.relpath(os.path.join(d, f), P).replace(os.sep, "/")
        if rel == N + "/README.md": rel = "%s/%s.md" % (N, N)
        files.setdefault(rel, os.path.join(d, f))

for need in ("Burnout 3 Takedown.sh", N + "/port.json", N + "/gameinfo.xml", N + "/screenshot.png", N + "/tools/patchscript",
             N + "/vulkan/malisx2_icd.aarch64.json"):
    if need not in files: sys.exit("missing: " + need)
bad = [f for f in files if GAME.search(f)]
if bad: sys.exit("game data must not be packaged: " + ", ".join(bad))
for f in (a.game, a.installer, a.vulkan_driver):
    h = open(f, "rb").read(20)
    if h[:4] != b"\x7fELF" or h[18:20] != b"\xb7\x00": sys.exit(f + ": not an aarch64 ELF file")
for f, p in files.items():
    if (f.endswith(".sh") or f.endswith("/patchscript")) and b"\r" in open(p, "rb").read(): sys.exit(p + ": CRLF line endings")
if json.load(open(files[N + "/port.json"], encoding="utf-8"))["name"] != N + ".zip": sys.exit("port.json: wrong name")

os.makedirs(a.out, exist_ok=True)
out = os.path.join(a.out, N + ".zip")
with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
    for rel in sorted(files):
        i = zipfile.ZipInfo.from_file(files[rel], rel)
        i.compress_type = zipfile.ZIP_DEFLATED
        i.create_system = 3
        i.external_attr = (0o100755 if rel.endswith((".sh", ".aarch64", "/patchscript")) else 0o100644) << 16
        with open(files[rel], "rb") as f: z.writestr(i, f.read())
print("%s: %d files, %d bytes" % (out, len(files), os.path.getsize(out)))
