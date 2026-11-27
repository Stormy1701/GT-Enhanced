#!/usr/bin/env python3
"""One-step setup: extract your disc, unpack the executables and recompile.

Usage: py tools/setup.py "<path to Gran Turismo (USA) (Rev 1).cue>"

Outputs (all under build/, which is git-ignored):
  build/extract/disc/      ISO9660 files
  build/extract/unpacked/  the five executables, PSLZ-decompressed
  build/gen/               recompiled C sources
"""
import hashlib
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
EXES = ["SCUS_941.94", "GTOS.EXE", "GTMENU.EXE", "GTMAIN.EXE", "GTEND.EXE"]
# SCUS_941.94 of the Redump dump this project was developed against (USA, Rev 1).
KNOWN_BOOT_SHA1 = "c2e9d2a86420"   # prefix


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    cue = sys.argv[1]
    text = open(cue, encoding="latin-1").read()
    m = re.search(r'FILE\s+"([^"]+)"\s+BINARY\s+TRACK\s+01\s+MODE2/2352', text, re.S)
    if not m:
        sys.exit("track 1 must be MODE2/2352 (raw BIN/CUE dump)")
    track1 = os.path.join(os.path.dirname(cue), m.group(1))
    build = os.path.join(ROOT, "build")
    ext = os.path.join(build, "extract")
    py = [sys.executable, "-I"]
    subprocess.check_call(py + [os.path.join(HERE, "psxiso.py"), track1, "extract", os.path.join(ext, "disc")])
    boot = os.path.join(ext, "disc", "SCUS_941.94")
    if not os.path.exists(boot):
        sys.exit("SCUS_941.94 not found: this project targets Gran Turismo (USA), SCUS-94194")
    sha = hashlib.sha1(open(boot, "rb").read()).hexdigest()
    print("SCUS_941.94 sha1", sha)
    if not sha.startswith(KNOWN_BOOT_SHA1):
        print("warning: boot executable differs from the known USA Rev 1 dump; continuing anyway")
    os.makedirs(os.path.join(ext, "unpacked"), exist_ok=True)
    for e in EXES:
        subprocess.check_call(py + [os.path.join(HERE, "pslz.py"), os.path.join(ext, "disc", e),
                                    os.path.join(ext, "unpacked", e)])
    subprocess.check_call(py + [os.path.join(ROOT, "recomp", "recomp.py"), ext, os.path.join(build, "gen")])
    print("\nnext:\n  cmake -G Ninja -B build/bin -DCMAKE_BUILD_TYPE=Release\n  ninja -C build/bin")


if __name__ == "__main__":
    main()
