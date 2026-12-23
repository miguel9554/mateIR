# DPI simulation performance — status (2026-12-09)

Pick-up document for further DPI-model speed work. History and per-step details:
`docs/scratch/plan_dpi_wrapper.md` (Phases C, D, B', E). Both files are local (docs/ is gitignored).

## Where we are

Merged to main as 3d43935 (local, not pushed). Commits bc1bd63..514cae2.

ibex_top coremark (`scripts/perf_ibex_sim.sh`, server, median of 3, us of sim per wall second):

| Config | Before (4b1688f) | Now (514cae2) |
|---|---|---|
| 1 Verilator RTL only (control) | 11040 | 10833 |
| 2 Verilator RTL only + waves (control) | 2518 | 2466 |
| 3 DPI model, no probing | 451.6 | **4213** (9.3x) |
| 4 DPI model + MATE_DPI_TRACE | 33.27 | 43.07 |

Compile time (`scripts/perf_ibex.sh`): 10.82 s, unchanged. Regression 427/427, fuzz unchanged.
The DPI model is still ~2.6x slower than Verilator running the RTL (cfg3 vs cfg1).

## Current architecture (generated DPI model)

- **Glue bypasses the generic ABI** on the hot path (`src/abi/abi_native_internal.h`): one DPI
  call per wrapper output group (dense bit-packed input/output vectors, `bit` under Verilator,
  `logic` + X check otherwise) and one fused call per edge process. No `$time` on hot calls;
  `*_full` variants carry tracing / eval log / 4-state checks. Generic hot entry points retired.
- **One contiguous instance buffer** (inputs | outputs | storage | spills) with constant word
  offsets baked into eval, commit and glue code; layout checked at instance creation.
- **Commits**: generated per clock domain (`pendClockDomainN` / `applyClockDomainN`) over a
  pending block of that domain's flops; reset pending = gen tag; FlopD snapshot = one contiguous
  copy; apply reports whether any Q changed (dirties only then).
- **Two eval regions (E1)**: OUTPUT = backward closure of all top output leaves (through inputs
  and flop Q), evaluated eagerly by group calls; D = everything else, evaluated only at a
  committing edge before the snapshot. Flags `out_dirty` / `d_dirty`; inputs dirty the regions
  that read them (D: live reads only). Non-committing edges never evaluate. ibex_top: 1.0 evalD
  + 1.61 evalOutputs per cycle (was 2.21 full evals).
- **Eval codegen**: chunk functions (cost budget 4000, per region) with spills at constant
  offsets — spills also carry OUTPUT values into the later D evaluation, so they are
  load-bearing. Irregular SLICEs -> `gatherTerms` (constant shift/mask terms); 2-way MUX ->
  branch-free `FixedValue::select`; <=64-bit CONCAT -> one OR of shifted words. Glue .cpp at -O2,
  model chunks at -O1.

## Where the time goes now (cfg3 profile, after E1)

| Category | Share |
|---|---|
| Eval (generated chunks) | ~31% |
| Mate glue (lane apply/gather, prologue, sync, commit) | ~36% |
| Verilator TB + wrapper + DPI marshalling | ~33% |

Glue is mostly a fixed per-call cost (~10 ns x ~56 calls/cycle): Verilator merges all 13 group
`always_comb` blocks into one function woken ~4x per cycle (posedge clk_i, gated clock posedge,
reset, delay resume), so every group is called each time whether its inputs changed or not.

## Open levers (rough value, not measured unless stated)

1. **Fewer DPI calls per cycle** (glue ~36%). Options: fewer output groups (merge groups when it
   cannot create false comb loops), or a different wrapper structure. Constraints: one writer per
   output port, no lint waivers in generated wrappers, outputs must be settled comb logic (a plain
   `always @(...)` gave stale-output races). SV-side call skipping was tried and failed (C3b,
   experiments in build/snippets/c3b_lint/). Wrapper design change -> user decision.
2. **Tracer** (cfg4 only): at B0, trace_dump was 57% of cfg4 with 31% in a `std::map` walk in
   `src/tracer/tracer.cpp`; we also emit ~2.4x more VCD data than Verilator. Untouched so far.
3. **Remaining eval hot spots**: 175 lambda+switch MUXes (hot ones are 32-way register-file reads
   returning variables), 32x1-bit concats (32 shift/OR terms), 32-bit reversals (3 sites, 32
   terms each; a bit-swap network would be cheaper). Profile first (D2 line profile).
4. **Per-group output cones (E2)**: implemented, correct, no wall-clock gain on ibex (eval share
   down 3 points, glue up). Dropped; patch in `build/snippets/e2_group_cones.patch`. Revisit for
   designs with frequent input-driven comb outputs.
5. **Finer dirty partitioning** (B2'a0, measured before E1): support-based ~30 partitions
   projected 8-13% then; after E1 most of that is captured. ESSENT-style value compares and many
   small partitions were measured net losses (overhead ~30% / ~26%). Low priority.
6. **D region per clock domain**: an edge in one domain would not evaluate other domains' D logic.
   Only matters for multi-clock designs (ibex_top: 1 evalD/cycle already).

## Known limitations / loose ends

- If a non-Verilator simulator releases gen NBAs one by one, syncApply throws (loud) when a reset
  pending is due while a same-pass clock pending is not (C2).
- `mate_get_observable` / `mate_get_all_observables` throw while a region is dirty (the tracer
  always settles first).
- ibex_top dpi-vcd-compare fails 8 scopes with name-only mismatches; pre-existing on main
  (baseline list `build/c1_base_fail.txt`).
- `external_clock_*_static` tests are not in `tests/regression.py` (not investigated).
- Streaming operator `{<<{x}}` is unsupported by the frontend.
- Generic-ABI per-entry pending offsets are recomputed from storage widths (only totals checked).

## How to measure (reuse, don't rebuild)

- Speed: `scripts/remote.sh --job ibexperf scripts/perf_ibex_sim.sh`, then one
  `scripts/remote.sh --wait ibexperf --timeout 3400`. Configs 1/2 are controls (must stay ~5%).
- Compile time: `scripts/perf_ibex.sh` (accept within 10%).
- Profile: LD_PRELOAD SIGPROF sampler `build/snippets/prof_sampler.c`; build/run/report scripts
  `build/snippets/c3a_prof_build.sh`, `c3a_prof_run.sh`, `c3a_prof_lines.py` (line level),
  `prof_report.py`. No perf/gdb attach on the laptop.
- Eval counts: `+MATE_DPI_EVAL_LOG=<file>` (line: `<t>: eval <site> <out|d>`);
  attribution tooling `build/snippets/ev_*`.
- Full acceptance template: `build/snippets/e1_all.sh` (regression, fuzz, probes, vcd compares,
  perf_ibex). Probes: `e1_probe.sv`, `e1_clk.sv`, `b1_probe.sv`, `c2_twodom.sv` (+`c2_probe2.py`
  for two clock domains; `tools/probe.py` only writes one-clock domain files).
- Watch for: stale binaries on the server (touch edited sources inside jobs); local
  `tests/*/rtl/generated/` files are stale vs HEAD — regenerate on the server before reading.
