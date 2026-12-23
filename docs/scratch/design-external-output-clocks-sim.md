# Design note: DPI support for clocks sourced at external-module outputs

Status: DRAFT (2026-12-04), revised after skeptic review and the epoch-snapshot probe; awaiting user approval. Plan: `docs/scratch/plan-external-clocks.md` Step 3.
Line numbers verified by analysts on 2026-12-04 at a81e3a0 (approximate where marked ~).

Principle (user, firm): external outputs are indistinguishable from top-level inputs; external
inputs are the same as top-level outputs.

## 1. How externals are simulated today (DPI flow)

The real external RTL is the only behaviour. The generated wrapper `<top>_dpi` instantiates it next
to the model; Verilator compiles all of `rtl/*.sv` for both the RTL DUT and the wrapper.

`src/dpi_codegen/dpi_codegen.cpp:1758` (makeSv)
```
// External module instances. The simulator has the real RTL, so the wrapper
// instantiates it and wires it to the model boundary: sinks are driven from
// the DPI, sources feed back in, and clock/reset pass through untouched.
```
- External OUTPUT -> model INPUT leaf `<inst>.<port>` (async or sync), registered by
  `collectExternalBoundaryMetadata` (`src/sim/runtime_metadata.cpp:~433-455`) and pushed into
  `ports.async_inputs`/`sync_inputs` (`dpi_codegen.cpp:~573`), never into `ports.clocks`.
- Model OUTPUT -> external INPUT: wrapper net written with NBA in the comb-refresh block
  (`dpi_codegen.cpp:~1960-1967`, "so the external module always samples their PRE-edge values")
  and in the edge block's output commit.
- External clock/reset inputs driven straight by a TOP clock/reset pin are a continuous
  `assign` pass-through, not a model output (`runtime_metadata.cpp:409-421`
  `topClockResetLeafNodes`, twin at `dpi_codegen.cpp:494-502`).
- Order per instant (wrapper blocks): input recorder `always @(data inputs)` stores inputs;
  comb refresh `always @(comb-cone inputs)` evaluates and writes comb outputs; edge block
  `always @(top clocks or resets)` (`dpi_codegen.cpp:~2000-2125`): record inputs,
  `_settle_if_dirty`, `_commit_<clk>_<edge>` for every changed clock, one `_settle`, outputs `<=`.
  Edge detection: `last_<clk>` + `!==`, both edge functions dispatched by value.
- No combinational-loop handling through externals; a model->external->model comb path closes
  through ordinary SV event scheduling (apb_ram: `ram_we/PADDR` -> `behavioral_ram` -> `rdata`).
- Same-instant guarantee is only within ONE run of the edge block (`dpi_codegen.cpp:~2048`):
  "Every edge in this instant commits first; the single settle below then evaluates once."
  There is no pre-edge snapshot across deltas (`_record_input_values` uses `$time` only to batch
  traces, `dpi_codegen.cpp:1294-1315`; `mate_commit_clock` uses `evaluate_before_commit=false`,
  `src/abi/abi_native.cpp:1158`).

## 2. Driving and edge-detecting an external-output clock

### Today
- Independent (`source: clk_o`): the registry holds `{[u_cg], Output, clk_o}`; DPI build throws
  at `runtime_metadata.cpp:147` ("unsupported non-top-input source"). Loud, fine.
- Same-as-input (`outputed_at: [clk_o]`): `global_domain_resolve.cpp:953-958` resolves the
  carried output to the driver of the external's input, and `internClock` (keyed on (source, edge),
  :617) gives the gated flops clk_i's ClockId. The IR keeps NO trace that they are clocked through
  `u_cg`. The DPI model would commit them on EVERY clk_i edge, including en=0. SILENTLY WRONG
  (currently hidden only because no outputed_at test has a verilator target).

### Root cause: a gate output is a DERIVED clock, not an outputed_at carrier
`ext_clkgate.sv` (the test gate, latch-based):
```sv
always_latch begin if (!clk_i) en_latch = en_i; end
assign clk_o = clk_i & en_latch;
```
| | `outputed_at` (carrier) | derived clock (gate, divider, mux) |
|---|---|---|
| timing / CDC | the input's domain | synchronous to the input's domain: timed crossings, no synchronizer |
| events | the input's edges (forwarded clock, buffer) | its own edges (disabled gate: none) |

