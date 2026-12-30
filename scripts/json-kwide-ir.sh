#!/bin/sh
# Inclusive instruction count inside capn_dyn_to_json for one joined chain.
#
# The library under test is a shared clang build:
#   meson setup <build> --buildtype=plain -Doptimization=2 -Db_ndebug=true \
#     -Ddefault_library=shared
#   ninja -C <build>
# The driver is json-time, linked to that library:
#   clang -O2 -std=c99 -Wall -D_FILE_OFFSET_BITS=64 -I lib -I compiler \
#     -o json-time scripts/json-time.c -ldl -lcapnp_c
# Valgrind 3.22 collects only that function:
#   valgrind --tool=callgrind --collect-atstart=no \
#     --toggle-collect=capn_dyn_to_json \
#     --dump-instr=no --collect-jumps=no \
#     --callgrind-out-file=<out.cg> \
#     ./json-time kwide <depth> 0
# The summary line is the inclusive count. calls= lines are the
# call counts. Flag 0 is compact.
# A repeat of the same depth is the optional fifth path. The kit names
# that file clang-tip-<depth>-r2.cg or clang-dev-<depth>-r2.cg.
# Absolute paths in the profile are reduced to the file's basename.
#
# Usage: json-kwide-ir.sh <json-time> <lib-dir> <depth> <out.cg> [repeat.cg]
#        json-kwide-ir.sh <json-time> <lib-dir> <shape> <depth> <out.cg> [repeat.cg]
# A numeric third argument is the depth and the shape is kwide, which is
# the original form. A name there is the shape (diamond, for example).
set -eu
if [ "$#" -lt 4 ] || [ "$#" -gt 6 ]; then
	echo "usage: json-kwide-ir.sh <json-time> <lib-dir> <depth> <out.cg> [repeat.cg]" >&2
	echo "       json-kwide-ir.sh <json-time> <lib-dir> <shape> <depth> <out.cg> [repeat.cg]" >&2
	exit 2
fi
driver=$1
libdir=$2
case $3 in
''|*[!0-9]*)
	if [ "$#" -lt 5 ]; then
		echo "usage: json-kwide-ir.sh <json-time> <lib-dir> <shape> <depth> <out.cg> [repeat.cg]" >&2
		exit 2
	fi
	shape=$3
	depth=$4
	out=$5
	repeat=${6:-}
	;;
*)
	shape=kwide
	depth=$3
	out=$4
	repeat=${5:-}
	;;
esac
export LD_LIBRARY_PATH=$libdir
unset TSAN_OPTIONS || true

strip_paths() {
	python3 - "$1" << 'PY'
import re
import sys
path = sys.argv[1]
text = open(path, "r", encoding="ascii", errors="replace").read()

def base(tok):
    tok = tok.rstrip("/")
    return tok.split("/")[-1]

def repl(match):
    return match.group(1) + base(match.group(2))

text = re.sub(r"(^|\s)(/[^\s]+)", repl, text, flags=re.M)
open(path, "w", encoding="ascii", errors="replace").write(text)
PY
}

collect() {
	dest=$1
	valgrind --tool=callgrind --collect-atstart=no \
		--toggle-collect=capn_dyn_to_json \
		--dump-instr=no --collect-jumps=no \
		--callgrind-out-file="$dest" \
		"$driver" "$shape" "$depth" 0
	strip_paths "$dest"
}

collect "$out"
if [ -n "$repeat" ]; then
	collect "$repeat"
fi
