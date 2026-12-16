#!/usr/bin/env python3
"""Acceptance of the window query CLI of mate-replay ('mate-replay query' / 'list', src/replay/query.cpp).

Run inside the dev container (scripts/docker-run.sh), after 'make dev', from the repo root:

  python tests/check_dpi_query.py accept --test CASE [--samples N] [--out DIR]
      Records CASE (+MATE_DPI_RECORD), builds mate-replay, reconstructs the full plain and hierarchical VCD
      (single-threaded, the step-2 oracle) and checks N random (signal, window) samples of 'query' against
      it (value at T0 = last VCD change <= T0, then every change in (T0, T1]; windows start mid-segment and
      cross keyframes) plus --at-edges tables (values at t^- of every EDGE of a clock). Keeps the artifacts.
  python tests/check_dpi_query.py perf --test CASE [--out DIR]     (after accept; the same artifacts)
      1000-cycle single-signal queries: median of 10 and the seek / replay / eval / format split.
  python tests/check_dpi_query.py errors --test CASE [--out DIR]   (after accept)
      unknown signal, window outside the recording, stale index, truncated recording.
"""
import argparse
import bisect
import random
import re
import shutil
import statistics
import subprocess
import sys
import time
from pathlib import Path

TESTS_DIR = Path(__file__).resolve().parent
sys.path.insert(0, str(TESTS_DIR))
import check_dpi_replay as C  # noqa: E402
import regression as R  # noqa: E402


def case_of(name):
    cases = [c for c in R.load_test_cases() if c["kind"] == "simulate" and c["name"] == name]
    if not cases:
        raise SystemExit(f"unknown test {name}")
    return cases[0]


def art_dir(args):
    return Path(args.out).resolve() / args.test.replace(":", "_")


def irof(replay):
    """The MateIR next to a replay binary (a copy 'model.mateir.json', or the generated '<top>.mateir.json')."""
    d = Path(replay).parent
    if (d / "model.mateir.json").exists():
        return d / "model.mateir.json"
    files = sorted(d.glob("*.mateir.json"))
    if len(files) != 1:
        raise RuntimeError(f"expected one IR file next to {replay}, found {files}")
    return files[0]


def sh(cmd, **kw):
    cmd = [str(c) for c in cmd]
    if len(cmd) > 1 and cmd[1] in ("query", "list") and "--ir" not in cmd:
        cmd += ["--ir", str(irof(cmd[0]))]
    return C.run(cmd, **kw)


