#!/bin/sh
# One process, one pinned core. Tip and develop alternate (ABAB).
# Each row prints the median of 21 pair ratios and the raw median of
# each side. twop-100000 stays in the set and is disclosed when develop
# faults. Do not drop or reorder a row: the list is main() in
# scripts/zero-clear-bench.c.
#
#   scripts/pair-rows.sh TIPSRC BASESRC [gcc|clang]
#   PAIR_WORK sets the object directory. The default is mktemp -d.
#
# The ratio is the median of the 21 half-up pair ratios (tip/dev),
# printed as N.NN. OVER means that median is above 3.00, or a side
# returned nonzero.
set -eu
root=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
tip=${1:?tip source}
base=${2:?base source}
ccname=${3:-gcc}
case "$ccname" in
gcc) cc=gcc ;;
clang) cc=clang ;;
*) cc=$ccname ;;
esac
if [ -n "${PAIR_WORK:-}" ]; then
	work=$PAIR_WORK
	rm -rf "$work"
	mkdir -p "$work"
else
	work=$(mktemp -d)
fi

cflags='-std=c11 -O2 -DNDEBUG -fvisibility=hidden -DCAPNP_C_BUILDING -pthread'

compile_side() {
	src=$1
	pre=$2
	objs="$work/$pre-capn.o $work/$pre-malloc.o $work/$pre-stream.o"
	"$cc" $cflags -I"$src/lib" -c "$src/lib/capn.c" -o "$work/$pre-capn.o"
	"$cc" $cflags -I"$src/lib" -c "$src/lib/capn-malloc.c" -o "$work/$pre-malloc.o"
	"$cc" $cflags -I"$src/lib" -c "$src/lib/capn-stream.c" -o "$work/$pre-stream.o"
	if [ -f "$src/lib/capn-load.c" ]; then
		"$cc" $cflags -I"$src/lib" -c "$src/lib/capn-load.c" \
			-o "$work/$pre-load.o"
		objs="$objs $work/$pre-load.o"
	fi
	if [ -f "$src/lib/capn-chain.c" ]; then
		"$cc" $cflags -I"$src/lib" -c "$src/lib/capn-chain.c" \
			-o "$work/$pre-chain.o"
		objs="$objs $work/$pre-chain.o"
	fi
	if [ -f "$src/lib/capn-clear.c" ]; then
		"$cc" $cflags -Wno-unused-function -I"$src/lib" \
			-c "$src/lib/capn-clear.c" -o "$work/$pre-clear.o"
		objs="$objs $work/$pre-clear.o"
	fi
	if [ -f "$src/lib/capn-spine.c" ]; then
		"$cc" $cflags -I"$src/lib" -c "$src/lib/capn-spine.c" \
			-o "$work/$pre-spine.o"
		objs="$objs $work/$pre-spine.o"
	fi
	# shellcheck disable=SC2086
	syms=$(nm -g --defined-only $objs | awk '{print $3}' | sort -u)
	set --
	for s in $syms; do
		set -- "$@" --redefine-sym "$s=${pre}_$s"
	done
	for obj in $objs; do
		objcopy "$@" "$obj"
	done
	eval "${pre}_objs=\"$objs\""
}

compile_side "$tip" tip
compile_side "$base" dev
"$cc" -std=c11 -O2 -DNDEBUG -DPAIR_BENCH -pthread -I"$tip/lib" \
	-o "$work/pair" \
	"$root/scripts/zero-clear-bench.c" \
	$tip_objs $dev_objs
echo "pair $ccname tip=$tip base=$base bin=$work/pair"
if [ -n "${PAIR_BUILD_ONLY:-}" ]; then
	exit 0
fi
if command -v taskset >/dev/null 2>&1; then
	exec taskset -c 0 "$work/pair"
fi
exec "$work/pair"
