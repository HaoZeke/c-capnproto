#!/bin/sh
# Meson test cpp14-oracle runs this script.
# It compiles tests/cpp14-oracle.cc when pkg-config reports capnp 1.6.1
# and compares stdout with tests/cpp14-oracle.out.
# Another capnp version exits 77. A missing pkg-config exits 77.
set -eu

if [ "$#" -ne 1 ]; then
  printf '%s\n' 'usage: cpp14-oracle-check.sh <source-root>' >&2
  exit 1
fi
root=$1

if ! command -v pkg-config >/dev/null 2>&1; then
  printf '%s\n' 'pkg-config absent; skip'
  exit 77
fi
ver=$(pkg-config --modversion capnp 2>/dev/null || true)
if [ "$ver" != "1.6.1" ]; then
  printf '%s\n' 'capnp 1.6.1 absent; skip'
  exit 77
fi
if ! pkg-config --exists capnp-json; then
  printf '%s\n' 'capnp-json 1.6.1 absent; skip'
  exit 77
fi

cxx=${CXX:-c++}
tmpdir=$(mktemp -d)
trap 'rm -rf "$tmpdir"' EXIT HUP INT TERM

libdir=$(pkg-config --variable=libdir capnp)
# shellcheck disable=SC2046
"$cxx" -std=c++14 $(pkg-config --cflags capnp-json) -I"$root/tests" \
  "$root/tests/cpp14-oracle.cc" $(pkg-config --libs capnp-json) -Wl,-rpath,"$libdir" -pthread \
  -o "$tmpdir/oracle"
"$tmpdir/oracle" > "$tmpdir/out"
diff -u "$root/tests/cpp14-oracle.out" "$tmpdir/out"
