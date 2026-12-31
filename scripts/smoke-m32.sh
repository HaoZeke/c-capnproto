#!/bin/sh
# 32-bit compile smoke for struct capn_segment alignment.
#
# Cap'n Proto words are 8 bytes. On ILP32, sizeof(struct capn_segment)
# is not a multiple of 8 unless the ALIGNED_(8) field attributes hold.
# lib/capn-malloc.c encodes that as a compile-time bitfield
# (check_segment_alignment); this script compiles the runtime with
# gcc -m32 so that check actually sees 32-bit pointers.
#
# Needs ILP32 libc headers (gnu/stubs-32.h). An empty gcc -m32 -c
# without those headers is not a working 32-bit toolchain.
#
# Lib sources compile as:
#   $CC -m32 -I<lib> -std=c99 -Wall -Wextra -c
# Each warning is counted by file, function, and warning text.
# A repeated text in a new place still counts. The base ref is the
# second argument, or develop. develop compiles capn-dyn.c on its own.
# This tree compiles it through capn.c. align.c stays a separate
# -m32 compile.
#
# When gcc -m32 can link and capnp is on PATH, an ILP32 capnpc-c must
# pass scripts/regen-generated.sh --check. It must also match a host
# capnpc-c on 6 codec schemas.
#
# Usage (from anywhere):
#   sh scripts/smoke-m32.sh <directory> [base-ref]
# The directory is the work area. The script creates its files there.
# Env:
#   CC  C compiler that accepts -m32 (default: gcc)
#
# Exit:
#   0  i386 objects built; sizeof(capn_segment) % 8 == 0; new lib warnings 0;
#      ILP32 capnpc-c output matches, or that step could not run
#   2  no working gcc -m32 -c (honest N/A)
#   1  compile, alignment, new-warning, or ILP32 capnpc-c output failure

set -eu

CC="${CC:-gcc}"

root=$(CDPATH='' cd -- "$(dirname "$0")/.." && pwd)
cd "$root"

if [ $# -lt 1 ] || [ $# -gt 2 ] || [ -z "$1" ]; then
	echo "usage: sh scripts/smoke-m32.sh <directory> [base-ref]" >&2
	exit 2
fi
base_ref=${2:-develop}

if [ ! -f lib/capn-malloc.c ] || [ ! -f lib/capnp_c.h ]; then
	echo "smoke-m32: not a c-capnproto tree: $root" >&2
	exit 1
fi

mkdir -p -- "$1"
tmp=$(mktemp -d "$1/c-capnproto-m32.XXXXXX")
trap 'rm -rf "$tmp"' EXIT INT TERM

# Must include a libc header. gcc -m32 can emit an empty i386 object
# without lib32-glibc; compiling capn.c then dies on gnu/stubs-32.h.
probe="$tmp/probe.c"
printf '#include <stdint.h>\nint probe_sizeof_void_star = (int)sizeof(void *);\n' >"$probe"

if ! "$CC" -m32 -c -o "$tmp/probe.o" "$probe" >"$tmp/probe.log" 2>&1; then
	echo "smoke-m32: N/A (no ILP32 libc headers; gcc -m32 -c cannot compile stdint.h)"
	echo "  CC=$CC"
	"$CC" --version 2>/dev/null | head -n 1 || true
	echo "  --- compiler output ---"
	sed 's/^/  /' "$tmp/probe.log"
	exit 2
fi

file_probe=$(file "$tmp/probe.o" 2>/dev/null || true)
case "$file_probe" in
*32-bit*|*i386*|*Intel\ 80386*)
	;;
*)
	echo "smoke-m32: N/A (gcc -m32 did not produce an i386 object)"
	echo "  file: $file_probe"
	exit 2
	;;
esac

echo "smoke-m32: compiler $($CC --version | head -n 1)"
echo "smoke-m32: probe $file_probe"

