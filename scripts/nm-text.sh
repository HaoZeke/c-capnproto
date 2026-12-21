#!/bin/sh
# nm -D --defined-only text symbols.
# Usage: scripts/nm-text.sh LIB [LIB...]
# Expects 274 defined text symbols in each library.
set -eu
if [ "$#" -lt 1 ]; then
	echo "usage: scripts/nm-text.sh LIB [LIB...]" >&2
	exit 2
fi
fail=0
for lib in "$@"; do
	n=$(nm -D --defined-only "$lib" | awk '$2 == "T" { c++ } END { print c + 0 }')
	printf '%s %s\n' "$n" "$lib"
	if [ "$n" -ne 274 ]; then
		fail=1
	fi
done
exit "$fail"
