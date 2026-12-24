#!/usr/bin/env python3
"""Per-pass DFG diff between two mate binaries on regression tests.

  tools/dfg_diff.py --a BIN_A --b BIN_B (--tests t1,t2 | --all-pass) [--jobs 8]

For each test, takes the frontend mate command from the test's own Makefile (`make -n` of the IR
rule, rtl/generated/<t>.mateir.json, in tests/<t>/work/verilator, so source list, --top, --domains
and any FRONTEND_ARGS follow the Makefile; the DPI codegen step runs from the IR and is not
involved), drops --emit-ir, adds --dump-passes, and runs it with each binary in its own
cwd under build/dfg_diff/<test>/{a,b}/ (debug_output/<top>/NN_<pass>.json is written there).
Then compares the per-pass JSON (and *.txt snapshots) and mateir.json (mate_version blanked) after normalizing pointer-like names
(`$anon_enum_<hex>`, 0x<hex> addresses) so allocation order does not show up as a diff.
Pre-Step-SM MUX dumps (`mux_selector_values`, roles `data[<code>]`) are rewritten to the sparse
form (`mux_arms`, one exact key per arm, no default, roles `arm[i]`) so old and new binaries compare.

Per test prints IDENTICAL, or DIFF <pass>: op-count deltas, node-count change, first differing
node (A vs B). A mate failure on either side prints MATE_FAIL <side> <first error line>.
Exit status 1 if any test differs or fails. --all-pass = every PASS line of
tests/regression_tests.txt. --keep leaves build/dfg_diff/ in place (default: removed on exit).
Runs from the host (re-executes itself in docker).
"""
import argparse
import json
import re
import shlex
import shutil
import sys
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import _mate_env as env  # noqa: E402

env.ensure_docker(__file__)

ROOT = env.ROOT
OUT = ROOT / "build" / "dfg_diff"
DROP_FLAG = {"--dpi-lib", "--dpi-no-observables"}
DROP_VAL = {"--emit-ir", "--output-dir", "--module-name", "--function-prefix", "--dpi-out-lib",
            "--dpi-include-dirs", "--dpi-link-libs", "--dpi-cxx-flags"}
# Artifacts that older binaries (before the MateIR file replaced them) wrote and current ones do
# not. They are ignored when only one side has them, so a ref build from before their removal
# can still be compared.
REMOVED_ARTIFACTS = ("hierarchy.json", "lang_metadata.json")
REMOVED_SUFFIX = "_dfg.json"  # the final <top>_dfg.json of --dump-passes
PTR = [(re.compile(r"\$anon_enum_[0-9a-fA-FxX]+"), "$anon_enum_N"),
       (re.compile(r"0x[0-9a-fA-F]{6,}"), "0xPTR")]


def normalize(text):
    for pat, rep in PTR:
        text = pat.sub(rep, text)
    return text


DATA_ROLE = re.compile(r"data\[-?\d+\]")


def _legacy_mux(obj):
    """Rewrite a pre-Step-SM MUX node (`mux_selector_values`, roles `data[<code>]`) into the
    sparse form (`mux_arms` with one exact "'h<code>" key per arm, no default, roles `arm[i]`)."""
    if isinstance(obj, list):
        for x in obj:
            _legacy_mux(x)
    elif isinstance(obj, dict):
        if obj.get("op") == "MUX" and "mux_selector_values" in obj:
            values = obj.pop("mux_selector_values")
            obj["mux_arms"] = [[f"'h{v:x}"] for v in values]
            obj["mux_has_default"] = False
            arm = 0
            for ref in obj.get("inputs", []):
                if isinstance(ref, dict) and DATA_ROLE.fullmatch(str(ref.get("role", ""))):
                    ref["role"] = f"arm[{arm}]"
                    arm += 1
        for v in obj.values():
            _legacy_mux(v)


WIDTH_ONLY_TYPES = False


def _width_only_types(obj):
    """Reduce every node type to {"width": N}: dumps from before T3c.7b carry sign/dims/kind,
    later ones only the width, so this makes the two compare on structure alone."""
    if isinstance(obj, dict) and isinstance(obj.get("nodes"), list):
        for n in obj["nodes"]:
            if isinstance(n, dict) and isinstance(n.get("type"), dict) and "width" in n["type"]:
                n["type"] = {"width": n["type"]["width"]}


def normalize_json(text):
    """Pointer-normalized JSON with legacy MUX payloads converted, in one canonical layout so
    both binaries' dumps compare as text."""
    text = normalize(text)
    try:
        obj = json.loads(text)
    except json.JSONDecodeError:
        return text
    _legacy_mux(obj)
    if WIDTH_ONLY_TYPES:
        _width_only_types(obj)
    return json.dumps(obj, indent=1, sort_keys=True)


