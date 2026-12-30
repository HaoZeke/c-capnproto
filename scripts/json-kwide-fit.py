#!/usr/bin/env python3
"""Split the tip/develop instruction gap of a joined chain by function.

Usage:
  json-kwide-fit.py [--repeat DEPTH TIP-R2.cg DEV-R2.cg]... \
      DEPTH TIP.cg DEV.cg [DEPTH TIP.cg DEV.cg ...]

Each profile was collected with --collect-atstart=no,
--toggle-collect=capn_dyn_to_json, --dump-instr=no and
--collect-jumps=no. The summary line is the inclusive count inside
capn_dyn_to_json. calls= lines are the call counts. The gap is tip
minus develop.

The split is the inclusive cost of the functions the shared table
still emits on this build: oa_eq_key, oa_enter, oa_grow, and
key_note. The cycle walk is the heap path set in the encoder
file. The first struct stays one pointer on the encode state. A
second struct allocates the set. The set doubles from cap 8.
path_step and oa_enter call oa_probe. That is the one probe
loop. This clang build emits an oa_probe fn record. The record
is not a bucket. oa_seat and oa_del are inlined on this clang
build, so they are not buckets. A bucket with
no fn= record on the tip fails the run. rest is the gap minus the oa_grow
inclusive cost. The other rows are the functions inside that
remainder; they nest, so they are not added to rest.

(a) The step slope is the change in the raw gap per added depth.
    Nothing is subtracted. Spread is the rms of the step slopes
    around their mean. Growth is the least-squares rise of that
    slope from the first step's midpoint to the last. (a) fails
    when that growth is positive and greater than the spread.
    A negative growth does not fail (a). A term that still
    grows is printed with its Ir at each call site.
    The script runs a synthetic self-test before the profiles.
    A depth-squared series must fail (a). A series whose per-level
    cost rises in a straight line must fail (a). A flat per-level
    series must pass (a). The self-test fails if a term is subtracted.
(b) constant(d) = oa_grow inclusive / oa_enter calls.
    oa_grow seats the old arrays into the new ones. oa_enter calls
    are the entries inserted. The constant's least-squares slope
    against depth must be <= 0.
(c) oa_eq_key calls / oa_enter calls at each depth.
    The least-squares slope of that ratio against depth must be <= 0.
"""
import re
import sys


BUCKETS = (
    "oa_eq_key",
    "oa_enter",
    "oa_grow",
    "key_note",
)

# The ancestor functions are reported. Their cost stays in the gap.
ANCESTOR = (
    "capn_json_cycle",
    "capn_json_struct",
    "json_fields_at",
)

# The fit subtracts nothing.
SUBTRACT = ()


def base_name(name):
    cut = name.find("'")
    if cut >= 0:
        return name[:cut]
    return name


