#!/bin/sh
# Diamond and cycle schemas must keep base field kinds and store the
# expected json_dup. A failed schema read must exit before any
# descriptor is written.
set -eu
root=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
capnp=${1:-capnp}
plugin=${2:-"$root/build/capnpc-c"}
base=${BASE_CAPNPC:-}
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

cat > "$work/ann.capnp" << 'EOF'
@0x9a1c0e5d7b2f4481;
using C = import "/c.capnp";
$C.reflect;

struct FlattenOptions {
  prefix @0 :Text = "";
}

annotation name @0xfa5b1fd61c2e7c3d (field, enumerant, group, union) :Text;
annotation flatten @0x82d3e852af0336bf (field, group, union) :FlattenOptions;
EOF

{
	cat "$work/ann.capnp"
	echo
	echo "struct D0 { x @0 :UInt32; }"
	i=1
	while [ "$i" -le 17 ]; do
		p=$((i - 1))
		echo "struct D$i { a @0 :D$p \$flatten(); b @1 :D$p \$flatten(); }"
		i=$((i + 1))
	done
} > "$work/diamond.capnp"

{
	cat "$work/ann.capnp"
	echo
	i=0
	while [ "$i" -lt 2000 ]; do
		n=$((i + 1))
		if [ "$i" -eq 1999 ]; then
			n=0
		fi
		echo "struct S$i { a @0 :UInt32 \$name(\"\"); b @1 :UInt32 \$name(\"\"); n @2 :S$n \$flatten(); }"
		i=$((i + 1))
	done
} > "$work/chain.capnp"

# P0 repeats a key. P1 to P40 flatten their child twice under two
# prefixes, so a parent that took a repeated child's keys would hold
# 2^40 of them.
{
	cat "$work/ann.capnp"
	echo
	echo "struct P0 { x @0 :UInt32 \$name(\"k\"); y @1 :UInt32 \$name(\"k\"); }"
	i=1
	while [ "$i" -le 40 ]; do
		p=$((i - 1))
		echo "struct P$i { a @0 :P$p \$flatten(prefix = \"a\"); b @1 :P$p \$flatten(prefix = \"b\"); }"
		i=$((i + 1))
	done
} > "$work/prefixed.capnp"

kinds() {
	python3 - "$1" << 'PY'
import sys
text = open(sys.argv[1], encoding="utf-8", errors="replace").read().splitlines()
name = None
rows = []
for line in text:
    if "CAPN_DYN_" in line and "{" in line:
        kind = line.split("CAPN_DYN_", 1)[1].split(",", 1)[0].strip()
        rows.append(kind)
    heads = ("const struct capn_dyn_struct ",
             "static const struct capn_dyn_struct ")
    if line.startswith(heads):
        name = line.split("capn_dyn_struct ", 1)[1].split(" ", 1)[0]
        print(name + " " + " ".join(rows))
        rows = []
PY
}

compile_one() {
	plugin_path=$1
	src=$2
	out=$3
	start=$(date +%s.%N)
	"$capnp" compile -o "$plugin_path:$out" -I "$root/compiler" --src-prefix "$work" "$src" || {
		echo "$(basename "$src"): plugin failed" >&2
		return 1
	}
	end=$(date +%s.%N)
	python3 -c 'import sys; print("%.3f" % (float(sys.argv[2]) - float(sys.argv[1])))' "$start" "$end"
}

timed() {
	label=$1
	shift
	t=$(compile_one "$@")
	echo "$label $t"
}

cmp_kinds() {
	label=$1
	tipf=$2
	basef=$3
	kinds "$tipf" > "$work/tip.kinds"
	if [ -n "$basef" ]; then
		kinds "$basef" > "$work/base.kinds"
		if ! cmp -s "$work/tip.kinds" "$work/base.kinds"; then
			echo "$label field kinds differ from base" >&2
			diff -u "$work/base.kinds" "$work/tip.kinds" | head -40 >&2
			exit 1
		fi
	fi
	if grep -q ' VOID' "$work/tip.kinds"; then
		echo "$label emitted CAPN_DYN_VOID" >&2
		exit 1
	fi
}

mkdir -p "$work/tip" "$work/base"
timed diamond "$plugin" "$work/diamond.capnp" "$work/tip"
timed chain "$plugin" "$work/chain.capnp" "$work/tip"
timed prefixed "$plugin" "$work/prefixed.capnp" "$work/tip"
if [ -n "$base" ]; then
	timed diamond-base "$base" "$work/diamond.capnp" "$work/base"
	timed chain-base "$base" "$work/chain.capnp" "$work/base"
	cmp_kinds diamond "$work/tip/diamond.capnp.c" "$work/base/diamond.capnp.c"
	cmp_kinds chain "$work/tip/chain.capnp.c" "$work/base/chain.capnp.c"
else
	cmp_kinds diamond "$work/tip/diamond.capnp.c" ""
	cmp_kinds chain "$work/tip/chain.capnp.c" ""
fi
python3 - "$work/tip/diamond.capnp.c" "$work/tip/chain.capnp.c" << 'PY'
import sys
dia, chain = sys.argv[1:]
d = open(dia, encoding="utf-8").read()
c = open(chain, encoding="utf-8").read()
if "CAPN_DYN_VOID" in d or "CAPN_DYN_VOID" in c:
    sys.exit("void field in generated output")
if d.count("CAPN_DYN_STRUCT") < 34:
    sys.exit("diamond lost struct fields")
if c.count("CAPN_DYN_UINT32") < 4000 or c.count("CAPN_DYN_STRUCT") < 2000:
    sys.exit("chain lost field kinds")
print("kinds ok")
PY

# json_dup is the last member of each struct initializer. D0 has one
# key. D1 to D17 flatten their child twice. Each chain struct has two
# empty names. P0 to P40 all repeat a key.
python3 - "$work/tip/diamond.capnp.c" "$work/tip/chain.capnp.c" "$work/tip/prefixed.capnp.c" << 'PY'
import re
import sys
pat = re.compile(r"^const struct capn_dyn_struct (\w+)_dyn = \{.*, (\d+)\};$", re.M)
dia = dict(pat.findall(open(sys.argv[1], encoding="utf-8").read()))
chain = dict(pat.findall(open(sys.argv[2], encoding="utf-8").read()))
pre = dict(pat.findall(open(sys.argv[3], encoding="utf-8").read()))
chain.pop("FlattenOptions", None)
want = {"FlattenOptions": "0", "D0": "0"}
want.update(("D%d" % i, "1") for i in range(1, 18))
if dia != want:
    sys.exit("diamond json_dup %s" % sorted(set(dia.items()) ^ set(want.items()))[:8])
if len(chain) != 2000 or set(chain.values()) != {"1"}:
    sys.exit("chain json_dup differs on %d structs" % sum(v != "1" for v in chain.values()))
want = {"FlattenOptions": "0"}
want.update(("P%d" % i, "1") for i in range(41))
if pre != want:
    sys.exit("prefixed json_dup %s" % sorted(set(pre.items()) ^ set(want.items()))[:8])
print("json_dup ok")
PY

# One segment, zero words, then padding. The root pointer is null.
printf '\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000' > "$work/bad.bin"
set +e
"$plugin" < "$work/bad.bin" > "$work/bad.out" 2> "$work/bad.err"
rc=$?
set -e
if [ "$rc" -eq 0 ]; then
	echo "bad schema read exited 0" >&2
	exit 1
fi
if [ -s "$work/bad.out" ]; then
	echo "bad schema read wrote a descriptor" >&2
	exit 1
fi
echo "bad-read exit $rc"