# One row per warning: file, function, warning text.
warn_rows() {
	awk '
		/In function/ {
			fn = $0
			sub(/.*In function /, "", fn)
			sub(/:.*/, "", fn)
			gsub(/^[^A-Za-z0-9_]+|[^A-Za-z0-9_]+$/, "", fn)
		}
		/: warning: / {
			file = $0
			sub(/:.*/, "", file)
			sub(/^.*\//, "", file)
			file = "lib/" file
			msg = $0
			sub(/.*: warning: /, "warning: ", msg)
			print file "\t" fn "\t" msg
		}
	' "$1"
}

warn_counts() {
	warn_rows "$1" | sort | uniq -c | sed 's/^ *\([0-9][0-9]*\) /\1	/' \
		| sort -t "$(printf '\t')" -k2
}

src_ok=0
: >"$tmp/tip.warn"
for src in lib/capn.c lib/capn-malloc.c lib/capn-stream.c; do
	base=$(basename "$src" .c)
	if "$CC" -m32 -I"${root}/lib" -std=c99 -Wall -Wextra -c -o "$tmp/${base}.o" "$src" >"$tmp/${base}.log" 2>&1; then
		echo "smoke-m32: compiled $src -> $(file "$tmp/${base}.o")"
		cat "$tmp/${base}.log" >>"$tmp/tip.warn"
		src_ok=$((src_ok + 1))
	else
		echo "smoke-m32: FAIL compiling $src with -m32" >&2
		cat "$tmp/${base}.log" >&2
		exit 1
	fi
done

dev="$tmp/develop"
mkdir -p "$dev"
git archive "$base_ref" lib | tar -x -C "$dev"
: >"$tmp/dev.warn"
for src in lib/capn.c lib/capn-malloc.c lib/capn-stream.c lib/capn-dyn.c; do
	base=$(basename "$src" .c)
	if "$CC" -m32 -I"$dev/lib" -std=c99 -Wall -Wextra -c -o "$tmp/dev-${base}.o" "$dev/$src" >"$tmp/dev-${base}.log" 2>&1; then
		cat "$tmp/dev-${base}.log" >>"$tmp/dev.warn"
	else
		echo "smoke-m32: FAIL compiling $base_ref $src with -m32" >&2
		cat "$tmp/dev-${base}.log" >&2
		exit 1
	fi
done
warn_counts "$tmp/tip.warn" >"$tmp/tip.counts"
warn_counts "$tmp/dev.warn" >"$tmp/dev.counts"
if ! awk -F '\t' '
	NR == FNR { base[$2 "\t" $3 "\t" $4] = $1; next }
	{
		key = $2 "\t" $3 "\t" $4
		b = (key in base) ? base[key] + 0 : 0
		if ($1 + 0 > b) {
			print ($1 + 0 - b) "\t" key
			bad = 1
		}
	}
	END { exit bad ? 1 : 0 }
' "$tmp/dev.counts" "$tmp/tip.counts" >"$tmp/new.warn"; then
	echo "smoke-m32: FAIL new lib warnings versus $base_ref" >&2
	cat "$tmp/new.warn" >&2
	exit 1
fi

# Companion asserts + integer dumps (visible in -S output).
cat >"$tmp/align.c" <<'EOF'
#include "capnp_c.h"
#include <stddef.h>

_Static_assert(sizeof(void *) == 4, "smoke-m32 expects ILP32");
_Static_assert(sizeof(struct capn_segment) % 8 == 0,
	"sizeof(struct capn_segment) must be a multiple of 8");
_Static_assert(offsetof(struct capn_segment, data) % 8 == 0,
	"capn_segment.data must be 8-byte aligned");
_Static_assert(offsetof(struct capn_segment, len) % 8 == 0,
	"capn_segment.len must be 8-byte aligned");
_Static_assert(offsetof(struct capn_segment, cap) % 8 == 0,
	"capn_segment.cap must be 8-byte aligned");
_Static_assert(offsetof(struct capn_segment, user) % 8 == 0,
	"capn_segment.user must be 8-byte aligned");

const int smoke_sizeof_void_star = (int)sizeof(void *);
const int smoke_sizeof_capn_segment = (int)sizeof(struct capn_segment);
const int smoke_capn_segment_mod8 = (int)(sizeof(struct capn_segment) % 8);
EOF

if ! "$CC" -m32 -I"${root}/lib" -std=c99 -c -o "$tmp/align.o" "$tmp/align.c"; then
	echo "smoke-m32: FAIL alignment _Static_assert under -m32" >&2
	exit 1
fi
"$CC" -m32 -I"${root}/lib" -std=c99 -S -o "$tmp/align.s" "$tmp/align.c"
echo "smoke-m32: align object $(file "$tmp/align.o")"
echo "smoke-m32: sizeof dumps (from -S):"
grep -E 'smoke_sizeof_void_star|smoke_sizeof_capn_segment|smoke_capn_segment_mod8' -A1 "$tmp/align.s" | sed 's/^/  /'

echo "smoke-m32: new lib warnings 0 versus $base_ref (-m32 -std=c99 -Wall -Wextra)"

# An ILP32 capnpc-c must emit the checked-in generated files unchanged.
# Needs a 32-bit libc to link and a capnp tool on PATH.
plugin="$tmp/capnpc-c"
if ! "$CC" -m32 -std=gnu99 -O1 -I"${root}/lib" -I"${root}/compiler" -o "$plugin" \
	compiler/capnpc-c.c compiler/codecgen.c compiler/schema.capnp.c compiler/str.c \
	compiler/reflectgen.c lib/capn.c lib/capn-malloc.c lib/capn-stream.c \
	>"$tmp/plugin.log" 2>&1; then
	echo "smoke-m32: PASS ($src_ok lib sources + align asserts, ILP32, no link)"
	echo "smoke-m32: capnpc-c not linked with -m32, regen check skipped"
	sed 's/^/  /' "$tmp/plugin.log" | tail -n 5
	exit 0
fi
if ! command -v capnp >/dev/null 2>&1; then
	echo "smoke-m32: PASS ($src_ok lib sources + align asserts, ILP32)"
	echo "smoke-m32: no capnp on PATH, regen check skipped"
	exit 0
fi
if ! bash scripts/regen-generated.sh --check "$plugin" >"$tmp/regen.log" 2>&1; then
	echo "smoke-m32: FAIL ILP32 capnpc-c output differs from the checked-in files" >&2
	grep -v '^ok' "$tmp/regen.log" >&2
	exit 1
fi
echo "smoke-m32: ILP32 capnpc-c regenerates $(grep -c '^ok' "$tmp/regen.log") checked-in files unchanged"

# The codec schemas are generated at build time, so compare the ILP32
# output with a host-built plugin instead.
host="$tmp/capnpc-c-host"
if ! "$CC" -std=gnu99 -O1 -I"${root}/lib" -I"${root}/compiler" -o "$host" \
	compiler/capnpc-c.c compiler/codecgen.c compiler/schema.capnp.c compiler/str.c \
	compiler/reflectgen.c lib/capn.c lib/capn-malloc.c lib/capn-stream.c \
	>"$tmp/host.log" 2>&1; then
	echo "smoke-m32: FAIL host capnpc-c did not build" >&2
	cat "$tmp/host.log" >&2
	exit 1
fi
for schema in codec-roundtrip data-codec empty-list group-in-union list-decode-srcdest null-text; do
	mkdir -p "$tmp/o32-$schema" "$tmp/o64-$schema"
	for side in 32 64; do
		p=$plugin
		[ "$side" = 64 ] && p=$host
		if ! capnp compile --src-prefix=tests -Icompiler -o "$p:$tmp/o$side-$schema" \
			"tests/$schema.capnp" >"$tmp/codec.log" 2>&1; then
			echo "smoke-m32: FAIL $schema.capnp with the $side-bit plugin" >&2
			cat "$tmp/codec.log" >&2
			exit 1
		fi
	done
	if ! diff -r "$tmp/o32-$schema" "$tmp/o64-$schema" >"$tmp/codec.diff"; then
		echo "smoke-m32: FAIL ILP32 and host output differ for $schema.capnp" >&2
		head -n 20 "$tmp/codec.diff" >&2
		exit 1
	fi
done
echo "smoke-m32: ILP32 and host capnpc-c agree on 6 codec schemas"
echo "smoke-m32: PASS ($src_ok lib sources + align asserts + ILP32 capnpc-c)"
exit 0
