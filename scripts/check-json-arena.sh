#!/bin/sh
# The repeated-key walk maps private 1 MiB pages and unmaps them before it returns.
# A freed block in those pages is filled with 0xa5.
# This runs the generator on a flatten chain and on the same chain without $C.reflect.
# The walk is entered for every request that parses. Without $C.reflect it returns
# before any arena page exists, so a leak on its first line is in both runs.
# Every run checks pages, live blocks, the fill, control pages, and the
# malloc-family call count. The control must map no page and leave none live.
# The chain must map the predicted pages, unmap them, and leave the fill.
# Both runs must show at least 1000 calls. That check does not count bytes.
# Byte counts run only when a generator can be built from base for this target.
# That needs this checkout to contain that commit, git meson and ninja present,
# and the built base the same ELF class and machine as the generator under test.
# The walk's excess is then the chain gap minus the control gap. Peak excess
# stays within the arena pages plus 1024 bytes, and net excess within 1024.
# A leak on the first line is in both tip runs, so it cancels in that excess
# and remains in the control's excess over base. struct node carries json_dup.
# On LP64 the int sits in padding and the control matches base within 1024 bytes.
# On ILP32 the struct is 4 bytes larger and this schema allocates 4004 of them,
# so the control may retain that many bytes more than base, plus the same 1024.
# When the base generator cannot be built, one line names the reason and the
# run exits 77. A 77 here means only the page check ran. A first-line
# leak, an indirect call, a tail jump, and a 1025-byte leak are byte counts,
# so outside a full checkout they exit 77. A shared map of at least one page
# still fails the page check. When the base should build and the build fails,
# the log tail is printed and the run fails.
# Pages, unmap and the fill are read from the chain run. A page is a private
# or shared anonymous map of at least one arena page made by the generator.
# Linux with glibc runs the check. Other hosts exit 77, as does a host with
# no C compiler that builds for the generator's ELF class and machine.
# A hard stack limit too small for this chain exits 77 as well.
# When the hooks see fewer than 1000 malloc-family calls, malloc has been replaced
# and the check exits 77 instead of passing on the page count alone.
set -eu
root=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
capnp=${1:-capnp}
plugin=${2:-"$root/build/capnpc-c"}
nodes=4000
page=1048576
slack=1024
# Nodes allocated while parsing this schema, including FlattenOptions and c.capnp.
# ILP32 control excess over base is this count times the growth of struct node.
parsed_nodes=4004
base_sha=3156bd9bc758cd65d667584e2a1f295d2ebf30ff
min_calls=1000

skip() {
	echo "json-arena-pages skip: $1" >&2
	exit 77
}

# ELF class and machine of a file, such as "ELF64 Advanced Micro Devices X86-64".
elf_id() {
	readelf -h "$1" 2>/dev/null | awk '
		/^ *Class:/ { sub(/^[^:]*:[ \t]*/, ""); c = $0 }
		/^ *Machine:/ { sub(/^[^:]*:[ \t]*/, ""); m = $0 }
		END { print c " " m }'
}

# The watcher is preloaded into the generator, so it has to be built for
# the generator's class and machine. Meson exports CC on the
# json-arena-pages test. A cross build runs a native generator, so cc,
# gcc and clang are tried after CC.
pick_cc() {
	pc_want=$(elf_id "$plugin")
	pc_dir=$(mktemp -d)
	printf '%s\n' 'int json_arena_probe;' > "$pc_dir/probe.c"
	for pick_c in ${CC:-} cc gcc clang; do
		if ! command -v "$pick_c" >/dev/null 2>&1; then
			continue
		fi
		if "$pick_c" $bits -c -o "$pc_dir/probe.o" "$pc_dir/probe.c" 2>/dev/null &&
			[ "$(elf_id "$pc_dir/probe.o")" = "$pc_want" ]; then
			rm -rf "$pc_dir"
			printf '%s\n' "$pick_c"
			return 0
		fi
	done
	rm -rf "$pc_dir"
	return 1
}

