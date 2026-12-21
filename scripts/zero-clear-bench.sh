#!/bin/sh
# Print the median of 21 clears.
# Pass a second source tree to compare:
#   scripts/zero-clear-bench.sh /path/to/base
set -e
root=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
cc=${CC:-cc}
opt=${OPT:--O2}
build_one() {
	dir=$1
	tag=$2
	out=$(mktemp -d)
	"$cc" -std=c11 "$opt" -I"$dir/lib" -o "$out/bench" \
		"$root/scripts/zero-clear-bench.c" \
		"$dir/lib/capn.c" \
		"$dir/lib/capn-malloc.c" "$dir/lib/capn-stream.c"
	echo "$tag $($cc -dumpversion 2>/dev/null) $opt"
	"$out/bench"
	rm -rf "$out"
}
build_one "$root" tip
if [ -n "$1" ]; then
	build_one "$1" base
fi
