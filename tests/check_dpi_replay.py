#!/usr/bin/env python3
"""Acceptance checks of the offline reconstruction (src/replay, tools: mate-replay).

Run inside the dev container (scripts/docker-run.sh), after 'make dev', from the repo root:

  python tests/check_dpi_replay.py suite  [-j N] [--test NAME ...] [--out DIR]
      For every PASS regression case: record (+MATE_DPI_RECORD), build mate-replay ('make replay'),
      index and reconstruct a canonical VCD from MateIR, then compare against the Verilator VCD.
      Written exceptions: tests/dpi_replay_exceptions.cfg. Also runs the eval-log coverage of the _full DPI entry
      points (EVALLOG_CASES), the window-query checks and the FST checks (FST_CASES: tests/check_fst_replay.py).
  python tests/check_dpi_replay.py selftest --test NAME [--require KIND ...] [--out DIR]
      comparator self-tests on a tampered Verilator VCD (candidates chosen deterministically among the really
      compared variables; a tampering that compares clean fails the selftest): a wrong value of a toggling sync signal,
      a flop Q, an async signal, one bit inside a packed struct vector, one name of a shared-id alias group and a
      constant; a missing, an extra, a wrong-range and a never-checked variable must FAIL; a difference only inside
      the settle window must PASS (excused).
  python tests/check_dpi_replay.py window  --test NAME [--out DIR] [--interval N]
      a window starting mid-segment and crossing >= 2 keyframes equals the same window cut from a full
      single-threaded reconstruction.
  python tests/check_dpi_replay.py truncate --test NAME [--out DIR]
      a recording of a killed (kill -9) run is indexed and reconstructed up to its last complete record.
  python tests/check_dpi_replay.py perf    --test NAME [--out DIR]
      1-core and all-core reconstruction time split (index / eval / write).
  python tests/check_dpi_replay.py errors  --test NAME --other NAME [--out DIR]
      stale index, mismatched recording / model: clear errors.
  python tests/check_dpi_replay.py noobs   --test NAME [--out DIR]
      a recording of a --dpi-no-observables model is replayed by an observables-enabled model (same VCD).
"""
import argparse
import collections
import json
import os
import re
import shutil
import signal
import subprocess
import sys
import threading
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

TESTS_DIR = Path(__file__).resolve().parent
REPO_ROOT = TESTS_DIR.parent
sys.path.insert(0, str(TESTS_DIR))
import regression as R  # noqa: E402

EXCEPTIONS = TESTS_DIR / "dpi_replay_exceptions.cfg"
TIMEOUT = 3600
LOCKS = collections.defaultdict(threading.Lock)


def run(cmd, cwd=None, timeout=TIMEOUT, env=None):
    for attempt in range(40):
        try:
            p = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True, timeout=timeout, env=env)
            break
        except OSError as e:
            # ETXTBSY: another thread is still copying this executable (its write fd leaked into our fork)
            if e.errno != 26 or attempt == 39:
                raise
            time.sleep(0.1)
    return p.returncode, p.stdout + p.stderr


def work_dir(case):
    return R.TESTS_DIR / case["dir"] / "work" / "verilator"


def gen(case):
    return R.TESTS_DIR / case["dir"] / "rtl" / "generated"


def ir_file(case):
    """The MateIR the case's model was generated from (written by the build next to the model)."""
    files = sorted(gen(case).glob("*.mateir.json"))
    if len(files) != 1:
        raise RuntimeError(f"expected one IR file in {gen(case)}, found {[str(f) for f in files]}")
    return files[0]


def make_sim(case, plusargs, generate_tb=True, extra=(), *, build="dev"):
    cmd = ["make", "simulate", "DPI=1", "DPI_BUILD_TARGET=noop", f"DPI_BUILD_PRESET={build}",
           f"GENERATE_TB={1 if generate_tb else 0}", *extra]
    if plusargs.strip():
        cmd.append(f"PLUSARGS={plusargs.strip()}")
    rc, out = run(cmd, cwd=work_dir(case))
    ok = rc == 0 and "PASS: 100% match" in out and "DPI and RTL mismatched" not in out
    if ok and case.get("require") and case["require"] not in out:
        ok = False
    return ok, out


def load_exceptions():
    """name, kind, target, reason; kind: 'ignore' (target = signal path prefix),
    'skip' (the oracle is not compared; target '-'), 'settle' (target = ps up to which differing checks are excused),
    'unchecked' (target = signal path prefix that may legitimately never be compared; any other mapped but
    never-checked signal fails the case). An 'ignore' target PATH@<=PS excuses the checks of PATH at t <= PS
    (a per-signal settle window); PATH@PS excuses only the check at exactly PS."""
    ex = []
    if EXCEPTIONS.exists():
        for line in EXCEPTIONS.read_text().splitlines():
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            parts = line.split(maxsplit=3)
            if len(parts) != 4:
                raise RuntimeError(f"{EXCEPTIONS}: bad line '{line}' (name kind target reason)")
            ex.append(tuple(parts))
    return ex


def header_vars(path):
    """Multiset of (scope path, name, width) of a VCD header."""
    c = collections.Counter()
    scopes = []
    with open(path, "r", errors="replace") as f:
        toks = []
        for line in f:
            if line.startswith("$enddefinitions"):
                break
            t = line.split()
            if not t:
                continue
            if t[0] == "$scope":
                scopes.append(t[2])
            elif t[0] == "$upscope":
                scopes.pop()
            elif t[0] == "$var":
                c[(".".join(scopes), t[4], int(t[2]))] += 1
    return c


def check_iface_array_vcd(path):
    """Check Mate's multidimensional interface scopes without an RTL oracle."""
    root = "iface_array_dims."
    expected = collections.Counter(
        (root + scope, name, width)
        for scope in [f"busd[{i}]" for i in range(3, -1, -1)]
        + ["busn[5]", "busn[4]"]
        + [f"bus2[{i}][{j}]" for i in range(2) for j in range(3)]
        for name, width in (("data", 8), ("valid", 1), ("W", 32))
    )
    observed = collections.Counter({
        key: count for key, count in header_vars(path).items()
        if key[0].startswith((root + "busd", root + "busn", root + "bus2"))
    })
    if observed != expected:
        return f"interface array declarations differ: missing {expected - observed}, extra {observed - expected}"
    return None


def check_iface_array_values(path):
    """Values of the bus2[i][j] members, which the oracle does not declare (Verilator rejects multidimensional interface
    instances): every bus2[i][j].data / .valid must equal its slice of bus2_snapshot (the concatenation of the six
    elements, MSB first, 9 bits each, which IS compared with Verilator). Evaluated at the end of every time group."""
    root = "iface_array_dims"
    scopes, snapshot_id = [], None
    elem = {}  # (k, "data" | "valid") -> id
    text = open(path, "r", errors="replace")
    for line in text:
        t = line.split()
        if not t:
            continue
        if t[0] == "$scope":
            scopes.append(t[2])
        elif t[0] == "$upscope":
            scopes.pop()
        elif t[0] == "$var":
            if scopes == [root] and t[4] == "bus2_snapshot":
                snapshot_id = t[3]
            elif len(scopes) == 2 and scopes[0] == root:
                m = re.fullmatch(r"bus2\[(\d)\]\[(\d)\]", scopes[1])
                if m and t[4] in ("data", "valid"):
                    elem[(int(m[1]) * 3 + int(m[2]), t[4])] = t[3]
        elif t[0] == "$enddefinitions":
            break
    if snapshot_id is None or len(elem) != 12:
        text.close()
        return f"bus2 value check: found snapshot={snapshot_id} and {len(elem)} of 12 bus2 members"
    cur = {}
    checked = 0

    def check_now():
        nonlocal checked
        if snapshot_id not in cur or any(i not in cur for i in elem.values()):
            return None
        snap = cur[snapshot_id]
        if not set(snap) <= set("01"):
            return None
        snap = snap.rjust(54, "0")
        for (k, what), i in sorted(elem.items()):
            want = snap[9 * k:9 * k + 8] if what == "data" else snap[9 * k + 8]
            have = cur[i]
            if not set(have) <= set("01"):
                return None
            if int(have, 2) != int(want, 2):
                return f"bus2 value check: bus2[{k // 3}][{k % 3}].{what} = {have} but bus2_snapshot holds {want}"
        checked += 1
        return None

    pending = False
    for line in text:
        line = line.strip()
        if not line or line[0] == "$":
            continue
        if line[0] == "#":
            if pending:
                err = check_now()
                if err:
                    return err
            pending = False
            continue
        if line[0] in "bB":
            v, i = line[1:].split()
        else:
            v, i = line[0], line[1:]
        cur[i] = v
        pending = True
    if pending:
        err = check_now()
        if err:
            return err
    text.close()
    if checked < 10:
        return f"bus2 value check: only {checked} time groups could be checked"
    return None