case $(uname -s) in
Linux) ;;
*) skip "need Linux" ;;
esac

if ! ldd --version 2>&1 | head -n 1 | grep -q GLIBC; then
	skip "need glibc"
fi

if [ ! -x "$plugin" ]; then
	echo "json-arena-pages: generator not found: $plugin" >&2
	exit 1
fi
plugin=$(CDPATH= cd -- "$(dirname "$plugin")" && pwd)/$(basename "$plugin")

# readelf, not ldd: ldd cannot open a foreign ELF, so a generator run
# under qemu-user would skip before the check.
if ! readelf -d "$plugin" 2>/dev/null | grep -q 'NEEDED.*libc\.so\.6'; then
	skip "generator is not linked to glibc"
fi

bits=
ptr=8
# LP64: jd_key 16, jd_edge 24, jd_rec 64, header word 8, jd_pfx 32, jd_map 24.
# ILP32: jd_key 12, jd_edge 16, jd_rec 52, header word 4, jd_pfx 20, jd_map 12.
# Each chain node asks for five keys and three edges. FlattenOptions is one more record.
key_sz=16
edge_sz=24
rec_s=64
pfx_sz=32
map_hdr=24
if readelf -h "$plugin" 2>/dev/null | grep -q 'Class:.*ELF32'; then
	bits=-m32
	ptr=4
	key_sz=12
	edge_sz=16
	rec_s=52
	pfx_sz=20
	map_hdr=12
fi

cc=$(pick_cc) || skip "no C compiler builds for the generator's $(elf_id "$plugin")"
command -v python3 >/dev/null 2>&1 || skip "no python3"
cc_arch=$(printf '%s\n' "$($cc -dumpmachine)" | awk -F- 'NR==1 { print $1 }')
if [ "$cc_arch" != "$(uname -m)" ] && [ -z "${QEMU_LD_PREFIX:-}" ]; then
	cc_triple=$($cc -dumpmachine)
	if [ -d "/usr/$cc_triple" ]; then
		QEMU_LD_PREFIX=/usr/$cc_triple
		export QEMU_LD_PREFIX
	fi
fi

layout=$(python3 - "$nodes" "$ptr" "$rec_s" "$key_sz" "$edge_sz" "$pfx_sz" "$map_hdr" "$page" << 'PY'
import sys
nodes, ptr, rec_s, key_sz, edge_sz, pfx_sz, map_hdr, page = map(int, sys.argv[1:])
hdr = ptr

def klass(need):
    c = 5
    while (1 << c) - hdr < need:
        c += 1
    return 1 << c

def run(n):
    maps = []
    def alloc(need):
        want = klass(need)
        if not maps or maps[0][0] - maps[0][1] < want:
            sz = want + page if want > page // 2 else page
            maps.insert(0, [sz, map_hdr])
        maps[0][1] += want
    cap = nrecs = 0
    total = n + 1
    while nrecs < total:
        if nrecs == cap:
            blk = klass((cap + 16) * 2 * rec_s)
            alloc((cap + 16) * 2 * rec_s)
            cap = (blk - hdr) // rec_s
        nrecs += 1
    alloc(32 * pfx_sz)
    alloc(3 * key_sz)
    alloc(edge_sz)
    kn = 5 * key_sz
    en = 3 * edge_sz
    for _ in range(n):
        alloc(kn)
        alloc(en)
    rb_cap = rb_sum = 0
    while rb_cap < n:
        blk = klass((rb_cap + 16) * 2 * rec_s)
        rb_sum += blk
        rb_cap = (blk - hdr) // rec_s
    body = rb_sum + n * (klass(kn) + klass(en))
    formula = (body + page - 1) // page
    return len(maps), sum(m[0] for m in maps), formula

def first(pred, lo, hi):
    ans = None
    while lo <= hi:
        mid = (lo + hi) // 2
        if pred(mid):
            ans = mid
            hi = mid - 1
        else:
            lo = mid + 1
    return ans

two = first(lambda n: run(n)[0] >= 2, 1, 20000)
formula_two = first(lambda n: run(n)[2] >= 2, 1, 20000)
third = first(lambda n: run(n)[0] >= 3, 1, 20000)
maps, nbytes, formula = run(nodes)
print(maps, nbytes, formula, two, formula_two, third)
PY
)
set -- $layout
need_pages=$1
arena_bytes=$2
formula_pages=$3
two_at=$4
formula_at=$5
third_at=$6
if [ "$need_pages" != "$formula_pages" ] || [ "$arena_bytes" -ne $((need_pages * page)) ]; then
	echo "json-arena-pages: chain of $nodes nodes maps $need_pages pages ($arena_bytes bytes) but the sum formula says $formula_pages" >&2
	echo "json-arena-pages: two pages begin at $two_at, the formula moves at $formula_at, a third page begins at $third_at" >&2
	exit 1
