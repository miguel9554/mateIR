# Plan: DPI wrapper — post-NBA commit and per-port comb outputs

Status: PHASE A DONE 2026-12-06 on branch dpi-wrapper-post-nba (4fd9763 A1', 6a03254 A2', 9159c66 manifest). Not merged/pushed. Remaining work = Deferred section.

## Goal

Generated SV DPI wrapper (`src/dpi_codegen/dpi_codegen.cpp`) + native ABI
(`src/abi/mate_model_abi.h`, `src/abi/abi_native.cpp`):

- (a) Flop state committed at an edge is NOT visible to any output until after the
  NBA region of that timestep (as with real flops).
- (b) Each output port is written by exactly one SV process; outputs are grouped
  per port into comb processes by input support, so no process reads an input
  that cannot reach a port it writes (no wrapper-made comb loops, except between
  members of one struct port — accepted).

## Red/green check (the objective)

`tests/dpi_comb_post_nba_visibility` (legacy `#0` drives on purpose). Run:
`scripts/remote.sh bash build/snippets/dcl_run.sh` (60 s wall cap per run).

- 2026-12-06: RED — `obs_o: MISMATCH`, `FAIL: DPI and RTL mismatched (199 total failures)`.
  TB snapshots `gpio` with `#0` after the edge (before NBA); RTL gives
  `q_old ^ din_new`, wrapper gives `q_new ^ din_new` because `mate_commit_clock`
  commits live state in the Active region.
- Done: `PASS: 100% match`; then add it to `tests/regression.py` (only test that
  observes outputs before NBA).

## Current design (verified 2026-12-05)

- Wrapper (~L1905-2222): `chandle ctx` + `initial` (`#0`, `_init_values`, writes
  outputs); ONE `always @(all clocks or resets)` edge block with SV-side edge
  detection (`last_<sig>`, `!==`) calling `_record_input_values`,
  `_settle_if_dirty`, `_begin_edges(ctx,$time,nba_epoch)`, `nba_epoch <= ~nba_epoch`,
  `_commit_<sig>_<edge>`, `_settle`, `_trace_dump`, then writes EVERY output with
  `<=`; ONE `always @(union of cone inputs)` comb block (`_set_input_values`, full
  eval) writing every comb output (`=`, `<=` for external-instance sinks); ONE
  record-only `always @(all data inputs)` block (also does C-side per-instant
  trace batching, ~L1338-1348).
- `WrapperCombAnalysis` (~L1529-1646): only two whole-design sets (outputs
  reachable from any input; inputs reaching any output). Data inputs only.
- The generated wrapper is the only caller of `mate_commit_clock` (~L1404).
  `clock_commit` / `reset_apply` write overlapping flop sets (`abi_native.cpp:447-470`).
- Output leaves are written as `port.field` paths (`svOutputLeafExpr`, ~L231).

## Decisions (user)

- Phase A = wrapper + commit semantics only. Per-cone evaluation deferred (with
  graph partitioning); the cone entry point exists now and evaluates only if dirty.
- Edge handling: ONE SV process per (clock/reset signal, edge) — no `last_*` state.
- Clock and reset signals on the datapath are NOT supported. The wrapper assumes no
  clock/reset leaf reaches an output; codegen throws if one does (never silent).
  Derived/gated clocks (e.g. ibex prim_clock_gating) are a separate engine concern
  and stay as today.
- Keep `chandle`/`initial` setup and the `nba_epoch` snapshot mechanism.
- Group comb outputs per PORT (union of member supports) — never split one port
  across processes (IEEE: an always_comb variable has one writer).

## Steps

Each step: implementer edit -> reviewer diff check -> commit. One full gate at the end of A2'.

### A1' — deferred commit, single output writer, per-edge processes  (objective a)

ABI (new entry points; remove the old commit/settle sequence only if nothing else
uses it — `mate_apply_clock/reset` harnesses must keep working):
- Commit at an edge writes a pending (shadow) buffer, keyed by ABI domain, tagged
  with the epoch it becomes visible in. Apply order on sync: clock pendings, then
  reset pendings (reset dominates). Define and document which epoch releases a
  reset shared by several clock domains.
- `mate_sync`: applies pendings whose epoch has passed (idempotent), marks dirty.
- `mate_eval_cone(instance, group_id, updates, n, …)`: apply input updates, sync,
  evaluate only if dirty (full evaluation for now — document the future cone-scoped
  evaluation), publish outputs. group_id may be ignored for now.
- `mate_instance_init` clears pendings like it resets `snapshot_epoch` (~L867).
- Native-ABI rule: every entry point touching instance state is fully native.

Wrapper:
- Replace the single edge block by one process per (signal, active edge), only for
  edges that commit something: `always @(posedge clk) if (initialized) begin
  <2-state check: $fatal if clk !== 1'b1>; settle_if_dirty; begin_edges(nba_epoch);
  commit_<sig>_<edge>; nba_epoch <= ~nba_epoch; end`. These processes write NO outputs.
  Several processes write `nba_epoch` with NBA (plain `always`, not `always_ff`).
- One comb process (`always_comb` or explicit list — pick what Verilator orders
  correctly and document) is the ONLY writer of all outputs: args = `nba_epoch`,
  cone inputs, `initialized`; calls `mate_eval_cone`. `initial` no longer writes
  outputs. Before init (`ctx` may be null at time 0) the C side must not crash and
  must still assign every output (document the value).
- External-instance sinks: decide `=` vs `<=` with evidence (external_clock_* tests);
  avoid `<=` inside `always_comb` (Verilator COMBDLY).
- Keep the record-only block (CDC storage + trace batching). Add an explicit trace
  process (writes no outputs) so `trace_dump` runs after commits become visible.
- Codegen throws if a clock/reset leaf reaches an output leaf.