def parse_compare(out):
    m = re.search(r"signals=(\d+) mapped=(\d+) name-unmapped\(in \w+\)=(\d+) missing-in-recon=(\d+)", out)
    n = re.search(r"compared=(\d+) never-checked=(\d+) ignored=(\d+).*checks=(\d+)", out)
    pm = re.search(r"parameters: mapped=(\d+) compared=(\d+)", out)
    k = re.search(r"mismatching signals=(\d+) mismatching checks=(\d+)", out)
    if not (m and n and k):
        return None
    st = re.search(r"strict: ours=(\d+) oracle=(\d+) equal=(\d+) \(scalar vs \[0:0\]: (\d+)\) excluded-C5=(\d+) excluded-C6=(\d+) excluded-C7=(\d+) "
                   r"missing=(\d+) extra=(\d+) shape-mismatch=(\d+) excused=(\d+)", out)
    mx = re.search(r"mixed-stream variables=(\d+)", out)
    c6 = re.search(r"c6-checked=(\d+) c6-unverified=(\d+)", out)
    strict = dict(ours=int(st[1]), oracle=int(st[2]), equal=int(st[3]), scalar=int(st[4]), c5=int(st[5]), c6=int(st[6]), c7=int(st[7]),
                  missing=int(st[8]), extra=int(st[9]), shape=int(st[10]), excused=int(st[11]), mixed=int(mx[1]) if mx else 0,
                  c6_checked=int(c6[1]) if c6 else -1, c6_unverified=int(c6[2]) if c6 else -1) if st else {}
    return dict(**strict, signals=int(m[1]), mapped=int(m[2]), unmapped=int(m[3]), missing_recon=int(m[4]),
                compared=int(n[1]), never=int(n[2]), ignored=int(n[3]), checks=int(n[4]),
                params_mapped=int(pm[1]) if pm else 0, params_compared=int(pm[2]) if pm else 0,
                bad_sigs=int(k[1]), bad_checks=int(k[2]))


def case_overrides(case, args):
    plus = case["plusargs"]
    if case["name"] == "ibex_top:coremark" and not args.full_cycles:
        # Verilator VCDs of the full 569k-cycle run are ~3.6 GB of VCD; 50k cycles is the acceptance size
        plus = plus.replace("+MAX_CYCLES=1000000", f"+MAX_CYCLES={args.cycles}")
        case["require"] = None  # a 50k-cycle run ends in IBEX_TIMEOUT, not IBEX_HALT
    return plus


def suite_case(case, args, exceptions):
    name = case["name"]
    art = Path(args.out).resolve() / name.replace(":", "_")
    shutil.rmtree(art, ignore_errors=True)
    art.mkdir(parents=True)
    res = {"name": name, "ok": False, "notes": []}
    plus = case_overrides(case, args)
    wd = work_dir(case)
    replay = gen(case) / "mate-replay"
    build = getattr(args, "build", "dev")
    with LOCKS[case["dir"]]:
        t0 = time.time()
        R.run_clean(case["dir"])
        rec = art / "run.rec"
        ok, out = make_sim(case, f"{plus} +MATE_DPI_RECORD={rec}", build=build)
        if not ok or not rec.exists():
            res["notes"].append("record run failed:\n" + out[-3000:])
            return res
        waves = wd / "waves.vcd"
        rtl_vcd = art / "rtl.vcd"
        if waves.exists():
            shutil.move(str(waves), str(rtl_vcd))
        rc, out = run(["make", "replay", "DPI=1", "DPI_BUILD_TARGET=noop", f"DPI_BUILD_PRESET={build}"], cwd=wd)
        if rc != 0 or not replay.exists():
            res["notes"].append("make replay failed:\n" + out[-3000:])
            return res
        # the case's generated dir is wiped by the next case of the same test dir: keep our own copy
        replay_copy = art / "mate-replay"
        shutil.copy(str(replay), str(replay_copy))
        replay = replay_copy
        ir_copy = art / "model.mateir.json"
        shutil.copy(str(ir_file(case)), str(ir_copy))
        rc, out = run([str(replay), "index", str(rec)])
        if rc != 0:
            res["notes"].append("index failed:\n" + out[-2000:])
            return res
        recon = art / "recon_plain.vcd"
        rc, out = run([str(replay), "vcd", str(rec), "-o", str(recon),
                       "--ir", str(ir_copy), "--threads", str(args.threads)])
        if rc != 0:
            res["notes"].append("vcd failed:\n" + out[-3000:])
            return res
        res["replay_stats"] = out.strip().splitlines()[-1]
        if name == "iface_array_dims":
            error = check_iface_array_vcd(recon) or check_iface_array_values(recon)
            if error:
                res["notes"].append(error)
                return res
    # Comparison uses only the retained artifacts and needs no lock.
    case_exceptions = [e for e in exceptions if e[0] == name]
    if any(e[1] == "skip" for e in case_exceptions):
        res["rtl"] = "skipped"
        res["ok"] = True
    elif not rtl_vcd.exists():
        res["notes"].append("rtl oracle VCD missing")
    else:
        cmd = [str(replay), "compare", str(rec), "--ir", str(ir_copy), "--recon", str(recon),
               "--oracle", str(rtl_vcd), "--oracle-scope", "tb.uut", "--oracle-iface-scope", "tb._if", "--label", "rtl", "--verbose"]
        for _, kind, target, reason in case_exceptions:
            if kind == "ignore":
                cmd += ["--ignore", f"{target}::{reason}"]
            elif kind == "unchecked":
                cmd += ["--allow-unchecked", f"{target}::{reason}"]
            elif kind == "declared":
                cmd += ["--excuse-decl", f"{target}::{reason}"]
            elif kind == "settle":
                cmd += ["--settle-ps", target, "--settle-reason", reason]
        rc, out = run(cmd)
        info = parse_compare(out)
        (art / "compare_rtl.txt").write_text(out)
        res["rtl"] = info
        if info is not None and "equal" in info:
            info["returncode"] = rc
            res["ok"] = (rc == 0 and info["bad_sigs"] == 0 and info["never"] == 0
                         and info["compared"] > 0 and info["missing"] == 0
                         and info["extra"] == 0 and info["shape"] == 0 and info["c6_unverified"] == 0)
            if info["c6_unverified"] != 0:
                # -1: the c6-checked= line is missing although the option is always passed
                res["notes"].append("C6 not verified: " + ("no c6-checked= line in the compare output" if info["c6_unverified"] < 0
                                    else "\n".join(l for l in out.splitlines() if "C6-UNVERIFIED" in l)))
        if not res["ok"]:
            res["notes"].append(f"compare rtl failed (rc={rc}):\n" + out[-2500:])
    res["seconds"] = round(time.time() - t0, 1)
    if res["ok"] and not args.keep:
        for f in art.glob("*.vcd"):
            f.unlink()
    return res


# (test, tampering kinds that must have a compared candidate there)
SELFTEST_CASES = (
    ("apb_gpio", ("sync", "q", "async", "const", "alias")),
    ("struct_top_ports", ("struct", "c6")),
)


def suite_selftest(args):
    """The comparator selftest is part of the suite: a comparator that cannot fail proves nothing."""
    for test, require in SELFTEST_CASES:
        st = argparse.Namespace(**vars(args))
        st.test = [test]
        st.require = list(require)
        print(f"== comparator selftest ({test}) ==", flush=True)
        try:
            cmd_selftest(st)
        except SystemExit as e:
            if e.code not in (0, None):
                print(f"comparator selftest ({test}) FAILED: suite fails", flush=True)
                sys.exit(1)


