#!/usr/bin/env python3
"""Per-function text sizes from nm -S, and the difference of two builds.

Usage:
  json-fn.py <obj> [<obj> ...]
  json-fn.py --diff <before.txt> <obj> [<obj> ...]

Objects are the compiler's .o files (nm -S --defined-only). Text symbols
are those whose type is T, t, W, or w. Sizes of the same name are summed,
so a library split across capn.c.o and capn-json-oa.c.o is one table.

The first form writes "size<TAB>name", largest first.
--diff reads that table as the before side and prints
name, before, after, and after-before for every symbol whose size
changed, smallest delta first. A symbol only on one side is included.
The last line is the summed before, after, and delta.
"""
import subprocess
import sys


def symbols(paths):
    total = {}
    for path in paths:
        proc = subprocess.run(
            ["nm", "-S", "--defined-only", path],
            capture_output=True,
            text=True,
        )
        if proc.returncode != 0:
            raise SystemExit(proc.stderr)
        for line in proc.stdout.splitlines():
            parts = line.split()
            if len(parts) != 4 or parts[2] not in "TtWw":
                continue
            name = parts[3]
            size = int(parts[1], 16)
            total[name] = total.get(name, 0) + size
    return total


def dump(total):
    rows = sorted(total.items(), key=lambda kv: (-kv[1], kv[0]))
    for name, size in rows:
        print("%d\t%s" % (size, name))
    print("SUM\t%d\t%d" % (sum(total.values()), len(total)))


def load_before(path):
    before = {}
    for line in open(path, encoding="ascii"):
        parts = line.split()
        if len(parts) != 2 or parts[0] == "SUM":
            continue
        before[parts[1]] = int(parts[0])
    return before


def diff(before, after):
    names = sorted(set(before) | set(after), key=lambda n: (after.get(n, 0) - before.get(n, 0), n))
    changed = 0
    print("delta\tbefore\tafter\tname")
    for name in names:
        b = before.get(name, 0)
        a = after.get(name, 0)
        if a == b:
            continue
        changed += 1
        print("%d\t%d\t%d\t%s" % (a - b, b, a, name))
    print(
        "SUM\t%d\t%d\t%d\tchanged %d"
        % (sum(after.values()) - sum(before.values()), sum(before.values()), sum(after.values()), changed)
    )


def main(argv):
    if len(argv) >= 3 and argv[1] == "--diff":
        diff(load_before(argv[2]), symbols(argv[3:]))
        return
    if len(argv) < 2:
        raise SystemExit("usage: json-fn.py [--diff before.txt] <obj> ...")
    dump(symbols(argv[1:]))


if __name__ == "__main__":
    main(sys.argv)
