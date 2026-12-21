#!/usr/bin/env python3
"""SHF_ALLOC sections of a shared object.

Usage: json-shf.py <label> <so> [<label> <so> ...]

readelf -S -W supplies each row. A section is counted when its flags
contain A. SHF_ALLOC is the sum of those sizes.

Develop and tip use the same meson options and the same compiler flags.
The compiler is selected by CC and CXX.

  CC=clang CXX=clang++ meson setup <build> <source> \
      --buildtype=plain -Doptimization=2 -Db_ndebug=true \
      -Ddefault_library=shared
  ninja -C <build> libcapnp_c.so.0.4.4

gcc is the same pair of commands with CC=gcc and CXX=g++.
The compile rule is `$CC $ARGS -c`. ARGS for the library is:

  -I<build> -I<source>/lib -I<source>/compiler -fvisibility=hidden \
      -DNDEBUG -D_FILE_OFFSET_BITS=64 -Wall -Winvalid-pch -std=c99 \
      -O2 -fPIC -DCAPNP_C_BUILDING

The link line adds -shared -fPIC -Wl,-soname,libcapnp_c.so.2.
Develop compiles capn-dyn.c as its own object.
Tip compiles capn-dyn.c through capn.c.
"""
import subprocess
import sys


def sections(path):
    proc = subprocess.run(
        ["readelf", "-S", "-W", path],
        capture_output=True,
        text=True,
    )
    if proc.returncode != 0:
        raise SystemExit(proc.stderr)
    rows = []
    for line in proc.stdout.splitlines():
        text = line.strip()
        if text[:1] != "[":
            continue
        rest = text.split("]", 1)[1].strip().split()
        if len(rest) < 7:
            continue
        name = rest[0]
        try:
            size = int(rest[4], 16)
        except ValueError:
            continue
        flags = rest[6]
        if "A" in flags:
            rows.append((name, size))
    return rows


def main(argv):
    if len(argv) < 3 or (len(argv) - 1) % 2 != 0:
        raise SystemExit("usage: json-shf.py <label> <so> [<label> <so> ...]")
    i = 1
    while i < len(argv):
        label = argv[i]
        path = argv[i + 1]
        i += 2
        rows = sections(path)
        total = 0
        print(label)
        for name, size in rows:
            print("  %-18s %d" % (name, size))
            total += size
        print("  %-18s %d" % ("SHF_ALLOC", total))


if __name__ == "__main__":
    main(sys.argv)