Acceptance (A1'): red/green check -> PASS; probes (a) (d) below PASS.

### A2' — per-port comb groups  (objective b)

- Comb analysis: per output PORT, the set of data-input leaves reaching any of its
  members. Group ports with identical support; ports with empty support form one
  registered group. One comb process per group, sole writer of its ports, args =
  `nba_epoch` (all domains for now), group support, `initialized`.
- Acceptance: probe (c); C1-style TB (comb output of one group fed back into an
  input of another group) builds without UNOPTFLAT and PASSes.

### Gate (after A2')

- Red/green check PASS; added to regression.
- `scripts/remote.sh --job dpiA scripts/docker-run.sh python3 tests/regression.py` all PASS.
- `tools/fuzz/check.py`: no seed leaves PASS.
- `scripts/perf_ibex.sh` within 10% of baseline; record `mate_evaluate_count` per
  edge on ibex_top hello_test before/after (informative).
- Probes (`tools/probe.py` snippets in `build/snippets/`, or small handwritten TBs
  where random stimulus can't express it):
  (a) one clock, flops with and without async reset; reset asserted mid-cycle AND
      coinciding with posedge clk;
  (c) struct output port whose members have different supports;
  (d) one MATE_DPI_TRACE VCD compare vs Verilator (regression never sets it).
- Docs/skill notes describing the wrapper updated.

### A4 — per-process gen counters; drop the record-only block  [user approved 2026-12-06]

- Replace the shared `nba_epoch` (MULTIDRIVEN waiver, written by every committing edge
  process) with one `int unsigned gen_<k>` per committing (signal, edge) process,
  incremented with NBA by that process only. ABI takes the gen vector
  (`mate_sync`, `mate_eval_cone`, `begin_edges`, trace): a pending from process k is
  tagged with gen_k at commit and is due once gen_k differs; the pre-edge D snapshot
  is keyed by the whole gen vector (retaken once any gen changed). No MULTIDRIVEN waiver.
- Remove the record-only `always @(all data inputs)` block. Edge processes already
  record all inputs at their edge; cones apply their own inputs. Inputs reaching no
  cone (D-only) are recorded between edges only for tracing, in the trace process,
  guarded by `trace_active`.
- Acceptance: no `lint_off` in generated wrappers; red/green check + dpi_* tests PASS;
  trace VCD compare PASS on apb_gpio and on a test whose D-only input changes mid-cycle;
  full gate (regression, fuzz, perf_ibex vs 2d4a067).

A4 DONE 2026-12-06: 91dbe3a on branch dpi-wrapper-gens (off main 42ca739). Gate: regression 427/427, fuzz 0 transitions, perf_ibex +1.0% vs 2d4a067. Opus review accepted.

## Deferred (not phase A)

- [-> Phase B] Per-cone evaluation (with graph partitioning): `mate_eval_cone` evaluates only the
  dirty part of its group. Criteria via `mate_evaluate_count` deltas: an input
  change wakes only dependent cones (C4); an edge in one domain does not evaluate
  other domains' cones (C5); a TB↔DUT chain costs one cone eval per hop (C6).
- Per-domain gen counters / precise domain deps per group (instead of one `nba_epoch`).
- Lazy per-instance creation keyed by `svGetScope()`; drop `chandle`/`initial`/`#0`.
- Tristate / inout: out/oe pairs in the IR, `assign x = oe ? q : 'z` in the wrapper.
- Backdoor peek/deposit: exported gens so TB-side access syncs first.
- X policy at the boundary (today: hard error on bval != 0).
- Internally generated clocks detected on commit by the engine; `force` on internal nets.

### Sim-speed baseline for per-cone evaluation (measured 2026-12-06)

Tree: 4b1688f (= A4 91dbe3a + dpi-only TB unmute). Server, ibex_top coremark
(`+PROG=../../sw/coremark.vmem +MAX_CYCLES=1000000`), 569,405 cycles (5694.055 us at
10 ns). 3 runs per config, interleaved, `taskset -c 2`, quiet machine (no other
mate-dev container, 1-min load <= 2.0). Max spread 3.6%. Coremark result identical
in all runs (`CoreMark / MHz: 2.080139`, crcfinal 0xe714, "Correct operation validated").

| # | Config (make knobs) | us/s median (min–max) | wall s median | cycles/s | VCD |
|---|---|---|---|---|---|
| 1 | `DPI=0 TB_VARIANT=rtl-only WAVES_ENABLE=0` | 11040 (10979–11079) | 0.526 | 1.10 M | – |
| 2 | `DPI=0 TB_VARIANT=rtl-only WAVES_ENABLE=1` (+WAVES) | 2518 (2437–2527) | 2.27 | 252 k | 1.89 GB |
| 3 | `DPI=1 TB_VARIANT=dpi-only WAVES_ENABLE=0 DPI_OBSERVABLES=0` | 451.6 (449.3–453.3) | 12.6 | 45.2 k | – |
| 4 | `DPI=1 TB_VARIANT=dpi-only WAVES_ENABLE=0 DPI_OBSERVABLES=1` +MATE_DPI_TRACE | 33.27 (32.81–33.53) | 171.1 | 3.33 k | 4.11 GB |

Ratios: DPI/Verilator 0.041x probing off (~24x slower), 0.013x probing on (~76x
slower); probing overhead 4.4x in Verilator, 13.6x in DPI. Expected effect of
per-cone evaluation: configs 3 and 4 improve; 1 and 2 are controls and must not move.
Re-run (after the change, from the laptop):

    scripts/remote.sh --job ibexperf scripts/perf_ibex_sim.sh
    scripts/remote.sh --wait ibexperf --timeout 3400     # once; ~25 min

`scripts/perf_ibex_sim.sh` builds mate (touching src/*.cpp first), builds each config's
`obj_dir/Vtb` untimed (separate `DPI_GEN_DIR` per DPI config) and copies it aside, then
runs 1-2-3-4 x3, each run waiting for a quiet machine and executed from
`tests/ibex_top/work/verilator` as `timeout -s KILL 1800 taskset -c 2 Vtb
[+WAVES=waves.vcd | +MATE_DPI_TRACE=dpi_trace.vcd] +verilator+seed+1 +PROG=... +MAX_CYCLES=1000000`
(VCDs sized then deleted per run; file-size ulimit 100 GB). us/s comes from `[SIM SPEED]`.
Output: per-run CSV in the job log and in `build/ibexperf/summary.csv` on the server
(`--fetch-job ibexperf` or `--fetch build/ibexperf` to copy back); take medians per cfg.
Valid only if every run has IBEX_HALT (a miss is just a WARN line) and all 12 console
md5s printed at the end are identical. Compare 3/4 against the table above; 1/2 must
stay within ~5% or the machine/TB changed.

## Phase C — zero-overhead DPI glue  [user approved 2026-12-06; runs BEFORE the rest of Phase B]

Decision (user 2026-12-06): glue must be ~0% of runtime. The generated per-design glue
bypasses the generic ABI (mate_model_abi.h) COMPLETELY on the DPI hot path: direct access
to instance memory at compile-time offsets, batched packed I/O per group, precise wakeups,
generated commits, no per-call/per-word checks (validated once at creation / codegen).
Generic ABI stays for the vector simulator, tooling, init/debug paths.
Status: PLAN DRAFTED, skeptic review NOT yet run. Next session: run skeptic on this section,
then C1..C3.

Glue analysis (Opus analyst 2026-12-06), key facts:
- Verilator merges all 13 group always_comb into ONE _nba_comb function triggered by
  posedge clk_i / posedge core_clock_gate_i_clk_o / negedge rst_ni / awaitingCurrentTime
  -> every group runs ~4x/cycle regardless of sensitivity (obj_dir/Vtb___024root__1.cpp
  ~3577, 4422). So per-call cost must be tiny + early-out when inputs and gens unchanged.
- 313 get_output = 78 leaves x 4 wakeups, each an ABI call + bit-loop unpack. Every leaf is a
  separate DPI arg (svLogic/svLogicVecVal).
- Slot indices are compile-time constants but words go through runtime {ptr,nwords} tables
  (allocateStorage); offsets derivable at codegen. Spill offsets already constant.
- commitToPending (abi_native.cpp ~450): copies ALL FlopQ to scratch, runs domain fn,
  compares ALL FlopQ, heap vector for resets. begin_edges copies 133 FlopD via indirection.
- Checks: null/id/width/ngens/gen_index guaranteed by codegen -> remove; pending
  owner/order invariants -> keep as cheap int compares; bval != 0 must stay (one OR over
  all bval words, cold path names the leaf).
- Other ABI users: vector sim REMOVED (4de6191); abi_interpreter gone; tracer uses
  mate_get_all_observables (input|output|storage prefix layout); taxi backend only uses the
  generated wrapper ports (import signatures free to change); multi-instance via chandle
  (no static mutable state); external instance outputs are ordinary model inputs; logEvals
  needs evaluate_count; sourceDrivesFlopD -> mate_settle after commit.

Design:
- One contiguous buffer per instance with constexpr word offsets: inputs | outputs |
  storage | spill | FlopD snapshot (FlopD contiguous -> one memcpy) | per-domain pending
  blocks (only that domain's flops) + masks. Generic entry mate_native_state(instance,
  layout_hash) called once at context creation returns base ptr + control struct (dirty,
  evaluate_count, snapshot_gens, pending valid/gen tags); abort on hash mismatch.
- Generated eval/commit take uint64_t* m with constant offsets (also removes slot
  indirection inside eval). Generic ABI + tracer call the SAME generated sync/commit/
  snapshot code via thin thunks (one implementation, no drift).
- Per group: import ... mate_T_cone_k(chandle ctx, bit initialized, bit[32*N-1:0] gens,
  logic [Win-1:0] in, output bit [Wout-1:0] out): not-initialized -> zero out; OR bval ->
  cold abort; word extract into m with changed->dirty; generated sync; eval if dirty;
  gather outputs. SV unpacks with one concatenation assignment. Tracing/eval-log one cold
  branch. Early-out if inputs + gens unchanged.
- Per committing edge: one fused call (X-check+record, sync, settle-if-dirty, snapshot,
  generated commit_<domain> writing its own pending block with mask = written, never for
  reset-held flops). Non-committing edges: level store (+record/trace if needed).
- Opt-in checked mode (env var read at create) running old validations; regression/fuzz
  must pass with it on and off.
- Risks: mask meaning change (changed -> written) vs reset pending applied between commit
  and sync; SV unused top bits must be masked; negedge record removal unproven (CDC /
  trace-only inputs); per-input changed flags should later feed Phase B dirtiness.

Skeptic review 2026-12-06 (adopted, supersedes conflicting points above):
- Early-out = skip apply/sync/eval when group inputs equal m, gens unchanged AND !dirty;
  ALWAYS gather every output arg from the instance output region (Verilator passes
  uninitialised output temps). No per-group output cache. Reset last-seen state on init.
- Committing edges record EVERY data input (cone + D-only), as today (same-instant
  input+clock race; CDC). Negedge record may go only if dpi_trace_d_only_input still passes
  (D-only trace process stays).
- Keep the clock/reset-as-data settle (sourceDrivesFlopD) after EVERY edge, both in the
  fused call and the level-only call.
- No $time on hot signatures; trace / eval-log use a separate cold variant under a flag.
- Marshalling: bit args under `ifdef VERILATOR (4-state sims keep logic + bval check, never
  silent X->0); gens as separate int unsigned scalars; each leaf in its own 64-bit-aligned
  lane of the packed in/out vectors; SV unpacks per leaf with part-selects.
- Generic ABI thunks are dead work: nothing outside abi_native + glue calls the hot entries.
  Retire mate_eval_cone/record/commit/begin_edges/sync/settle hot entries once unused; keep
  create/init/observables/get_all_observables/evaluate_count/enable_trace. Trace/flush/
  destructor paths must use the SAME glue sync/settle (no second state machine).
- Pending: entry = D snapshot when the guard passes else live Q; apply = plain memcpy of
  the domain block. Invariants (codegen-asserted where possible): clock-domain Q blocks
  disjoint; only later-applied reset pendings write live Q between commit and apply; init
  clears pendings.
- "Checked mode" DROPPED: regression + fuzz already compare against Verilator RTL.
- Layout changes once (C3), with dpi-vcd-compare + perf_ibex.sh in its acceptance.
- Target: non-eval mate samples <= 5% of config-3 profile; report cone/record/commit calls
  per cycle and the Verilator-side marshalling floor.

Steps (edit -> reviewer diff check -> commit; one full gate at end):
- C1: batched per-group cone call + fused edge call (per-leaf word pointers resolved once at
  context creation; glue reaches instance internals via an internal header, inline hot
  functions; early-out per spec; no per-call checks except bval under non-Verilator).
  Acceptance: regression + fuzz; dpi_* tests incl. dpi_comb_struct_port,
  dpi_unpacked_array_ports, dpi_trace_d_only_input, dpi_async_reset_same_pass,
  external_clock_*; apb_gpio dpi-vcd-compare; re-profile config 3.
- C1 IMPLEMENTED 2026-12-06 (uncommitted, under Opus review): regression 427/427, fuzz 0
  transitions, apb_gpio vcd-compare pass (ibex_top vcd-compare: 8 scopes name-only
  mismatches, identical at HEAD 20456e5 — pre-existing). Config 3: 450.5 -> 866.9 us/s
  (1.92x); eval 48.7%, non-eval mate 40.1% (clockEdge/commit 18.3%, cone/edge
  marshalling ~18%, beginEdges 1.9%, syncApply 1.6%), Verilator side 11.2%; 56.2 DPI
  calls/cycle, 0 generic ABI calls. Scripts build/snippets/c1_*, results build/c1prof.
- C2: generated per-domain commit / pending block / snapshot (memcpy apply).
  Acceptance: regression + fuzz; async reset / external clock probes above; re-profile.
- C2 IMPLEMENTED 2026-12-06 (uncommitted, under Opus review): generated domain-sized
  pend/apply, reset pending = gen tag, generated contiguous FlopD snapshot. Regression
  427/427, fuzz 0 transitions, two-domain probe build/snippets/c2_twodom.sv PASS. Config 3:
  866.9 -> 1073.3 us/s; eval 60.5%, non-eval mate 19.2% (clockEdge 2.5%, cone/edge glue
  self 15.2%), Verilator side 20.3%. Note: external_clock_*_static tests are not in
  tests/regression.py (pre-existing, not investigated).
  Opus review: accept. Known limitation: syncApply throws (loud) if a reset pending is
  released while an outstanding clock pending of the same pass is not yet due — unreachable
  under Verilator (all gen NBAs commit together), reachable on an IEEE event sim that runs
  processes between individual NBA updates. Follow-up nit: ABI recomputes per-entry pending
  offsets from storage widths (only total cross-checked); emit offsets from codegen.
- C3a (added 2026-12-06 after C2 profile): remaining glue = cone/edge glue self 15.2% +
  Verilator-side marshalling (part of 20.3%). Profile-driven micro-optimization of the
  per-call path toward non-eval mate <= 5%; see brief in C3a dispatch.
- C3a DONE 2026-12-06 (Opus review accepted): dense bit-packed DPI vectors
  (supersedes the skeptic's 64-bit lanes: <=64-bit vectors pass as plain ints in
  Verilator), generated straight-line apply/gather, glue .cpp at -O2 only. Config 3:
  1074 -> 1324 us/s; eval 74.6%, non-eval mate 10.6% (per-call cone glue ~7% = ~10 ns x 56
  calls/cycle; C2 commit path 3.4%), Verilator marshalling 3.9%, TB/scheduler 11%.
  perf_ibex +4.7%. Scripts build/snippets/c3a_*.
- C3b (next): (1) SV-side skip of a cone DPI call when the group's inputs + gens +
  initialized are unchanged since that group's last call (outputs held in module regs,
  assigned continuously). Sound because a group's outputs are a pure function of its input
  support and flop Q, and Q changes only via gen advance / init (clock/reset on datapath to
  outputs rejected); last-seen is per group on the SV side, not instance storage, so the
  same-region edge-record race does not apply. (2) hoist the async-reset guard out of the
  per-flop loop in generated pendClockDomain*.
- C3b RESULT 2026-12-06: (2) reset-guard hoist done (regression 427/427, fuzz 0). (1) SV-side
  call skip DROPPED: every held-state form inside Verilator's comb scheduling raises
  LATCH/UNOPTFLAT/MULTIDRIVEN (A4 rule: no lint_off in generated wrappers), and a plain
  triggered always @(...) is not settled comb logic, so a TB posedge process reads stale
  outputs when an input changes in the same instant (dpi_async_reset_same_pass failed).
  Experiments: build/snippets/c3b_lint/. The C-side early-out (C1) stays; the ~10 ns x 56
  calls/cycle floor is accepted. Next: eval is ~75% -> C3 then the slimmed Phase B.
- C3 DONE 2026-12-06 (Opus review accepted): one contiguous word buffer,
  constant offsets everywhere. Step-1 A/B: indirection + I/O/FlopQ/FlopD loads/stores ~17%
  of eval. Config 3: 1324 -> 1576 us/s; perf_ibex +1.2%. Eval breakdown (C3 step 1): gatherBits
  43% of eval (!), other chunk lines 27%, FixedValue helpers ~9% -> next lever is eval
  codegen (gatherBits), then Phase B.
- C3 (original text, superseded by the line above): contiguous layout + constexpr offsets in eval.
  Acceptance: regression + fuzz, dpi-vcd-compare apb_gpio + ibex_top, perf_ibex.sh.
- Gate: regression, fuzz, perf_ibex.sh, dpi-vcd-compare apb_gpio + ibex_top,
  perf_ibex_sim.sh job; re-profile (build/snippets/b0_*) vs the <=5% target.

## Phase D — eval codegen hot spots  [2026-12-06, within the approved "improve and measure" goal]

- D1: SLICE gather codegen. gatherBits (src/sim/fixed_value.h:184, per-bit loop over a
  std::array temporary, emitted only by the SLICE fallback at dpi_codegen.cpp ~3229 when
  sliceAffinePattern (dfg.h:761) fails) = 43% of ibex_top eval samples. 94 sites, all
  <=32-bit outputs: 26 single-bit broadcasts, ~30 run+replicated-sign-bit, tiled repeats,
  6 reversals, small permutations. Plan: decompose indices into segments (ascending run /
  repeated bit), emit per-segment shift+mask OR-ed at constant offsets (single-word fast
  path; multi-word falls back to slice/copyBits); generic leftover grouped by shift amount;
  gatherBits fallback with constexpr indices. Acceptance: regression, fuzz, a probe with
  sign-extension / broadcast / reversal / permutation / >64-bit slices, perf_ibex.sh,
  re-profile config 3. Analysis script build/snippets/gb.py.

- D1 DONE 2026-12-06 (Opus review; clang >256 fold limit fixed): gatherTerms / gatherSegments /
  constexpr gatherBits. ibex_top: all 94 sites -> gatherTerms. Config 3: 1576 -> ~3050 us/s;
  perf_ibex unchanged. New profile: eval 49.4%, non-eval mate 20.5%, Verilator marshalling
  8.1%. Eval breakdown: switch/select lines 52.8%, appendConcatPart 10%, local read/write
  ~20%, gatherTerms 3.5%, other FixedValue ~11%. Streaming operator {<<{x}} unsupported
  by mate (pre-existing).

- D2 (2026-12-06): MUX + CONCAT codegen. Analysis (on a pre-C3 local copy; histogram
  structure still valid): every MUX is an immediately-invoked lambda with a switch; 683 of
  881 ibex_top MUXes are 2-way (one case + default); arms eager; ~19% of nodes feed only
  one MUX's arms (small cones, lazy eval deferred). CONCAT = fold over appendConcatPart.
  Plan: (1) 2-way MUX -> ternary / branchless mask-select for single-word data;
  (2) single-word CONCAT -> one OR of constant-shifted lowU64 parts; (3) dense constant-arm
  switches -> range/mask tests or small tables, only if the re-profile justifies it.
  Scripts build/snippets/mux_hist.py, mux_lazy.py.

- D2 DONE 2026-12-06 (Opus review accepted): 706 two-way selects, 220 single-word concats.
  3057 -> 3158 us/s. (c) skipped: hot remaining switches are 32-way regfile reads of
  variables. Remaining: 175 lambda+switch MUXes, 32x1-bit concats.

## Phase B' — dirty-driven evaluation, re-planned 2026-12-06 after C/D

State: eval ~48% of config-3 runtime, 2.27 full evals/cycle. B0 activity still applies
(design property): ~30% of evals have 0 dirty nodes (clock-only steps), post-edge evals
~70% dirty, later input-change evals ~18% (input closure).
- B1': skip no-op evals. C2's syncApply copies whole pending blocks and marks the instance
  dirty unconditionally; make apply (and reset apply) report whether any Q word changed and
  dirty only then. Measure evals/cycle and us/s.
- B2': partitioned dirty-driven settle + group-scoped cone eval (original Phase B design and
  its skeptic findings), re-planned after B1' measurement.


### B1' result 2026-12-06
Correct but ~no gain on ibex_top (2.270 -> 2.269 evals/cycle; posedge applies nearly always
change some Q). Idle design: 2002 -> 3 evals. Per timestamp: 32.9k one eval, 15.0k two, 1.7k
three; 48.4k evals at posedge times, 19.6k at negedge (TB input changes).

### B2' design (2026-12-06)
- Partitions = intervals of the existing DFS topo order (acyclic by construction). Cut on
  class change (class = set of wrapper output groups whose backward cone holds the node,
  plus "feeds only flop D / other") or when a cost budget is reached (tunable; measure
  e.g. 64/256/1024). Partitions live inside chunks (never span a chunk); every value used
  across partitions is a spill slot (spill region of the contiguous buffer).
- Runtime: per-instance dirty bitmap (uint64 words) in the instance buffer/control block.
  Each partition is a guarded block: if (dirty bit) { clear; compute; for each boundary
  value: compare with old spill/storage word(s), store, on change OR the consumer bitmask }.
  Consumer masks and source->reader masks are constexpr tables.
- Sources: input word store (cone, edge data, trace-only inputs), clock/reset LEVEL store
  (replaces the forced evaluate on sourceDrivesFlopD and keeps aliased observables fresh),
  clock/reset pending apply (per-slot compare -> reader mask), initFlops/init (all dirty).
  Observable seed copies for INPUT/CONST-bound observables become part of the source's
  reader partition set.
- settle (settleIfDirty): run dirty partitions in order until none; beginEdges asserts
  bitmap empty. eval_cone(group k): run only dirty partitions in group k's cone mask (in
  order); others stay dirty. Trace dump / flush: settle dirty only (no forced full eval).
- evaluate_count counts calls that ran >= 1 partition; add a partition-run counter.
- Check mode (MATE_DPI_CHECK_DIRTY=1, read once at instance creation): after each settle,
  copy the buffer, run a full eval on the copy (all partitions forced), compare outputs +
  storage + spills, abort on mismatch naming the first differing slot; after eval_cone
  compare that group's outputs only. regression.py and fuzz/check.py get a passthrough so the
  whole regression + fuzz can run with it on.
- SKEPTIC 2026-12-07 (fix-first): at ~0.25 ns/node, guards + boundary compares are costly;
  DFS-interval cuts fragment (group-cone nodes interleave with D traversal) -> sort by class
  (popcount desc, stable DFS inside class; valid topo order) + min partition size ~100 nodes
  (merge into neighbour with union class), budgets 256-4000. Level stores: reader masks from
  EVERY read of the level slot (aliased observables, seeds); seeds become per-source
  pseudo-partitions (incl. FlopQ-bound). Per-slot change reports in apply_* / clock_apply /
  reset_apply. eval_cone early-out uses bitmap & coneMask_k; chunk guards test dirty&allowed.
  Init sets all bits + one pass; single ordered pass + assert empty (no loop). Check mode also
  at gather, beginEdges, trace_dump; once on 1M-cycle coremark; mate_get_observable throws if
  dirty. Simpler variant: static support masks (partition runs iff any source in its support
  changed; no boundary compares) reaches B0's support-based activity. Realistic net estimate
  5-12% runtime (B0 numbers), negative if fragmented. B0's "30% zero-dirty evals" contradicts
  B1' (no evals removed) -> re-measure.
- B2'a0 (go/no-go, measurement only): partition stats (DFS-interval vs class-sorted, budgets,
  min size), support-based vs value-pruned activity per eval on the current tree, forced-on
  guard overhead (text-hacked model). Go if projected net >= ~5% of runtime.
- B2'a0 RESULT 2026-12-07 (build/b2a0/, scripts build/snippets/b2a0_*): B0's "30% zero-dirty"
  was a VCD-timing artifact: 0% of evals have no changed source (56% inputs-only, 44% Q-only).
  Eval = 43.7% of runtime. ~30 partitions (DFS intervals, budget ~256, merged to >=100 nodes):
  support-based would run 65% of eval cost; value-pruned 56%. Class sorting gains nothing.
  Overhead (all forced on): guards+stores ~+4.7% runtime at ~30 partitions, +25.6% at 355;
  boundary compares +29-31% -> value pruning NO-GO. Prototype with real skipping (GSU1, 30
  partitions, per-eval straight-line scan of 180 source slots) = -3.3% runtime (identical
  coremark output); the scan costs +10.1% -> with change detection at store/apply time,
  projected net 8-13% -> GO for support-based only.
  DECISION (data-driven, deviates from the ESSENT boundary-compare model, reported to user):
  support-based dirtiness, ~30 partitions, static support masks, change detection inside the
  existing input-store and Q-apply compares (OR reader masks per slot), no boundary compares,
  no class sorting. Do the eval-count fixes (per-site attribution in progress) first.
- Steps: B2'a partitions + dirty bitmap + dirty settle (eval_cone still settles all) + check
  mode + counters; B2'b group-scoped eval_cone + trace dirty-only + C4/C5/C6 probes on the
  partition counter. Gate: regression + fuzz with check mode on and off, probes from the
  original Phase B skeptic list, perf_ibex.sh, vcd-compare apb_gpio + ibex_top,
  perf_ibex_sim.sh job, re-profile.

## GATE + MERGE 2026-12-09  (pick-up summary: docs/scratch/dpi_perf_status.md)
Final gate at 514cae2: regression 427/427, fuzz 0 transitions, apb_gpio vcd pass, ibex_top same
8 name-only scopes, perf_ibex 10.82 s. perf_ibex_sim (us/s median): cfg1 10833, cfg2 2466
(controls, -2%), cfg3 4213 (was 451.6, 9.3x), cfg4 43.07 (was 33.27). All 12 md5 identical.
Merged dpi-partition into main locally (not pushed). Phase C/D/E1 DONE; E2 dropped.

## Phase E — two-region lazy evaluation  [user proposal 2026-12-07; replaces B2' partitions for now]

Eval attribution 2026-12-07 (build/snippets/ev_*; ibex_top 20k cycles): 2.207 evals/cycle,
ALL from cone calls, none from edge calls: posedge #1 cone_6 after Q apply 1.000; negedge
cone_6 after D-only inputs (gnt/rdata/data_bank rdata) recorded by edge_clk_i_negedge 0.659;
posedge #2/#3 cone_0 / cone_4 own inputs (rvalid, tag rdata) changed by the same NBA 0.548.
(Agent's "every cone applies all inputs" fix rejected: it makes every group process read all
inputs -> false comb deps, violating A2' objective b.)

User design: inputs are just recorded; the full D logic is computed only at a clock edge;
only outputs (whose cones include top inputs AND flop Q) are computed eagerly.
- Regions (codegen): OUTPUT region = union of backward cones of all top output leaves (closed
  under predecessors); D region = all other nodes (feed only flop D / internal). Emit the
  OUTPUT region first in topo order, then the D region; values crossing regions are spills.
  Two generated entry points evalOutputs(m) / evalD(m) (chunked as today).
- Dirty: out_dirty, d_dirty. Input lane store: lanes in the output-region support set both;
  D-only lanes set d_dirty only. Q apply change sets both (refine later). Clock/reset level read
  as data: dirty the region(s) that read it (no forced evaluate). Init: both dirty + run both.
- Cone call: apply own lanes, sync, if out_dirty evalOutputs, gather. Edge call (committing):
  record all data inputs, sync, if out_dirty evalOutputs, if d_dirty evalD, beginEdges,
  commit. Non-committing edge: record + level store only (no eval). beginEdges asserts clean.
- Observables: D-region internal observables are stale between edges; trace dump / flush /
  mate_get_all_observables paths run both regions first (dirty-only).
- Expected ibex_top: ~1 evalD (~70%) + ~1.55 evalOutputs (~30%) per cycle ~= 1.2 full-eval
  equivalents vs 2.21 -> ~45% less eval work (~15-20% runtime).
- E1 DONE 2026-12-07 (Opus review accepted): ibex_top OUTPUT 1204 nodes /
  cost 2134 (1 chunk), D 3100 / 5610 (2 chunks), spills 291 -> 328. 1.000 evalD + 1.614
  evalOutputs per cycle. Config 3 ~3150 -> ~4250 us/s (+35%). Profile: eval 30.7%, non-eval
  mate 27.4%. perf_ibex 10.76 s. D dirty marking counts only live D reads.
- E2 IMPLEMENTED 2026-12-09, NOT committed (patch build/snippets/e2_group_cones.patch, also
  in the working tree): per-group cone functions + per-group dirty bits. Correct (427/427,
  fuzz 0, probes, vcd) but NO wall-clock gain on ibex_top (interleaved A/B E1 ~4250 vs E2
  ~4210 us/s, noise); evalOutputs 1.614 -> 1.000 + g0 0.529 (cost 20) + g4/g5 0.085; eval
  share 30.7% -> 27.6% but glue apply/prologue grew; compile +4% (g4/g8 cones ~69% of region
  duplicated). User 2026-12-09: DROPPED (patch kept in build/snippets).
- E2 (original text): split OUTPUT region per wrapper group (user priority 1) so input-change evals
  (cone_0 rvalid) run only that group's cone; optionally D region per clock domain.

## Phase B — partitioned, dirty-driven evaluation  [user approved direction 2026-12-06]

Status: PLANNED. Branch: `dpi-partition` off main (20456e5).

### Decisions (user, 2026-12-06)

- Goal: less work per evaluation. No numeric speed target: improve and measure
  (configs 3 and 4 of the baseline table above). C4/C5/C6 are correctness checks on
  eval/partition counters, not the goal.
- Priority 1: an input change that reaches outputs (`mate_eval_cone`) recomputes only
  that group's cone, not the whole graph. Priority 2: the main settle (before edges,
  after commits) is granular: dirty tracking so one changed value doesn't recompute
  everything.
- Model: ESSENT-style. Disjoint, acyclic partitions of the flat DFG, one dirty bit
  each. A partition runs only if dirty; when it runs it compares each boundary output
  with the old value and dirties consumer partitions only on change.
- Partitions are whole chunks or smaller, never across chunks; boundary values are
  spill slots (spill criterion becomes "crosses a partition"). In-house partitioner,
  no external library (no KaHyPar/METIS).
- Codegen-only (`src/dpi_codegen/`, `src/abi/`). No DFG pass, no mateir.json change.
- Source dirtiness per top-input slot and per flop Q: codegen tables source ->
  reader partitions; input apply / pending sync dirty readers only of values that
  actually changed. Replaces the global `inputs_dirty`.
- Observables: a skipped partition's observables are still valid (inputs unchanged),
  so trace paths settle dirty partitions only (no forced full eval); input/CONST-bound
  observable seeds update per source. Verified by `dpi-vcd-compare`.
- Step 0 measures activity first: go/no-go before building.

### Design sketch (refined by step 0 / skeptic)

- Partitioning: partitions are intervals of ONE global topo order (acyclic by
  construction). Order nodes so that nodes with equal class are contiguous where the
  order allows; class = (set of output groups whose backward cone holds the node,
  reaches-flop-D/other). Cut on class change or partition cost budget (tunable,
  measured). This keeps each group's input cone in its own small partitions.
- Runtime state per instance: dirty bitmap (one bit per partition). Static tables:
  partition -> consumer partitions per boundary slot; input slot -> partitions;
  flop Q slot -> partitions; group -> its cone partitions (topo order).
- `settle` / `settle_if_dirty`: run all dirty partitions in topo order (invariant at
  `mate_begin_edges` holds: nothing dirty). `mate_eval_cone(group)`: run dirty
  partitions in the group's cone only; the rest stays dirty for the next settle.
- Counters: `mate_evaluate_count` unchanged meaning (calls that ran >=1 partition);
  new partition-run counter (and nodes-evaluated) for measurement.
- Debug check mode (runtime env var, e.g. `MATE_DPI_CHECK_DIRTY=1`): after each
  dirty-driven eval, run a full eval into shadow buffers and throw on any difference in
  outputs / FlopD / spills / observables. Plus a force-full-eval knob for A/B.

### Skeptic review 2026-12-06 (adopted)

- Staging (within the approved model): priority 1 first with one generated function
  per output group = that group's backward cone to sources, in topo order, all locals,
  recomputed fully per call; the rest of the design stays dirty for settle. Partitions +
  boundary compare then serve priority 2 (main settle) only.
- Every writer of input / Q storage must dirty the readers of the slots it changed:
  applyRawInputUpdates, mate_set_input(s), setStorageFromEdge (clock/reset levels, today
  NOT dirtying; hidden by unconditional mate_settle after commits when sourceDrivesFlopD,
  dpi_codegen.cpp ~1752/1775, and by _trace_dump's forced settle ~1514), applyPending,
  reset_apply (deferred/direct), clock_commit (mate_apply_clock), flops_init,
  mate_instance_init. setStorageFromEdge returns changed.
  User 2026-12-06: clock/reset edges themselves dirty nothing; they only commit flops, and
  a Q that actually changes dirties its readers. The only extra case is a clock/reset
  LEVEL read as data by comb logic (codegen already detects it: sourceDrivesFlopD) or by
  submodule observables aliasing clk/rst: then that level slot dirties its readers like
  any input (static table; empty for designs without such use).
- `mate_settle` = dirty-only settle once partitions exist; a separate full-eval entry for
  the vector-sim harness paths if they need it. Init sets all dirty bits.
- `mate_begin_edges` throws if any dirty bit is set.
- Check mode: after eval_cone(A) compare only A's outputs + clean partitions' stores; at
  settle points compare everything. Env var read once at instance creation. Must run over
  the whole regression + fuzz (pass-through in tests/regression.py, tools/fuzz/check.py).
- Boundary compare: precomputed consumer bitmask per boundary slot, one OR; all words,
  top word masked. Report run-all-with-guards vs today (overhead alone).
- Partitioner: exact algorithm defined in B2 (e.g. Kahn with class priority + merge of
  adjacent partitions into union classes); report partition count, mean cost, spill words,
  boundary words.
- Counters: C4/C5/C6 assert on partition/cone-run counters, not mate_evaluate_count.
- Item 12 resolved (analyst): top output and flop D leaves are bound to OUTPUT sink nodes
  (copy of driver, never skipped), so their stores run whenever their node runs. The
  convention is unenforced: B1 adds a codegen throw if an output / d_node binding is not
  an OUTPUT node. Stale comment dpi_codegen.cpp ~3134 (FlopD half) to fix in B1.
- Considered and OK: external instances (gated clock edge settles before snapshot),
  MUX arms eager, X lowers to zero() and is not a source.
- Old ibex numbers (300k nodes, 91.6k spills, 99.5% one component) predate vectorize/cse:
  ibex_top model now has 3 chunks, ~4.3k locals, 291 spill words; config 3 is ~22 us/cycle,
  so eval may not dominate. B0 profiles first.

### Steps (each: implementer edit -> reviewer diff check -> commit; one full gate at the end)

#### B0 — measurement  (no src changes; go/no-go)
- Profile ibex_top coremark config 3 (and config 4 briefly): share of runtime in
  evaluate_combinational vs wrapper/DPI glue/commit/record. Evals per cycle by site.
- Static: per output group with input support, backward-cone size (nodes, cost) as % of
  design; same for apb_gpio.
- Activity upper bound per evaluation call (not per timestep): a node is dirty if any
  source in its transitive support changed since the previous eval.
- Analyst: how output / FlopD slots bound directly to INPUT/CONST nodes are filled today.
- Go criterion: eval share x (1 - dirty fraction) is worth it; else bring options.

##### B0 results (2026-12-06, server, tree 7a12ffdd; scripts build/snippets/b0_*, prof_*; raw build/b0/)
- Config 3 profile: eval chunks 25.1%, mate glue 69.5% (mate_eval_cone incl. 38.3 of which
  ~25 eval; record_input_values 14.3; commit_clock 10.6; get_output 9.2; checkedInstance /
  validateWords / wordCount ~8.7 self), Verilator TB+wrapper 5.4%. Config 4: trace_dump
  56.7% (31% Rb_tree walk in the VCD tracer), eval 12.9%.
- Per cycle: 2.27 evals (all at eval-cone site), 52 mate_eval_cone calls (13 groups x ~4),
  313 mate_get_output calls, 4 record, 4 commit_clock. ~2.45 us per full eval.
- ibex_top DFG 5,002 nodes / 2,635 compute. Input-supported group cones: union 23% of
  nodes (sum 58.7%); flop-D cone 92%; all inputs reach 49.6%.
- Activity: 30% of evals are clock-only with 0 dirty nodes; post-edge evals ~70% dirty;
  later (input-change) evals: input closure 18% of nodes, group cone ~1.7%.
- Ceiling of node-granular dirty eval: ~16-17% of runtime (~1.2x). Skipping clock-only
  evals alone ~7.5%. B1 alone (cone funcs) gains ~nothing: the input change still has to
  reach flop D (18%), so the pre-edge settle would do a full eval instead.
- Verdict: NO-GO as the main lever; glue (~70%) dominates. Options brought to user.

#### B1 — per-group cone functions  (priority 1)
- Codegen: one function per wrapper output group computing its backward cone (locals only,
  writes the group's outputs + cone nodes' stores consistently); mate_eval_cone(group)
  applies inputs/sync then runs only that function, leaving the design marked dirty for
  settle. Cone-run counter. Check mode (outputs of A after eval_cone; full at settle).
- Acceptance: regression + fuzz with check mode on and off; C4/C6 probes on the counter.

#### B2 — partitioned dirty-driven settle  (priority 2) + trace paths
- Partitioner, per-partition dirty bits, boundary compare, per-source dirtiness for all
  writers above, dirty-only mate_settle replacing the post-commit full settle and the
  trace-dump forced settle (measure the trace change on its own), begin_edges invariant.
- Probes: sync-reset flop reading async reset level; clock as data into D; submodule
  observable aliasing clk/rst (trace VCD compare); CDC input recorded by another domain's
  edge then that domain's edge; two instances different stimulus; reset+clock pending on
  the same slot in one sync; C5 on the counter.
- Gate: regression + fuzz (check mode on and off), perf_ibex.sh (compile within 10%),
  dpi-vcd-compare apb_gpio + ibex_top, perf_ibex_sim.sh job (3/4 measured; 1/2 within ~5%).

## Log

- 2026-12-06: Phase B planned (partitioned dirty-driven eval); user approved all recommendations, no speed target.
- 2026-12-06 GATE PASS at 9159c66: regression 426/426, fuzz 0 transitions vs ref, perf_ibex 10.75 s vs ref 2d4a067 10.64 s (+1.0%, server), apb_gpio trace VCD compare all pass. No repo docs/scratch/skills described wrapper internals, so A3 needed no doc edits.

- 2026-12-05: analysis of current wrapper vs proposal; red/green check built.
- 2026-12-06: check RED as predicted. Skeptic review: adopted A1'/A2' reorder,
  per-port grouping, pending-buffer spec, trace process, probes (a)(c)(d).
  User: per-(signal,edge) processes; clock/reset on datapath unsupported.
- 2026-12-06: A1' committed 4fd9763 (branch dpi-wrapper-post-nba). Opus review found
  reset-vs-clock same-pass bug (reset pending diffed against live Q) -> fixed with exact
  per-reset slot list (reset_written_storage_indices); test dpi_async_reset_same_pass.
  Red/green check now PASS. Deviations: mate_sync/mate_eval_cone take epoch; inactive
  edges get level-only processes; external sinks written with '=' from always_comb.
