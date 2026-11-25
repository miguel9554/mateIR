#!/usr/bin/env python3
"""Probe one SystemVerilog file: mate DPI model vs Verilator, random stimulus, one line per binary.

  tools/probe.py snippet.sv --top m [--mate BIN]... [--ref REV]... [--cycles N] [--keep]

Runs from the host (re-executes itself in docker). For every binary a scratch test is built under
build/probe/run-<pid>/ and the normal DPI flow (tests/common/verilator.mk) is run on it; prints

  <label>: PASS | MISMATCH <line> | MATE_ERROR <line> | BUILD_FAIL <line>

Binaries: build/dev/mate (label "work") unless --mate is given (replaces it); --ref REV adds the
cached build of that git rev (scripts/ref_build.sh). A --mate BIN needs the three DPI libs
(libmate-abi-native.a, libmate-tracer.a, libmate-vcd-tracer.a) next to it; if BIN's dir has a src/
(as build/ref/<rev>/ does) its headers are used for the generated code, else the working tree's.

Generated automatically (all of it deleted unless --keep, which prints the dir):
  - rtl/<top>.sv: the file as given; --top is the top, other modules in it are children.
  - domains yaml: clock = port `clk` (or `clock`; override with --clock); reset = `rst_n`/`rstn`/
    `reset_n` (negative) or `rst`/`reset` (positive) if present; every other port, input and
    output, is put in that clock's domain. A purely combinational top still needs a clock port
    (existing comb tests declare an unused `clk`); without one the probe errors out.
  - tb/uut_tb.sv: reset asserted at start, then every other input gets fresh pseudo-random bits
    each posedge (tb_pkg::next_lfsr words), $finish after --cycles posedges (default 200).
  - Verilator runs with -Wno-fatal (snippets are lint-noisy; real errors still fail).
Limits: ports must be scalar or one packed vector dimension (numeric after eval); no structs,
interfaces, unpacked arrays; no parameter overrides (defaults used).
"""
import argparse
import hashlib
import re
import shutil
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import _mate_env as env  # noqa: E402

env.ensure_docker(__file__)
import gen_tb  # noqa: E402  (pyslang: only after ensure_docker)

ROOT = env.ROOT
CLOCKS = ("clk", "clock")
RESETS = {"rst_n": "negative", "rstn": "negative", "reset_n": "negative",
          "rst": "positive", "reset": "positive"}
CRASH = re.compile(r"Segmentation fault|core dumped|Aborted|terminate called|Assertion|Stack dump")
CXX_ERR = re.compile(r"\.(cpp|cc|h|hpp):\d+:\d+: error")


def port_width(p):
    if p.struct_leaves or p.named_struct_type or p.unpacked_dims or p.interface_type:
        sys.exit(f"probe: port '{p.name}' is a struct/unpacked/interface port; unsupported")
    dims = p.resolved_dims.strip()
    if not dims:
        return 1
    m = re.fullmatch(r"\[\s*([\d\s+\-*()]+):([\d\s+\-*()]+)\]", dims)
    if not m:
        sys.exit(f"probe: port '{p.name}' has unsupported dims '{dims}' (need one numeric range)")
    hi, lo = (eval(x) for x in m.groups())  # chars restricted to digits/arith by the regex
    return abs(hi - lo) + 1


