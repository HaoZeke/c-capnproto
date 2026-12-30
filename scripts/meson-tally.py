#!/usr/bin/env python3
"""Print the meson test summary as Ok, Fail, and Skipped.

Usage: meson-tally.py <build-dir>
"""
import re
import subprocess
import sys

def main():
    if len(sys.argv) != 2:
        print("usage: meson-tally.py <build-dir>", file=sys.stderr)
        return 2
    p = subprocess.run(
        ["meson", "test", "-C", sys.argv[1], "--no-rebuild"],
        text=True, capture_output=True,
    )
    text = p.stdout + "\n" + p.stderr
    found = {}
    for key in ("Ok", "Fail", "Skipped"):
        m = re.search(r"(?m)^%s:\s+(\d+)\s*$" % key, text)
        found[key] = m.group(1) if m else None
    if found["Skipped"] is None and found["Ok"] != None:
        found["Skipped"] = "0"
    for key in ("Ok", "Fail", "Skipped"):
        value = found[key]
        if value is None:
            value = "missing"
        print("%s: %s" % (key, value))
    if found["Ok"] is None or found["Fail"] is None:
        sys.stdout.write(text)
        return 1
    return 0 if found["Fail"] == "0" else 1

if __name__ == "__main__":
    sys.exit(main())
