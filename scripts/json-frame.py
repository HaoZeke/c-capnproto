#!/usr/bin/env python3
"""Stack frame of one symbol from an object built with -fstack-usage.

Usage: json-frame.py <object> <symbol>

Prints the .su line when the compiler left it beside the object,
then the prologue: callee-saved pushes and the sub of rsp.
The frame is pushes times 8 plus that sub.
A function with no rsp subtraction has sub 0. The frame is the
push bytes, which is the prologue cost.
"""
import subprocess
import sys


def main(argv):
    if len(argv) != 3:
        raise SystemExit("usage: json-frame.py <object> <symbol>")
    path, sym = argv[1], argv[2]
    su = path[:-2] + ".su" if path.endswith(".o") else path + ".su"
    try:
        for line in open(su, encoding="utf-8", errors="replace"):
            if sym in line:
                shown = line.rstrip()
                mark = shown.find("lib/")
                if mark > 0:
                    shown = shown[mark:]
                print("su", shown)
    except OSError as exc:
        print("su missing", exc.strerror)
    text = subprocess.check_output(["objdump", "-d", path], text=True, errors="replace")
    lines = text.splitlines()
    start = None
    for i, line in enumerate(lines):
        if "<%s>:" % sym in line:
            start = i
            break
    if start is None:
        raise SystemExit("symbol not in %s" % path)
    pushes = 0
    sub = None
    for line in lines[start + 1 : start + 30]:
        if "\tpush" in line:
            pushes += 1
            continue
        if "sub" in line and "%rsp" in line:
            parts = line.split("$")
            if len(parts) > 1:
                hexpart = parts[1].split(",")[0]
                sub = int(hexpart, 16)
            break
        if line.startswith("000") and "<" in line:
            break
    if sub is None:
        sub = 0
    print("pushes %d bytes %d" % (pushes, pushes * 8))
    print("sub %d" % sub)
    print("frame %d" % (pushes * 8 + sub))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
