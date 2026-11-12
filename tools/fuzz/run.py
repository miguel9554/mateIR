#!/usr/bin/env python3
"""Differential fuzz driver: random RTL -> mate DPI model vs Verilator, classify each seed.

Run inside the canonical container (pyslang lives in the poetry venv):
  scripts/docker-run.sh poetry run python tools/fuzz/run.py --seeds 0:50
  scripts/docker-run.sh poetry run python tools/fuzz/run.py --seeds 7 --disable dynamic,genloop

Per-seed test dirs (same layout as tests/<name>/) are created under build/fuzz/fuzz_<seed>/
and reuse tests/common/*.mk and tools/gen_tb.py's generators. Needs build/dev/mate
(`make dev`). Non-PASS seeds keep their dir plus log.txt; PASS dirs are removed unless
--keep-pass.

Classes: PASS, MISMATCH (silent miscompile), MATE_REJECT (mate error on valid RTL),
CRASH (mate crash/timeout or sim crash), BUILD_FAIL (generated model fails to compile/link),
GEN_INVALID (Verilator rejects the RTL: generator bug).
"""
import argparse
import os
import re
import shutil
import signal
import subprocess
import sys
from collections import defaultdict
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent.parent
sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(ROOT / "tools"))
import gen  # noqa: E402
import gen_tb  # noqa: E402

OUT = ROOT / "build" / "fuzz"
CRASH_PAT = re.compile(r"Segmentation fault|core dumped|Aborted|terminate called|Assertion|"
                       r"AddressSanitizer|UndefinedBehavior|runtime error:|Stack dump|\*\*\* Error in")


def write_tb_files(name, d):
    """Same as tools/gen_tb.py main() with --dpi, but rooted at the fuzz dir."""
    rtl_dir = d / "rtl"
    module = gen_tb.parse_module(rtl_dir / f"{name}.sv")
    domains = gen_tb.load_domains(rtl_dir / f"{name}.domains.yaml", {p.name for p in module.ports})
    gen_tb.validate(module, domains)
    g = d / "tb" / "generated"
    g.mkdir(parents=True, exist_ok=True)
    (g / "uut_if.sv").write_text(gen_tb.gen_uut_if(module))
    (g / "tb.sv").write_text(gen_tb.gen_tb(module, include_rtl=True, include_dpi=True,
                                           include_recorder=False))
    (g / "uut_recorder.sv").write_text(gen_tb.gen_recorder(module, domains))
    (g / "checker_dpi.sv").write_text(gen_tb.gen_dpi_checker(module, domains))


def scaffold(seed, disabled):
    name = f"fuzz_{seed}"
    d = OUT / name
    if d.exists():
        shutil.rmtree(d)
    rtl, yaml, tb = gen.generate(seed, disabled)
    (d / "rtl").mkdir(parents=True)
    (d / "tb").mkdir()
    (d / "work" / "verilator").mkdir(parents=True)
    (d / "rtl" / f"{name}.sv").write_text(rtl)
    (d / "rtl" / f"{name}.domains.yaml").write_text(yaml)
    (d / "tb" / "uut_tb.sv").write_text(tb)
    os.symlink(ROOT / "tests" / "common" / "tb", d / "tb" / "common")
    os.symlink(ROOT / "tests" / "common" / "verilator.mk", d / "work" / "verilator" / "Makefile")
    # generated designs are lint-noisy (width mixing, ascending ranges); real errors still fail
    (d / "work" / "verilator" / "verilator.warns").write_text("-Wno-fatal\n")
    write_tb_files(name, d)
    return name, d


MEM_LIMIT = {"bytes": 4 << 30}


def sh(cmd, cwd, timeout):
    # Own session so a timeout kills the whole tree (a runaway simulation is a
    # grandchild of make), plus an address-space cap against memory blowups.
    if MEM_LIMIT["bytes"]:  # prlimit applies the cap via exec; no preexec_fn (thread-unsafe)
        prlimit = shutil.which("prlimit")
        if prlimit is None:
            raise RuntimeError("prlimit not found; cannot apply --mem-limit-gb")
        cmd = [prlimit, f"--as={MEM_LIMIT['bytes']}", "--", *cmd]
    p = subprocess.Popen(cmd, cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                         text=True, start_new_session=True)
    try:
        out, err = p.communicate(timeout=timeout)
    except subprocess.TimeoutExpired:
        os.killpg(p.pid, signal.SIGKILL)
        try:
            out, err = p.communicate(timeout=10)
        except subprocess.TimeoutExpired:
            out, err = "", "pipes still held after kill"
        return -999, (out or "") + (err or "") + "\nTIMEOUT"
    try:
        os.killpg(p.pid, signal.SIGKILL)
    except ProcessLookupError:
        pass
    return p.returncode, out + err


def first_line(out, pats):
    for pat in pats:
        for ln in out.splitlines():
            if re.search(pat, ln):
                return ln.strip()
    lines = [l for l in out.splitlines() if l.strip()]
    return lines[-1].strip() if lines else "(no output)"