def gen_tb_sv(inputs, clk, rst, cycles):
    L = ["module uut_tb(", "    uut_if.master _if", ");", "    logic [31:0] lfsr;", "",
         "    initial lfsr = 32'hACE1_2468;", "    initial begin",
         f"        _if.{clk} = 1'b0;", f"        forever #5ns _if.{clk} = ~_if.{clk};", "    end", ""]
    if rst:
        name, pol = rst
        act, idle = ("1'b0", "1'b1") if pol == "negative" else ("1'b1", "1'b0")
        L += ["    initial begin", f"        _if.{name} = {idle};", f"        #1ns _if.{name} = {act};",
              f"        #12ns _if.{name} = {idle};", "    end", ""]
    L += ["    initial begin", f"        repeat ({cycles}) @(posedge _if.{clk});", "        $finish;",
          "    end", "", f"    always @(posedge _if.{clk}) begin"]
    drive = []
    for i, (n, w) in enumerate(inputs):
        words = []
        for j in range((w + 31) // 32):
            salt = ((i * 8 + j + 1) * 0x9E3779B1) & 0xFFFFFFFF
            words.append(f"tb_pkg::next_lfsr(tb_pkg::next_lfsr(lfsr ^ 32'h{salt:08X}))")
        drive.append(f"_if.{n} <= {w}'({{{', '.join(reversed(words))}}});")
    step = "lfsr <= tb_pkg::next_lfsr(tb_pkg::next_lfsr(tb_pkg::next_lfsr(lfsr)));"
    if rst:
        L += [f"        if (_if.{rst[0]} == {act}) begin"]
        L += [f"            _if.{n} <= '0;" for n, _ in inputs]
        L += ["        end else begin", f"            {step}"] + [f"            {d}" for d in drive] + ["        end"]
    else:
        L += [f"        {step}"] + [f"        {d}" for d in drive]
    L += ["    end", "endmodule", ""]
    return "\n".join(L)


def scaffold(d, src, top, clock, cycles):
    """Create the scratch test dir d (named <top>); returns nothing, raises/exit on bad input."""
    (d / "rtl").mkdir(parents=True)
    (d / "tb").mkdir()
    (d / "work" / "verilator").mkdir(parents=True)
    shutil.copy(src, d / "rtl" / f"{top}.sv")
    (d / "tb" / "common").symlink_to(ROOT / "tests" / "common" / "tb")
    (d / "work" / "verilator" / "Makefile").symlink_to(ROOT / "tests" / "common" / "verilator.mk")
    (d / "work" / "verilator" / "verilator.warns").write_text("-Wno-fatal\n")
    mod = gen_tb.parse_module(d / "rtl" / f"{top}.sv")
    if mod.name != top:
        sys.exit(f"probe: --top {top} not found in {src} (first module: {mod.name})")
    names = [p.name for p in mod.ports]
    clk = clock or next((c for c in CLOCKS if c in names), None)
    if clk is None:
        sys.exit(f"probe: no clock port ({'/'.join(CLOCKS)}) in {top}; add an unused `input clk` or pass --clock")
    rst = next(((n, RESETS[n]) for n in names if n in RESETS), None)
    special = {clk} | ({rst[0]} if rst else set())
    for p in mod.ports:
        if p.direction not in ("input", "output"):
            sys.exit(f"probe: port '{p.name}' direction '{p.direction}' unsupported")
    inputs = [(p.name, port_width(p)) for p in mod.ports if p.direction == "input" and p.name not in special]
    io = [p.name for p in mod.ports if p.name not in special]
    y = [f"module_name: {top}", ""]
    if rst:
        y += ["resets:", f"  {rst[0]}:", f"    polarity: {rst[1]}", ""]
    y += ["clock_domains:", f"  {clk}:", f"    source: {clk}", "    polarity: posedge", "    inputs_outputs: [" + ", ".join(io) + "]", ""]
    (d / "rtl" / f"{top}.domains.yaml").write_text("\n".join(y))
    (d / "tb" / "uut_tb.sv").write_text(gen_tb_sv(inputs, clk, rst, cycles))
    domains = gen_tb.load_domains(d / "rtl" / f"{top}.domains.yaml", set(names))
    gen_tb.validate(mod, domains)
    g = d / "tb" / "generated"
    g.mkdir()
    (g / "uut_if.sv").write_text(gen_tb.gen_uut_if(mod))
    (g / "tb.sv").write_text(gen_tb.gen_tb(mod, include_rtl=True, include_dpi=True, include_recorder=False))
    (g / "uut_recorder.sv").write_text(gen_tb.gen_recorder(mod, domains))
    (g / "checker_dpi.sv").write_text(gen_tb.gen_dpi_checker(mod, domains))


def first(out, pats):
    out = re.sub(r"\x1b\[[0-9;]*m", "", out)
    for pat in pats:
        for ln in out.splitlines():
            if re.search(pat, ln) and not ln.startswith("make"):
                return ln.strip()[:200]
    lines = [x for x in out.splitlines() if x.strip()]
    return lines[-1].strip()[:200] if lines else "(no output)"


def flow(d, top, mate, timeout):
    dist = Path(mate).resolve().parent
    for lib in env.DPI_LIBS:
        if not (dist / lib).is_file():
            return f"BUILD_FAIL {dist / lib} missing (DPI link lib must sit next to the binary)"
    src = dist / "src" if (dist / "src").is_dir() else ROOT / "src"
    inc = f"{src},{ROOT}/external/slang/external/ieee1800,{ROOT}/external/cpp-vcd-tracer/src"
    if not Path(mate).is_file() or Path(mate).name != "mate":
        return f"BUILD_FAIL binary must be a file named 'mate' (the Makefile appends /mate): {mate}"
    mk = ["make", "-C", str(d / "work" / "verilator"), "GENERATE_TB=0", "DPI=1", "DPI_BUILD_TARGET=noop",
          f"PROJECT_ROOT={ROOT}", f"BUILD_DIR={dist}", f"DPI_INCLUDE_DIRS={inc}"]
    rc, out = env.run(mk + ["../../rtl/generated/.stamp"], d, timeout)
    if rc != 0:
        if CXX_ERR.search(out):
            return "BUILD_FAIL " + first(out, [r": error"])
        return "MATE_ERROR " + first(out, [CRASH.pattern, r"^ERROR", r"[Ee]rror", r"TIMEOUT"])
    rc, out = env.run(mk + ["simulate"], d, timeout)
    if "DPI and RTL mismatched" in out:
        return "MISMATCH " + first(out, [r"mismatch"])
    if "PASS: 100% match" in out:
        return "PASS"
    return "BUILD_FAIL " + first(out, [r"%Error", r": error", CRASH.pattern, r"Error", r"TIMEOUT"])


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter, epilog=__doc__)
    ap.add_argument("file")
    ap.add_argument("--top", required=True)
    ap.add_argument("--mate", action="append", default=[], help="mate binary (repeatable); replaces build/dev/mate")
    ap.add_argument("--ref", action="append", default=[], help="git rev to compare (cached build, repeatable)")
    ap.add_argument("--cycles", type=int, default=200)
    ap.add_argument("--clock", help="clock port name (default clk/clock)")
    ap.add_argument("--keep", action="store_true", help="keep the scratch dirs and print them")
    ap.add_argument("--timeout", type=int, default=600, help="per-step seconds")
    a = ap.parse_args()
    src = Path(a.file).resolve()
    if not src.is_file():
        sys.exit(f"probe: {a.file} not found")
    bins = [(m, m) for m in a.mate] or [("work", str(ROOT / "build" / "dev" / "mate"))]
    bins += [(f"ref:{r}", env.ref_mate(r)) for r in a.ref]
    run_dir = ROOT / "build" / "probe" / f"run-{a.top}-{hashlib.md5(str(src).encode()).hexdigest()[:6]}-{abs(hash(src)) % 10**6}"
    shutil.rmtree(run_dir, ignore_errors=True)
    dirs = []
    try:
        for i, (label, _) in enumerate(bins):
            d = run_dir / f"b{i}" / a.top
            scaffold(d, src, a.top, a.clock, a.cycles)
            dirs.append(d)
        with ThreadPoolExecutor(len(bins)) as ex:
            res = list(ex.map(lambda t: flow(t[0], a.top, t[1][1], a.timeout), zip(dirs, bins)))
        for (label, _), r in zip(bins, res):
            print(f"{label}: {r}")
    finally:
        if a.keep:
            print(f"kept: {run_dir}")
        else:
            shutil.rmtree(run_dir, ignore_errors=True)
    if any(not r.startswith("PASS") for r in res):
        sys.exit(1)


if __name__ == "__main__":
    main()