# +MATE_DPI_EVAL_LOG selects the _full DPI entry points (4-state, time-stamped; the ones every non-Verilator simulator
# calls) under Verilator. One case each of: multi-clock external clocks, async reset, external module (struct ports),
# comb outputs, opposite clock edges, and ibex (capped).
EVALLOG_CASES = ("external_clock_cross_dpi", "dpi_async_reset_same_pass", "external_struct_ports", "apb_gpio",
                 "global_domains_opposite_edges", "ibex_top:coremark")
EVALLOG_IBEX_CYCLES = 3000


def evallog_case(case, art, args):
    """Port check of the DPI model with the eval log on: the normal checker must report 100% match, the log must
    exist and hold eval lines. Returns an error string or None."""
    log = art / "eval.log"
    plus = case["plusargs"]
    case = dict(case)
    if case["name"] == "ibex_top:coremark":
        plus = plus.replace("+MAX_CYCLES=1000000", f"+MAX_CYCLES={EVALLOG_IBEX_CYCLES}")
        case["require"] = None  # a capped run ends in IBEX_TIMEOUT, not IBEX_HALT
    with LOCKS[case["dir"]]:
        R.run_clean(case["dir"])
        ok, out = make_sim(case, f"{plus} +MATE_DPI_EVAL_LOG={log}", build=getattr(args, "build", "dev"))
    if not ok:
        return "port check failed with the eval log on:\n" + out[-2500:]
    if not log.exists() or log.stat().st_size == 0:
        return f"eval log {log} is missing or empty"
    first = log.read_text(errors="replace").splitlines()[0]
    if not re.match(r"^\d+: eval \S+ (out|d)$", first):
        return f"unexpected first eval log line: {first!r}"
    return None


def suite_evallog_checks(args, out_dir):
    """The _full entry points keep committed coverage: returns the number of failed cases."""
    by_name = {c["name"]: c for c in R.load_test_cases() if c["kind"] == "simulate"}
    missing = [n for n in EVALLOG_CASES if n not in by_name]
    if missing:
        print(f"FAIL eval-log cases not in the regression list: {missing}", flush=True)
        return len(missing)
    art = Path(out_dir).resolve() / "evallog"
    shutil.rmtree(art, ignore_errors=True)
    art.mkdir(parents=True)
    print("== eval log (_full DPI entry points) ==", flush=True)

    def one(name):
        d = art / name.replace(":", "_")
        d.mkdir()
        return name, evallog_case(by_name[name], d, args), d / "eval.log"
    bad = 0
    with ThreadPoolExecutor(max_workers=max(1, args.jobs)) as pool:
        for name, err, log in pool.map(one, EVALLOG_CASES):
            if err:
                bad += 1
                print(f"FAIL eval log {name}: {err}", flush=True)
            else:
                print(f"PASS eval log {name}: {log.stat().st_size} bytes", flush=True)
    print(f"eval-log checks: {len(EVALLOG_CASES) - bad}/{len(EVALLOG_CASES)} pass", flush=True)
    return bad


# FST output (tests/check_fst_replay.py): structs, interface arrays, packed arrays of structs, multi-clock, async, wide
# vectors, parameters, unpacked structs, and ibex_top:coremark (capped at --cycles). The first one is also the one the
# target / signal / size-limit checks run on; the tamper self-test runs on the first case that has the material for it
# (aliases, ranges), and the free-space sweep on the first of FST_SWEEP_CASES (the FST must fit the 16 MB tmpfs; the sweep runs
# a narrow window once per free page; ibex has thousands of variables, so its hierarchy block is a large part of the file).
FST_CASES = ("apb_gpio", "struct_top_ports", "packed_array_of_structs", "iface_array_dims", "external_clock_divider_dpi",
             "global_domains_opposite_edges", "dpi_async_reset_same_pass", "wide_constants", "param_override_types",
             "generate_localparam_vcd_compare", "unpacked_struct_ops", "ibex_top:coremark")
FST_SWEEP_CASES = ("ibex_top:coremark", "param_override_types", "apb_gpio")
FST_THREADS = (1, 16)


def suite_fst_checks(args, results, cases):
    """'mate-replay fst' equals 'mate-replay vcd' (declarations, alias groups, every value transition; also a window, a window
    without changes, a truncated recording, signals, a size limit and a free-space sweep) on the retained artifacts of the suite cases.
    Unfiltered runs check FST_CASES, every one of which must exist, and zero cases is a failure; filtered runs (--test) check
    the selected cases themselves. Returns the number of failed checks."""
    import check_fst_replay as F
    selected = [c["name"] for c in cases]
    filtered = bool(getattr(args, "test", None)) or getattr(args, "filtered", False)
    print("== FST output ==", flush=True)
    if filtered:
        names = selected
        if not names:
            print("SKIPPED FST checks: the filtered run selected no case", flush=True)
            return 0
    else:
        known = {c["name"] for c in R.load_test_cases() if c["kind"] == "simulate"}
        gone = [n for n in FST_CASES if n not in known]
        if gone:
            print(f"FAIL FST: FST_CASES names that are not simulate cases of the regression list: {gone}", flush=True)
            return len(gone)
        names = [n for n in FST_CASES if n in selected]
        if not names:
            print("FAIL FST: the run selected zero FST cases (a comparison of nothing proves nothing)", flush=True)
            return 1
    passed = {r["name"] for r in results if r["ok"]}
    out_dir = Path(args.out).resolve()
    sanitized = getattr(args, "build", "dev") == "sanitized"
    bad = 0
    first = names[0]
    sweep_case = next((n for n in FST_SWEEP_CASES if n in names), None)  # only FSTs that fit the small tmpfs
    skipped = []
    if sweep_case is None:
        print("SKIPPED FST free-space sweep: no selected case is one of FST_SWEEP_CASES (small FSTs)", flush=True)
        skipped.append("free-space sweep")

    # the tamper self-test needs aliases, ranges and a value transition: the first selected case that has them
    tamper_done = None
    for name in names:
        if name not in passed:
            continue
        try:
            lines = []
            msg = F.selftest(out_dir / name.replace(":", "_"), log=lines.append)
            print(f"PASS FST tamper self-test on {name}: {msg}", flush=True)
            print("\n".join(lines), flush=True)
            tamper_done = name
            break
        except F.NotApplicable as e:
            print(f"  tamper self-test: {name} has no material ({e}); trying the next case", flush=True)
        except (RuntimeError, ValueError, subprocess.SubprocessError, OSError) as e:
            bad += 1
            tamper_done = name
            print(f"FAIL FST tamper self-test on {name}: {e}", flush=True)
            break
    if tamper_done is None:
        if filtered:
            print("SKIPPED FST tamper self-test: no selected case has aliases, ranges and value transitions", flush=True)
            skipped.append("tamper self-test")
        else:
            bad += 1
            print("FAIL FST tamper self-test: no case of FST_CASES has aliases, ranges and value transitions", flush=True)

    def one(name):
        if name not in passed:
            return name, "the replay case itself failed", ""
        art = out_dir / name.replace(":", "_")
        lines = []
        try:
            summary = F.check_case(art, FST_THREADS, log=lambda m: lines.append(m), destinations=(name == first),
                                   sweep=(name == sweep_case), sanitized=sanitized, skipped=skipped)
            return name, None, summary + "\n" + "\n".join(lines)
        except (RuntimeError, ValueError, subprocess.SubprocessError, OSError) as e:
            return name, str(e), "\n".join(lines)
    with ThreadPoolExecutor(max_workers=max(1, min(args.jobs, 4))) as pool:
        for name, err, info in pool.map(one, names):
            if err:
                bad += 1
                print(f"FAIL FST {name}: {err}\n{info}", flush=True)
            else:
                print(f"PASS FST {name}: {info.splitlines()[0]}", flush=True)
                print("\n".join(info.splitlines()[1:]), flush=True)
    note = "".join(f"\nSKIPPED: {s}" for s in skipped)
    print(f"FST checks: {len(names) - bad}/{len(names)} pass{note}", flush=True)
    return bad


QUERY_ACCEPT = ("apb_gpio", "external_clock_divider_dpi", "dpi_async_reset_same_pass")
QUERY_ERRORS = "apb_gpio"