fi
if [ $((nodes * 10)) -lt $((two_at * 13)) ]; then
	echo "json-arena-pages: chain of $nodes is under 30% past the two-page threshold $two_at" >&2
	exit 1
fi
peak_ceiling=$((arena_bytes + slack))
net_ceiling=$slack

hard=$(ulimit -Hs 2>/dev/null || printf '%s\n' unknown)
if [ "$hard" = unlimited ]; then
	if ! ulimit -s unlimited 2>/dev/null; then
		skip "could not raise the stack limit"
	fi
else
	case $hard in
	''|*[!0-9]*) skip "stack hard limit $hard is too low for the chain" ;;
	esac
	if [ "$hard" -lt 12288 ]; then
		skip "stack hard limit ${hard} KiB is too low for the chain"
	fi
	if ! ulimit -s "$hard" 2>/dev/null; then
		skip "could not raise the stack soft limit"
	fi
fi

work=$(mktemp -d)
base_dir=
cleanup() {
	rm -rf "$work"
	if [ -n "$base_dir" ]; then
		rm -rf "$base_dir"
	fi
}
trap cleanup EXIT

if ! "$cc" -shared -fPIC -O2 -Wall -Wextra -Werror -fno-builtin $bits \
	-o "$work/watch.so" "$root/scripts/json-arena-watch.c" -ldl; then
	echo "json-arena-pages: watcher did not build" >&2
	exit 1
fi

write_schema() {
	ws_reflect=$1
	ws_out=$2
	{
		printf '%s\n' '@0x9a1c0e5d7b2f4481;'
		printf '%s\n' 'using C = import "/c.capnp";'
		if [ "$ws_reflect" -eq 1 ]; then
			printf '%s\n' '$C.reflect;'
		fi
		printf '%s\n' 'struct FlattenOptions {'
		printf '%s\n' '  prefix @0 :Text = "";'
		printf '%s\n' '}'
		printf '%s\n' 'annotation name @0xfa5b1fd61c2e7c3d (field, enumerant, group, union) :Text;'
		printf '%s\n' 'annotation flatten @0x82d3e852af0336bf (field, group, union) :FlattenOptions;'
		ws_i=0
		while [ "$ws_i" -lt "$nodes" ]; do
			ws_n=$((ws_i + 1))
			if [ "$ws_i" -eq $((nodes - 1)) ]; then
				ws_n=0
			fi
			printf 'struct S%d { a @0 :UInt32 $name(""); b @1 :UInt32 $name(""); n @2 :S%d $flatten(); }\n' \
				"$ws_i" "$ws_n"
			ws_i=$((ws_i + 1))
		done
	} > "$ws_out"
}

compile_req() {
	cr_schema=$1
	cr_req=$2
	set +e
	"$capnp" compile -o- -I "$root/compiler" --src-prefix "$work" "$cr_schema" > "$cr_req"
	cr_rc=$?
	set -e
	if [ "$cr_rc" -ne 0 ]; then
		if [ "$hard" != unlimited ] && [ "$cr_rc" -ge 128 ]; then
			skip "stack hard limit ${hard} KiB is too low for the chain"
		fi
		echo "json-arena-pages: capnp compile exited $cr_rc" >&2
		exit 1
	fi
}

