#!/usr/bin/env python3
"""Acceptance checks of the offline reconstruction (src/replay, tools: mate-replay).

Run inside the dev container (scripts/docker-run.sh), after 'make dev', from the repo root:

  python tests/check_dpi_replay.py suite  [-j N] [--test NAME ...] [--out DIR]
      For every PASS regression case: record (+MATE_DPI_RECORD), build mate-replay ('make replay'),
      index + reconstruct (flat and hierarchical), run the MATE_DPI_TRACE oracle (flat and
      hierarchical) and compare the reconstructed VCD with BOTH oracles (the DPI trace and the Verilator
      RTL VCD) at the frame points; also checks that the signal names / hierarchy of the reconstruction
      equal the tracer's. Written exceptions: tests/dpi_replay_exceptions.cfg.
  python tests/check_dpi_replay.py selftest --test NAME [--out DIR]
      comparator self-tests: a tampered oracle that differs for the whole run must FAIL (also with a settle
      window); a difference only inside the settle window must PASS (excused).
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


def make_sim(case, plusargs, generate_tb=True, extra=()):
    cmd = ["make", "simulate", "DPI=1", "DPI_BUILD_TARGET=noop", "DPI_BUILD_PRESET=dev",
           f"GENERATE_TB={1 if generate_tb else 0}", *extra]
    if plusargs.strip():
        cmd.append(f"PLUSARGS={plusargs.strip()}")
    rc, out = run(cmd, cwd=work_dir(case))
    ok = rc == 0 and "PASS: 100% match" in out and "DPI and RTL mismatched" not in out
    if ok and case.get("require") and case["require"] not in out:
        ok = False
    return ok, out


def load_exceptions():
    """name, kind, oracle ('trace' | 'rtl' | 'both'), target, reason; kind: 'ignore' (target = signal path prefix),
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
            parts = line.split(maxsplit=4)
            if len(parts) != 5:
                raise RuntimeError(f"{EXCEPTIONS}: bad line '{line}' (name ignore|skip oracle target reason)")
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


def parse_compare(out):
    m = re.search(r"signals=(\d+) mapped=(\d+) name-unmapped\(in \w+\)=(\d+) missing-in-recon=(\d+)", out)
    n = re.search(r"compared=(\d+) never-checked=(\d+) ignored=(\d+).*checks=(\d+)", out)
    pm = re.search(r"parameters: mapped=(\d+) compared=(\d+)", out)
    k = re.search(r"mismatching signals=(\d+) mismatching checks=(\d+)", out)
    if not (m and n and k):
        return None
    return dict(signals=int(m[1]), mapped=int(m[2]), unmapped=int(m[3]), missing_recon=int(m[4]),
                compared=int(n[1]), never=int(n[2]), ignored=int(n[3]), checks=int(n[4]),
                params_mapped=int(pm[1]) if pm else 0, params_compared=int(pm[2]) if pm else 0,
                bad_sigs=int(k[1]), bad_checks=int(k[2]))