def hex_of(bits, width):
    if "x" in bits or "z" in bits:
        return "x"
    return "0x" + format(int(bits, 2), "0%dx" % ((width + 3) // 4))


def parse_vcd(path, wanted_names):
    """Header names -> (id, width); then the (time, value) changes of the ids of 'wanted_names'."""
    names = {}
    dups = set()
    scopes = []
    with open(path, "r", errors="replace") as f:
        for line in f:
            if line.startswith("$scope"):
                scopes.append(line.split()[2])
            elif line.startswith("$upscope"):
                scopes.pop()
            elif line.startswith("$var"):
                p = line.split()
                key = ".".join(scopes[1:] + [p[4]])
                if key in names and names[key][0] != p[3]:
                    dups.add(key)
                names[key] = (p[3], int(p[2]))
            elif line.startswith("$enddefinitions"):
                break
        want_ids = {}
        for n in wanted_names:
            if n in names:
                want_ids.setdefault(names[n][0], []).append(n)
        series = {n: [] for n in wanted_names if n in names}
        t = 0
        for line in f:
            c = line[0]
            if c == "#":
                t = int(line[1:])
            elif c == "b":
                v, i = line[1:].split()
                for n in want_ids.get(i, ()):
                    series[n].append((t, hex_of(v, names[n][1])))
            elif c in "01xz":
                i = line[1:].strip()
                for n in want_ids.get(i, ()):
                    series[n].append((t, hex_of(c, 1)))
    return names, series, dups


def vcd_end(path):
    with open(path, "rb") as f:
        f.seek(0, 2)
        f.seek(max(0, f.tell() - (1 << 16)))
        tail = f.read().decode(errors="replace")
    return max(int(m) for m in re.findall(r"^#(\d+)$", tail, re.M))


def value_at(series, t, strict):
    """Last value with time <= t (strict: < t); consecutive duplicates do not matter."""
    times = [x[0] for x in series]
    i = (bisect.bisect_left(times, t) if strict else bisect.bisect_right(times, t)) - 1
    return series[i][1] if i >= 0 else "x"


def changes(series, t0, t1):
    out = []
    cur = value_at(series, t0, False)
    for t, v in series:
        if t0 < t <= t1 and v != cur:
            out.append((t, v))
            cur = v
    return out


def parse_query(text):
    chg, cols, rows = [], [], []
    for line in text.splitlines():
        if line.startswith("# columns:"):
            cols = line.split()[2:]
        elif line.startswith("#") or line.startswith("mate-replay"):
            continue
        elif cols:
            rows.append(line.split())
        else:
            t, n, v = line.split()
            chg.append((int(t), n, v))
    return chg, cols, rows


def list_names(replay, rec, hier):
    rc, out = sh([replay, "list", rec] + (["--hier"] if hier else []))
    if rc != 0:
        raise RuntimeError(out)
    res = []
    for line in out.splitlines():
        n, w, d = line.rsplit(" ", 2)
        res.append((n, int(w), d))
    return res


def prepare(args):
    case = case_of(args.test)
    art = art_dir(args)
    if (art / "mate-replay").exists() and (art / "plain.vcd").exists() and not args.redo:
        return case, art
    shutil.rmtree(art, ignore_errors=True)
    art.mkdir(parents=True)
    plus = C.case_overrides(case, args)
    with C.LOCKS[case["dir"]]:
        rec, replay = C.record_case(case, art, plus, args)
        shutil.copy(str(replay), str(art / "mate-replay"))
        shutil.copy(str(C.ir_file(case)), str(art / "model.mateir.json"))
    replay = art / "mate-replay"
    rc, out = sh([replay, "index", rec, "--interval", str(args.interval), "--keyframes"])
    print(out.splitlines()[0] if out else out)
    for tag, flags in (("plain", ["--ir", str(art / "model.mateir.json")]), ("hier", ["--hier"])):
        rc, out = sh([replay, "vcd", rec, "-o", art / f"{tag}.vcd", "--threads", "1"] + flags)
        if rc != 0:
            raise RuntimeError(out)
    return case, art


def run_query(replay, rec, qargs):
    rc, out = sh([replay, "query", rec] + qargs)
    return rc, out


def check_packed_members(replay, rec, art, end):
    # outer_t has a two-bit header, two three-bit responses, and a one-bit trailer.
    # The ascending array puts element zero at the more significant end.
    fields = {"o3.arr": (1, 6), "o3.arr[0]": (4, 3), "o3.arr[0].code": (4, 2)}
    _, series, _ = parse_vcd(art / "plain.vcd", {"o3", "a$q", "a_q"})
    _, grouped, _ = parse_vcd(art / "hier.vcd", {"flops.a_q.d"})
    if set(series) != {"o3", "a$q", "a_q"} or "flops.a_q.d" not in grouped:
        print("FAIL packed member test: missing packed vector, dollar identifier, or grouped flop D oracle")
        return False

    t0 = end // 2 + 1
    expected = dict(grouped)
    expected.update({n: series[n] for n in ("a$q", "a_q")})
    for name, (lsb, width) in fields.items():
        expected[name] = [
            (t, "x" if v == "x" else hex_of(format((int(v, 16) >> lsb) & ((1 << width) - 1), f"0{width}b"), width))
            for t, v in series["o3"]
        ]
    rc, out = run_query(replay, rec, ["--signals", ",".join(expected), "--from", str(t0), "--to", str(end)])
    if rc != 0:
        print("FAIL packed member query", out[-500:])
        return False
    got, _, _ = parse_query(out)
    ok = True
    for name, values in expected.items():
        want = [(t0, value_at(values, t0, False))] + changes(values, t0, end)
        if [(t, v) for t, n, v in got if n == name] != want:
            print(f"FAIL packed member test at {t0}: {name} differs from the VCD")
            ok = False
    return ok


def cmd_accept(args):
    case, art = prepare(args)
    replay, rec = art / "mate-replay", art / "run.rec"
    rng = random.Random(args.seed)
    rc, info = sh([replay, "info", rec])
    edges = [(int(a), int(b)) for a, b in re.findall(r"clock \d+: (\d+) edges, last at (-?\d+)", info)]
    tot_ticks = max(b for a, b in edges)
    period = max(1, tot_ticks // max(a for a, b in edges))
    ok = True
    summary = []
    for tag in ("plain", "hier"):
        hier = tag == "hier"
        vcd = art / f"{tag}.vcd"
        names = list_names(replay, rec, hier)
        end = vcd_end(vcd)
        nsamples = args.samples if not hier else max(40, args.samples // 4)
        # plan: groups of 1-3 signals sharing a window
        plan = []
        while sum(len(g[0]) for g in plan) < nsamples:
            k = rng.choice((1, 1, 2, 3))
            sigs = [rng.choice(names) for _ in range(k)]
            width = rng.choice((period, 10 * period, 300 * period, 1000 * period, 3000 * period))
            t0 = rng.randint(0, max(0, end - 1))
            plan.append((sigs, t0, min(end, t0 + width)))
        # edge tables: clocks are the non-async / non-static domains
        clocks = sorted({c for n, w, d in names for c in d.split(",") if c not in ("async", "static")})
        eplan = []
        for _ in range(args.edge_samples if clocks else 0):
            clk = rng.choice(clocks)
            pool = [x for x in names if x[2] in (clk, "async")] or names
            sigs = [rng.choice(pool) for _ in range(rng.choice((1, 2, 3)))]
            t0 = rng.randint(0, max(0, end - 1))
            eplan.append((clk, sigs, t0, min(end, t0 + rng.choice((20, 200, 2000)) * period)))
        clk_sig = {}
        for clk in clocks:
            cands = [n for n, w, d in names if w == 1 and (n == clk or n.endswith("." + clk))]
            if cands:
                clk_sig[clk] = cands[0]
        want = {n for g in plan for n, w, d in g[0]} | {n for g in eplan for n, w, d in g[1]} | set(clk_sig.values())
        vnames, series, dups = parse_vcd(vcd, want)
        bad = n_ok = n_skip = 0
        for sigs, t0, t1 in plan:
            sigs = [s for s in sigs if s[0] in series and s[0] not in dups]
            if not sigs:
                n_skip += 1
                continue
            rc, out = run_query(replay, rec, ["--signals", ",".join(s[0] for s in sigs), "--from", str(t0), "--to", str(t1)]
                               )
            if rc != 0:
                print("FAIL query rc", rc, sigs, t0, t1, out[-400:])
                bad += 1
                continue
            chg, _, _ = parse_query(out)
            for n, w, d in sigs:
                got_i = [(t, v) for t, nn, v in chg if nn == n and t == t0]
                got_c = [(t, v) for t, nn, v in chg if nn == n and t > t0]
                exp_i = value_at(series[n], t0, False)
                exp_c = changes(series[n], t0, t1)
                if [v for t, v in got_i] != [exp_i] or got_c != exp_c:
                    bad += 1
                    print(f"MISMATCH {tag} {n} [{t0},{t1}]: init got {got_i} exp {exp_i}; changes got {got_c[:4]}.. exp {exp_c[:4]}.. ({len(got_c)} vs {len(exp_c)})")
                else:
                    n_ok += 1
        e_ok = e_bad = e_clk = 0
        skip = {"no surviving signals": 0, "no clock signal": 0, "empty rows": 0}
        for clk, sigs, t0, t1 in eplan:
            sigs = [s for s in sigs if s[0] in series and s[0] not in dups]
            if not sigs:
                skip["no surviving signals"] += 1
                continue
            rc, out = run_query(replay, rec, ["--signals", ",".join(s[0] for s in sigs), "--from", str(t0), "--to", str(t1), "--at-edges", clk])
            if rc != 0:
                print("FAIL edges rc", rc, clk, sigs, out[-400:])
                e_bad += 1
                continue
            _, cols, rows = parse_query(out)
            names_cols = cols[1:]
            cs = clk_sig.get(clk)
            if not rows:
                skip["empty rows"] += 1
            elif not (cs and cs in series):
                skip["no clock signal"] += 1
            if cs and cs in series and rows:
                tr = [t for t, v in series[cs] if t0 <= t <= t1]
                rise = {t for (t, v), (_, pv) in zip(series[cs][1:], series[cs]) if v == "0x1" and pv != "0x1" and t0 <= t <= t1}
                fall = {t for (t, v), (_, pv) in zip(series[cs][1:], series[cs]) if v == "0x0" and pv != "0x0" and t0 <= t <= t1}
                got_t = {int(r[0]) for r in rows}
                if got_t != rise and got_t != fall:
                    e_bad += 1
                    print(f"EDGE TIMES {tag} clk={clk} [{t0},{t1}]: rows {sorted(got_t)[:5]}.. rise {sorted(rise)[:5]}.. fall {sorted(fall)[:5]}..")
                else:
                    e_clk += 1
            for r in rows:
                t = int(r[0])
                for n, v in zip(names_cols, r[1:]):
                    ex = value_at(series[n], t, True)
                    if ex != v:
                        e_bad += 1
                        print(f"EDGE MISMATCH {tag} clk={clk} {n} t={t}: got {v} exp {ex}")
                    else:
                        e_ok += 1
        if dups:
            d = sorted(dups)[0]
            rc, out = run_query(replay, rec, ["--signals", d, "--from", "0", "--to", str(end)])
            chg, _, _ = parse_query(out) if rc == 0 else ([], [], [])
            shown = {n for t, n, v in chg}
            good = rc == 0 and len(shown) >= 2
            print(f"{'OK  ' if good else 'FAIL'} {tag}: name shared by several signals ({len(dups)} such names) -> shown as {sorted(shown)[:3]}")
            ok &= good
            # their values against the hierarchical VCD (unique names)
            _, hser, _ = parse_vcd(art / "hier.vcd", shown)
            for n in sorted(shown):
                if n not in hser:
                    print(f"FAIL dup {tag} {d}: shown name {n} not in the hierarchical VCD")
                    ok = False
                    continue
                got_i = [v for t, nn, v in chg if nn == n and t == 0]
                got_c = [(t, v) for t, nn, v in chg if nn == n and t > 0]
                exp_i, exp_c = value_at(hser[n], 0, False), changes(hser[n], 0, end)
                if got_i != [exp_i] or got_c != exp_c:
                    print(f"FAIL dup values {tag} {n}: init got {got_i} exp {exp_i}; changes {len(got_c)} vs {len(exp_c)}")
                    ok = False
                else:
                    print(f"OK   dup values {tag} {n}: {len(exp_c)} changes match the hierarchical VCD")
        summary.append(f"{tag}: {n_ok} value samples ok, {bad} bad, {n_skip} skipped (not in VCD); edge cells {e_ok} ok {e_bad} bad, {e_clk} tables with row times == clock-signal edges "
                       f"({len(eplan)} tables: {len(eplan) - sum(skip.values())} checked, {sum(skip.values())} skipped ("
                       + ", ".join(f"{k}: {v}" for k, v in skip.items() if v) + "))")
        ok &= bad == 0 and e_bad == 0 and n_ok > 0
    if args.test == "packed_array_of_structs":
        ok &= check_packed_members(replay, rec, art, vcd_end(art / "plain.vcd"))
    print(f"{args.test}: " + " | ".join(summary))
    print("PASS" if ok else "FAIL")
    sys.exit(0 if ok else 1)


def cmd_perf(args):
    case, art = prepare(args)
    replay, rec = art / "mate-replay", art / "run.rec"
    rc, out = sh([replay, "index", rec])  # the default keyframe interval (accept uses a small one)
    print(out.splitlines()[0])
    rc, info = sh([replay, "info", rec])
    edges = [(int(a), int(b)) for a, b in re.findall(r"clock \d+: (\d+) edges, last at (-?\d+)", info)]
    end = max(b for a, b in edges)
    names = list_names(replay, rec, True)
    rng = random.Random(7)
    clk = sorted({d for n, w, d in names if d not in ("async", "static")})[0]
    probe = names[0][0]
    rc, out = sh([replay, "query", rec, "--signals", probe, "--from", str(end // 3), "--to", str(end // 3 + 2000), "--at-edges", clk])
    ts = [int(l.split()[0]) for l in out.splitlines() if l and l[0] != "#"]
    period = ts[1] - ts[0]
    print(f"clock {clk}: period {period} ticks")
    sync = [n for n in names if n[2] not in ("async", "static") and n[0].startswith("flops.") is False]
    qs = [n for n in names if n[0].startswith("flops.")]
    asy = [n for n in names if n[2] == "async"]
    for label, pool in (("sync", sync), ("flopQ", qs), ("async", asy)):
        if not pool:
            continue
        sig = rng.choice(pool)
        res = []
        for i in range(10):
            t0 = rng.randint(end // 4, end // 2)
            t1 = t0 + 1000 * period
            t = time.time()
            rc, out = sh([replay, "query", rec, "--signals", sig[0], "--from", str(t0), "--to", str(t1), "--stats"])
            wall = time.time() - t
            m = re.search(r"setup\(model\+names\)=([\d.]+)ms index=([\d.]+)ms resolve=([\d.]+)ms \| seek=([\d.]+)ms replay=([\d.]+)ms eval=([\d.]+)ms "
                          r"\((\d+) evals\) format=([\d.]+)ms \| query total=([\d.]+)ms", out)
            if not m:
                print(out[-600:])
                raise SystemExit("no stats line")
            res.append([float(x) for x in m.groups()] + [wall * 1000])
        med = [statistics.median(c) for c in zip(*res)]
        print(f"{label} {sig[0]} ({sig[2]}, {sig[1]}b), 1000 cycles = {1000*period} ticks: median of 10: setup {med[0]:.1f} ms, index {med[1]:.1f}, "
              f"resolve {med[2]:.1f} | seek {med[3]:.1f} replay {med[4]:.1f} eval {med[5]:.1f} ({med[6]:.0f} evals) format {med[7]:.2f} | "
              f"query total {med[8]:.1f} ms | process wall {med[9]:.1f} ms")


def cmd_errors(args):
    case, art = prepare(args)
    replay, rec = art / "mate-replay", art / "run.rec"
    ok = True

    def expect(label, good, text=""):
        nonlocal ok
        ok &= good
        print(("OK   " if good else "FAIL ") + label + (": " + text.strip().replace("\n", " | ")[:300] if text else ""))

    names = list_names(replay, rec, False)
    real = names[len(names) // 2][0]
    rc, out = sh([replay, "query", rec, "--signals", real[:-1] + "Q" if len(real) > 3 else "nosuch", "--from", "0", "--to", "100"])
    expect("unknown signal lists close matches", rc != 0 and "unknown signal" in out and "close matches" in out, out)
    rc, out = sh([replay, "query", rec, "--signals", "no_such_glob_*", "--from", "0", "--to", "100"])
    expect("glob without match", rc != 0 and "matches no observable" in out, out)
    rc, info = sh([replay, "info", rec])
    end = max(int(b) for a, b in re.findall(r"clock \d+: (\d+) edges, last at (-?\d+)", info))
    rc, out = sh([replay, "query", rec, "--signals", real, "--from", str(end * 10 + 1000), "--to", str(end * 10 + 2000)])
    expect("window after the recording", rc != 0 and "outside the recording" in out, out)
    rc, out = sh([replay, "query", rec, "--signals", real, "--from", str(end - 100), "--to", str(end * 10)])
    expect("window partly outside is clamped (note on stderr)", rc == 0 and "clamped" in out, out.splitlines()[0] if out else "")
    rc, out = sh([replay, "query", rec, "--signals", real, "--from", "5", "--to", "1"])
    expect("empty window", rc != 0 and "empty window" in out, out)
    # stale index: flip a bit in the INIT record (same trick as check_dpi_replay errors)
    data = bytearray(rec.read_bytes())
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
    rc, out = sh([replay, "query", stale, "--signals", real, "--from", "0", "--to", "100", "--no-rebuild-index"])
    expect("stale index rejected with --no-rebuild-index", rc != 0 and "cannot be used" in out, out)
    rc, out = sh([replay, "query", stale, "--signals", real, "--from", "0", "--to", "100"])
    expect("stale index rebuilt with a message", rc == 0 and "index rebuilt" in out, out.splitlines()[0] if out else "")
    # truncated recording (a killed run): works up to the last record and equals the full recording below the safe time
    (art / "t").mkdir(exist_ok=True)
    if args.no_truncate:
        sys.exit(0 if ok else 1)
    args.full_cycles = True  # the killed run must be the long one
    with C.LOCKS[case["dir"]]:
        trec, treplay = C.record_case(case, art / "t", C.case_overrides(case, args), args, kill_at=args.kill_bytes)
    full = art / "t" / "full.rec"
    sh([treplay, "index", trec])
    rc, out = sh([treplay, "info", trec])
    last = [int(x) for x in re.findall(r"last at (-?\d+)", out) if int(x) >= 0]
    safe = min(last)
    cand = [n for n in list_names(treplay, trec, False) if n[2] not in ("async", "static") and n[1] >= 16]
    sig = ([n for n in cand if "pc" in n[0]] or cand)[0][0]
    print("truncated check signal:", sig)
    a = sh([treplay, "query", trec, "--signals", sig, "--from", "0", "--to", str(safe - 1)])
    b = sh([treplay, "query", full, "--signals", sig, "--from", "0", "--to", str(safe - 1)])
    expect("truncated recording equals the full one below the last EDGE", a[0] == 0 and b[0] == 0 and
           [l for l in a[1].splitlines() if not l.startswith("mate-replay")] == [l for l in b[1].splitlines() if not l.startswith("mate-replay")], a[1][-200:])
    a = sh([treplay, "query", trec, "--signals", sig, "--from", str(safe - 1000), "--to", str(safe * 100)])
    expect("truncated recording: window beyond the end is clamped, warning on stderr", a[0] == 0 and "truncated" in a[1], a[1][:200])
    sys.exit(0 if ok else 1)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("mode", choices=("accept", "perf", "errors"))
    ap.add_argument("--test", required=True)
    ap.add_argument("--out", default=str(R.TESTS_DIR.parent / "build" / "query_accept"))
    ap.add_argument("--samples", type=int, default=220)
    ap.add_argument("--edge-samples", type=int, default=30)
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--cycles", type=int, default=50000)
    ap.add_argument("--full-cycles", action="store_true")
    ap.add_argument("--interval", type=int, default=64, help="keyframe interval of the index used for the accept run")
    ap.add_argument("--kill-bytes", type=int, default=2_000_000)
    ap.add_argument("--redo", action="store_true")
    ap.add_argument("--no-truncate", action="store_true", help="errors: skip the truncated-recording check (needs a long run)")
    args = ap.parse_args()
    {"accept": cmd_accept, "perf": cmd_perf, "errors": cmd_errors}[args.mode](args)


if __name__ == "__main__":
    main()