write_schema 1 "$work/chain.capnp"
write_schema 0 "$work/control.capnp"
compile_req "$work/chain.capnp" "$work/chain.req"
compile_req "$work/control.capnp" "$work/control.req"

# b_sanitize links the sanitizer runtime into the shared library.
# A clang shared link with --no-undefined does not pull that runtime.
# A plain -fsanitize flag does not provide it.
san_mode=
if nm "$plugin" 2>/dev/null | grep -q '__asan_'; then
	san_mode=address
fi
if nm "$plugin" 2>/dev/null | grep -q '__ubsan_'; then
	if [ -n "$san_mode" ]; then
		san_mode="$san_mode,undefined"
	else
		san_mode=undefined
	fi
fi

if ldd "$plugin" 2>/dev/null | grep -q 'libasan'; then
	case ${ASAN_OPTIONS-} in
	*verify_asan_link_order=0*) ;;
	*verify_asan_link_order*)
		ASAN_OPTIONS=$(printf '%s\n' "$ASAN_OPTIONS" | sed \
			's/verify_asan_link_order=[^:,]*/verify_asan_link_order=0/g')
		;;
	'') ASAN_OPTIONS=verify_asan_link_order=0 ;;
	*) ASAN_OPTIONS=$ASAN_OPTIONS:verify_asan_link_order=0 ;;
	esac
	export ASAN_OPTIONS
fi

preload=$work/watch.so
if [ -n "${LD_PRELOAD:-}" ]; then
	preload=$work/watch.so:${LD_PRELOAD}
fi

run_gen() {
	rg_plugin=$1
	rg_req=$2
	rg_tag=$3
	mkdir -p "$work/out-$rg_tag"
	rm -f "$work/rep-$rg_tag"
	set +e
	(
		cd "$work/out-$rg_tag"
		env LD_PRELOAD="$preload" JSON_ARENA_OUT="$work/rep-$rg_tag" \
			"$rg_plugin" < "$rg_req" > "$work/plug-$rg_tag.out" 2> "$work/plug-$rg_tag.err"
	)
	rg_rc=$?
	set -e
	if [ "$rg_rc" -ne 0 ]; then
		if [ "$hard" != unlimited ] && [ "$rg_rc" -ge 128 ]; then
			skip "stack hard limit ${hard} KiB is too low for the chain"
		fi
		echo "json-arena-pages: generator exited $rg_rc ($rg_tag)" >&2
		cat "$work/plug-$rg_tag.err" >&2
		exit 1
	fi
	if [ ! -s "$work/out-$rg_tag/chain.capnp.c" ] && [ ! -s "$work/out-$rg_tag/control.capnp.c" ]; then
		echo "json-arena-pages: generator wrote no descriptor ($rg_tag)" >&2
		exit 1
	fi
	if [ ! -s "$work/rep-$rg_tag" ]; then
		echo "json-arena-pages: no accounting report ($rg_tag)" >&2
		exit 1
	fi
}

field_of() {
	fo_file=$1
	fo_key=$2
	awk -v k="$fo_key" 'NR==1 {
		for (i = 1; i < NF; i++) if ($i == k) { print $(i + 1); exit }
	}' "$fo_file"
}

run_gen "$plugin" "$work/chain.req" tip-chain
tip_calls=$(field_of "$work/rep-tip-chain" calls)
if [ -z "$tip_calls" ] || [ "$tip_calls" -lt "$min_calls" ]; then
	skip "allocator hooks saw ${tip_calls:-0} malloc-family calls from the generator, below $min_calls"
fi

elf_field() {
	ef_bin=$1
	ef_key=$2
	readelf -h "$ef_bin" | awk -v key="$ef_key" '
		index($0, key ":") {
			sub(/^[^:]*:[ \t]*/, "")
			print
			exit
		}'
}