Gate sidecars (`prim_clock_gating`, `ext_clkgate` tests) use `outputed_at` only because it is the one
way to say "synchronous to clk_i, no CDC"; it also claims identical edges, which is false. Decision
(user, 2026-12-04): add a sidecar notion of a derived clock; KEEP `outputed_at` for modules that
forward their clock.
```yaml
# ext_clkgate.domains.yaml
clock_domains:
  clk_i: { source: clk_i, edge: posedge, inputs_outputs: [en_i] }   # unchanged
  gclk:
    source: clk_o
    derived_from: clk_i      # own ClockId, own edges; synchronous to clk_i's domain
```
- Analysis: `gclk` interns its own ClockId (`{[u_cg], Output, clk_o}`) with
  `derived_from: <clk_i's ClockId>`. Domain/CDC checks treat a derived clock and its root as
  synchronous (canonicalise to the root). Simulation: an ordinary external-output clock (Step 3a).
- `outputed_at` keeps its meaning (forwarded clock = the input's domain AND edges). Simulation
  reuses the input clock's commits: a forwarded clock's edge lands in the same pass as the input's
  (combinational path through the black box), and the epoch snapshot (Sec. 3) makes the commit
  order irrelevant, so this is exact. A sidecar that lies (`outputed_at` on a gate) shows up as a
  DPI-vs-RTL mismatch, not silently. No IR change for `outputed_at`.


### Proposed
External-output clocks become wrapper clocks, exactly like top clock pins (principle):
- `runtime_metadata` resolves a clock source `{[path], Output, port}` to the external-output
  input leaf `path.port` (generalise `resolveTopInputSource`; register external leaves before
  the clock/reset loops, today they come after, `:604/:624` vs `:637`). Kind Clock leaves go to
  `ports.clocks`, not `async_inputs`.
- Wrapper: the edge block is sensitive to the external output net, with `last_<sanitized>`, and
  `_commit_<sanitized>_posedge/negedge` (names via `sanitizeIdentifier`, the leaf name is dotted).
- `abi_native.cpp:395-398` `commitClockEdge` already drives the clock by its source storage index
  looked up by leaf name; works for an external leaf unchanged.
- Independent and derived clocks are handled identically in simulation: both edge on the observed
  `clk_o`. They differ only in analysis (derived: synchronous to its root). `outputed_at`
  (forwarded) clocks reuse the input clock's commits.

## 3. Timing: the delta-cycle question

Trace, time T, clk_i 0->1, en_q (clk_i domain) drives `u_cg.en_i`, flop `a` on clk_i, flop `b`
on clk_o, `b <= a` and `a <= b`.

Verilator/RTL (IEEE regions):
| region | event |
|---|---|
| active | clk_i=1; latch closes; `clk_o = clk_i & en_latch` rises (same active region) |
| active | `@(posedge clk_i)` and `@(posedge clk_o)` blocks run: `a`, `b`, en_q all sample PRE-edge values |
| NBA | a, b, en_q update; en_i changes but the latch is closed until clk_i falls |

DPI wrapper with clk_o added to today's edge block (no other change). Under IEEE scheduling
alone the order of the gate's `assign` and the edge block is unspecified:
- case A, edge block first: commit clk_i, settle; clk_o rises; edge block runs again and
  `_commit_clk_o_posedge` commits FlopD from the post-clk_i settle (`b` gets NEW `a`). Wrong.
- case B, gate first: one edge-block run sees both changes; all commits read the same pre-edge
  FlopD snapshot (`dpi_codegen.cpp:~2048`). Correct.

**Measured on Verilator 5.046 (the repo's image): case B.** Probe `build/snippets/s5/` (real
`ext_clkgate.sv`, wrapper-style edge block `always @(clk_i or clk_o)` with `last_` registers,
opaque DPI commit calls; default flags and the test Makefile's flags, `--x-initial unique`):
```
run t=5 clk_i=1 clk_o=1 last_i=0 last_o=0     <- one run per instant, both edges visible
run t=10 clk_i=0 clk_o=0 last_i=1 last_o=1
```
Verilator evaluates combinational logic feeding a trigger (the latch + `assign`) while computing
triggers, before running the triggered edge block. So for a combinational gate like `ext_clkgate`, today's single-run batch happens to be exact on
Verilator 5.046. This is not IEEE-guaranteed, and it breaks for any clock edge that arrives a delta
late (proved below); hence the epoch snapshot.

Flop-derived external clocks (divider: `always_ff @(posedge clk_i) div <= ~div`): `div` rises in
the NBA region; RTL's `@(posedge div)` flops sample post-NBA values, and the model must too (the
epoch snapshot below retakes the snapshot there). Model outputs stay written `<=` in the first
iteration, same NBA region as RTL flop Q.

Enable path (model -> `u_cg.en_i`): written with `<=` in the same NBA region as RTL's `en_q <=`;
the latch is closed then, so exact. A combinational enable changing in the same instant the latch
closes is a race in RTL too.

Model output -> another external's clock input: `runtime_metadata.cpp:409-411` is this hazard:
```
// ... An external module port driven directly by one of these is a pass-through: the generated
// wrapper wires it straight to the real clock/reset net, so it must NOT become a DPI model output
// (an NBA-delayed clock would shift the edge by a delta cycle).
```
The pass-through set holds only TOP clock/reset leaves, so `u_cg.clk_o -> ext2.clk_i` becomes an
NBA model output and ext2's flops sample post-edge values: wrong. Fix (principle): the pass-through
set covers every Clock/Reset-kind input leaf, top pin or external output (both twins). A clock
reaching an external clock input THROUGH model logic is a generated clock: loud CompilerError.

### Order-independent fix: nba_epoch pre-edge snapshot (proposed, probe-proven)

Relying on Verilator's ordering is not needed. Root cause of case A: a model commit takes effect
immediately and the settle after it overwrites FlopD, while RTL flops update only in the NBA region.
Fix: every commit in one scheduler pass reads ONE pre-edge FlopD snapshot, however many times the
edge block runs in that pass:
```sv
logic nba_epoch = 1'b0;                 // toggled only via NBA: changes only in the NBA region
always @(clk_i or u_cg__clk_o ...) begin
  _begin_edges(ctx, nba_epoch);         // model: if snapshot tag != nba_epoch, copy FlopD, tag it
  nba_epoch <= ~nba_epoch;              // every run in this pass schedules the same toggle
  if (clk_i_changed) _commit_clk_i_posedge(ctx);    // commits read the snapshot
  if (u_cg__clk_o_changed) _commit_u_cg__clk_o_posedge(ctx);
  _settle(ctx);                         // live state moves on; the snapshot stays
  ...
end
```
- Never reset: only equality matters. Between two `_begin_edges` calls the bit moves at most once
  (every toggle is scheduled by a run that called `_begin_edges` first), and within one pass all
  runs read the same old value, so it moves exactly once per pass. One bit suffices. Only the
  model's tag is initialised ("no snapshot", in `mate_instance_init`/`_init_values`).
- Same pass (gate, buffer, a gate whose output lands a delta late): tag unchanged, snapshot reused,
  all commits pre-edge. Correct.
- Flop-derived clock (divider): `div` and `nba_epoch` both update in the NBA region; the variable
  update happens before any re-triggered process runs, so the next run retakes the snapshot from
  the post-NBA settle. Correct (a `$time`-keyed snapshot gets this wrong).
- TB data driven with `<=` at the edge lands in the NBA region: new pass, cannot leak into this
  edge's commits. Settles outside the edge block (comb refresh, recorder) move only live state.
- Cost: one FlopD copy per pass that has edges, one new ABI entry point (`_begin_edges`), commits
  read the snapshot instead of live FlopD. Perf to be measured (`perf_ibex.sh`).

**Proof: `build/snippets/s5/epoch/`** (toy model in `model.cpp` with live state, FlopD from the last
settle and the epoch-tagged snapshot; `t.sv` runs RTL flops and two wrappers side by side,
Verilator 5.046, default flags and the test Makefile's flags, identical results). Flops: `a <= a+1`
on clk_i; `b <= a` on `clk_g`, a gate whose output lands one delta late (`always @(clk_i) #0 clk_g
= clk_i & en`), which FORCES case A under IEEE scheduling; `c <= a` on `div` (external divider,
flop-derived); `d <= a` on the real latch gate `ext_clkgate.clk_o`.
```
t=6  RTL a=1 b=0 c=1 d=0 | w0 a=1 b=1 c=1 d=0 | w1(epoch) a=1 b=0 c=1 d=0
t=16 RTL a=2 b=1 c=1 d=1 | w0 a=2 b=2 c=1 d=1 | w1(epoch) a=2 b=1 c=1 d=1
...
w0 (today) mismatching samples: 6 ; w1 (epoch) mismatching samples: 0
```
- w0 (today's wrapper): `b` takes the POST-edge `a` at every edge: case A is real once a clock
  edge arrives a delta late, even if Verilator orders the latch gate favourably (`d` correct).
- w1 (epoch): matches RTL on all four flops, including the post-NBA divider sample `c`.
- Limits: a toy model, not generated code; TB `<=` data at the edge and async resets through the
  edge block are argued above, not probed. Step 3a's tests cover them on the real flow.

What the design gives up: nothing known vs Verilator for clocks that reach the wrapper as nets
(top pins, external outputs). An earlier variant (deferring commits to an NBA-toggled commit block)
was rejected by review: comb refresh can run between edge capture and commit and leak post-edge TB
data into FlopD, and it shifts model outputs one region late. The epoch snapshot keeps commits in
the edge block and outputs where they are today.

## 4. Downstream code assuming top-input clock sources

| site | today | change |
|---|---|---|
| `src/sim/runtime_metadata.cpp:17-18` `isTopInputSource`, `:147` throw | rejects | accept `{path,Output,port}` -> external leaf; keep throw for anything else (internal signal) |
| `runtime_metadata.cpp:604-616, 624-635`, `runtime_metadata.h:191-193` (`clock_domains_by_top_input`, `reset_*`) | keyed by top leaf; read only by the legacy vector simulator | deleted with it (Step 3-0); register external leaves before the clock/reset loops (`:637`) |
| `runtime_metadata.cpp:409-421` `topClockResetLeafNodes` + twin `dpi_codegen.cpp:494-502` | top pins only | all Clock/Reset-kind leaves incl. external outputs |
| `dpi_codegen.cpp:~573` external outputs -> async/sync | clock leaf treated as data | Clock-kind -> `ports.clocks` |
| `dpi_codegen.cpp:717-728` `ports.clocks` from top inputs; `:779` "requires at least one clock input" | | include external-output clocks |
| `dpi_codegen.cpp:829-875` `runtimeClocksForPort`, `clockSourceNode` (match by `port.leaves.front()`) | silently no match for ext clocks | works once ext clock is a Port in `ports.clocks`; add a throw if any metadata clock is unmatched |
| `dpi_codegen.cpp:1242, 1318-1345, 1611, 1831/1867, 1991-2026, 2062-2092` (init, commit fns, last_, edge block) | bare `clock.name` identifiers | sanitized identifiers; `nba_epoch` + `_begin_edges` (Sec. 3) |
| `abi_native.cpp` commit path (`mate_commit_clock`, `evaluate_before_commit=false`, :1158) | commits read live FlopD | new `mate_begin_edges(epoch)`; commits read the epoch snapshot |
| `src/abi/abi_native.cpp:380-410` `commitClockEdge`, `:515-545` `buildClocks`, `:1006-1029` `mate_clock_id` (by `display_name`), `:~415` sync-input clock_id check | one runtime clock per ClockId, by leaf name | no change: every edge source is its own ClockId (derived clocks) or reuses the input's (forwarded) |
| `runtime_metadata.h:194` `flops_by_clock` (map by ClockId), `dpi_codegen.cpp:2134-2140` `generatedClockIdForDomain` (first match), `:1326,1618` `syncInputsForClockDomain` | one runtime clock per ClockId | as above |
| `global_domain_resolve.cpp:793-800` `recordTopClockDomain` (early return for Output, handled by `recordTopExternalClock` :631); `recordTopResetDomain` ~820 silently returns for non-Input | | resets from external outputs already a CompilerError upstream (Decisions); make this return a throw (invariant) |
| `tools/mate-vector-simulator/vcd_writer.cpp:~234` | throws | deleted (Step 3-0) |
| `global_domain_resolve.cpp:953-958` (`resolveExternalOutputSource`, reached from flop path `:1057-1060` AND port-demand path `:729-735`/`sourceForInput` `:919`) outputed_at -> clk_i ClockId | correct for a forwarded clock | unchanged; `derived_from` domains intern their own ClockId (both paths) |
| sidecar loader `passes/io_domains_set.cpp`, `src/domains.schema.json`; domain/CDC comparisons (~11 `clock_domain ==` sites, `sync_domain_propagate`, `cdc_check`) | no derived clocks | `derived_from` key; ClockDomain gains `derived_from: optional<ClockId>`; comparisons canonicalise to the root |

## 5. Test plan

Observability rule (review B2): the DPI checker compares only TOP OUTPUTS at top clock edges
(`tools/gen_tb.py:813-860`). Today's `external_clock_output*` RTL exposes no gated flop
(`q` is on clk_i; "The gated counters feed nothing in clk_i's domain"), so they would pass even
if every gated flop were wrong. Every DPI test below must drive a top output from gated flops. For
independent clocks the top output is declared in a top domain `source: u_cg.clk_o` (supported
since 108acb9, cf. `external_clock_top_source_static`); for outputed_at it is clk_i's domain.
Negative control: each step's acceptance shows the test FAILS with the fix disabled.

Existing tests promoted to DPI PASS (add `work/verilator`, add a gated top output):
- `external_clock_output` (independent, posedge, enable = model flop) -> Step 3a.
- `external_clock_edges_static` (independent, pos + neg) -> Step 3a.
- `external_clock_output_same` (gate, posedge, model enable): sidecar migrated from `outputed_at`
  to `derived_from` -> Step 3b.
- `external_clock_wrapper_static`, `_same_module_static`, `_top_source_static`,
  `_carried_source_static`: stay static-only (their structure is covered by the above; add
  verilator targets only if cheap). Check Verilator lint of `ext_clkgate.sv` under the repo's
  `VERILATOR_WARNS` first (probe s5: no LATCH warning with default flags).

New:
- `external_clock_cross_dpi` (3a): `a` on clk_i, `b` on gated clk_o, `b <= a`, `a <= b`, both visible
  at top outputs; TB toggles enable. Pins the Sec. 3 single-batch behaviour.
- `external_clock_sync_input_dpi` (3a): a top input declared sync to the external-output clock
  (top sidecar `source: u_cg.clk_o`) sampled by gated flops; exercises the sync-input clock_id
  check (`abi_native.cpp:~415`).
- `external_clock_feeds_external_dpi` (3a): gated `clk_o` wired straight into a second external's
  clock input (pass-through generalisation); FAIL sibling: the same through model logic -> error.
- `external_clock_divider_dpi` (3a): external divider (flop-derived clock), model flops on it
  sampling clk_i-domain flops, exposed at top outputs.
- derived variants (3b): posedge and negedge, enable = model flop and comb enable; a gated flop
  sampling an ungated flop of the root domain and vice versa with no synchronizer (must be accepted
  by analysis and exact in DPI).
- forwarded clock (3b): an external with `assign clk_o = clk_i;` and `outputed_at: [clk_o]`; flops on
  it sampling clk_i flops; DPI PASS.
- FAIL (3b): crossing between a derived clock and an UNRELATED clock without a synchronizer is
  still a CDC error; `derived_from` naming a non-clock / unknown domain is a load error.

## 6. Implementation steps

Step 3-0 — remove the legacy vector simulator (Q4); scope in `docs/scratch/plan-external-clocks.md` Step 3.


Step 3a — independent external-output clocks in the DPI model.
- runtime_metadata: register external leaves before the clock/reset loops; accept a clock source
  `{path, Output, port}` as that leaf; keep the throw for internal-signal sources; (the `*_by_top_input` maps are gone after Step 3-0). Pass-through set = all Clock/Reset-kind leaves (both twins:
  `runtime_metadata.cpp:409-421`, `dpi_codegen.cpp:494-502`); clock reaching an external clock
  input through model logic -> CompilerError.
- dpi_codegen: Clock-kind external outputs go to `ports.clocks` (not `async_inputs`), with sanitized
  SV identifiers for `last_`, `_changed` and commit functions; throw if any metadata clock matches no
  wrapper clock (`runtimeClocksForPort` silent miss).
- outputed_at (forwarded) clocks: flops reuse the input clock's commits; no change needed beyond
  the pass-through generalisation.
- `recordTopResetDomain` silent return for non-Input sources -> throw.
- Epoch snapshot (Sec. 3): ABI `mate_begin_edges(epoch)` + FlopD snapshot tagged by epoch, commits
  read it; wrapper `nba_epoch` bit, `_begin_edges` at the top of the edge block. Applies to every
  DPI test (top clocks too).
- Tests: Sec. 5 items marked 3a, plus `external_clock_late_edge_dpi`: an external whose clock output
  lands a delta late (`always @(clk_i) #0 clk_o = clk_i & en`, as in probe s5/epoch) and a
  `b <= a` cross flop at a top output (fails without the snapshot). Add PASS/FAIL lines to
  `tests/regression_tests.txt`.
- Acceptance: each new/promoted test PASSes (`make -C tests/<t>/work/verilator simulate DPI=1`,
  `PASS: 100% match`), and the negative controls fail as expected (`external_clock_output` with the clock
  left in `async_inputs`); full regression
  green on the server (touch edited sources in the job); fuzz 0 transitions; `perf_ibex.sh` within 10%;
  dfg/hierarchy diff vs HEAD identical on the 13 domain tests + ibex_core.

Step 3b — derived clocks (`derived_from`) in sidecars and domain analysis.
- Schema + loader: `derived_from: <domain>` on a domain with `source` = an output (external
  sidecars; top sidecars too if needed by a top-sourced derived domain); unknown / self / cyclic
  reference -> load error.
- IR: `ClockDomain` gains `derived_from: optional<ClockId>`; `global_domain_resolve` interns the
  derived clock at its external-output source (flop path and port-demand path) and links it.
- Analysis: domain/CDC comparisons canonicalise to the root clock (derived and root are
  synchronous); hierarchy.json emits `derived_from`.
- Migrate gate sidecars: `tests/ibex_top/rtl/prim_clock_gating.domains.yaml` and the `ext_clkgate`
  test sidecars currently using `outputed_at` (`external_clock_output_same`, `_wrapper_static`,
  `_carried_source_static`); update their check.sh. Infer mode is unaffected (it reads sidecars).
- Tests: Sec. 5 items marked 3b.
- Acceptance: new/migrated DPI tests PASS with negative control (the same sidecar with
  `outputed_at` instead of `derived_from` mismatches in DPI); ibex_top static yaml + infer pass;
  full regression + fuzz; hierarchy diff identical on tests without derived clocks.

## 7. Open questions (with recommendations)

Decisions (user, 2026-12-04): Q2 adopt the nba_epoch snapshot; Q3 CompilerError for a clock reaching
an external clock input through model logic; Q4 REMOVE the legacy vector simulator
(`tools/mate-vector-simulator`, incl. `vcd_writer.cpp`) altogether (Step 3-0).
Internal-signal `source` keeps its loud throw. Q1 decided (see Q1).

Q1. DECIDED (user, 2026-12-04): a gate output is a derived clock; add `derived_from` to the sidecar
  schema (own ClockId, synchronous to its root); keep `outputed_at` for forwarded clocks. Open
  detail: key name `derived_from` (recommended: says where the clock comes from; synchrony
  follows) vs `synchronous_to`.
Q2. Order independence: add the nba_epoch pre-edge snapshot (Sec. 3, probe-proven) rather than
  rely on Verilator's trigger ordering. Recommend yes: one bit in the wrapper, one ABI entry point,
  one FlopD copy per edge pass; exact under IEEE scheduling, including late-delta and
  flop-derived clocks.
Q3. Clock reaching an external clock input through model logic (generated clock): CompilerError.
  Recommend yes.
Q4. DECIDED: remove the legacy vector simulator (Step 3-0); internal-signal `source` keeps its
  loud throw.