def suite_query_checks(args, out_dir):
    """Window-query acceptance (tests/check_dpi_query.py) as subprocesses (that script imports this module).
    Returns the number of failed checks."""
    script = str(Path(__file__).resolve().parent / "check_dpi_query.py")
    qdir = str(out_dir / "query")
    runs = [("accept", t, []) for t in QUERY_ACCEPT] + [("errors", QUERY_ERRORS, ["--no-truncate"])]
    if getattr(args, "query_ibex", False):
        runs.append(("accept", "ibex_top:coremark", []))
    bad = 0
    for mode, test, extra in runs:
        print(f"== query {mode} {test} ==", flush=True)
        rc, out = run([sys.executable, script, mode, "--test", test, "--out", qdir] + extra)
        print(out[-3000:] if rc != 0 else "\n".join(out.splitlines()[-3:]), flush=True)
        if rc != 0:
            print(f"FAIL query {mode} {test}", flush=True)
            bad += 1
    print(f"query checks: {len(runs) - bad}/{len(runs)} pass", flush=True)
    return bad


def result_line(r):
    flag = "PASS" if r["ok"] else "FAIL"

    def cov(x):
        if isinstance(x, str):
            return "skip"
        if x is None:
            return "-"
        return f"{x['compared']}/{x['signals']} (unmapped {x['unmapped']} never {x['never']} params {x['params_compared']}/{x['params_mapped']})"
    rt = r.get("rtl")
    strict = (f" strict equal={rt['equal']} C5={rt['c5']} C6={rt['c6']} C7={rt['c7']} missing={rt['missing']} extra={rt['extra']} shape={rt['shape']} excused={rt['excused']} mixed={rt['mixed']} c6-checked={rt['c6_checked']} c6-unverified={rt['c6_unverified']}"
              if isinstance(rt, dict) and "equal" in rt else "")
    return (f"{flag} {r['name']}: rtl {cov(rt)}{strict} "
            f"{r.get('replay_stats', '')}")


def run_suite_cases(args, exceptions, cases):
    """Runs suite_case on every case (args.jobs at a time), prints one line per case as it completes."""
    out_dir = Path(args.out)
    out_dir.mkdir(parents=True, exist_ok=True)
    results = []
    with ThreadPoolExecutor(max_workers=args.jobs) as pool:
        for r in pool.map(lambda c: suite_case(c, args, exceptions), cases):
            results.append(r)
            print(result_line(r), flush=True)
            for n in r["notes"]:
                print("    " + n.replace("\n", "\n    "), flush=True)
    (out_dir / "summary.json").write_text(json.dumps(results, indent=1, default=str))
    return results


def print_totals(results, exceptions=(), cases=()):
    bad = [r for r in results if not r["ok"]]
    tot = lambda o, k: sum(r[o][k] for r in results if isinstance(r.get(o), dict))
    print(f"\n{len(results) - len(bad)}/{len(results)} cases pass")
    o = "rtl"
    print(f"  {o}: params-compared={tot(o, 'params_compared')}/{tot(o, 'params_mapped')} signals={tot(o, 'signals')} mapped={tot(o, 'mapped')} compared={tot(o, 'compared')} "
          f"name-unmapped={tot(o, 'unmapped')} never-checked={tot(o, 'never')} ignored={tot(o, 'ignored')} "
          f"checks={tot(o, 'checks')} mismatching-signals={tot(o, 'bad_sigs')}")
    print(f"  strict (rtl): ours={tot('rtl', 'ours')} oracle={tot('rtl', 'oracle')} equal={tot('rtl', 'equal')} (scalar vs [0:0] {tot('rtl', 'scalar')}) "
          f"excluded C5={tot('rtl', 'c5')} C6={tot('rtl', 'c6')} C7={tot('rtl', 'c7')} missing={tot('rtl', 'missing')} extra={tot('rtl', 'extra')} "
          f"shape-mismatch={tot('rtl', 'shape')} excused-declarations={tot('rtl', 'excused')} mixed-stream={tot('rtl', 'mixed')}")
    print(f"  C6 (top-level interface port members / parameters): checked against the testbench interface instances={tot('rtl', 'c6_checked')} "
          f"unverified (no counterpart in the oracle)={tot('rtl', 'c6_unverified')}")
    names = {c["name"] for c in cases} or {r["name"] for r in results}
    used = [e for e in exceptions if e[0] in names]
    print(f"  written exceptions of the run: {len(used)} (tests/dpi_replay_exceptions.cfg)")
    for e in used:
        print(f"    {e[0]} {e[1]} {e[2]}: {e[3][:150]}")
    return bad


def vcd_flavour(args, cases):
    """The VCD flavour of tests/regression.py (--vcd): comparator selftest, then for every PASS case record -> replay ->
    strict comparison with the Verilator VCD.
    Returns the exit code."""
    suite_selftest(args)
    if not cases:
        print("FAIL: the VCD flavour selected zero simulate cases (a comparison of nothing proves nothing)", flush=True)
        return 1
    exceptions = load_exceptions()
    results = run_suite_cases(args, exceptions, cases)
    bad = print_totals(results, exceptions, cases)
    fbad = suite_fst_checks(args, results, cases)
    return 1 if bad or fbad else 0


def cmd_suite(args):
    suite_selftest(args)
    cases = [c for c in R.load_test_cases() if c["kind"] == "simulate"]
    cases = R.filter_cases_by_name(cases, args.test)
    if not cases:
        sys.exit("FAIL: the suite selected zero simulate cases (a comparison of nothing proves nothing)")
    exceptions = [] if args.no_exceptions else load_exceptions()
    out_dir = Path(args.out)
    results = run_suite_cases(args, exceptions, cases)
    bad = print_totals(results, exceptions, cases)
    ebad = suite_evallog_checks(args, out_dir)
    qbad = suite_query_checks(args, out_dir)
    fbad = suite_fst_checks(args, results, cases)
    sys.exit(1 if bad or qbad or ebad or fbad else 0)


def vcd_ps_per_tick(lines):
    for i, l in enumerate(lines):
        if l.startswith("$timescale"):
            ts = "".join(lines[i:i + 3]).replace("$timescale", "").replace("$end", "").split()
            ts = "".join(ts)
            m = re.match(r"(\d+)(fs|ps|ns|us|ms|s)", ts)
            return int(m[1]) * {"ps": 1, "ns": 1000, "us": 10**6, "ms": 10**9, "s": 10**12}[m[2]]
    raise RuntimeError("no timescale")


def vcd_value_lines(lines, hdr_end):
    """Line numbers of the value lines of every VCD id after the header."""
    pos = collections.defaultdict(list)
    for i in range(hdr_end, len(lines)):
        l = lines[i]
        if not l or l[0] == "#":
            continue
        if l[0] in "bB":
            c = l[1:].split()[1]
        elif l[0] in "01xXzZ":
            c = l[1:]
        else:
            continue
        pos[c].append(i)
    return pos


def flip_bit(line, width, bit):
    """The VCD value line with bit 'bit' (0 = LSB) inverted, or None when the value has x / z."""
    if line[0] in "bB":
        v, c = line[1:].split()
        if not set(v) <= set("01"):
            return None
        v = v.rjust(width, "0")
        i = len(v) - 1 - bit
        if i < 0:
            return None
        return "b" + v[:i] + ("0" if v[i] == "1" else "1") + v[i + 1:] + " " + c
    if line[0] not in "01":
        return None
    return ("0" if line[0] == "1" else "1") + line[1:]


def retag(line, new_id):
    """The VCD value line written for another id."""
    if line[0] in "bB":
        return line.split()[0] + " " + new_id
    return line[0] + new_id


def parse_compared(out):
    """path -> dict(cls, q, param, composite, checks) from the COMPARED lines of 'compare --list-compared'."""
    res = {}
    for m in re.finditer(r"^COMPARED (\S+) ([^\n]*?) checks=(\d+)$", out, re.M):
        tok = m[2].split()
        res[m[1]] = dict(cls=tok[0], q="Q" in tok[1:], param="param" in tok[1:], composite="composite" in tok[1:], checks=int(m[3]))
    return res


SELFTEST_KINDS = ("sync", "q", "async", "const", "alias", "struct", "c6")