base_block() {
	if ! command -v git >/dev/null 2>&1; then
		printf '%s\n' "git is not installed"
		return 0
	fi
	if ! command -v meson >/dev/null 2>&1; then
		printf '%s\n' "meson is not installed"
		return 0
	fi
	if ! command -v ninja >/dev/null 2>&1; then
		printf '%s\n' "ninja is not installed"
		return 0
	fi
	if ! git -C "$root" rev-parse --is-inside-work-tree >/dev/null 2>&1; then
		printf '%s\n' "this tree is not a git checkout"
		return 0
	fi
	if ! git -C "$root" cat-file -e "${base_sha}^{commit}" >/dev/null 2>&1; then
		bb_shallow=$(git -C "$root" rev-parse --is-shallow-repository 2>/dev/null || printf '%s\n' false)
		if [ "$bb_shallow" = true ]; then
			printf '%s\n' "shallow checkout does not contain $base_sha"
		else
			printf '%s\n' "$base_sha is not in this repository"
		fi
	fi
}

# A compiler for another machine gets a cross file, so the base binary is that machine.
write_cross() {
	wc_arch=$(printf '%s\n' "$($cc -dumpmachine)" | awk -F- 'NR==1 { print $1 }')
	wc_host=$(uname -m)
	cross_file=
	if [ "$wc_arch" = "$wc_host" ]; then
		return 0
	fi
	wc_triple=$($cc -dumpmachine)
	wc_qemu=$(command -v "qemu-${wc_arch}-static" 2>/dev/null || true)
	wc_sys=/usr/$wc_triple
	wc_ar=$(command -v "${wc_triple}-ar" 2>/dev/null || true)
	case $(basename "$cc") in
	*-gcc-*) wc_cpp=$(basename "$cc" | sed 's/-gcc-/-g++-/') ;;
	*-gcc) wc_cpp=$(basename "$cc" | sed 's/-gcc$/-g++/') ;;
	*) wc_cpp=$(basename "$cc") ;;
	esac
	if command -v "$wc_cpp" >/dev/null 2>&1; then
		wc_cpp=$(command -v "$wc_cpp")
	else
		wc_cpp=$cc
	fi
	if [ -z "$wc_qemu" ] || [ -z "$wc_ar" ] || [ ! -d "$wc_sys" ]; then
		return 1
	fi
	cross_file=$base_dir/cross.ini
	cat > "$cross_file" << EOF
[binaries]
c = '$cc'
cpp = '$wc_cpp'
ar = '$wc_ar'
exe_wrapper = ['$wc_qemu', '-L', '$wc_sys']

[properties]
sys_root = '$wc_sys'

[host_machine]
system = 'linux'
cpu_family = '$wc_arch'
cpu = '$wc_arch'
endian = 'little'
EOF
	if [ -z "${QEMU_LD_PREFIX:-}" ]; then
		QEMU_LD_PREFIX=$wc_sys
		export QEMU_LD_PREFIX
	fi
	return 0
}

node_bytes() {
	nb_dir=$1
	cat > "$work/nodesz.c" << 'EOF'
#include <stdio.h>
#include "codecgen.h"
int main(void)
{
	printf("%zu\n", sizeof(struct node));
	return 0;
}
EOF
	if ! "$cc" $bits -I"$nb_dir/compiler" -I"$nb_dir/lib" -o "$work/nodesz" "$work/nodesz.c" \
		> "$work/nodesz.log" 2>&1; then
		echo "json-arena-pages: could not measure struct node" >&2
		cat "$work/nodesz.log" >&2
		exit 1
	fi
	"$work/nodesz"
}

add_why() {
	if [ -n "$why" ]; then
		why="$why, $1"
	else
		why=$1
	fi
}

run_gen "$plugin" "$work/control.req" tip-control