def mate_args(test):
    """Absolute-path mate argument list (without the binary) for `test`, from its Makefile."""
    vdir = ROOT / "tests" / test / "work" / "verilator"
    if not vdir.is_dir():
        sys.exit(f"dfg_diff: no such test dir {vdir}")
    rc, out = env.run(["make", "-n", "-B", "-C", str(vdir), "DPI=1", "GENERATE_TB=0",
                       "DPI_BUILD_TARGET=noop", f"PROJECT_ROOT={ROOT}", f"../../rtl/generated/{test}.mateir.json"],
                      ROOT, 60)
    if rc != 0:
        sys.exit(f"dfg_diff: `make -n` failed for {test}:\n{out[-500:]}")
    text = out.replace("\\\n", " ")
    line = next((l for l in text.splitlines() if "--emit-ir" in l and "mate" in l), None)
    if line is None:
        sys.exit(f"dfg_diff: no mate --emit-ir (frontend) command in `make -n` output for {test}")
    toks = shlex.split(line)[1:]  # drop the binary
    args, i = [], 0
    while i < len(toks):
        t = toks[i]
        if t in DROP_FLAG:
            i += 1
        elif t in DROP_VAL:
            i += 2
        else:
            p = vdir / t
            args.append(str(p.resolve()) if not t.startswith("-") and p.exists() else t)
            i += 1
    return args + ["--dump-passes"]


def dump(test, side, binary, args):
    d = OUT / test / side
    shutil.rmtree(d, ignore_errors=True)
    d.mkdir(parents=True)
    rc, out = env.run([binary] + args, d, 600)
    if rc != 0:
        err = next((l for l in out.splitlines() if re.search(r"error|ERROR|rror", l)), out.strip().splitlines()[-1:] or ["?"])
        return None, (err if isinstance(err, str) else err[0]).strip()[:200]
    dbg = d / "debug_output"
    tops = [p for p in dbg.iterdir() if p.is_dir()] if dbg.is_dir() else []
    if len(tops) != 1:
        return None, f"expected one debug_output/<top>/ dir, found {[p.name for p in tops]}"
    return tops[0], None


def node_key(n):
    return json.dumps(n, sort_keys=True)


def summarize(name, ta, tb):
    """Short description of how two normalized JSON texts of one pass differ."""
    try:
        ja, jb = json.loads(ta), json.loads(tb)
    except json.JSONDecodeError:
        return f"{name}: text differs (not JSON)"
    na = ja.get("nodes") if isinstance(ja, dict) else None
    nb = jb.get("nodes") if isinstance(jb, dict) else None
    if na is None or nb is None:
        return f"{name}: non-node JSON differs"
    ca, cb = Counter(n.get("op") for n in na), Counter(n.get("op") for n in nb)
    deltas = [f"{op} {ca[op]}->{cb[op]}" for op in sorted(set(ca) | set(cb), key=str) if ca[op] != cb[op]]
    s = f"{name}: nodes {len(na)}->{len(nb)}"
    if deltas:
        s += "; ops: " + ", ".join(deltas[:8]) + (" ..." if len(deltas) > 8 else "")
    for i, (x, y) in enumerate(zip(na, nb)):
        if node_key(x) != node_key(y):
            keys = [k for k in sorted(set(x) | set(y)) if x.get(k) != y.get(k)]
            s += f"\n      first differing node #{i}: id={x.get('id')} op={x.get('op')} name={x.get('name')} loc={x.get('loc')}"
            for k in keys:
                s += f"\n        {k}: A={json.dumps(x.get(k))[:240]}\n        {' ' * len(k)}  B={json.dumps(y.get(k))[:240]}"
            return s
    if len(na) != len(nb):
        extra = (na if len(na) > len(nb) else nb)[min(len(na), len(nb))]
        s += f"\n      first extra node ({'A' if len(na) > len(nb) else 'B'}): {json.dumps(extra)[:300]}"
    return s


def is_removed_artifact(name):
    return name in REMOVED_ARTIFACTS or name.endswith(REMOVED_SUFFIX)


def blank_mate_version(text):
    """mateir.json carries the binary's build id; two binaries always differ there."""
    return re.sub(r'"mate_version":"[^"]*"', '"mate_version":"-"', text)


def has_flop_declarations(text):
    return "flop_declarations" in json.loads(text)["top"]