def case_overrides(case, args):
    plus = case["plusargs"]
    if case["name"] == "ibex_top:coremark" and not args.full_cycles:
        # trace oracles of the full 569k-cycle run are ~3.6 GB of VCD; 50k cycles is the acceptance size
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
    with LOCKS[case["dir"]]:
        t0 = time.time()
        R.run_clean(case["dir"])
        rec = art / "run.rec"
        ok, out = make_sim(case, f"{plus} +MATE_DPI_RECORD={rec}")
        if not ok or not rec.exists():
            res["notes"].append("record run failed:\n" + out[-3000:])
            return res
        waves = wd / "waves.vcd"
        rtl_vcd = art / "rtl.vcd"
        if waves.exists():
            shutil.move(str(waves), str(rtl_vcd))
        rc, out = run(["make", "replay", "DPI=1", "DPI_BUILD_TARGET=noop", "DPI_BUILD_PRESET=dev"], cwd=wd)
        if rc != 0 or not replay.exists():
            res["notes"].append("make replay failed:\n" + out[-3000:])
            return res
        # the case's generated dir is wiped by the next case of the same test dir: keep our own copy
        replay_copy = art / "mate-replay"
        shutil.copy(str(replay), str(replay_copy))
        replay = replay_copy
        rc, out = run([str(replay), "index", str(rec)])
        if rc != 0:
            res["notes"].append("index failed:\n" + out[-2000:])
            return res
        for flat in (True, False):
            tag = "flat" if flat else "hier"
            rc, out = run([str(replay), "vcd", str(rec), "-o", str(art / f"recon_{tag}.vcd")] + (["--flat"] if flat else [])
                          + ["--threads", str(args.threads)])
            if rc != 0:
                res["notes"].append(f"vcd {tag} failed:\n" + out[-3000:])
                return res
            if flat:
                res["replay_stats"] = out.strip().splitlines()[-1]
        # oracle 1: the DPI tracer (flat and hierarchical runs; same stimulus)
        for flat in (True, False):
            tag = "flat" if flat else "hier"
            tr = art / f"trace_{tag}.vcd"
            ok, out = make_sim(case, f"{plus} +MATE_DPI_TRACE={tr}" + (" +MATE_DPI_TRACE_FLAT=1" if flat else ""), generate_tb=False)
            if not ok:
                res["notes"].append(f"trace {tag} run failed:\n" + out[-3000:])
                return res
            (wd / "waves.vcd").unlink(missing_ok=True)
            a = header_vars(art / f"recon_{tag}.vcd")
            b = header_vars(tr)
            if a != b:
                only_r = list((a - b).items())[:5]
                only_t = list((b - a).items())[:5]
                res["notes"].append(f"names ({tag}) differ: recon-only {only_r} trace-only {only_t}")
                res["names_" + tag] = False
            else:
                res["names_" + tag] = True
    # comparisons need no lock (artifacts only)
    skips = {(e[2]) for e in exceptions if e[0] == name and e[1] == "skip"}
    top = f"{name_module(case)}_dpi"
    # (key, exception oracle, oracle VCD, oracle scope, recon VCD, hierarchical recon)
    plan = (("trace", "trace", art / "trace_flat.vcd", top, art / "recon_flat.vcd", False),
            ("trace_hier", "trace", art / "trace_hier.vcd", top, art / "recon_hier.vcd", True),
            ("rtl", "rtl", art / "rtl.vcd", "tb.uut", art / "recon_flat.vcd", False))
    for key, orc, vcd, scope, recon, hier in plan:
        if orc in skips or "both" in skips:
            res[key] = "skipped"
            continue
        if not vcd.exists():
            res["notes"].append(f"{key} oracle VCD missing")
            res[key] = None
            continue
        cmd = [str(replay), "compare", str(art / "run.rec"), "--recon", str(recon), "--oracle", str(vcd),
               "--oracle-scope", scope, "--label", key, "--verbose"] + (["--hier"] if hier else [])
        for e in exceptions:
            if e[0] != name or e[2] not in (orc, "both"):
                continue
            if e[1] == "ignore":
                cmd += ["--ignore", f"{e[3]}::{e[4]}"]
            elif e[1] == "unchecked":
                cmd += ["--allow-unchecked", f"{e[3]}::{e[4]}"]
            elif e[1] == "settle":
                cmd += ["--settle-ps", e[3], "--settle-reason", e[4]]
        rc, out = run(cmd)
        info = parse_compare(out)
        res[key] = info
        (art / f"compare_{key}.txt").write_text(out)
        if info is None or rc != 0:
            res["notes"].append(f"compare {key} failed (rc={rc}):\n" + out[-2500:])
    keys = [p[0] for p in plan]
    res["ok"] = (all(res.get(k) is not None for k in keys)
                 and all(isinstance(res[k], str) or (res[k]["bad_sigs"] == 0 and res[k]["never"] == 0 and res[k]["compared"] > 0)
                         for k in keys)
                 and res.get("names_flat") and res.get("names_hier"))
    res["seconds"] = round(time.time() - t0, 1)
    if res["ok"] and not args.keep:
        for f in art.glob("*.vcd"):
            f.unlink()
    return res


def name_module(case):
    # the DPI wrapper's top scope is <test dir>_dpi (MODULE_NAME in tests/common/verilator.mk)
    return case["dir"]


def suite_selftest(args):
    """The comparator selftest (on apb_gpio) is part of the suite: a comparator that cannot fail proves nothing."""
    st = argparse.Namespace(**vars(args))
    st.test = ["apb_gpio"]
    print("== comparator selftest (apb_gpio) ==", flush=True)
    try:
        cmd_selftest(st)
    except SystemExit as e:
        if e.code not in (0, None):
            print("comparator selftest FAILED: suite fails", flush=True)
            sys.exit(1)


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


