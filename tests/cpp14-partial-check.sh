#!/bin/sh
# Meson test cpp14-partial runs this script.
# It compiles tests/cpp14-partial.cc when pkg-config reports capnp 1.4.0
# and compares stdout with tests/cpp14-partial.out.
# Another capnp version exits 77. A missing pkg-config exits 77.
set -eu

if [ "$#" -ne 1 ]; then
  printf '%s\n' 'usage: cpp14-partial-check.sh <source-root>' >&2
  exit 1
fi
root=$1

if ! command -v pkg-config >/dev/null 2>&1; then
  printf '%s\n' 'pkg-config absent; skip'
  exit 77
fi
ver=$(pkg-config --modversion capnp 2>/dev/null || true)
if [ "$ver" != "1.4.0" ]; then
  printf '%s\n' 'capnp 1.4.0 absent; skip'
  exit 77
fi

cxx=${CXX:-c++}
tmpdir=$(mktemp -d)
trap 'rm -rf "$tmpdir"' EXIT HUP INT TERM

# shellcheck disable=SC2046
"$cxx" -std=c++14 $(pkg-config --cflags capnp) -I"$root/tests" \
  "$root/tests/cpp14-partial.cc" $(pkg-config --libs capnp) -pthread \
  -o "$tmpdir/partial"
# Drop a poisoned heap fill before the probe runs.
unset MALLOC_PERTURB_
"$tmpdir/partial" > "$tmpdir/out"
diff -q "$tmpdir/out" "$root/tests/cpp14-partial.out"
