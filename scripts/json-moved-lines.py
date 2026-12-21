#!/usr/bin/env python3
"""Line counts for lib/capn-dyn.c against develop.

Usage: json-moved-lines.py <repo> [base]

The diff is `git diff --diff-algorithm=myers -U0 <base> -- lib/capn-dyn.c`.
RAW_REMOVED and RAW_ADDED count every diff line. A blank line and a line
that is only a brace are then dropped. Each remaining line is counted
with multiplicity: a text that develop removed R times and this tree
added A times contributes min(R, A) to MOVED. REMOVALS is the kept
removed lines after that match. ADDED_NET is the kept added lines after
that match. The script prints each moved copy and every removal.
"""
import subprocess
import sys
from collections import Counter


def main(argv):
    repo = argv[1] if len(argv) > 1 else "."
    base = argv[2] if len(argv) > 2 else "f169f2cf"
    diff = subprocess.check_output(
        ["git", "diff", "--diff-algorithm=myers", "-U0", base, "--", "lib/capn-dyn.c"],
        cwd=repo,
        text=True,
    )
    removed = []
    added = []
    for line in diff.splitlines():
        if line.startswith("---") or line.startswith("+++") or line.startswith("@@"):
            continue
        if line.startswith("-") and not line.startswith("---"):
            removed.append(line[1:])
        elif line.startswith("+") and not line.startswith("+++"):
            added.append(line[1:])

    def keep(text):
        s = text.strip()
        if s == "" or s == "{" or s == "}" or s == "};":
            return False
        return True

    rc = Counter(t for t in removed if keep(t))
    ac = Counter(t for t in added if keep(t))
    kept_removed = [t for t in removed if keep(t)]
    kept_added = [t for t in added if keep(t)]
    both = []
    removals = []
    for t in kept_removed:
        if rc[t] <= 0 or ac[t] <= 0:
            removals.append(t)
            continue
        both.append(t)
        rc[t] -= 1
        ac[t] -= 1
    print("RAW_REMOVED %d" % len(removed))
    print("RAW_ADDED %d" % len(added))
    print("KEPT_REMOVED %d" % len(kept_removed))
    print("KEPT_ADDED %d" % len(kept_added))
    print("MOVED %d" % len(both))
    print("REMOVALS %d" % len(removals))
    print("ADDED_NET %d" % (len(kept_added) - len(both)))
    for i, t in enumerate(both, 1):
        print("MOVED_LINE %d\t%s" % (i, t))
    for i, t in enumerate(removals, 1):
        print("REMOVAL %d\t%s" % (i, t))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