def cmd_suite(args):
    suite_selftest(args)
    cases = [c for c in R.load_test_cases() if c["kind"] == "simulate"]
    cases = R.filter_cases_by_name(cases, args.test)
    exceptions = load_exceptions()
    out_dir = Path(args.out)
    out_dir.mkdir(parents=True, exist_ok=True)
    results = []
    with ThreadPoolExecutor(max_workers=args.jobs) as pool:
        for r in pool.map(lambda c: suite_case(c, args, exceptions), cases):
            results.append(r)
            flag = "PASS" if r["ok"] else "FAIL"
            def cov(x):
                if isinstance(x, str):
                    return "skip"
                if x is None:
                    return "-"
                return f"{x['compared']}/{x['signals']} (unmapped {x['unmapped']} never {x['never']} params {x['params_compared']}/{x['params_mapped']})"
            print(f"{flag} {r['name']}: trace {cov(r.get('trace'))} trace-hier {cov(r.get('trace_hier'))} rtl {cov(r.get('rtl'))} names flat={r.get('names_flat')} hier={r.get('names_hier')} "
                  f"{r.get('replay_stats', '')}", flush=True)
            for n in r["notes"]:
                print("    " + n.replace("\n", "\n    "), flush=True)
    (out_dir / "summary.json").write_text(json.dumps(results, indent=1, default=str))
    bad = [r for r in results if not r["ok"]]
    tot = lambda o, k: sum(r[o][k] for r in results if isinstance(r.get(o), dict))
    print(f"\n{len(results) - len(bad)}/{len(results)} cases pass")
    for o in ("trace", "trace_hier", "rtl"):
        print(f"  {o}: params-compared={tot(o, 'params_compared')}/{tot(o, 'params_mapped')} signals={tot(o, 'signals')} mapped={tot(o, 'mapped')} compared={tot(o, 'compared')} "
              f"name-unmapped={tot(o, 'unmapped')} never-checked={tot(o, 'never')} ignored={tot(o, 'ignored')} "
              f"checks={tot(o, 'checks')} mismatching-signals={tot(o, 'bad_sigs')}")
    qbad = suite_query_checks(args, out_dir)
    sys.exit(1 if bad or qbad else 0)


def vcd_ps_per_tick(lines):
    for i, l in enumerate(lines):
        if l.startswith("$timescale"):
            ts = "".join(lines[i:i + 3]).replace("$timescale", "").replace("$end", "").split()
            ts = "".join(ts)
            m = re.match(r"(\d+)(fs|ps|ns|us|ms|s)", ts)
            return int(m[1]) * {"ps": 1, "ns": 1000, "us": 10**6, "ms": 10**9, "s": 10**12}[m[2]]
    raise RuntimeError("no timescale")


