#!/bin/sh
# Instruction counts for one clear, tip against develop.
# scripts/callgrind-rows.sh [TIPSRC] BASESRC
#
# Builds each side with -DGRIND under gcc and clang, then runs
# valgrind --tool=callgrind --dump-instr=yes once per row.
# Prints Ir for both sides. Writes one .ann file per run.
#
# Divisors are the pointer-bearing objects the row builds.
# struct8 is the chain depth, 1000.
# twop-10000 is tw_n, 10000.
# fan5-64 is 1 + 64 * 4 hashed frames, 257.
# fanm5-100 is 1 + 100 * 4 hashed frames, 401.
# wide3-40 is the wide struct plus 40 mids, 41.
# stride-16 is 16 groups of 3 pointer objects plus 2, 50.
set -eu
root=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
tip=${1:-$root}
base=${2:?develop source}
out=${CALLGRIND_OUT:-$root/callgrind-out}
rows=${CALLGRIND_ROWS:-"struct8 twop-10000 fan5-64 fanm5-100 wide3-40 stride-16"}
ccs=${CALLGRIND_CC:-"gcc clang"}

mkdir -p "$out"
cflags='-std=c11 -O2 -DNDEBUG -DGRIND -g -gdwarf-4 -fno-pie -no-pie -fvisibility=hidden -DCAPNP_C_BUILDING -pthread -Wno-unused-function'

build_one() {
	cc=$1
	src=$2
	bin=$3
	(
		cd "$src"
		# shellcheck disable=SC2086
		"$cc" $cflags -Ilib -o "$bin" \
			"$tip/scripts/zero-clear-bench.c" \
			lib/capn.c \
			lib/capn-malloc.c \
			lib/capn-stream.c \
			-ldl
	)
}

for cc in $ccs; do
	build_one "$cc" "$tip" "$out/$cc-tip"
	build_one "$cc" "$base" "$out/$cc-dev"
	echo "built $cc tip=$tip base=$base"
done

divisor() {
	case $1 in
	struct8) echo 1000 ;;
	twop-10000) echo 10000 ;;
	twop-100000) echo 100000 ;;
	fan5-64) echo 257 ;;
	fanm5-100) echo 401 ;;
	wide3-40) echo 41 ;;
	stride-16) echo 50 ;;
	*) echo 1 ;;
	esac
}

for cc in $ccs; do
	for side in tip dev; do
		for row in $rows; do
			raw="$out/$cc/$side/$row.cg"
			ann="$out/$cc/$side/$row.ann"
			src=$tip
			if [ "$side" = dev ]; then
				src=$base
			fi
			mkdir -p "$out/$cc/$side"
			stack=16777216
			if [ "$row" = "twop-100000" ]; then
				ulimit -s unlimited
				stack=268435456
			fi
			BENCH_ONLY=$row valgrind \
				--tool=callgrind \
				--instr-atstart=no \
				--dump-instr=yes \
				--main-stacksize="$stack" \
				--callgrind-out-file="$raw" \
				"$out/$cc-$side" > "$out/$cc/$side/$row.run" 2>"$out/$cc/$side/$row.vg"
			part=$(python3 - "$raw" <<'PY'
import glob, sys
base = sys.argv[1]
best, bestn = base, -1
for p in glob.glob(base + "*"):
    tot = -1
    for line in open(p, errors="replace"):
        if line.startswith("totals:"):
            tot = int(line.split()[1])
            break
    if tot > bestn:
        best, bestn = p, tot
print(best)
PY
)
			(
				cd "$src"
				callgrind_annotate --auto=yes --inclusive=no \
					"$part" lib/capn.c > "$ann"
			)
			python3 - "$part" "$ann" "$cc" "$side" "$row" "$(divisor "$row")" <<'PY'
import re, sys
raw, ann, cc, side, row, nodes = sys.argv[1:]
nodes = int(nodes)
total = None
for line in open(raw, errors="replace"):
    if line.startswith("totals:"):
        total = int(line.split()[1])
        break
fns = []
in_fn = False
for line in open(ann, errors="replace"):
    if line.startswith("Ir ") and "file:function" in line:
        in_fn = True
        continue
    if not in_fn:
        continue
    if line.startswith("-- "):
        break
    m = re.match(r"\s*([0-9,]+)\s+\([^)]*\)\s+(\S+)", line)
    if not m:
        continue
    ir = int(m.group(1).replace(",", ""))
    name = m.group(2).split(":")[-1]
    name = re.sub(r"\.(isra|constprop|part)\.\d+$", "", name)
    fns.append((ir, name))

