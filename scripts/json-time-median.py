#!/usr/bin/env python3
"""Median of 21 interleaved tip/develop pair ratios. One core.

Usage: json-time-median.py <driver> <base-lib-dir> <tip-lib-dir>

The driver is scripts/json-time.c. A pair is one tip run and one
develop run, back to back, under:
  setarch x86_64 -R taskset -c 1
  env MALLOC_ARENA_MAX=1 LD_LIBRARY_PATH=<lib-dir> <driver> <shape> <depth> <flag> [nesting]
Flag 0 is compact. Flag 1 is spaced. Flag 2 is compact and plain.
Even pairs run tip then develop. Odd pairs run develop then tip.
The row's ratio is the median of those 21 tip/develop ratios.
Every row is at most 2.0.
"""
import os
import subprocess
import sys
from pathlib import Path

ROWS = [
    ("chain", "2000", "0"),
    ("chain", "2000", "1"),
    ("fork", "2500", "0"),
    ("fork", "2500", "1"),
    ("segs", "600", "0"),
    ("segs", "600", "1"),
    ("gouter", "70", "0"),
    ("gouter", "70", "1"),
    ("box2", "70", "0"),
    ("box2", "70", "1"),
    ("nodek", "70", "0"),
    ("nodek", "70", "1"),
    ("gnest", "70", "0"),
    ("gnest", "70", "1"),
    ("fork", "70", "0"),
    ("fork", "70", "1"),
    ("link", "70", "0"),
    ("link", "70", "1"),
    ("wide", "0", "0"),
    ("wide", "0", "1"),
    ("diamond", "10", "0"),
    ("diamond", "10", "1"),
    ("fan", "100", "0"),
    ("fan", "100", "1"),
    ("flatnull", "1", "0"),
    ("flatnull", "1", "1"),
    ("flathvy", "16", "0"),
    ("flathvy", "16", "1"),
    ("flatdag", "8", "0"),
    ("flatdag", "8", "1"),
    ("types", "2048", "0"),
    ("types", "2048", "1"),
    ("layer", "30", "0"),
    ("layer", "30", "2"),
    ("wlist", "64", "0"),
    ("wlist", "64", "2"),
    ("wroot", "2048", "0"),
    ("fdag", "24", "0"),
    ("pdag", "4", "0"),
    ("pdag", "8", "0"),
    ("pdag", "12", "0"),
    ("star", "2048", "0"),
    ("star", "2048", "2"),
    ("wide65", "65", "0"),
    ("wide65", "65", "1"),
    ("twodag", "24", "0"),
    ("twodag", "24", "1"),
    ("jnest", "64", "0"),
    ("jnest", "64", "1"),
    ("kclose", "12", "0"),
    ("kclose", "12", "1"),
    ("kwide", "12", "0"),
    ("kwide", "12", "1"),
    ("kwide", "24", "0"),
    ("kwide", "24", "1"),
    ("kwide", "32", "0"),
    ("kwide", "32", "1"),
    ("kwide", "64", "0"),
    ("kwide", "64", "1"),
    # cdag builds a flatten back-edge. The driver prints CYCLE 1 from
    # that shape. tests/cpp14-oracle.out prefixed-cdag is the 1.4.0
    # THROW for this class, so the row is a parity drop: tip DOC 0 and
    # decode_err 1, develop encodes. The 2.0 ratio cap still applies.
    # ldag is that schema with the last layer's flatten edges removed.
    ("cdag", "24", "0"),
    ("cdag", "24", "1"),
    ("ldag", "24", "0"),
    ("ldag", "24", "1"),
    # 1000 independent chains, each 64 structs with 32 ints.
    ("kforest", "1000", "0"),
    ("kforest", "1000", "1"),
    # Same shapes with the session nesting limit raised. The ancestor
    # walk follows that limit. Depth stays the shape's own depth.
    ("kforest", "1000", "0", "200"),
    ("kforest", "1000", "1", "200"),
    ("kforest", "1000", "0", "1000"),
    ("kforest", "1000", "1", "1000"),
    ("kwide", "64", "0", "200"),
    ("kwide", "64", "1", "200"),
    ("kwide", "64", "0", "1000"),
    ("kwide", "64", "1", "1000"),
]


