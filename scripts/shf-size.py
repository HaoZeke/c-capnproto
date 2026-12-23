#!/usr/bin/env python3
"""SHF_ALLOC for two libraries built the same way.

Both libraries are libcapnp_c shared objects from one Meson setup:
  -Ddebug=false -Db_ndebug=true -Dbuildtype=plain
  -Dc_args="-O2 -DNDEBUG" -Ddefault_library=shared
  -Denable_tests=false

Usage:
  scripts/shf-size.py TIPID CC LABEL SO LABEL SO

TIPID is the measured commit. The first line of the report is that id.
CC is gcc or clang. The report prints the cap for that compiler and the
margin of the second library under the cap.
"""
import subprocess
import sys

FLAG = "WAXMSILOGTCDElp"
CAPS = {"gcc": 296358, "clang": 288765}


def readelf_alloc(path):
    out = subprocess.check_output(["readelf", "-W", "-S", path], text=True)
    total = 0
    rows = []
    text = 0
    for line in out.splitlines():
        toks = line.split()
        if not toks or not toks[0].startswith("[") or toks[0] == "[Nr]":
            continue
        for i, tok in enumerate(toks):
            if tok and all(c in FLAG for c in tok) and "A" in tok and i >= 2:
                size = int(toks[i - 2], 16)
                name = toks[2] if toks[1].endswith("]") else toks[1]
                rows.append((name, size, tok))
                total += size
                if name == ".text":
                    text = size
                break
    return total, text, rows


def nm_funcs(path):
    out = subprocess.check_output(
        ["nm", "-S", "--defined-only", path], text=True, errors="replace")
    funcs = {}
    for line in out.splitlines():
        parts = line.split()
        if len(parts) < 4:
            continue
        size_s, typ, name = parts[-3], parts[-2], parts[-1]
        if typ not in ("T", "t"):
            continue
        try:
            size = int(size_s, 16)
        except ValueError:
            continue
        funcs[name] = funcs.get(name, 0) + size
    return funcs


def main(argv):
    if len(argv) != 7 or argv[2] not in CAPS:
        sys.stderr.write(
            "usage: shf-size.py TIPID gcc|clang LABEL SO LABEL SO\n")
        return 2
    tipid = argv[1]
    cc = argv[2]
    labels = (argv[3], argv[5])
    paths = (argv[4], argv[6])
    print("tip %s" % tipid)
    print("cc %s" % cc)
    print("cap %d" % CAPS[cc])
    allocs = []
    texts = []
    funcsets = []
    for label, path in zip(labels, paths):
        total, text, rows = readelf_alloc(path)
        funcs = nm_funcs(path)
        allocs.append(total)
        texts.append(text)
        funcsets.append(funcs)
        print("%s SHF_ALLOC %d" % (label, total))
        print("%s .text %d" % (label, text))
        fsum = sum(funcs.values())
        print("%s functions %d" % (label, fsum))
        print("%s text_minus_functions %d" % (label, text - fsum))
        for name, size, flags in rows:
            print("%s section %s %d %s" % (label, name, size, flags))
    print("delta SHF_ALLOC %d" % (allocs[1] - allocs[0]))
    print("delta .text %d" % (texts[1] - texts[0]))
    print("margin %d" % (CAPS[cc] - allocs[1]))
    base, tip = funcsets
    names = set(base) | set(tip)
    rows = []
    for name in names:
        b = base.get(name, 0)
        t = tip.get(name, 0)
        if b != t:
            rows.append((t - b, t, b, name))
    rows.sort(key=lambda r: (-r[0], r[3]))
    print("changed %d" % len(rows))
    for delta, t, b, name in rows:
        print("fn %d %d %d %s" % (delta, t, b, name))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