def cmd_selftest(args):
    """Comparator self-tests on a tampered copy of the trace oracle: a constant signal flipped for the WHOLE run
    must fail (also with a settle window covering its first checks); flipped only up to the end of the settle
    window must pass (excused)."""
    case = one_case(args)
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
        recon = art / "recon_flat.vcd"
        rc, out = run([str(replay), "vcd", str(rec), "--flat", "-o", str(recon)])
        if rc != 0:
            raise SystemExit("vcd failed:\n" + out[-2000:])
        trace = art / "trace_flat.vcd"
        ok, out = make_sim(case, f"{plus} +MATE_DPI_TRACE={trace} +MATE_DPI_TRACE_FLAT=1", generate_tb=False)
        if not ok:
            raise SystemExit("trace run failed:\n" + out[-2000:])
    scope = name_module(case) + "_dpi"

    def compare(oracle, extra=()):
        rc, out = run([str(replay), "compare", str(rec), "--recon", str(recon), "--oracle", str(oracle), "--oracle-scope", scope,
                       "--label", "selftest", *extra])
        return rc, out

    rc, out = compare(trace)
    good = True
    print(f"untampered oracle: rc={rc} (expect 0)")
    good &= rc == 0
    lines = trace.read_text().split("\n")
    ps = vcd_ps_per_tick(lines)
    hdr_end = next(i for i, l in enumerate(lines) if l.startswith("$enddefinitions"))
    widths = {}
    names = {}
    for l in lines[:hdr_end]:
        t = l.split()
        if t and t[0] == "$var":
            widths[t[3]] = int(t[2])
            names[t[3]] = t[4]
    times = [(i, int(l[1:])) for i, l in enumerate(lines) if i > hdr_end and l.startswith("#")]
    pos = collections.defaultdict(list)
    for i in range(hdr_end, len(lines)):
        l = lines[i]
        if not l or l[0] == "#":
            continue
        if l[0] in "bB":
            v, c = l[1:].split()
        elif l[0] in "01":
            c = l[1:]
        else:
            continue
        pos[c].append(i)

    def flip(l):
        if l[0] in "bB":
            v, c = l[1:].split()
            if not set(v) <= set("01"):
                return None
            return "b" + v[:-1] + ("0" if v[-1] == "1" else "1") + " " + c
        return ("0" if l[0] == "1" else "1") + l[1:]

    tend = times[-1][1]
    # the settle window ends at the first time group at or after a quarter of the run (a group of the oracle)
    win_i, win_t = next((i, t) for i, t in times if t >= tend // 4 and t > 0)
    settle_ps = win_t * ps
    done = 0
    for c, ps_list in pos.items():
        if len(ps_list) != 1 or done >= 3:
            continue
        i0 = ps_list[0]
        bad_line = flip(lines[i0])
        if bad_line is None:
            continue
        # (1) constant difference for the whole run
        whole = list(lines)
        whole[i0] = bad_line
        wp = art / f"whole_{done}.vcd"
        wp.write_text("\n".join(whole))
        rc1, o1 = compare(wp)
        if rc1 == 0:
            continue  # this signal is not compared (unmapped / never checked): try the next constant
        rc2, o2 = compare(wp, ("--settle-ps", str(settle_ps), "--settle-reason", "selftest"))
        # (2) different only up to the end of the settle window
        part = list(lines)
        part[i0] = bad_line
        part.insert(win_i + 1, lines[i0])  # restored at the first group of the window end
        pp = art / f"part_{done}.vcd"
        pp.write_text("\n".join(part))
        rc3, o3 = compare(pp, ("--settle-ps", str(settle_ps), "--settle-reason", "selftest"))
        rc4, o4 = compare(pp)
        print(f"signal {names[c]} (width {widths[c]}) tampered at line {i0}:")
        print(f"  differs whole run, no settle:           rc={rc1} (expect != 0)")
        print(f"  differs whole run, settle <= {settle_ps} ps: rc={rc2} (expect != 0)")
        print(f"  differs only until {settle_ps} ps, settle: rc={rc3} (expect 0)")
        print(f"  differs only until {settle_ps} ps, no settle: rc={rc4} (expect != 0)")
        good &= rc1 != 0 and rc2 != 0 and rc3 == 0 and rc4 != 0
        done += 1
    if done == 0:
        print("no constant compared signal found to tamper")
        good = False
    print("SELFTEST " + ("PASS" if good else "FAIL"))
    sys.exit(0 if good else 1)


def record_case(case, art, plus, args, kill_at=None):
    """Record run of one case; returns (recording path, replay binary). With kill_at, runs the model binary
    directly and kill -9s it once the recording reaches that many bytes."""
    wd = work_dir(case)
    rec = art / "run.rec"
    if kill_at is None:
        R.run_clean(case["dir"])
        ok, out = make_sim(case, f"{plus} +MATE_DPI_RECORD={rec}")
        if not ok:
            raise RuntimeError("record run failed:\n" + out[-2000:])
    else:
        ok, out = make_sim(case, f"{plus} +MATE_DPI_RECORD={art / 'full.rec'}")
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
        os.killpg(p.pid, signal.SIGKILL)
        p.wait()
    rc, out = run(["make", "replay", "DPI=1", "DPI_BUILD_TARGET=noop", "DPI_BUILD_PRESET=dev"], cwd=wd)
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
    rc1, o1 = run([str(replay), "vcd", str(rec), "--flat", "-o", str(full), "--threads", "1", "--interval", str(args.interval)])
    win = art / "window.vcd"
    rc2, o2 = run([str(replay), "vcd", str(rec), "--flat", "-o", str(win), "--threads", "4", "--from", str(t0), "--to", str(t1),
                   "--interval", str(args.interval)])
    print(o1.strip().splitlines()[-1] if o1.strip() else o1)
    print(o2.strip().splitlines()[-1] if o2.strip() else o2)
    cut = art / "cut.vcd"
    cut_vcd(full, cut, t0, t1)
    same = cut.read_bytes() == win.read_bytes()
    # multi-threaded full run must also equal the single-threaded one
    multi = art / "multi.vcd"
    rc3, o3 = run([str(replay), "vcd", str(rec), "--flat", "-o", str(multi), "--threads", str(os.cpu_count()), "--interval", str(args.interval)])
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
    full = art / "full.rec"
    size = rec.stat().st_size
    rc, out = run([str(replay), "index", str(rec)])
    print(out)
    tr = art / "trunc.vcd"
    rc2, o2 = run([str(replay), "vcd", str(rec), "--flat", "-o", str(tr)])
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
    run([str(replay), "vcd", str(rec), "--flat", "-o", str(a), "--from", "0", "--to", str(t_safe)])
    run([str(replay), "vcd", str(full), "--flat", "-o", str(b), "--from", "0", "--to", str(t_safe)])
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
        rc, out = run([str(art / f"replay_{binary}"), "vcd", str(art / f"{rec}.rec"), "--flat", "-o", str(art / f"{name}.vcd")])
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
                rc, out = run([str(replay), "vcd", str(rec), "--flat", "-o", str(out_vcd), "--threads", str(threads)])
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
    rc, out = run([str(replay), "vcd", str(stale), "--flat", "-o", str(art / "s.vcd"), "--no-rebuild-index"])
    expect("stale index rejected", rc, out, "cannot be used")
    rc, out = run([str(replay), "vcd", str(rec), "--flat", "-o", str(art / "s.vcd")])
    print(f"{'OK  ' if rc == 0 else 'FAIL'} valid index reused: rc={rc}")
    ok &= rc == 0
    # truncated-by-one-byte copy of the index's recording: size mismatch
    short = art / "short.rec"
    short.write_bytes(rec.read_bytes()[:-1])
    shutil.copy(str(rec) + ".idx", str(short) + ".idx")
    rc, out = run([str(replay), "vcd", str(short), "--flat", "-o", str(art / "s.vcd"), "--no-rebuild-index"])
    expect("index of a different size rejected", rc, out, "recording size")
    # default: a stale index is rebuilt (with a message), never silently used
    rc, out = run([str(replay), "vcd", str(stale), "--flat", "-o", str(art / "s.vcd")])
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
    rc, out = run([str(replay), "vcd", str(bad_ir), "--flat", "-o", str(art / "s.vcd")])
    expect("recording with another IR hash", rc, out, "does not match this replay model")
    # model of another test
    other_replay = gen(other) / "mate-replay"
    if not other_replay.exists():
        rc0, o0 = run(["make", "replay", "DPI=1", "DPI_BUILD_TARGET=noop", "DPI_BUILD_PRESET=dev"], cwd=work_dir(other))
    rc, out = run([str(other_replay), "vcd", str(rec), "--flat", "-o", str(art / "s.vcd")])
    expect("replay binary of another design", rc, out, "does not match this replay model")
    sys.exit(0 if ok else 1)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("mode", choices=("suite", "window", "truncate", "perf", "errors", "noobs", "selftest"))
    ap.add_argument("--test", action="append")
    ap.add_argument("--other")
    ap.add_argument("-j", "--jobs", type=int, default=os.cpu_count() or 1)
    ap.add_argument("--out", default=str(REPO_ROOT / "build" / "replay_accept"))
    ap.add_argument("--threads", type=int, default=2, help="replay threads per case in the suite")
    ap.add_argument("--query-ibex", action="store_true", help="suite: also run the window-query accept on ibex_top:coremark")
    ap.add_argument("--keep", action="store_true", help="keep the VCDs of passing suite cases")
    ap.add_argument("--cycles", type=int, default=50000)
    ap.add_argument("--full-cycles", action="store_true")
    ap.add_argument("--interval", type=int, default=64)
    ap.add_argument("--kill-bytes", type=int, default=2_000_000)
    args = ap.parse_args()
    {"suite": cmd_suite, "window": cmd_window, "truncate": cmd_truncate, "perf": cmd_perf, "errors": cmd_errors, "noobs": cmd_noobs, "selftest": cmd_selftest}[args.mode](args)


if __name__ == "__main__":
    main()