def parse_profile(path):
    names = {}
    self_c = {}
    out_c = {}
    calls = {}
    current = None
    callee = None
    pending = False
    pending_n = 0
    summary = None
    edges = {}
    with open(path, "r", encoding="ascii", errors="replace") as fh:
        for line in fh:
            line = line.rstrip("\n")
            if line.startswith("summary:") or line.startswith("totals:"):
                summary = int(line.split()[1])
                continue
            matched = re.match(r"fn=\((\d+)\)(?:\s+(.*))?$", line)
            if matched:
                current = int(matched.group(1))
                if matched.group(2) and matched.group(2).strip():
                    names[current] = matched.group(2).strip()
                pending = False
                continue
            matched = re.match(r"cfn=\((\d+)\)(?:\s+(.*))?$", line)
            if matched:
                callee = int(matched.group(1))
                if matched.group(2) and matched.group(2).strip():
                    names[callee] = matched.group(2).strip()
                pending = False
                continue
            matched = re.match(r"calls=(\d+)\s+", line)
            if matched and callee is not None:
                pending_n = int(matched.group(1))
                calls[callee] = calls.get(callee, 0) + pending_n
                pending = True
                continue
            if line[:1].isdigit() or (line[:1] in "+-*" and len(line) > 1):
                parts = line.split()
                if len(parts) >= 2 and current is not None:
                    ir = int(parts[1])
                    if pending:
                        # A differentiated clone sometimes records a cost
                        # larger than the whole profile. That line is not Ir.
                        if summary is None or ir <= summary:
                            out_c[current] = out_c.get(current, 0) + ir
                            caller = base_name(names.get(current, "?"))
                            called = base_name(names.get(callee, "?"))
                            prev = edges.get((caller, called), (0, 0))
                            edges[(caller, called)] = (prev[0] + ir, prev[1] + pending_n)
                        pending = False
                    else:
                        self_c[current] = self_c.get(current, 0) + ir
                continue
            pending = False
    if summary is None:
        raise SystemExit("no summary in %s" % path)
    inclusive = {}
    call_n = {}
    self_n = {}
    for ident, raw in list(names.items()):
        name = base_name(raw)
        self_n[name] = self_n.get(name, 0) + self_c.get(ident, 0)
        if "'" in raw:
            continue
        inc = self_c.get(ident, 0) + out_c.get(ident, 0)
        inclusive[name] = inclusive.get(name, 0) + inc
        call_n[name] = call_n.get(name, 0) + calls.get(ident, 0)
    # Self of a differentiated clone is real Ir. A name that appears
    # only as a clone still needs its self cost in the rising-rate table.
    for ident, cost in self_c.items():
        raw = names.get(ident, "")
        if not raw:
            continue
        name = base_name(raw)
        if name not in self_n:
            self_n[name] = cost
    return summary, inclusive, call_n, self_n, edges


def fit_slope(xs, ys):
    n = float(len(xs))
    mx = sum(xs) / n
    my = sum(ys) / n
    num = 0.0
    den = 0.0
    for x, y in zip(xs, ys):
        num += (x - mx) * (y - my)
        den += (x - mx) * (x - mx)
    if den == 0:
        return 0.0
    return num / den


def spread(count, repeat):
    base = count if count else 1
    return abs(count - repeat) / float(base)


def parse_args(argv):
    repeats = []
    prim = []
    args = argv[1:]
    i = 0
    while i < len(args):
        if args[i] == "--repeat":
            if i + 3 >= len(args):
                raise SystemExit("repeat needs DEPTH TIP-R2.cg DEV-R2.cg")
            repeats.append((int(args[i + 1]), args[i + 2], args[i + 3]))
            i += 4
            continue
        if i + 2 >= len(args):
            raise SystemExit(
                "usage: json-kwide-fit.py [--repeat DEPTH TIP-R2.cg DEV-R2.cg]... "
                "DEPTH TIP.cg DEV.cg ..."
            )
        prim.append((int(args[i]), args[i + 1], args[i + 2]))
        i += 3
    return prim, repeats


def column(inclusive, calls, name):
    return inclusive.get(name, 0), calls.get(name, 0)


def step_rates(series, depths):
    rates = []
    for i in range(len(depths) - 1):
        span = float(depths[i + 1] - depths[i])
        rates.append((series[i + 1] - series[i]) / span)
    return rates


def midpoints(depths):
    return [
        (depths[i] + depths[i + 1]) / 2.0 for i in range(len(depths) - 1)
    ]


def second_slope(series, depths):
    """Least-squares slope of the step rate against the step midpoint."""
    rates = step_rates(series, depths)
    if not rates:
        return 0.0
    return fit_slope(midpoints(depths), rates)


def passes_growth(growth, spread_v):
    """Fail only a positive rise that exceeds the spread."""
    return growth <= spread_v


def linearity(series, depths):
    """Positive growth beyond the spread fails.
    A flat series passes. Negative growth does not fail."""
    slopes = step_rates(series, depths)
    if len(slopes) < 2:
        return True, 0.0, 0.0
    mean = sum(slopes) / float(len(slopes))
    spread_v = (sum((s - mean) ** 2 for s in slopes) / float(len(slopes))) ** 0.5
    mids = midpoints(depths)
    growth = fit_slope(mids, slopes) * (mids[-1] - mids[0])
    return passes_growth(growth, spread_v), growth, spread_v


