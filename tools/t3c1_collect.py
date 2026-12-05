#!/usr/bin/env python3
"""Run mate --check-dfg-types=log on every PASS test and aggregate dfg_operand_check.log
(operand-contract offenders) into build/t3c1/summary.txt.  Offenders are keyed by the first
pass at which (test, module, node_id, op, rule, loc) appears."""
import shutil, sys
from collections import Counter, defaultdict
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parent))
import dfg_diff as dd

env, ROOT = dd.env, dd.ROOT
OUT = ROOT / "build" / "t3c1"
MATE = str(ROOT / "build" / "dev" / "mate")


def run_one(test):
    args = [a for a in dd.mate_args(test) if a != "--dump-passes"] + ["--check-dfg-types=log"]
    d = OUT / "runs" / test
    shutil.rmtree(d, ignore_errors=True)
    d.mkdir(parents=True)
    rc, out = env.run([MATE] + args, d, 900)
    logs = list(d.glob("debug_output/*/dfg_operand_check.log"))
    if rc != 0 or not logs:
        return test, None, f"rc={rc} {out.strip().splitlines()[-1] if out.strip() else ''}"
    text = logs[0].read_text()
    # Node-type shape findings (T3c.7b: node types must be unsigned width-only) join the offenders.
    for tl in d.glob("debug_output/*/dfg_type_check.log"):
        for ln in tl.read_text().splitlines():
            f = ln.split("\t")
            if len(f) >= 7 and f[4] == "shape":
                text += "\t".join([f[0], "-", f[1], "node_type_shape", f[6], f[2], f[3]]) + "\n"
    shutil.rmtree(d, ignore_errors=True)
    return test, text, ""


def main():
    tests = dd.all_pass()
    with ThreadPoolExecutor(8) as ex:
        results = list(ex.map(run_one, tests))
    fails = [(t, m) for t, l, m in results if l is None]
    first = Counter(); per_pass_rule = Counter(); locs = defaultdict(Counter)
    widths = defaultdict(Counter); per_test = Counter(); total = 0
    for t, log, _ in results:
        if log is None:
            continue
        seen = set()
        for ln in log.splitlines():
            if ln.startswith("#"):
                continue
            p, mod, op, rule, w, nid, loc = ln.split("\t")
            total += 1
            k = (t, mod, nid, op, rule, loc)
            if k in seen:
                continue
            seen.add(k)
            cls = (p, op, rule)
            first[cls] += 1
            locs[cls][loc] += 1
            widths[cls][w] += 1
            per_test[t] += 1
    L = [f"tests: {len(tests)}, mate failures: {len(fails)}, offender records (all passes): {total}, "
         f"distinct offenders: {sum(first.values())}"]
    for t, m in fails:
        L.append(f"  FAIL {t}: {m}")
    L.append("\n== classes by (first pass, op, rule): count ==")
    for cls, n in first.most_common():
        L.append(f"{n:7d}  {cls[0]} {cls[1]} {cls[2]}")
        L.append("         widths: " + "; ".join(f"{w} x{c}" for w, c in widths[cls].most_common(4)))
        L.append("         locs: " + "; ".join(f"{l} x{c}" for l, c in locs[cls].most_common(3)))
    L.append("\n== by (op, rule) ==")
    agg = Counter()
    for (p, op, rule), n in first.items():
        agg[(op, rule)] += n
    for k, n in agg.most_common():
        L.append(f"{n:7d}  {k[0]} {k[1]}")
    L.append("\n== by first pass ==")
    pp = Counter()
    for (p, op, rule), n in first.items():
        pp[p] += n
    for k, n in sorted(pp.items()):
        L.append(f"{n:7d}  {k}")
    L.append("\n== per test (top 25) ==")
    for k, n in per_test.most_common(25):
        L.append(f"{n:7d}  {k}")
    OUT.mkdir(parents=True, exist_ok=True)
    (OUT / "summary.txt").write_text("\n".join(L) + "\n")
    print("\n".join(L[:3]))


main()