def run_seed(seed, disabled, timeout):
    name, d = scaffold(seed, disabled)
    vdir = d / "work" / "verilator"
    log = []

    def result(cls, msg):
        (d / "log.txt").write_text("\n".join(log))
        return cls, msg

    # 1. Verilator lint of the RTL alone: generator-validity check
    rc, out = sh(["verilator", "--lint-only", "-Wno-fatal", "--top-module", name,
                  str(d / "rtl" / f"{name}.sv")], d, timeout)
    log.append("== verilator lint ==\n" + out)
    if rc != 0 or "%Error" in out:
        return result("GEN_INVALID", first_line(out, [r"%Error"]))

    mk = ["make", "-C", str(vdir), "GENERATE_TB=0", "DPI=1", "DPI_BUILD_TARGET=noop",
          "DPI_BUILD_PRESET=dev", f"PROJECT_ROOT={ROOT}"]
    # 2. mate --dpi-lib (stamp target)
    rc, out = sh(mk + ["../../rtl/generated/.stamp"], d, timeout)
    log.append("== mate ==\n" + out)
    if rc != 0:
        if rc == -999 or rc < 0 or CRASH_PAT.search(out) or "Error 13" in out and "mate" in out and False:
            return result("CRASH", first_line(out, [CRASH_PAT.pattern, "TIMEOUT"]))
        # make reports a signaled/aborted mate as "Error 134/139"
        if re.search(r"Error (134|139|136|132|137)\b", out):
            return result("CRASH", first_line(out, [r"Error (134|139|136|132|137)"]))
        if re.search(r"error|Error", out) and ("g++" in out or "clang" in out) and "CompilerError" not in out \
                and "mate" not in first_line(out, [r"error"]).lower():
            return result("BUILD_FAIL", first_line(out, [r"error:", r"[Ee]rror"]))
        return result("MATE_REJECT", first_line(out, [r"^ERROR", r"CompilerError", r"[Ee]rror:?\s", r"rror"]))

    # 3. Verilator build + simulate
    rc, out = sh(mk + ["simulate"], d, timeout)
    log.append("== simulate ==\n" + out)
    if "DPI and RTL mismatched" in out:
        return result("MISMATCH", first_line(out, [r"mismatch"]))
    if "PASS: 100% match" in out:
        return result("PASS", "")
    if CRASH_PAT.search(out) or rc < 0:
        return result("CRASH", first_line(out, [CRASH_PAT.pattern, "TIMEOUT"]))
    return result("BUILD_FAIL", first_line(out, [r"%Error", r"error:", r"Error"]))


def normalize(msg):
    msg = re.sub(r"fuzz_\d+", "fuzz_N", msg)
    msg = re.sub(r"/\S+/", "", msg)
    msg = re.sub(r"\[\d+\]", "[N]", msg)
    msg = re.sub(r"\[?\d+(ns|ps)?\]?", "N", msg)
    return msg[:160]


def parse_seeds(s):
    if ":" in s:
        a, b = s.split(":")
        return list(range(int(a), int(b)))
    return [int(x) for x in s.split(",")]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--seeds", default="0:50", help="'a:b' (b exclusive) or 'a,b,c'")
    ap.add_argument("--disable", default="", help="comma-separated features to turn off "
                    "(see gen.py --list-features)")
    ap.add_argument("--jobs", type=int, default=4)
    ap.add_argument("--timeout", type=int, default=600, help="per-step timeout, seconds")
    ap.add_argument("--mem-limit-gb", type=float, default=4.0,
                    help="per-subprocess address-space cap, GB (0 disables)")
    ap.add_argument("--keep-pass", action="store_true")
    args = ap.parse_args()
    MEM_LIMIT["bytes"] = int(args.mem_limit_gb * (1 << 30))
    disabled = [x for x in args.disable.split(",") if x]
    bad = [x for x in disabled if x not in gen.FEATURES]
    if bad:
        sys.exit(f"unknown features: {bad}")
    if not (ROOT / "build" / "dev" / "mate").exists():
        sys.exit("build/dev/mate missing; run `make dev`")
    seeds = parse_seeds(args.seeds)
    OUT.mkdir(parents=True, exist_ok=True)

    def job(s):
        try:
            cls, msg = run_seed(s, disabled, args.timeout)
        except Exception as e:  # driver bug: surface loudly, do not misclassify
            cls, msg = "DRIVER_ERROR", repr(e)
        if cls == "PASS" and not args.keep_pass:
            shutil.rmtree(OUT / f"fuzz_{s}", ignore_errors=True)
        print(f"seed {s:4d}: {cls:12s} {msg[:140]}", flush=True)
        return s, cls, msg

    with ThreadPoolExecutor(args.jobs) as ex:
        results = list(ex.map(job, seeds))

    by_class = defaultdict(list)
    for s, c, m in results:
        by_class[c].append((s, m))
    print("\n=== summary ===")
    order = ["PASS", "MISMATCH", "MATE_REJECT", "CRASH", "BUILD_FAIL", "GEN_INVALID", "DRIVER_ERROR"]
    for c in order:
        print(f"{c:13s} {len(by_class.get(c, []))}")
    for c in order[1:]:
        if not by_class.get(c):
            continue
        buckets = defaultdict(list)
        for s, m in by_class[c]:
            buckets[normalize(m)].append(s)
        print(f"\n--- {c} buckets ---")
        for m, ss in sorted(buckets.items(), key=lambda kv: -len(kv[1])):
            print(f"[{len(ss)}] seeds {ss[:8]}{'...' if len(ss) > 8 else ''}: {m}")
    print(f"\nnon-PASS dirs kept under {OUT}/fuzz_<seed>/ (log.txt, rtl/)")


if __name__ == "__main__":
    main()