def residual_gate(gap, subtracted, depths):
    residual = [g - s for g, s in zip(gap, subtracted)]
    slopes = step_rates(residual, depths)
    mean = sum(slopes) / float(len(slopes))
    spread_v = (sum((s - mean) ** 2 for s in slopes) / float(len(slopes))) ** 0.5
    mids = midpoints(depths)
    growth = fit_slope(mids, slopes) * (mids[-1] - mids[0])
    passed = passes_growth(growth, spread_v)
    return passed, growth, spread_v, residual, slopes


def rising_per_level(depths):
    """Cumulative cost whose per-level rate rises by 500 each step."""
    gap = [0.0]
    for i in range(len(depths) - 1):
        rate = 1000.0 + 500.0 * i
        span = float(depths[i + 1] - depths[i])
        gap.append(gap[-1] + rate * span)
    return gap


def self_test():
    """Synthetic series the script checks on every run.
    A depth-squared series fails (a). A per-level series that rises
    in a straight line fails (a). A flat per-level series passes (a).
    Nothing is subtracted. A subtraction list fails the test."""
    depths = [8, 12, 16, 24, 32, 48, 64]
    zero = [0 for _ in depths]
    cases = (
        ("depth-squared", [100 * d * d for d in depths], False),
        ("rise-per-level", rising_per_level(depths), False),
        ("flat", [1000 * d for d in depths], True),
    )
    ok = True
    print("self-test")
    if SUBTRACT:
        ok = False
        print("  subtraction list %s" % ",".join(SUBTRACT))
    else:
        print("  subtraction list empty")
    for name, gap, want in cases:
        passed, growth, spread_v, _, _ = residual_gate(gap, zero, depths)
        print(
            "  %s (a) %s growth %.4f spread %.4f taken none"
            % (name, "PASS" if passed else "FAIL", growth, spread_v)
        )
        if passed != want:
            ok = False
            print("  %s EXPECT %s" % (name, "PASS" if want else "FAIL"))
    print("SELF-TEST %s" % ("PASS" if ok else "FAIL"))
    return ok


def self_series(rows, name):
    return [row["tip_self"].get(name, 0) - row["dev_self"].get(name, 0) for row in rows]


def dev_series(rows, name):
    return [row["dev_self"].get(name, 0) for row in rows]


def tip_series(rows, name):
    return [row["tip_self"].get(name, 0) for row in rows]


def print_growing_sites(rows, growing, memset_names):
    """Ir of each growing term at the call that produced it."""
    print("growing term call sites")
    if not growing:
        print("  none named")
        return
    for term in growing:
        print("term %s" % term)
        for row in rows:
            print("  depth %d" % row["depth"])
            shown = False
            for caller, called in sorted(row["tip_edges"]):
                ir, ncall = row["tip_edges"][(caller, called)]
                hit = called == term or (term == "memset" and "memset" in called)
                if not hit:
                    continue
                print("    %s ir %d calls %d" % (caller, ir, ncall))
                shown = True
            if not shown:
                print("    self %d" % row["tip_self"].get(term, 0))