def strip_additive_ir_keys(text):
    """Drop the keys added without touching any DFG (flop declarations, interface array_dims).
    Only for comparing against an older binary, whose mateir.json lacks them."""
    def walk(m):
        m.pop("flop_declarations", None)
        for f in m["flops"]:
            f.pop("declaration", None)
        for s in m["submodules"]:
            walk(s)
    doc = json.loads(text)
    walk(doc["top"])
    for r in doc["lang_metadata"]["records"]:
        r["attrs"].pop("array_dims", None)
    return json.dumps(doc, separators=(",", ":"))


def compare(da, db, skip_mateir=False):
    fa = {p.name: p for p in da.iterdir() if p.suffix in (".json", ".txt")}
    fb = {p.name: p for p in db.iterdir() if p.suffix in (".json", ".txt")}
    for fs in (fa, fb):
        for name in [n for n in fs if is_removed_artifact(n)]:
            del fs[name]
    if set(fa) != set(fb):
        return f"file set differs: only A {sorted(set(fa) - set(fb))}, only B {sorted(set(fb) - set(fa))}"
    for name in sorted(fa):  # NN_ prefixes sort in pass order; mateir.json after
        norm = normalize_json if name.endswith(".json") else normalize
        ta, tb = fa[name].read_text(), fb[name].read_text()
        if name == "mateir.json":
            if skip_mateir:
                continue
            ta, tb = blank_mate_version(ta), blank_mate_version(tb)
            if has_flop_declarations(ta) != has_flop_declarations(tb):
                ta, tb = strip_additive_ir_keys(ta), strip_additive_ir_keys(tb)
            ta, tb = normalize(ta), normalize(tb)
            if ta != tb:
                return "mateir.json differs"
            continue
        ta, tb = norm(ta), norm(tb)
        if ta != tb:
            return summarize(name, ta, tb) if name.endswith(".json") else f"{name}: text differs"
    return None


def one(test, a, b, skip_mateir=False):
    args = mate_args(test)
    da, ea = dump(test, "a", a, args)
    db, eb = dump(test, "b", b, args)
    if ea or eb:
        return test, "MATE_FAIL", "; ".join(f"{s} {e}" for s, e in (("A", ea), ("B", eb)) if e)
    d = compare(da, db, skip_mateir)
    return test, ("IDENTICAL" if d is None else "DIFF"), d or ""


def all_pass():
    tests = []
    for ln in (ROOT / "tests" / "regression_tests.txt").read_text().splitlines():
        ln = ln.split("#")[0].split()
        if len(ln) >= 2 and ln[1] == "PASS":
            tests.append(ln[0])
    if not tests:
        sys.exit("dfg_diff: no PASS tests found in tests/regression_tests.txt")
    return tests


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter, epilog=__doc__)
    ap.add_argument("--a", required=True, help="mate binary A (e.g. build/ref/<rev>/mate)")
    ap.add_argument("--b", required=True, help="mate binary B")
    g = ap.add_mutually_exclusive_group(required=True)
    g.add_argument("--tests", help="comma-separated test names")
    g.add_argument("--all-pass", action="store_true")
    ap.add_argument("--jobs", type=int, default=8)
    ap.add_argument("--keep", action="store_true")
    ap.add_argument("--skip-mateir", action="store_true",
                    help="compare pass artifacts across MateIR format versions")
    ap.add_argument("--width-only-types", action="store_true",
                    help="compare node types by width only (binary A predates width-only node types)")
    a = ap.parse_args()
    global WIDTH_ONLY_TYPES
    WIDTH_ONLY_TYPES = a.width_only_types
    for p in (a.a, a.b):
        if not Path(p).is_file():
            sys.exit(f"dfg_diff: binary not found: {p}")
    A, B = str(Path(a.a).resolve()), str(Path(a.b).resolve())
    tests = all_pass() if a.all_pass else [t for t in a.tests.split(",") if t]
    OUT.mkdir(parents=True, exist_ok=True)
    try:
        with ThreadPoolExecutor(a.jobs) as ex:
            results = list(ex.map(lambda t: one(t, A, B, a.skip_mateir), tests))
    finally:
        if not a.keep:
            shutil.rmtree(OUT, ignore_errors=True)
    for t, st, msg in results:
        print(f"{t}: {st}" + (f"\n    {msg}" if msg else ""))
    n = Counter(st for _, st, _ in results)
    print(f"\nsummary: {len(results)} tests: {n['IDENTICAL']} IDENTICAL, {n['DIFF']} DIFF, {n['MATE_FAIL']} MATE_FAIL")
    if n["DIFF"] or n["MATE_FAIL"]:
        sys.exit(1)


if __name__ == "__main__":
    main()