def once(driver, lib, spec):
    env = os.environ.copy()
    env["LD_LIBRARY_PATH"] = lib
    env["MALLOC_ARENA_MAX"] = "1"
    env.pop("LD_PRELOAD", None)
    cmd = ["setarch", "x86_64", "-R", "taskset", "-c", "1", driver, *spec]
    proc = subprocess.run(cmd, env=env, capture_output=True, text=True, timeout=120)
    usec = doc = None
    cycle = 0
    for line in proc.stdout.splitlines():
        if line.startswith("USEC "):
            usec = int(line.split()[1])
        elif line.startswith("DOC "):
            doc = line
        elif line.startswith("CYCLE "):
            cycle = int(line.split()[1])
    if usec is None:
        raise SystemExit(
            "missing USEC %s %s exit %s out %r err %r"
            % (spec, lib, proc.returncode, proc.stdout, proc.stderr)
        )
    return usec, doc, cycle


def oracle_prefixed_cdag_throws():
    """The shipped 1.4.0 row for a prefixed flatten back-edge."""
    path = Path(__file__).resolve().parents[1] / "tests" / "cpp14-oracle.out"
    for line in path.read_text(encoding="utf-8").splitlines():
        if (
            line.startswith("prefixed-cdag THROW")
            and "cyclic JSON flattening detected" in line
        ):
            return True
    return False


def median(xs):
    ys = sorted(xs)
    return ys[len(ys) // 2]


def doc_len_err(line):
    parts = line.split()
    if len(parts) < 4 or parts[0] != "DOC":
        return None
    return int(parts[1]), int(parts[3])


def main(argv):
    if len(argv) != 4:
        raise SystemExit("usage: json-time-median.py <driver> <base-lib-dir> <tip-lib-dir>")
    driver, base, tip = argv[1], argv[2], argv[3]
    n = int(os.environ.get("N", "21"))
    cycle_class = oracle_prefixed_cdag_throws()
    mismatch = 0
    docs = {}
    cycles = {}
    for row in ROWS:
        _base_usec, base_doc, base_cycle = once(driver, base, row)
        _tip_usec, tip_doc, tip_cycle = once(driver, tip, row)
        docs[row] = tip_doc
        cycles[row] = tip_cycle
        # The drop follows the driver's back-edge mark and the oracle
        # row. The shape name is not the key. Both libraries are
        # driven by the same binary, so the mark matches.
        if tip_cycle == 1 and base_cycle == 1 and cycle_class:
            base_le = doc_len_err(base_doc)
            tip_le = doc_len_err(tip_doc)
            # Tip DOC 0 and decode_err 1. Develop encodes.
            ok = (
                base_le is not None and tip_le is not None
                and tip_le[0] == 0 and tip_le[1] == 1
                and base_le[0] > 0 and base_le[1] == 0
            )
            if not ok:
                mismatch += 1
                print(
                    "DROP MISMATCH", " ".join(row),
                    "base", base_doc, "tip", tip_doc, flush=True)
            else:
                print("DROP-PATH", " ".join(row), "base", base_doc, "tip", tip_doc, flush=True)
            continue
        if base_doc != tip_doc:
            mismatch += 1
            print("DOC MISMATCH", " ".join(row), "base", base_doc, "tip", tip_doc, flush=True)
    print("DOC match" if mismatch == 0 else "DOC mismatches %d" % mismatch, flush=True)
    bad = mismatch != 0
    print("%-28s %8s %8s %8s %8s" % ("row", "base", "tip", "bytes", "pair"), flush=True)
    for row in ROWS:
        bases = []
        tips = []
        ratios = []
        for i in range(n):
            if i % 2 == 0:
                tv = once(driver, tip, row)[0]
                bv = once(driver, base, row)[0]
            else:
                bv = once(driver, base, row)[0]
                tv = once(driver, tip, row)[0]
            bases.append(bv)
            tips.append(tv)
            ratios.append(tv / bv if bv else float("inf"))
        base_med = median(bases)
        tip_med = median(tips)
        ordered = sorted(ratios)
        mid = ordered[len(ordered) // 2]
        if mid > 2:
            bad = True
        parts = docs[row].split()
        nbytes = int(parts[1]) if len(parts) > 1 else 0
        if mid > 2:
            mark = " OVER"
        elif cycles[row] == 1 and cycle_class:
            mark = " drop-path"
        else:
            mark = ""
        print(
            "%-28s %8d %8d %8d %8.3f%s min %8.3f max %8.3f"
            % (" ".join(row), base_med, tip_med, nbytes, mid, mark, ordered[0], ordered[-1]),
            flush=True,
        )
        print(
            "pairs %s %s" % (" ".join(row), " ".join("%.3f" % r for r in ratios)),
            flush=True,
        )
        print("row %s done" % " ".join(row), flush=True)
    print("RESULT", "FAIL" if bad else "PASS", flush=True)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