def bucket(name):
    base = name.split("[")[0]
    if base in ("zput", "zplace", "zgrow", "zreinsert"):
        return "insert"
    if base == "zpop":
        return "pop"
    if base in ("zpush", "zpush_grow", "znewchunk"):
        return "push"
    if base in (
        "zclear_word", "zrun", "zarm", "zstruct_finish", "zfit",
        "zzero", "znear", "zcomp_body", "zpad_ok", "zseg_ok",
        "zhome", "zmul",
    ):
        return "walk"
    if re.search(r"malloc|calloc|free", base):
        return "alloc"
    return ""

src_ir = {}
src_incl = {}
cur = None
for line in open(ann, errors="replace"):
    m = re.search(r"static (?:int|void|struct \w+ \*) (\w+)\(", line)
    if m and "=>" not in line:
        cur = m.group(1)
        src_ir.setdefault(cur, 0)
        src_incl.setdefault(cur, 0)
        continue
    if cur and line.startswith("static "):
        cur = None
        continue
    if not cur:
        continue
    m = re.match(r"\s*([0-9,]+)\s", line)
    if not m:
        continue
    ir = int(m.group(1).replace(",", ""))
    if "=>" in line:
        if cur == "zreinsert" and "zplace" in line:
            src_incl[cur] = src_incl.get(cur, 0) + ir
        continue
    src_ir[cur] = src_ir.get(cur, 0) + ir
    src_incl[cur] = src_incl.get(cur, 0) + ir

def region(start_pat, end_pat):
    total = 0
    on = False
    found = False
    for line in open(ann, errors="replace"):
        if (not on) and start_pat in line and "=>" not in line:
            on = True
            found = True
            continue
        if on and end_pat in line:
            break
        if not on:
            continue
        m = re.match(r"\s*([0-9,]+)\s", line)
        if m:
            total += int(m.group(1).replace(",", ""))
    return total, found

groups = {"insert": 0, "pop": 0, "push": 0, "walk": 0, "alloc": 0}
seen = {k: [] for k in groups}
for ir, name in fns:
    b = bucket(name)
    if not b:
        continue
    groups[b] += ir
    seen[b].append("%s=%d" % (name, ir))
push_ir, push_found = region(
    "One push writes the frame.", "The push ends here.")
pop_ir, pop_found = region(
    "One pop clears the slot", "The pop ends here.")
if push_found:
    groups["push"] = push_ir
if pop_found:
    groups["pop"] = pop_ir

# Call counts from the raw profile. positions may be instr+line.
cur = None
callee = None
ccalls = {}
mcalls = {}
named = {}

def cname(spec):
    m = re.match(r"\((\d+)\)\s*(.*)$", spec)
    if not m:
        return spec
    slot, name = m.group(1), m.group(2).strip()
    if name:
        named[slot] = name
        return name
    return named.get(slot, spec)

for line in open(raw, errors="replace"):
    line = line.strip()
    if line.startswith("fn="):
        cur = cname(line.split("=", 1)[1])
        callee = None
    elif line.startswith("cfn="):
        callee = cname(line.split("=", 1)[1])
    elif line.startswith("calls=") and callee:
        n = int(line.split()[0].split("=", 1)[1])
        ccalls[callee] = ccalls.get(callee, 0) + n
        if "memset" in callee:
            mcalls[cur or "?"] = mcalls.get(cur or "?", 0) + n
        callee = None

def per(ir):
    if not nodes:
        return 0
    return ir // nodes

print(
    "ROW %s %s %s total %s per %s divisor %d insert %s pop %s push %s walk %s alloc %s"
    % (
        cc, side, row,
        total if total is not None else -1,
        per(total or 0), nodes,
        groups["insert"], groups["pop"], groups["push"],
        groups["walk"], groups["alloc"],
    )
)
print(
    "PARTS %s %s %s %s"
    % (cc, side, row, " ".join("%s:%s" % (k, ",".join(seen[k])) for k in groups))
)
grow = sum(v for k, v in ccalls.items() if k.endswith("zgrow") or " zgrow" in k or k == "zgrow")
calloc_n = sum(v for k, v in ccalls.items() if "calloc" in k)
want = (
    "zclear_word", "zrun", "zput", "zplace", "zgrow", "zreinsert",
    "zpush", "zpop", "zreserve", "zrelease", "zzero",
)
print(
    "SRC %s %s %s %s"
    % (
        cc, side, row,
        " ".join("%s=%d" % (n, src_ir.get(n, 0)) for n in want),
    )
)
print(
    "CALLS %s %s %s zgrow %d calloc %d memset %s"
    % (
        cc, side, row, grow, calloc_n,
        ",".join("%s=%d" % (k, mcalls[k]) for k in sorted(mcalls)),
    )
)
zri = src_incl.get("zreinsert", src_ir.get("zreinsert", 0))
print(
    "INCL %s %s %s zreinsert %d per %d push %d pop %d push_found %d pop_found %d"
    % (cc, side, row, zri, per(zri), push_ir, pop_ir, int(push_found), int(pop_found))
)
PY
		done
	done
done
