#!/bin/sh
# Bytes allocated, bytes zeroed, and minor faults for one clear.
#
#   scripts/alloc-acct.sh TIPSRC ROW [gcc|clang]
#
# ROW is struct8, fan5-64, or twop-100000.
# twop-100000 is run with an unlimited stack. Develop's default stack
# faults on that row, so the byte count needs the tall stack.
# The last acct line is the measured clear. ACCT_HIST prints its sizes.
set -eu
root=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
src=${1:?source}
row=${2:?row}
ccname=${3:-gcc}
case "$ccname" in
gcc) cc=gcc ;;
clang) cc=clang ;;
*) cc=$ccname ;;
esac
tipid=$(git -C "$src" rev-parse HEAD)
work=${ACCT_WORK:-$root/acct-work}
rm -rf "$work"
mkdir -p "$work"
cflags='-std=c11 -O2 -DNDEBUG -fvisibility=hidden -DCAPNP_C_BUILDING -pthread'
"$cc" $cflags -I"$src/lib" -c "$src/lib/capn.c" -o "$work/capn.o"
"$cc" $cflags -I"$src/lib" -c "$src/lib/capn-malloc.c" -o "$work/malloc.o"
"$cc" $cflags -I"$src/lib" -c "$src/lib/capn-stream.c" -o "$work/stream.o"
"$cc" -std=c11 -O2 -DNDEBUG -pthread -I"$src/lib" -I"$root/scripts" \
	-Wl,--wrap=capn_setp -o "$work/acct" \
	"$root/scripts/alloc-acct.c" \
	"$work/capn.o" "$work/malloc.o" "$work/stream.o" -ldl
echo "tip $tipid"
echo "cc $ccname"
echo "row $row"
echo "source $src"
if [ "$row" = "twop-100000" ]; then
	ulimit -s unlimited
	echo "stack unlimited"
fi
export BENCH_ONLY=$row
export ACCT_HIST=1
"$work/acct"