pages=$(field_of "$work/rep-tip-chain" pages)
live=$(field_of "$work/rep-tip-chain" live)
fills=$(field_of "$work/rep-tip-chain" fills)
overflow=$(field_of "$work/rep-tip-chain" overflow)
heap_overflow=$(field_of "$work/rep-tip-chain" heap_overflow)
ctrl_pages=$(field_of "$work/rep-tip-control" pages)
ctrl_live=$(field_of "$work/rep-tip-control" live)
ctrl_calls=$(field_of "$work/rep-tip-control" calls)
if [ "$(field_of "$work/rep-tip-control" overflow)" != 0 ] \
	|| [ "$(field_of "$work/rep-tip-control" heap_overflow)" != 0 ]; then
	heap_overflow=1
fi

bad=0
why=""
if [ "$overflow" -ne 0 ] || [ "$heap_overflow" -ne 0 ]; then
	bad=1
	add_why "overflow"
fi
if [ "$pages" -ne "$need_pages" ] || [ "$live" -ne 0 ] || [ "$fills" -lt 8 ]; then
	bad=1
	add_why "pages $pages live $live fills $fills"
fi
if [ "$ctrl_pages" -ne 0 ] || [ "$ctrl_live" -ne 0 ]; then
	bad=1
	add_why "control pages $ctrl_pages live $ctrl_live"
fi
if [ -z "$ctrl_calls" ] || [ "$ctrl_calls" -lt "$min_calls" ]; then
	bad=1
	add_why "control calls ${ctrl_calls:-0}"
fi
if [ "$bad" -ne 0 ]; then
	echo "json-arena-pages: pages $pages live $live fills $fills calls $tip_calls control pages $ctrl_pages live $ctrl_live" >&2
	echo "json-arena-pages: $why" >&2
	exit 1
fi

base_reason=$(base_block || true)
if [ -n "$base_reason" ]; then
	echo "json-arena-pages: base guard skipped: $base_reason" >&2
	exit 77
fi

base_dir=$(mktemp -d)
mkdir -p "$base_dir/src"
if ! write_cross; then
	echo "json-arena-pages: base guard skipped: $cc targets a machine this host cannot run" >&2
	exit 77
fi
if ! git -C "$root" archive --format=tar "$base_sha" > "$base_dir/src.tar"; then
	echo "json-arena-pages: could not extract $base_sha" >&2
	exit 1
fi
tar -C "$base_dir/src" -xf "$base_dir/src.tar"
setup_cross=
if [ -n "$cross_file" ]; then
	setup_cross="--cross-file $cross_file"
fi
if ! CC="$cc" meson setup "$base_dir/build" "$base_dir/src" \
	--buildtype=release -Denable_tests=disabled $setup_cross \
	-Dc_args="$bits" -Dc_link_args="$bits" \
	${san_mode:+-Db_sanitize=$san_mode -Db_lundef=false} \
	> "$base_dir/meson.log" 2>&1; then
	echo "json-arena-pages: base generator did not configure" >&2
	tail -n 40 "$base_dir/meson.log" >&2
	exit 1
fi
if ! ninja -C "$base_dir/build" capnpc-c > "$base_dir/ninja.log" 2>&1; then
	echo "json-arena-pages: base generator did not build" >&2
	tail -n 40 "$base_dir/ninja.log" >&2
	exit 1
fi
base_plugin=$base_dir/build/capnpc-c
if [ ! -x "$base_plugin" ]; then
	echo "json-arena-pages: base generator did not build" >&2
	tail -n 40 "$base_dir/ninja.log" >&2
	exit 1
fi
if nm "$base_plugin" 2>/dev/null | grep -q ' json_dup_walk$'; then
	echo "json-arena-pages: base generator contains the repeated-key walk" >&2
	exit 1
fi

tip_class=$(elf_field "$plugin" Class)
tip_mach=$(elf_field "$plugin" Machine)
base_class=$(elf_field "$base_plugin" Class)
base_mach=$(elf_field "$base_plugin" Machine)
if [ "$tip_class" != "$base_class" ] || [ "$tip_mach" != "$base_mach" ]; then
	echo "json-arena-pages: base guard skipped: base is $base_class $base_mach, generator is $tip_class $tip_mach" >&2
	exit 77
fi

