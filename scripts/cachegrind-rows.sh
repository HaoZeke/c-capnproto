#!/bin/sh
# Last-level cache misses, tip against develop.
# The count is the whole process that runs the clear.
# That process builds the object and then clears it.
# twop-100000 runs in a child, so the larger instruction count is kept.
# The child stack is 256 MiB, because develop recurses.
#
#   scripts/cachegrind-rows.sh TIPSRC BASESRC
#
# Builds each side with -DGRIND under gcc and clang, then runs
# valgrind --tool=cachegrind once per row. Prints Ir and LL misses
# for both sides. LL misses are ILmr + DLmr + DLmw.
set -eu
root=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
tip=${1:?tip source}
base=${2:?base source}
out=${CACHEGRIND_OUT:-$root/cachegrind-out}
rows=${CACHEGRIND_ROWS:-"struct8 fan5-64 twop-100000"}
ccs=${CACHEGRIND_CC:-"gcc clang"}
tipid=$(git -C "$tip" rev-parse HEAD)

mkdir -p "$out"
echo "tip $tipid"
cflags='-std=c11 -O2 -DNDEBUG -DGRIND -g -gdwarf-4 -fno-pie -no-pie -fvisibility=hidden -DCAPNP_C_BUILDING -pthread -Wno-unused-function'

build_one() {
	cc=$1
	src=$2
	bin=$3
	# shellcheck disable=SC2086
	"$cc" $cflags -I"$src/lib" -o "$bin" \
		"$tip/scripts/zero-clear-bench.c" \
		"$src/lib/capn.c" \
		"$src/lib/capn-malloc.c" \
		"$src/lib/capn-stream.c" \
		-ldl
}

for cc in $ccs; do
	build_one "$cc" "$tip" "$out/$cc-tip"
	build_one "$cc" "$base" "$out/$cc-dev"
	echo "built $cc"
done

for cc in $ccs; do
	for side in tip dev; do
		for row in $rows; do
			raw="$out/$cc-$side-$row.cg"
			stack=16777216
			if [ "$row" = "twop-100000" ]; then
				ulimit -s unlimited
				stack=268435456
			fi
			rm -f "$raw" "$raw".*
			BENCH_ONLY=$row valgrind \
				--tool=cachegrind \
				--cache-sim=yes \
				--branch-sim=no \
				--trace-children=yes \
				--main-stacksize="$stack" \
				--cachegrind-out-file="$raw.%p" \
				"$out/$cc-$side" > "$out/$cc-$side-$row.run" \
				2>"$out/$cc-$side-$row.vg"
			python3 - "$raw" "$cc" "$side" "$row" <<'PY'
import glob, sys
base, cc, side, row = sys.argv[1:]
best = None
for path in sorted(glob.glob(base + ".*")):
    events = None
    summary = None
    for line in open(path, errors="replace"):
        if line.startswith("events:"):
            events = line.split()[1:]
        elif line.startswith("summary:"):
            summary = [int(x) for x in line.split()[1:]]
    if not events or not summary:
        continue
    got = dict(zip(events, summary))
    ir = got.get("Ir", 0)
    if best is None or ir > best[0]:
        best = (ir, got, path)
if best is None:
    sys.stderr.write("missing summary %s\n" % base)
    sys.exit(1)
got = best[1]
ll = got.get("ILmr", 0) + got.get("DLmr", 0) + got.get("DLmw", 0)
print("%s %s %s Ir %d ILmr %d DLmr %d DLmw %d LL %d" % (
    cc, side, row, got.get("Ir", 0), got.get("ILmr", 0),
    got.get("DLmr", 0), got.get("DLmw", 0), ll))
PY
		done
	done
done