def cmd_selftest(args):
    """Comparator self-tests on a tampered copy of the Verilator VCD (the oracle). Candidates are chosen
    deterministically among the variables the untampered comparison really compared ('compare --list-compared'),
    and a tampering that the comparison does not report is a FAILURE of the selftest (it never moves on to another
    candidate). Untampered the oracle must pass; every tampering must fail with its own message naming the variable:
      a wrong value of a toggling sync signal / a flop Q / an async signal / one bit inside a packed struct vector /
      one name of a shared-id alias group (given its own id in the tampered file) / a constant (whole run; and only up
      to the end of the settle window, which must pass excused and fail without the window);
      a missing, an extra, a wrong-range and a never-valued variable; extra and duplicate reconstruction variables.
    --require KIND (repeatable; kinds: sync q async const alias struct c6) makes a missing candidate of that kind a
    failure (a kind without --require and without a candidate in this design is skipped, and said so)."""
    case = one_case(args)
    require = set(getattr(args, "require", None) or [])
    art = Path(args.out).resolve() / (case["name"].replace(":", "_") + "_selftest")
    shutil.rmtree(art, ignore_errors=True)
    art.mkdir(parents=True)
    plus = case_overrides(case, args)
    with LOCKS[case["dir"]]:
        rec, replay = record_case(case, art, plus, args)
        rc, out = run([str(replay), "index", str(rec)])
        replay_copy = art / "mate-replay"
        shutil.copy(str(replay), str(replay_copy))
        replay = replay_copy
        ir = art / "model.mateir.json"
        shutil.copy(str(ir_file(case)), str(ir))
        rtl = art / "rtl.vcd"
        shutil.move(str(work_dir(case) / "waves.vcd"), str(rtl))
        recon = art / "recon.vcd"
        rc, out = run([str(replay), "vcd", str(rec), "--ir", str(ir), "-o", str(recon)])
        if rc != 0:
            raise SystemExit("vcd failed:\n" + out[-2000:])

    def compare(oracle, extra=(), *, reconstruction=recon):
        return run([str(replay), "compare", str(rec), "--ir", str(ir), "--recon", str(reconstruction), "--oracle", str(oracle),
                    "--oracle-scope", "tb.uut", "--label", "selftest", *extra])

    good = True

    def expect(label, rc, out, fail_text=None, want_fail=True):
        nonlocal good
        ok = (rc != 0 and (fail_text is None or fail_text in out)) if want_fail else rc == 0
        good &= ok
        print(f"{'OK  ' if ok else 'FAIL'} {label}: rc={rc} (expect {'!= 0' if want_fail else '0'}"
              f"{', ' + repr(fail_text) if fail_text and want_fail else ''})")
        if not ok:
            print("      " + "\n      ".join(out.strip().splitlines()[-6:]))

    def fail(msg):
        nonlocal good
        good = False
        print("FAIL " + msg)

    rc, out = compare(rtl, ("--list-compared",))
    expect("untampered Verilator VCD", rc, out, want_fail=False)
    compared = parse_compared(out)
    if not compared:
        fail("the untampered comparison listed no compared variable")
    lines = rtl.read_text().split("\n")
    ps = vcd_ps_per_tick(lines)
    hdr_end = next(i for i, l in enumerate(lines) if l.startswith("$enddefinitions"))
    # header: variables of the uut subtree (line, scope path, width, id, name, range)
    scopes, uut = [], []
    for i in range(hdr_end):
        t = lines[i].split()
        if not t:
            continue
        if t[0] == "$scope":
            scopes.append(t[2])
        elif t[0] == "$upscope":
            scopes.pop()
        elif t[0] == "$var" and scopes[:2] == ["tb", "uut"]:
            uut.append(dict(line=i, scope=tuple(scopes), w=int(t[2]), id=t[3], name=t[4], rng=t[5] if t[5] != "$end" else "",
                            path=".".join(scopes[2:] + [t[4]])))
    pos = vcd_value_lines(lines, hdr_end)
    times = [(i, int(l[1:])) for i, l in enumerate(lines) if i > hdr_end and l.startswith("#")]
    by_path = {v["path"]: v for v in uut}
    id_names = collections.defaultdict(list)
    for v in uut:
        id_names[v["id"]].append(v["path"])

    def nl(path):
        return len(pos.get(by_path[path]["id"], []))

    def cands(pred):
        """Compared variables of the oracle's uut scope satisfying pred(path, meta), most value lines first, then by name."""
        c = [p for p, m in compared.items() if p in by_path and pred(p, m)]
        return sorted(c, key=lambda p: (-nl(p), p))

    def variant(name, mutate):
        p = art / name
        new = mutate(list(lines))
        p.write_text("\n".join(new))
        return p

    def flip_index(path, bit):
        """Index (into the file) of the value line of path's id to tamper: the middle one that has no x / z."""
        v = by_path[path]
        ls = pos[v["id"]]
        mid = len(ls) // 2
        for k in sorted(range(len(ls)), key=lambda k: (abs(k - mid), k)):
            if flip_bit(lines[ls[k]], v["w"], bit) is not None:
                return ls[k]
        return None

    def tamper_one(kind, label, path, *, expect_text=None):
        """Flip one bit of the middle value line of path's id: the comparison must report MISMATCH of path."""
        v = by_path[path]
        bit = v["w"] // 2 if v["w"] > 1 else 0
        i0 = flip_index(path, bit)
        if i0 is None:
            fail(f"{kind}: {path} has no value line without x / z to tamper")
            return
        bad = flip_bit(lines[i0], v["w"], bit)
        p = variant(f"tamper_{kind}.vcd", lambda L: [bad if k == i0 else x for k, x in enumerate(L)])
        rc, out = compare(p)
        expect(f"{label} {path} (width {v['w']}, bit {bit}, {nl(path)} value lines)", rc, out, expect_text or f"MISMATCH {path} [")

    def pick(kind, pred):
        c = cands(pred)
        if not c:
            if kind in require:
                fail(f"no compared {kind} variable to tamper (required)")
            else:
                print(f"SKIP {kind}: no compared candidate in this design")
            return None
        return c[0]

    # (1) a toggling sync signal (changes about as often as it is checked, not twice per check like a clock: every change
    # reaches a frame point),
    # (2) a flop Q, (3) an async signal, (4) one bit inside a packed struct vector
    def changes_checked(p, m):
        return m["cls"] == "async" or nl(p) * 2 <= m["checks"] * 3
    sync_p = pick("sync", lambda p, m: m["cls"] == "sync" and not m["q"] and not m["param"] and not m["composite"]
                  and nl(p) >= 3 and changes_checked(p, m))
    if sync_p:
        tamper_one("sync", "wrong value of toggling sync signal", sync_p)
    q_p = pick("q", lambda p, m: m["q"] and not m["composite"] and nl(p) >= 3 and changes_checked(p, m))
    if q_p:
        tamper_one("q", "wrong value of flop Q", q_p)
    async_p = pick("async", lambda p, m: m["cls"] == "async" and not m["param"] and not m["composite"] and nl(p) >= 3)
    if async_p:
        tamper_one("async", "wrong value of async signal", async_p)
    struct_p = pick("struct", lambda p, m: m["composite"] and by_path[p]["w"] >= 2 and nl(p) >= 3 and changes_checked(p, m))
    if struct_p:
        tamper_one("struct", "one wrong bit inside packed struct vector", struct_p)
    # (5) one name of a shared-id alias group: only that name gets another id (and one wrong value) in the oracle
    groups = sorted(((names, pos.get(by_path[names[0]]["id"], [])) for names in id_names.values() if len(names) > 1),
                    key=lambda g: (-len(g[1]), sorted(g[0])[0]))
    alias = None
    for names, ls in groups:
        names_c = sorted(n for n in names if n in compared and len(ls) >= 3)
        if names_c:
            alias = (names, names_c[-1])
            break
    if alias is None:
        if "alias" in require:
            fail("no shared-id alias group with a compared name and >= 3 value lines (required)")
        else:
            print("SKIP alias: no candidate in this design")
    else:
        names, path = alias
        v = by_path[path]
        bit = v["w"] // 2 if v["w"] > 1 else 0
        i0 = flip_index(path, bit)
        new_id = "~~alias"
        if i0 is None:
            fail(f"alias: {path} has no value line without x / z")
        else:
            ls = set(pos[v["id"]])

            def alias_mut(L):
                out_l = []
                for k, x in enumerate(L):
                    if k == v["line"]:
                        tok = x.split()
                        tok[3] = new_id
                        x = x[:len(x) - len(x.lstrip())] + " ".join(tok)
                    out_l.append(x)
                    if k in ls:
                        out_l.append(retag(flip_bit(x, v["w"], bit) if k == i0 else x, new_id))
                return out_l
            p = variant("tamper_alias.vcd", alias_mut)
            others = [n for n in names if n != path]
            rc, out = compare(p)
            expect(f"wrong value of {path} only (id shared with {', '.join(others)} in the untampered file)", rc, out,
                   f"MISMATCH {path} [")
            if rc != 0 and any(f"MISMATCH {o} [" in out for o in others):
                fail(f"the alias tampering of {path} also reported its un-tampered names {others}")
    # (6) a constant: wrong for the whole run, and wrong only up to the end of the settle window
    tend = times[-1][1]
    win_i, win_t = next((i, t) for i, t in times if t >= tend // 4 and t > 0)
    settle_ps = win_t * ps
    const_p = pick("const", lambda p, m: nl(p) == 1)
    if const_p:
        v = by_path[const_p]
        i0 = pos[v["id"]][0]
        bad_line = flip_bit(lines[i0], v["w"], 0)
        if bad_line is None:
            fail(f"const: the value of {const_p} has x / z")
        else:
            whole = variant("wrong_whole.vcd", lambda L: [bad_line if k == i0 else x for k, x in enumerate(L)])
            rc1, o1 = compare(whole)
            expect(f"wrong value of {const_p} for the whole run", rc1, o1, f"MISMATCH {const_p} [")
            rc2, o2 = compare(whole, ("--settle-ps", str(settle_ps), "--settle-reason", "selftest"))
            expect(f"wrong value for the whole run, settle <= {settle_ps} ps", rc2, o2, f"MISMATCH {const_p} [")

            def part_mut(L):
                L[i0] = bad_line
                L.insert(win_i + 1, lines[i0])  # restored at the first group of the window end
                return L
            part = variant("wrong_part.vcd", part_mut)
            rc3, o3 = compare(part, ("--settle-ps", str(settle_ps), "--settle-reason", "selftest"))
            expect(f"wrong only until {settle_ps} ps, settle window", rc3, o3, want_fail=False)
            rc4, o4 = compare(part)
            expect(f"wrong only until {settle_ps} ps, no settle window", rc4, o4, f"MISMATCH {const_p} [")
    # (7) declarations: missing, extra, wrong range; (8) a compared variable that never gets a value
    top = cands(lambda p, m: len(by_path[p]["scope"]) == 2)
    if not top:
        fail("no compared variable directly under tb.uut")
    else:
        v = by_path[top[0]]
        p = variant("missing.vcd", lambda L: [x for k, x in enumerate(L) if k != v["line"]])
        rc, out = compare(p)
        expect(f"missing variable {v['path']}", rc, out, f"MISSING-IN-ORACLE {v['path']}")

        def extra_mut(L):
            L.insert(v["line"], "$var wire 1 ~~~~ selftest_extra_var $end")
            return L
        p = variant("extra.vcd", extra_mut)
        rc, out = compare(p)
        expect("extra variable", rc, out, "EXTRA-IN-ORACLE selftest_extra_var")
        # C7: oracle-only block-local / static-subroutine names are excluded, near misses and ordinary names are not
        def c7_variant(label, scopes, name):
            def mut(L):
                add = [f"$scope module {s} $end\n" for s in scopes] + [f"$var wire 1 ~~~~ {name} $end\n"] + \
                      ["$upscope $end\n"] * len(scopes)
                return L[:v["line"]] + add + L[v["line"]:]
            return compare(variant(f"c7_{label}.vcd", mut))
        for label, scopes, name, excluded in (
            ("blk", ["unnamedblk7"], "selftest_c7_var", True),
            ("static", [], "f__Vstatic__t", True),
            ("static_struct", ["f__Vstatic__t"], "y", True),
            ("static_struct_near", ["f__Vstatic_t"], "y", False),
            ("ordinary", ["selftest_blk"], "selftest_c7_var", False),
            ("blkx", ["unnamedblkX"], "selftest_c7_var", False),
            ("blkprefix", ["my_unnamedblk1"], "selftest_c7_var", False),
            ("blkempty", ["unnamedblk"], "selftest_c7_var", False),
            ("varname", [], "unnamedblk1", False),
            ("vstatic_near", [], "f__Vstatic_t", False),
            ("vstatic_noname", [], "__Vstatic__t", False),
        ):
            rc, out = c7_variant(label, scopes, name)
            path = ".".join(scopes + [name])
            if excluded:
                expect(f"C7 oracle-only {path}", rc, out, want_fail=False)
            else:
                expect(f"not C7 oracle-only {path}", rc, out, f"EXTRA-IN-ORACLE {path}")
    recon_lines = recon.read_text().splitlines(keepends=True)
    decl = next(i for i, line in enumerate(recon_lines) if line.lstrip().startswith("$var "))
    for label, added in (
        ("unexpected", "$var wire 1 ~~~~ selftest_extra_var $end\n"),
        ("duplicate", recon_lines[decl]),
    ):
        tampered = art / f"recon_{label}.vcd"
        tampered.write_text("".join(recon_lines[:decl] + [added] + recon_lines[decl:]))
        rc, out = compare(rtl, reconstruction=tampered)
        expect(f"{label} reconstruction variable", rc, out, f"{label} reconstruction declaration")
    multi = cands(lambda p, m: by_path[p]["w"] > 1 and by_path[p]["rng"])
    if multi:
        m = by_path[multi[0]]
        hi, lo = m["rng"].strip("[]").split(":")
        new_rng = f"[{lo}:{hi}]" if hi != lo else "[1:1]"
        p = variant("range.vcd", lambda L: [x.replace(m["rng"], new_rng, 1) if k == m["line"] else x for k, x in enumerate(L)])
        rc, out = compare(p)
        expect(f"wrong range of {m['path']} ({m['rng']} -> {new_rng})", rc, out, f"SHAPE {m['path']}:")
    else:
        fail("no compared vector with a declared range to change the range of")
    never = sorted((p for p in compared if p in by_path and nl(p) >= 1), key=lambda p: (len(id_names[by_path[p]["id"]]) > 1, p))
    if never:
        x = by_path[never[0]]
        drop = set(pos[x["id"]])
        p = variant("never.vcd", lambda L: [e for k, e in enumerate(L) if k not in drop])
        rc, out = compare(p)
        expect(f"never-checked variable {x['path']}", rc, out, f"NEVER-CHECKED {x['path']} [")
    else:
        fail("no compared variable with value lines to drop")
    # C6: top-level interface port members are looked up in the testbench interface scope; a lookup that fails must fail the
    # comparison (C6-UNVERIFIED), not pass with a note.
    rc, out = compare(rtl, ("--oracle-iface-scope", "tb._if"))
    info = parse_compare(out)
    if info and info.get("c6_checked", 0) > 0:
        expect("C6 with the right oracle interface scope", rc, out, want_fail=False)
        rc, out = compare(rtl, ("--oracle-iface-scope", "tb._no_such_if"))
        expect("C6 with a wrong oracle interface scope", rc, out, "C6-UNVERIFIED")
    elif "c6" in require:
        fail("no top-level interface port member checked through --oracle-iface-scope (c6 required)")
    else:
        print("SKIP C6: no top-level interface port members in this design")
    print("SELFTEST " + ("PASS" if good else "FAIL"))
    sys.exit(0 if good else 1)


def record_case(case, art, plus, args, kill_at=None):
    """Record run of one case; returns (recording path, replay binary). With kill_at, runs the model binary
    directly and kill -9s it once the recording reaches that many bytes."""
    wd = work_dir(case)
    rec = art / "run.rec"
    build = getattr(args, "build", "dev")
    if kill_at is None:
        R.run_clean(case["dir"])
        ok, out = make_sim(case, f"{plus} +MATE_DPI_RECORD={rec}", build=build)
        if not ok:
            raise RuntimeError("record run failed:\n" + out[-2000:])
    else:
        ok, out = make_sim(case, f"{plus} +MATE_DPI_RECORD={art / 'full.rec'}", build=build)
        if not ok:
            raise RuntimeError("record run failed:\n" + out[-2000:])
        exe = wd / "obj_dir" / "Vtb"
        rec.unlink(missing_ok=True)
        # the killed run is the long one (full coremark), so it cannot finish before the kill
        p = subprocess.Popen([str(exe), f"+MATE_DPI_RECORD={rec}"] + case["plusargs"].split(), cwd=wd, stdout=subprocess.DEVNULL,
                             stderr=subprocess.DEVNULL, start_new_session=True)
        t0 = time.time()
        while p.poll() is None and (not rec.exists() or rec.stat().st_size < kill_at):
            if time.time() - t0 > 600:
                os.killpg(p.pid, signal.SIGKILL)
                raise RuntimeError("recording did not reach the kill size")
            time.sleep(0.01)
        if p.poll() is not None:
            size = rec.stat().st_size if rec.exists() else 0
            raise RuntimeError(f"test too short: {case['name']} finished (exit {p.returncode}) with a {size}-byte recording before "
                               f"reaching the kill size of {kill_at} bytes; the killed-run checks need a longer test "
                               f"(or lower --kill-bytes)")
        os.killpg(p.pid, signal.SIGKILL)
        p.wait()
    rc, out = run(["make", "replay", "DPI=1", "DPI_BUILD_TARGET=noop", f"DPI_BUILD_PRESET={build}"], cwd=wd)
    replay = gen(case) / "mate-replay"
    if rc != 0 or not replay.exists():
        raise RuntimeError("make replay failed:\n" + out[-2000:])
    return rec, replay


def one_case(args):
    cases = [c for c in R.load_test_cases() if c["kind"] == "simulate" and c["name"] == args.test[0]]
    if not cases:
        raise SystemExit(f"unknown test {args.test[0]}")
    return cases[0]


def cut_vcd(src, dst, t0, t1):
    """Header + the time groups with t0 <= time <= t1 of a VCD (the same cut mate-replay --from/--to makes)."""
    with open(src, "r", errors="replace") as f, open(dst, "w") as o:
        keep = False
        in_header = True
        for line in f:
            if in_header:
                o.write(line)
                if line.startswith("$enddefinitions"):
                    in_header = False
                continue
            if line.startswith("#"):
                t = int(line[1:])
                keep = t0 <= t <= t1
            if keep:
                o.write(line)


def cmd_window(args):
    case = one_case(args)
    art = Path(args.out).resolve() / (case["name"].replace(":", "_") + "_window")
    shutil.rmtree(art, ignore_errors=True)
    art.mkdir(parents=True)
    plus = case_overrides(case, args)
    with LOCKS[case["dir"]]:
        rec, replay = record_case(case, art, plus, args)
    irf = ["--ir", str(ir_file(case))]
    rc, out = run([str(replay), "index", str(rec), "--interval", str(args.interval), "--keyframes"])
    print(out)
    kf = [(int(m[1]), int(m[2])) for m in re.finditer(r"keyframe (\d+) rec=\d+ off=\d+ last_time=(-?\d+)", out)]
    if len(kf) < 5:
        raise SystemExit(f"need >= 5 keyframes, got {len(kf)}: lower --interval")
    s = len(kf) // 3
    t0 = (kf[s][1] + kf[s + 1][1]) // 2  # mid-segment
    t1 = (kf[s + 3][1] + kf[s + 4][1]) // 2  # crosses keyframes s+1 .. s+3
    print(f"window [{t0}, {t1}] crosses keyframes {s + 1}..{s + 3} of {len(kf)}")
    full = art / "full.vcd"
    rc1, o1 = run([str(replay), "vcd", str(rec), *irf, "-o", str(full), "--threads", "1", "--interval", str(args.interval)])
    win = art / "window.vcd"
    rc2, o2 = run([str(replay), "vcd", str(rec), *irf, "-o", str(win), "--threads", "4", "--from", str(t0), "--to", str(t1),
                   "--interval", str(args.interval)])
    print(o1.strip().splitlines()[-1] if o1.strip() else o1)
    print(o2.strip().splitlines()[-1] if o2.strip() else o2)
    cut = art / "cut.vcd"
    cut_vcd(full, cut, t0, t1)
    same = cut.read_bytes() == win.read_bytes()
    # multi-threaded full run must also equal the single-threaded one
    multi = art / "multi.vcd"
    rc3, o3 = run([str(replay), "vcd", str(rec), *irf, "-o", str(multi), "--threads", str(os.cpu_count()), "--interval", str(args.interval)])
    same_multi = multi.read_bytes() == full.read_bytes()
    print(f"window == cut of full single-threaded: {same}; multi-threaded full == single-threaded full: {same_multi}")
    sys.exit(0 if (same and same_multi and rc1 == rc2 == rc3 == 0) else 1)


def cmd_truncate(args):
    case = one_case(args)
    art = Path(args.out).resolve() / (case["name"].replace(":", "_") + "_trunc")
    shutil.rmtree(art, ignore_errors=True)
    art.mkdir(parents=True)
    plus = case_overrides(case, args)
    with LOCKS[case["dir"]]:
        rec, replay = record_case(case, art, plus, args, kill_at=args.kill_bytes)
    irf = ["--ir", str(ir_file(case))]
    full = art / "full.rec"
    size = rec.stat().st_size
    rc, out = run([str(replay), "index", str(rec)])
    print(out)
    tr = art / "trunc.vcd"
    rc2, o2 = run([str(replay), "vcd", str(rec), *irf, "-o", str(tr)])
    print(o2)
    m = re.search(r"valid_end=(\d+) truncated=(\d)", out)
    valid_end = int(m[1])
    prefix_ok = rec.read_bytes()[:valid_end] == full.read_bytes()[:valid_end]
    rc3, out3 = run([str(replay), "index", str(full), "--keyframes"])
    print(f"killed recording: {size} bytes, valid_end {valid_end}, truncated={m[2]}, complete records are a prefix of the full run: {prefix_ok}")
    # same window from both: everything strictly before the last record time is identical
    rc4, o4 = run([str(replay), "info", str(rec), "--keyframes"])
    # the lag write of a domain's next (missing) EDGE lands at that domain's last EDGE time, so the
    # reconstruction is complete for t < min over domains of the last EDGE time
    last_edges = [int(x) for x in re.findall(r"clock \d+: \d+ edges, last at (-?\d+)", o4) if int(x) >= 0]
    t_safe = min(last_edges) - 1
    a, b = art / "w_trunc.vcd", art / "w_full.vcd"
    run([str(replay), "vcd", str(rec), *irf, "-o", str(a), "--from", "0", "--to", str(t_safe)])
    run([str(replay), "vcd", str(full), *irf, "-o", str(b), "--from", "0", "--to", str(t_safe)])
    same = a.read_bytes() == b.read_bytes()
    print(f"VCD up to t={t_safe} equal between the killed and the full recording: {same}")
    sys.exit(0 if (m[2] == "1" and prefix_ok and same and rc2 == 0) else 1)


def cmd_noobs(args):
    """A recording of a compute-only (--dpi-no-observables) model is replayed by an observables-enabled model."""
    case = one_case(args)
    art = Path(args.out).resolve() / (case["name"].replace(":", "_") + "_noobs")
    shutil.rmtree(art, ignore_errors=True)
    art.mkdir(parents=True)
    plus = case_overrides(case, args)
    wd = work_dir(case)
    with LOCKS[case["dir"]]:
        for tag, extra in (("a", ()), ("b", ("DPI_OBSERVABLES=0",))):
            R.run_clean(case["dir"])
            ok, out = make_sim(case, f"{plus} +MATE_DPI_RECORD={art / (tag + '.rec')}", extra=extra)
            if not ok:
                raise SystemExit(f"record run {tag} failed:\n{out[-2000:]}")
            rc, out = run(["make", "replay", "DPI=1", "DPI_BUILD_TARGET=noop", "DPI_BUILD_PRESET=dev", *extra], cwd=wd)
            if rc != 0:
                raise SystemExit(f"make replay {tag} failed:\n{out[-2000:]}")
            shutil.copy(str(gen(case) / "mate-replay"), str(art / f"replay_{tag}"))
    ok = True
    for tag in "ab":
        rc, out = run([str(art / f"replay_{tag}"), "info", str(art / f"{tag}.rec")])
        print(out.splitlines()[1])
    outs = {}
    for name, binary, rec in (("a_a", "a", "a"), ("b_b", "b", "b"), ("b_on_a", "b", "a"), ("a_on_b", "a", "b")):
        rc, out = run([str(art / f"replay_{binary}"), "vcd", str(art / f"{rec}.rec"), "--ir", str(ir_file(case)), "-o", str(art / f"{name}.vcd")])
        print(f"replay binary {binary} (observables {'on' if binary == 'a' else 'off build, replay lib on'}) on recording {rec}: rc={rc}")
        ok &= rc == 0
        outs[name] = (art / f"{name}.vcd").read_bytes() if rc == 0 else b""
    same = len(set(outs.values())) == 1 and outs["a_a"] != b""
    print(f"all four reconstructions identical: {same} ({len(outs['a_a'])} bytes)")
    sys.exit(0 if ok and same else 1)


def cmd_perf(args):
    case = one_case(args)
    art = Path(args.out).resolve() / (case["name"].replace(":", "_") + "_perf")
    shutil.rmtree(art, ignore_errors=True)
    art.mkdir(parents=True)
    plus = case_overrides(case, args)
    with LOCKS[case["dir"]]:
        rec, replay = record_case(case, art, plus, args)
    irf = ["--ir", str(ir_file(case))]
    print(f"cores: {os.cpu_count()}; recording {rec.stat().st_size} bytes")
    idx = Path(str(rec) + ".idx")
    idx.unlink(missing_ok=True)
    t0 = time.time()
    rc, out = run([str(replay), "index", str(rec)])
    print(f"index pass alone: {time.time() - t0:.3f}s process wall; {out.strip().splitlines()[0]}")
    shm = Path("/dev/shm/mate_replay_perf")
    shm.mkdir(exist_ok=True)
    ncpu = os.cpu_count()
    for where, d in (("disk", art),):
        for threads in sorted({1, 2, 4, 8, ncpu}):
            walls = []
            for rep in range(5):
                out_vcd = d / "p.vcd"
                out_vcd.unlink(missing_ok=True)
                t0 = time.time()
                rc, out = run([str(replay), "vcd", str(rec), *irf, "-o", str(out_vcd), "--threads", str(threads)])
                walls.append(time.time() - t0)
                last = out.strip().splitlines()[-1]
            walls.sort()
            print(f"{where} threads={threads}: process wall median {walls[2]:.2f}s (min {walls[0]:.2f} max {walls[-1]:.2f}), "
                  f"output {out_vcd.stat().st_size} bytes\n    last: {last}")
        (d / "p.vcd").unlink(missing_ok=True)


def cmd_errors(args):
    case = one_case(args)
    art = Path(args.out).resolve() / (case["name"].replace(":", "_") + "_errors")
    shutil.rmtree(art, ignore_errors=True)
    art.mkdir(parents=True)
    plus = case_overrides(case, args)
    with LOCKS[case["dir"]]:
        rec, replay = record_case(case, art, plus, args)
    irf = ["--ir", str(ir_file(case))]
    other = [c for c in R.load_test_cases() if c["kind"] == "simulate" and c["name"] == args.other][0]
    ok = True
    def expect(label, rc, out, needle):
        nonlocal ok
        good = rc != 0 and needle in out
        ok &= good
        print(f"{'OK  ' if good else 'FAIL'} {label}: rc={rc} {out.strip().splitlines()[-1] if out.strip() else ''}")
    run([str(replay), "index", str(rec)])
    # stale index: the recording changed after the index was built
    data = bytearray(rec.read_bytes())
    # flip a bit in the last byte of the INIT record (the last Q slot's value): still a valid recording
    body_len = int.from_bytes(data[12:20], "little")
    ro = 20 + body_len
    first = data[ro]
    ln, hdr_len = first >> 3, 1
    if ln == 31:
        ln, shift, k = 0, 0, ro + 1
        while True:
            b = data[k]
            ln |= (b & 0x7F) << shift
            shift += 7
            k += 1
            if not b & 0x80:
                break
        hdr_len = k - ro
    data[ro + hdr_len + ln - 1] ^= 0x01
    stale = art / "stale.rec"
    stale.write_bytes(data)
    shutil.copy(str(rec) + ".idx", str(stale) + ".idx")
    rc, out = run([str(replay), "vcd", str(stale), *irf, "-o", str(art / "s.vcd"), "--no-rebuild-index"])
    expect("stale index rejected", rc, out, "cannot be used")
    rc, out = run([str(replay), "vcd", str(rec), *irf, "-o", str(art / "s.vcd")])
    print(f"{'OK  ' if rc == 0 else 'FAIL'} valid index reused: rc={rc}")
    ok &= rc == 0
    # truncated-by-one-byte copy of the index's recording: size mismatch
    short = art / "short.rec"
    short.write_bytes(rec.read_bytes()[:-1])
    shutil.copy(str(rec) + ".idx", str(short) + ".idx")
    rc, out = run([str(replay), "vcd", str(short), *irf, "-o", str(art / "s.vcd"), "--no-rebuild-index"])
    expect("index of a different size rejected", rc, out, "recording size")
    # default: a stale index is rebuilt (with a message), never silently used
    rc, out = run([str(replay), "vcd", str(stale), *irf, "-o", str(art / "s.vcd")])
    good = rc == 0 and "index rebuilt" in out
    ok &= good
    print(f"{'OK  ' if good else 'FAIL'} stale index rebuilt with a message: rc={rc}")
    # mismatched IR: patch the ir_hash in the recording header
    patched = bytearray(rec.read_bytes())
    ir = re.search(rb"src-[0-9a-f]+", bytes(patched[:200]))
    start = ir.end() + 1
    patched[start] ^= 0x01  # first char of the ir_hash string (after its length byte)
    bad_ir = art / "badir.rec"
    bad_ir.write_bytes(patched)
    rc, out = run([str(replay), "vcd", str(bad_ir), *irf, "-o", str(art / "s.vcd")])
    expect("recording with another IR hash", rc, out, "is not the IR of the recording")
    rc, out = run([str(replay), "vcd", str(rec), "-o", str(art / "s.vcd")])
    expect("no --ir given", rc, out, "needs --ir")
    other_ir = [p for p in gen(other).glob("*.mateir.json")]
    if other_ir:
        rc, out = run([str(replay), "vcd", str(rec), "--ir", str(other_ir[0]), "-o", str(art / "s.vcd")])
        expect("--ir of another design", rc, out, "is not the IR of the recording")
    rc, out = run([str(replay), "vcd", str(rec), "--ir", str(art / "missing.json"), "-o", str(art / "s.vcd")])
    expect("--ir file missing", rc, out, "cannot open the IR file")
    # model of another test
    other_replay = gen(other) / "mate-replay"
    if not other_replay.exists():
        rc0, o0 = run(["make", "replay", "DPI=1", "DPI_BUILD_TARGET=noop", "DPI_BUILD_PRESET=dev"], cwd=work_dir(other))
    rc, out = run([str(other_replay), "vcd", str(rec), *irf, "-o", str(art / "s.vcd")])
    expect("replay binary of another design", rc, out, "does not match this replay model")
    sys.exit(0 if ok else 1)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("mode", choices=("suite", "window", "truncate", "perf", "errors", "noobs", "selftest"))
    ap.add_argument("--test", action="append")
    ap.add_argument("--other")
    ap.add_argument("--require", action="append", choices=SELFTEST_KINDS,
                    help="selftest: a tampering kind that must have a compared candidate (repeatable)")
    ap.add_argument("-j", "--jobs", type=int, default=os.cpu_count() or 1)
    ap.add_argument("--out", default=str(REPO_ROOT / "build" / "replay_accept"))
    ap.add_argument("--threads", type=int, default=2, help="replay threads per case in the suite")
    ap.add_argument("--query-ibex", action="store_true", help="suite: also run the window-query accept on ibex_top:coremark")
    ap.add_argument("--no-exceptions", action="store_true", help="suite: ignore tests/dpi_replay_exceptions.cfg (shows which exceptions are still needed)")
    ap.add_argument("--keep", action="store_true", help="keep the VCDs of passing suite cases")
    ap.add_argument("--cycles", type=int, default=50000)
    ap.add_argument("--full-cycles", action="store_true")
    ap.add_argument("--interval", type=int, default=64)
    ap.add_argument("--kill-bytes", type=int, default=2_000_000)
    args = ap.parse_args()
    try:
        {"suite": cmd_suite, "window": cmd_window, "truncate": cmd_truncate, "perf": cmd_perf, "errors": cmd_errors, "noobs": cmd_noobs, "selftest": cmd_selftest}[args.mode](args)
    except RuntimeError as e:
        sys.exit(f"FAIL: {e}")


if __name__ == "__main__":
    main()