tip_node=$(node_bytes "$root")
base_node=$(node_bytes "$base_dir/src")
node_growth=$((tip_node - base_node))
if [ "$node_growth" -lt 0 ]; then
	echo "json-arena-pages: struct node shrank from $base_node to $tip_node" >&2
	exit 1
fi
ctrl_ceiling=$((node_growth * parsed_nodes + slack))

run_gen "$base_plugin" "$work/chain.req" base-chain
run_gen "$base_plugin" "$work/control.req" base-control

# A base report with no hooked calls is not a baseline.
# One rerun covers a preload that missed the first process.
base_calls_ok() {
	bc_chain=$(field_of "$work/rep-base-chain" calls)
	bc_ctrl=$(field_of "$work/rep-base-control" calls)
	[ -n "$bc_chain" ] && [ -n "$bc_ctrl" ] \
		&& [ "$bc_chain" -ge "$min_calls" ] \
		&& [ "$bc_ctrl" -ge "$min_calls" ]
}
if ! base_calls_ok; then
	run_gen "$base_plugin" "$work/chain.req" base-chain
	run_gen "$base_plugin" "$work/control.req" base-control
fi
if ! base_calls_ok; then
	echo "json-arena-pages: base accounting saw ${bc_chain:-0} chain calls and ${bc_ctrl:-0} control calls" >&2
	exit 1
fi

tip_chain_peak=$(field_of "$work/rep-tip-chain" peak)
tip_chain_net=$(field_of "$work/rep-tip-chain" net)
tip_ctrl_peak=$(field_of "$work/rep-tip-control" peak)
tip_ctrl_net=$(field_of "$work/rep-tip-control" net)
base_chain_peak=$(field_of "$work/rep-base-chain" peak)
base_chain_net=$(field_of "$work/rep-base-chain" net)
base_ctrl_peak=$(field_of "$work/rep-base-control" peak)
base_ctrl_net=$(field_of "$work/rep-base-control" net)
for ho in \
	"$(field_of "$work/rep-base-chain" heap_overflow)" \
	"$(field_of "$work/rep-base-control" heap_overflow)"
do
	if [ "$ho" != 0 ]; then
		heap_overflow=1
	fi
done

excess_peak=$(( (tip_chain_peak - base_chain_peak) - (tip_ctrl_peak - base_ctrl_peak) ))
excess_net=$(( (tip_chain_net - base_chain_net) - (tip_ctrl_net - base_ctrl_net) ))
ctrl_peak=$((tip_ctrl_peak - base_ctrl_peak))
ctrl_net=$((tip_ctrl_net - base_ctrl_net))
raw_net=$((tip_chain_net - tip_ctrl_net))
base_raw_net=$((base_chain_net - base_ctrl_net))

bad=0
why=""
if [ "$heap_overflow" -ne 0 ]; then
	bad=1
	add_why "overflow"
fi
if [ "$excess_peak" -gt "$peak_ceiling" ]; then
	bad=1
	add_why "excess peak $excess_peak ceiling $peak_ceiling"
fi
if [ "$excess_net" -gt "$net_ceiling" ]; then
	bad=1
	add_why "excess net $excess_net ceiling $net_ceiling"
fi
if [ "$ctrl_peak" -gt "$ctrl_ceiling" ] || [ "$ctrl_net" -gt "$ctrl_ceiling" ]; then
	bad=1
	add_why "control peak $ctrl_peak net $ctrl_net ceiling $ctrl_ceiling"
fi
line="pages $pages live $live fills $fills calls $tip_calls excess_peak $excess_peak excess_net $excess_net ctrl_peak $ctrl_peak ctrl_net $ctrl_net ctrl_ceiling $ctrl_ceiling growth $node_growth raw_net $raw_net base_raw_net $base_raw_net base_calls $bc_chain base_ctrl_calls $bc_ctrl two $two_at formula $formula_at third $third_at"
if [ "$bad" -ne 0 ]; then
	echo "json-arena-pages: $line" >&2
	echo "json-arena-pages: $why" >&2
	exit 1
fi

echo "json-arena-pages ok: $line"