def main(argv):
    self_ok = self_test()
    prim, repeats = parse_args(argv)
    if len(prim) < 4:
        raise SystemExit("need at least 4 depths")
    rows = []
    for depth, tip_path, dev_path in prim:
        tip_sum, tip_inc, tip_calls, tip_self, tip_edges = parse_profile(tip_path)
        dev_sum, dev_inc, dev_calls, dev_self, dev_edges = parse_profile(dev_path)
        rows.append(
            {
                "depth": depth,
                "tip": tip_sum,
                "dev": dev_sum,
                "gap": tip_sum - dev_sum,
                "tip_inc": tip_inc,
                "dev_inc": dev_inc,
                "tip_calls": tip_calls,
                "dev_calls": dev_calls,
                "tip_self": tip_self,
                "dev_self": dev_self,
                "tip_edges": tip_edges,
                "dev_edges": dev_edges,
            }
        )
    rows.sort(key=lambda r: r["depth"])
    print("depth      tip      dev      gap")
    for row in rows:
        print("%5d %8d %8d %8d" % (row["depth"], row["tip"], row["dev"], row["gap"]))
    for row in rows:
        gap = row["gap"]
        print("split depth %d gap %d" % (row["depth"], gap))
        missing = []
        for name in BUCKETS:
            inc = column(row["tip_inc"], row["tip_calls"], name)[0]
            inc -= column(row["dev_inc"], row["dev_calls"], name)[0]
            ncall = column(row["tip_calls"], row["tip_calls"], name)[1]
            if name not in row["tip_inc"]:
                missing.append(name)
                print("  %s absent" % name)
                continue
            print("  %s %d calls %d" % (name, inc, ncall))
        if missing:
            raise SystemExit(
                "bucket absent from tip profile: %s" % ",".join(missing)
            )
        grown = column(row["tip_inc"], row["tip_calls"], "oa_grow")[0]
        grown -= column(row["dev_inc"], row["dev_calls"], "oa_grow")[0]
        row["grown"] = grown
        row["rest"] = gap - grown
        row["inserts"] = column(row["tip_calls"], row["tip_calls"], "oa_enter")[1]
        row["eq_calls"] = column(row["tip_calls"], row["tip_calls"], "oa_eq_key")[1]
        print("  rest %d" % row["rest"])

    known = {row["depth"]: row for row in rows}
    worst_spread = None
    for depth, tip_path, dev_path in repeats:
        if depth not in known:
            raise SystemExit("repeat depth %d is outside the fit" % depth)
        row = known[depth]
        tip2, _, _, _, _ = parse_profile(tip_path)
        dev2, _, _, _, _ = parse_profile(dev_path)
        st = spread(row["tip"], tip2)
        sd = spread(row["dev"], dev2)
        print(
            "repeat depth %d tip %d r2 %d spread %.4f%% dev %d r2 %d spread %.4f%%"
            % (depth, row["tip"], tip2, 100 * st, row["dev"], dev2, 100 * sd)
        )
        pair = max(st, sd)
        worst_spread = pair if worst_spread is None else max(worst_spread, pair)
    if worst_spread is None:
        print("repeat spread unread")
        print("single-step noise unread")
        noise = None
        rep = None
    else:
        rep = worst_spread
        # One repeat of one depth is the single-step measurement.
        noise = worst_spread
        print("repeat spread %.4f%%" % (100 * rep))
        print(
            "single-step noise %.4f%% = largest |summary - repeat| / summary"
            % (100 * noise)
        )

    depths = [row["depth"] for row in rows]
    names = set()
    for row in rows:
        names |= set(row["tip_self"]) | set(row["dev_self"])
    memset_names = sorted(n for n in names if "memset" in n)
    print("memset tail")
    for name in memset_names:
        series = self_series(rows, name)
        print(
            "  %s %s"
            % (name, " ".join("%d" % v for v in series))
        )
    memset = []
    for row in rows:
        memset.append(
            sum(row["tip_self"].get(n, 0) - row["dev_self"].get(n, 0) for n in memset_names)
        )
        row["memset"] = memset[-1]
    print("memset tail gap %s" % " ".join("%d" % v for v in memset))

    print("ancestor term")
    for name in ANCESTOR:
        print(
            "  tip %s second %.4f self %s"
            % (
                name,
                second_slope(tip_series(rows, name), depths),
                " ".join("%d" % v for v in tip_series(rows, name)),
            )
        )
        present = any(name in row["dev_self"] for row in rows)
        if present:
            print(
                "  develop %s second %.4f self %s"
                % (
                    name,
                    second_slope(dev_series(rows, name), depths),
                    " ".join("%d" % v for v in dev_series(rows, name)),
                )
            )
        else:
            print("  develop %s absent second 0" % name)
    print("develop encode self, second slope")
    dev_names = set()
    for row in rows:
        dev_names |= set(row["dev_self"])
    shown_dev = 0
    for name in sorted(dev_names):
        if "json_" not in name:
            continue
        series = dev_series(rows, name)
        if max(series) < 1000:
            continue
        rates = step_rates(series, depths)
        second = fit_slope(midpoints(depths), rates)
        print(
            "  %s second %.4f rates %s"
            % (name, second, " ".join("%.1f" % r for r in rates))
        )
        shown_dev += 1
    if shown_dev == 0:
        print("  none")

    print("term linearity")
    subtracted = [0 for _ in rows]
    grown_series = [row["grown"] for row in rows]
    watched = [("memset", memset), ("oa_grow", grown_series)]
    for name in ANCESTOR:
        watched.append((name, self_series(rows, name)))
    growing = []
    for name, series in watched:
        linear, growth_t, spread_t = linearity(series, depths)
        fate = "kept"
        if not linear and growth_t > spread_t:
            growing.append(name)
        print(
            "  %s linear %d growth %.4f spread %.4f %s series %s"
            % (
                name,
                1 if linear else 0,
                growth_t,
                spread_t,
                fate,
                " ".join("%d" % v for v in series),
            )
        )
    anc_gap = self_series(rows, ANCESTOR[0])
    for name in ANCESTOR[1:]:
        anc_gap = [a + b for a, b in zip(anc_gap, self_series(rows, name))]
    print("ancestor self gap %s" % " ".join("%d" % v for v in anc_gap))
    a_ok, growth, spread_v, residual, res_slopes = residual_gate(
        [row["gap"] for row in rows], subtracted, depths
    )
    print("residual slope")
    for i, slope in enumerate(res_slopes):
        print("  %d to %d %.4f" % (depths[i], depths[i + 1], slope))
    mids = midpoints(depths)
    print("spread %.4f = rms of residual slopes around their mean" % spread_v)
    print(
        "growth %.4f = least-squares rise from midpoint %.1f to midpoint %.1f"
        % (growth, mids[0], mids[-1])
    )
    print(
        "derivation: residual = raw gap; nothing subtracted; "
        "growth %.4f; spread %.4f"
        % (growth, spread_v)
    )
    if not self_ok:
        a_ok = False
    print("(a) %s" % ("PASS" if a_ok else "FAIL"))
    if not a_ok:
        print_growing_sites(rows, growing, memset_names)

    print("(b) oa_grow / entries")
    constants = []
    b_ok = True
    for row in rows:
        inserts = row["inserts"]
        if inserts <= 0:
            print(
                "  %d grow %d inserts 0 constant unread"
                % (row["depth"], row["grown"])
            )
            b_ok = False
            constants.append(0.0)
            continue
        const = row["grown"] / float(inserts)
        constants.append(const)
        print(
            "  %d grow %d inserts %d constant %.4f"
            % (row["depth"], row["grown"], inserts, const)
        )
    depths = [row["depth"] for row in rows]
    b_slope = fit_slope(depths, constants)
    print("slope %.4f per depth" % b_slope)
    print(
        "derivation: constant = oa_grow inclusive / oa_enter calls, "
        "least-squares slope %.4f" % b_slope
    )
    if b_slope > 0:
        b_ok = False
    print("(b) %s" % ("PASS" if b_ok else "FAIL"))

    print("(c) oa_eq_key calls per insert")
    per = []
    c_ok = True
    for row in rows:
        inserts = row["inserts"]
        eqc = row["eq_calls"]
        if inserts <= 0:
            print("  %d calls %d inserts 0 per insert unread" % (row["depth"], eqc))
            c_ok = False
            per.append(0.0)
            continue
        ratio = eqc / float(inserts)
        per.append(ratio)
        print(
            "  %d calls %d inserts %d per insert %.4f"
            % (row["depth"], eqc, inserts, ratio)
        )
    c_slope = fit_slope(depths, per)
    print("slope %.4f per depth" % c_slope)
    print(
        "derivation: calls per insert = oa_eq_key calls / oa_enter calls, "
        "least-squares slope %.4f" % c_slope
    )
    if c_slope > 0:
        c_ok = False
    print("(c) %s" % ("PASS" if c_ok else "FAIL"))

    if a_ok and b_ok and c_ok:
        print("RESULT PASS")
        return 0
    print("RESULT FAIL")
    return 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
