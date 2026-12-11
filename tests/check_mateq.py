#!/usr/bin/env python3
"""mateq golden-output check.

For every case in tests/mateq/cases.json: build the case's test IR with the test's work/static
makefile (tests/common/static.mk target <top>.mateir.json; STATIC_BUILD_TARGET=noop so it does not
rebuild the compiler), run `build/<preset>/mateq <ir> <args...>` twice, require both runs to be
byte-identical (determinism) and compare against tests/mateq/golden/<case>.out.

Golden format: the first line is `exit=<code>`, the rest is the stdout of the run. stderr is not
compared. The IR identity fields that change with every source edit (ir.sha256, ir.mate_version)
are replaced by <normalized> before comparing, so goldens only change when query results change.

Usage: check_mateq.py [--build dev|sanitized] [--case NAME]... [--test TEST]... [--update]
  --case    run only the named cases (repeatable)
  --test    run only the cases over the named tests (repeatable)
  --update  rewrite the goldens from the current output instead of comparing
"""

import argparse
import json
import re
import subprocess
import sys
from pathlib import Path

TESTS_DIR = Path(__file__).resolve().parent
REPO_ROOT = TESTS_DIR.parent
CASES_FILE = TESTS_DIR / "mateq" / "cases.json"
GOLDEN_DIR = TESTS_DIR / "mateq" / "golden"

_NORMALIZE = [
    (re.compile(r'("sha256"\s*:\s*")[0-9a-fA-F]+(")'), r"\1<normalized>\2"),
    (re.compile(r'("mate_version"\s*:\s*")[^"]*(")'), r"\1<normalized>\2"),
    # --format text header line
    (re.compile(r"\bir=[0-9a-fA-F]+"), "ir=<normalized>"),
    (re.compile(r"(mate_version=)\S+"), r"\1<normalized>"),
    # DFG node ids are positions valid in one IR only; they shift whenever the compiler's passes
    # change the DFG, so goldens do not pin them (determinism still compares them raw).
    (re.compile(r'("(?:node|q|d)"\s*:\s*)\d+'), r"\g<1>0"),
    (re.compile(r"\b(node:|[qd]=)\d+"), r"\g<1>0"),
]


def _plain_run(cmd, cwd):
    return subprocess.run(cmd, cwd=cwd, capture_output=True, text=True)


def load_cases():
    cases = json.loads(CASES_FILE.read_text())
    names = [c["name"] for c in cases]
    if len(set(names)) != len(names):
        raise RuntimeError(f"duplicate case names in {CASES_FILE}")
    return cases


def case_tests(cases):
    return sorted({c["test"] for c in cases})


def build_ir(test, build, run=_plain_run):
    """Builds tests/<test>/work/static/<test>.mateir.json. Returns (ir_path, error_or_None)."""
    static_dir = TESTS_DIR / test / "work" / "static"
    ir = static_dir / f"{test}.mateir.json"
    result = run(
        ["make", "-C", str(static_dir), f"{test}.mateir.json",
         "STATIC_BUILD_TARGET=noop", f"STATIC_BUILD_PRESET={build}"],
        str(REPO_ROOT),
    )
    if result.returncode != 0 or not ir.exists():
        return None, f"{test}: IR build failed (exit {result.returncode})\n" + (
            result.stdout[-2000:] + result.stderr[-4000:])
    return ir, None


def normalize(text):
    for pat, repl in _NORMALIZE:
        text = pat.sub(repl, text)
    return text


def run_case(mateq, ir, case, run=_plain_run):
    result = run([str(mateq), str(ir), *case["args"]], str(REPO_ROOT))
    return result.returncode, result.stdout


def render(code, out):
    return f"exit={code}\n{out}"


def run_checks(build="dev", cases_filter=None, tests_filter=None, update=False, run=_plain_run):
    """Returns (ok, output)."""
    mateq = REPO_ROOT / "build" / build / "mateq"
    if not mateq.exists():
        return False, f"{mateq} does not exist (make {build})"
    cases = load_cases()
    if cases_filter:
        unknown = set(cases_filter) - {c["name"] for c in cases}
        if unknown:
            return False, f"unknown cases: {sorted(unknown)}"
        cases = [c for c in cases if c["name"] in cases_filter]
    if tests_filter:
        cases = [c for c in cases if c["test"] in tests_filter]
    if not cases:
        return False, "no mateq cases selected"
    GOLDEN_DIR.mkdir(parents=True, exist_ok=True)
    lines, ok = [], True
    irs = {}
    for test in sorted({c["test"] for c in cases}):
        ir, err = build_ir(test, build, run)
        if err:
            return False, "\n".join(lines + [err])
        irs[test] = ir
    for case in cases:
        name = case["name"]
        first = render(*run_case(mateq, irs[case["test"]], case, run))
        second = render(*run_case(mateq, irs[case["test"]], case, run))
        same = first == second
        first = normalize(first)
        golden = GOLDEN_DIR / f"{name}.out"
        if not same:  # raw outputs: includes the unnormalized node ids and the IR sha256
            ok = False
            lines.append(f"FAIL  {name}: nondeterministic (two runs differ)")
            continue
        if update:
            golden.write_text(first)
            lines.append(f"UPDATED {name} ({len(first)} bytes)")
            continue
        if not golden.exists():
            ok = False
            lines.append(f"FAIL  {name}: no golden {golden} (run with --update)")
        elif golden.read_text() != first:
            ok = False
            lines.append(f"FAIL  {name}: output differs from {golden.relative_to(REPO_ROOT)}")
            actual = GOLDEN_DIR / f"{name}.actual"
            actual.write_text(first)
            lines.append(f"      actual output kept at {actual.relative_to(REPO_ROOT)}")
        else:
            lines.append(f"PASS  {name}")
    if not update:
        stale = sorted(p.name for p in GOLDEN_DIR.glob("*.out")
                       if p.stem not in {c["name"] for c in load_cases()})
        if stale:
            ok = False
            lines.append(f"FAIL  stale goldens with no case: {stale}")
    lines.append(f"mateq check: {'PASS' if ok else 'FAIL'} ({len(cases)} cases)")
    return ok, "\n".join(lines)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawTextHelpFormatter)
    ap.add_argument("--build", choices=("dev", "sanitized"), default="dev")
    ap.add_argument("--case", action="append", dest="cases")
    ap.add_argument("--test", action="append", dest="tests")
    ap.add_argument("--update", action="store_true")
    args = ap.parse_args()
    ok, output = run_checks(args.build, args.cases, args.tests, args.update)
    print(output)
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
