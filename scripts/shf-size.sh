#!/bin/sh
# Build tip and develop with one Meson setup and print SHF_ALLOC.
# The compilers, the flags, and the build type are the same on both trees.
#
#   scripts/shf-size.sh TIPSRC BASESRC [gcc|clang]
#
# Flags:
#   -Ddebug=false -Db_ndebug=true -Dbuildtype=plain
#   -Dc_args="-O2 -DNDEBUG" -Ddefault_library=shared
#   -Denable_tests=false
#
# The report names the tip commit. Caps are gcc 296358 and clang 288765.
# The margin is the cap minus the tip sum.
set -eu
root=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
tip=${1:?tip source}
base=${2:?base source}
ccname=${3:-gcc}
case "$ccname" in
gcc|clang) ;;
*) echo "cc must be gcc or clang" >&2; exit 2 ;;
esac
tipid=$(git -C "$tip" rev-parse HEAD)
work=${SHF_WORK:-$root/shf-work}
rm -rf "$work"
mkdir -p "$work"

setup_one() {
	src=$1
	name=$2
	CC=$ccname meson setup "$work/$name" "$src" \
		-Ddebug=false -Db_ndebug=true -Dbuildtype=plain \
		-Dc_args="-O2 -DNDEBUG" -Ddefault_library=shared \
		-Denable_tests=false
	meson compile -C "$work/$name"
}

setup_one "$base" develop
setup_one "$tip" tip
exec python3 "$root/scripts/shf-size.py" "$tipid" "$ccname" \
	develop "$work/develop/libcapnp_c.so.0.4.4" \
	tip "$work/tip/libcapnp_c.so.0.4.4"
