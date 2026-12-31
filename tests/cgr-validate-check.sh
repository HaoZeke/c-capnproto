#!/bin/sh
# Meson test cgr-validate runs this script.
# It builds tests/cgr-mutate.cc against the capnp pkg-config package,
# changes the request for tests/cgr-validate.capnp in 17 ways, and checks
# that capnpc-c refuses each with exit 2.
# capnpc-c++ 1.6.1 refuses each too, with exit 1.
# The unchanged request must still compile.
# group-big gives S.g 9 data words; capnpc-c++ 1.6.1 then sizes S at 9
# words, and capnpc-c must emit S_word_count = 9.
# A missing pkg-config or capnp package exits 77.
set -eu

if [ "$#" -ne 3 ]; then
  printf '%s\n' 'usage: cgr-validate-check.sh <source-root> <capnp> <capnpc-c>' >&2
  exit 1
fi
root=$1
capnp=$2
plugin=$3

if ! command -v pkg-config >/dev/null 2>&1 || ! pkg-config --exists capnp; then
  printf '%s\n' 'capnp pkg-config package absent; skip'
  exit 77
fi

cxx=${CXX:-c++}
tmpdir=$(mktemp -d)
trap 'rm -rf "$tmpdir"' EXIT HUP INT TERM

libdir=$(pkg-config --variable=libdir capnp)
# shellcheck disable=SC2046
"$cxx" -std=c++14 $(pkg-config --cflags capnp) "$root/tests/cgr-mutate.cc" \
  $(pkg-config --libs capnp) -Wl,-rpath,"$libdir" -pthread -o "$tmpdir/mutate"
(cd "$root/tests" && "$capnp" compile -o- cgr-validate.capnp) > "$tmpdir/req.bin"

fail=0
for m in none u64-offset bool-offset ptr-offset disc-offset group-scope \
         group-shared group-not-group disc-offset-max disc-offset-past \
         u64-offset-wrap u64-offset-past disc-count-more disc-count-less \
         disc-count-one group-scope-zero group-flag group-big; do
  "$tmpdir/mutate" "$m" < "$tmpdir/req.bin" > "$tmpdir/$m.bin"
  mkdir "$tmpdir/out-$m"
  rc=0
  (cd "$tmpdir/out-$m" && "$plugin" < "$tmpdir/$m.bin") >/dev/null \
    2>"$tmpdir/$m.err" || rc=$?
  case $m in none | group-big) want=0 ;; *) want=2 ;; esac
  if [ "$rc" -ne "$want" ]; then
    printf '%s: exit %s, want %s\n' "$m" "$rc" "$want"
    cat "$tmpdir/$m.err"
    fail=1
  fi
done
if ! grep -q 'S_word_count = 9;' "$tmpdir/out-group-big/cgr-validate.capnp.h"; then
  printf '%s\n' 'group-big: S_word_count is not 9'
  fail=1
fi
exit "$fail"
