# Plan: clocks sourced from external-module outputs

Status: APPROVED (2026-11-25; 2b added 2026-12-03). Steps 0-2b DONE; Step 2c DONE (121df6a); absorbing folds DONE (4bda335); Step 3 DONE (4de6191, 7ffed7a, 390a8d1, cd27aed). PLAN COMPLETE 2026-12-05. Branch `external-modules`.

Goal: an external (black-box, `<mod>.external.yaml`) module's output port can be a
clock in the parent. Driver: `tests/ibex_top` (`prim_clock_gating core_clock_gate_i
(.clk_i(clk_i), .en_i(clock_en), .test_en_i(test_en_i), .clk_o(clk))`), where `make -C
tests/ibex_top/work/static INFER_TOP_DOMAINS=1 INFER_SYNCHRONIZERS=1` fails:
```
global_domain_resolve: unsupported clock connection for gen_regfile_ff.register_file_i.clk_i
in parent module 'ibex_top' at <top>: parent signal 'clk' is not a resolved clock input alias
```

## Decisions (user, 2026-11-25)
- SUPERSEDED 2026-12-03 (see Step 2b): ~~Infer mode never reads sidecars (top or external).
  An external output used as a clock is inferred as its OWN, separate clock domain.~~
- (2026-12-03) Infer mode infers ONLY the top module. Every external module REQUIRES its
  `<mod>.domains.yaml` in both modes; infer mode reads it exactly like yaml mode does. mate
  never infers or emits external sidecars; a user who lacks one runs an isolated infer run
  with the external as top (outside mate's flow) or writes it by hand.
- `clock_domains` key = domain name only. The implicit "domain name is the input port"
  default is removed. `input_name` is replaced by optional `source`: an input, output, or
  internal signal of the module.
  - A domain that any input port belongs to (via `inputs_outputs`) MUST have `source`,
    and it must be an input port of that module.
  - A domain with only output ports may have `source` = input, output, or internal
    signal.
  - Missing `source` is valid only in an external module's sidecar (boundary-domain
    information). Top modules always need `source`.
  - Internal-signal `source`: accepted, not interpreted (no generated-clock support).
- (2026-12-04) A clock gate's output is a DERIVED clock: sidecar `derived_from: <domain>`, own
  ClockId, synchronous to its root (design note Q1). `outputed_at` is kept for forwarded clocks.
- `outputed_at` stays: "this output carries this domain's clock". On an external, it
  means the output is the same clock as the domain's source input.
- Migration of existing yaml is its own commit.
- DPI/simulation support is a separate, later step. Until then the existing loud throw
  (`sim/runtime_metadata.cpp:147` "unsupported non-top-input source") stands.
- Resets sourced from an external output: explicit `CompilerError` ("not supported"),
  not a silent drop.
- (2026-11-25) External outputs MUST be indistinguishable from top-level inputs in the
  domain analysis: a flop clocked (directly or via wire aliases) by an external output
  is handled exactly like one clocked by a top input, in any module.
- (2026-11-25) A clock input declared in an external module's sidecar is a clock use,
  exactly like a flop clock: it classifies whatever drives it (hoisted through parents).
- (2026-11-25) Step 1 rule extended: a domain holding input ports must have `source` = a
  top input OR an external instance output `<inst path>.<port>`.

## Rules
- Same as `docs/scratch/plan_frontend_semantics.md` "Rules for every step", except: single tests may run locally via
  `scripts/docker-run.sh` (user, 2026-11-19). Laptop `~/.cache` is root-owned: run local
  docker with `MATE_CCACHE_DIR=<writable dir>`.
- Regression PASS tests are DPI-only, so until Step 3 positive coverage is static-target
  runs listed in each step's acceptance, plus FAIL tests in `tests/regression_tests.txt`.
- Fail loudly. No silent drops: `clock_reset_demands.cpp:218-222` (`if (inputName)
  addClockResetDemand(...)`, no else) must throw for anything it can't resolve.

## Facts (analyst, 2026-11-25; verify before relying)
- Schema `src/domains.schema.json:43-86` (`input_name`, `polarity`, `inputs_outputs`,
  `outputed_at`). Loader `passes/io_domains_set.cpp` (clock-key parse ~132-150, "is not a
  module input" check ~268, outputed_at → port class ~334-337, `loadExternalIODomains`
  ~357; externals get no `TopClockInputFact`).
- Sidecar loading only in yaml mode: `systemverilog_pipeline.cpp:147-166`, called at 387.
  Infer mode: `systemverilog_pipeline.cpp:390-396`, pass 9 `infer_top_clock_reset_domains`.
- Infer clock rule: flop clock/reset trigger hoisted through child connections,
  `clock_reset_demands.cpp:150` / `:182`, alias walk `resolveAliasToLocalInput` only ends
  at input nodes. Top demand must be an input: `top_io_domains_infer.cpp:305-313`.
  External outputs are `BoundarySource{path, port}` (`top_io_domains_infer.cpp:88-95`);
  they only get data domains (`recordExternal`, :451/:481).
- Registry: `ClockDomain{id, display_name, edge, HierSignalRef source}`
  (`mateir/domains.h:67-80`), interned by (source, edge) in `internClock`
  (`global_domain_resolve.cpp:364`); `sourceForInput` (:420-440) builds top-input refs.
  Natural ref for the gated clock: `{[core_clock_gate_i], SignalNamespace::Output, "clk_o"}`.
- Child clock resolution: `global_domain_resolve.cpp` `localClockSources` ~445-535,
  `resolveChildInputSource` ~612-627, `transparentAliasTarget` 69-98, flop clock check
  ~668. Alias/demand helpers are DUPLICATED in `clock_reset_demands.cpp` and
  `global_domain_resolve.cpp:62-245`; change both consistently.
- Emitter: `top_io_domains_emit.cpp:398-406` writes `<top>.inferred.domains.yaml` and one
  `<ExtType>.inferred.domains.yaml` per external type; `externalModuleDomainsYaml` (:228).
- Downstream assuming top-input clock sources: `sim/runtime_metadata.cpp:17,147`,
  `dpi_codegen.cpp:494-560,722,1831ff`, `abi_native.cpp:399`, `recordTopClockDomain`
  (global_domain_resolve.cpp:537, silently ignores non-top sources).

## Steps

### Step 0 — commit the ibex_top RTL fix  [DONE]
`tests/ibex_top/rtl/ibex_top.sv:748-749`: per-way `icache_tag_alert[way] = 1'b0` /
`icache_data_alert[way] = 1'b0` instead of a whole-vector assign repeated per loop
iteration (was "Multiple drivers for target 'icache_tag_alert'").

### Step 1 — `source` replaces `input_name` and the name default  [DONE 7c5f861, f1ba8b7 — regression 379/379]
Goal: implement the schema/loader rules in Decisions; migrate all yaml.
Files: `src/domains.schema.json`, `passes/io_domains_set.cpp` (+ header), emitter
`passes/top_io_domains_emit.cpp` (emit `source:` always), any other `input_name` user
(`grep -rn input_name src` — 3 hits), every committed `*.domains.yaml` (313 files, only 1
uses `input_name`; add `source: <key>` via a script, kept in `tools/` only if reusable,
else in the scratch dir), and regenerate the 7 committed `*.inferred.domains.yaml`.
Two commits: (a) code + schema + new FAIL tests, (b) yaml migration. The tree must pass
regression only after (b); land them together.
Behaviour:
- Missing `source` on a top module → CompilerError naming the domain and file.
- Domain with an input port in `inputs_outputs` and `source` missing or not an input →
  CompilerError.
- `source` that is not a port/known signal name: input/output must be real ports;
  internal names accepted as-is (not resolved; note it in a comment).
- Output-sourced or source-less domains on an external are parsed and stored, but if
  anything tries to USE such a domain as a clock source before Step 2 lands it throws
  "not yet supported" (no silent behaviour).
New FAIL tests (`skills/add-testcase/`): `domains_missing_source_fail`,
`domains_input_port_in_output_sourced_domain_fail`.
Acceptance: `python tests/regression.py` all PASS with no test output changed except the
new tests; `git grep -n input_name -- '*.yaml' src` empty.

### Step 2 — external-output clocks in domain inference and resolution  [DONE 108acb9 — regression 388/388]
Goal: `clk_o` of an external instance resolves as a clock source in both modes.
- Infer mode: a clock demand whose alias walk ends at an external instance's output leaf
  becomes an independent clock domain with source `{inst_path, Output, port}`. Both
  copies of the alias/demand helpers updated. Fix the silent drop at
  `clock_reset_demands.cpp:218-222` (throw with location for unresolved sources). A
  RESET demand ending at an external output → CompilerError "reset sourced from
  external module output '<inst>.<port>' is not supported".
- Emitter: `<ExtType>.inferred.domains.yaml` emits the inferred output clock as
  `<port>: {source: <port>, polarity: ...}` (no `outputed_at`, since infer can't know
  the relationship).
- Yaml mode: external sidecar domain with `source: <output port>` → independent clock,
  same registry source ref as infer. `outputed_at: [<out>]` on an external's
  input-sourced domain → the output resolves to the clock source of whatever the parent
  connects to that input (same clock id).
- `global_domain_resolve`: `localClockSources` / `resolveChildInputSource` / flop clock
  resolution accept these sources; `recordTopClockDomain` must not silently ignore them
  (throw or handle explicitly).
- Downstream DPI/runtime: unchanged; confirm the existing throw fires with a clear message.
Tests: FAIL test for the reset case; FAIL test for a yaml-mode external output clock with
no sidecar domain covering it. Positive static cases (new test dir, e.g.
`external_clock_output`, gated-clock black box feeding a flop and a submodule):
`make -C tests/external_clock_output/work/static analyze` in infer mode and in yaml mode
for both sidecar variants (independent; `outputed_at` same-source), and an infer → emit →
yaml round trip giving the same clock set in `hierarchy.json`. Don't add it to regression
as PASS until Step 3.
Acceptance: the above static runs succeed; ibex_top static
(`INFER_TOP_DOMAINS=1 INFER_SYNCHRONIZERS=1`) gets past `global_domain_resolve` (report
the next failure, don't fix it); full regression green; fuzz check unchanged.

### Step 2b — infer mode requires external sidecars, infers only the top  [DONE 9227b68 — regression 388/388]
Goal: infer mode reads every external's `<mod>.domains.yaml` (missing → the same error as
yaml mode, `has no '<mod>.domains.yaml' sidecar`) and resolves external ports/clocks through
the SAME code as yaml mode. It infers and emits only `<top>.inferred.domains.yaml`.
Remove (no dead code left behind):
- emission of `<Ext>.inferred.domains.yaml` (`top_io_domains_emit.cpp`, incl. per-type
  edge union and the per-instance role-conflict throw);
- infer-mode inference of external-output clocks (`clock_reset_demands.cpp` external-output
  recording) and of external port data domains (`top_io_domains_infer.cpp`
  `recordExternal`, BoundarySource for externals);
- the `systemverilog_pipeline.cpp:390` "no sidecar is read in infer mode" branch for
  externals (top stays inferred).
Keep: everything yaml-mode from Step 2 (source:<output>, outputed_at, sidecar clock/reset
inputs as clock uses, alias-following flop clocks, top `source: <inst>.<port>` + validation,
lazy interning). The top inferred yaml still emits `source: <inst>.<port>` domains when top
ports are sync to an independent external-output clock.
Tests: tests relying on inferred external sidecars get committed sidecars or are removed
(`external_clock_role_conflict_fail` goes away); infer-mode variant of
`external_missing_domains_fail`; round trips compare only the top yaml
(`tests/common/hierarchy_roundtrip.sh`). ibex_top: commit hand-written sidecars in
`tests/ibex_top/rtl/` for each instantiated external — `prim_clock_gating`
(`clk_i: {source: clk_i, outputed_at: [clk_o]}`, en_i/test_en_i classified per its RTL),
`prim_ram_1p` (from an isolated infer run with it as top, if its RTL allows; else by hand),
`ibex_register_file_fpga` only if instantiated in the static config.
Acceptance: regression green (no unrelated test output change; list every changed/removed
test and why); round trips identical; `make -C tests/ibex_top/work/static
INFER_TOP_DOMAINS=1 INFER_SYNCHRONIZERS=1` gets past the domain passes (report the next
failure or success verbatim; don't fix beyond scope); fuzz check exits 0.

### Step 2c — external inputs are checked like top-level outputs  [DONE 121df6a — regression 394/394]
Decision (user, 2026-12-03): an external instance's INPUT is the same as a top-level OUTPUT:
its actual domain (from what drives it) is checked against what its sidecar declares;
mismatch → CompilerError. Today `sync_domain_propagate.cpp:706-717` just propagates the
driver's domain into the input and nothing compares (`cdc_check` only checks flop D).
Goal: reuse the existing top-output declared-vs-actual check (same rules, same message
style, with instance path + port + sidecar named, source location of the connection) for
every data input of every external instance, in both modes. Clock/reset inputs keep their
existing demand handling. Probe: `build/snippets/s4/gap` must error.
Tests: FAIL tests (async → sync external input; sync from another clock → sync external
input); existing tests must not change unless they really had a mismatch (report each).
Acceptance: regression green (list changed tests + why); fuzz exits 0; ibex_top static
infer outcome reported verbatim (expected: `test_en_i` mismatch — do NOT change sidecars to
hide it; the user decides).

### Step 3 — DPI/simulation support for external-output clocks  [DONE 4de6191, 7ffed7a, 390a8d1, cd27aed — regression 413/413]
Scope: `sim/runtime_metadata.cpp`, `dpi_codegen.cpp` clock list and wrapper edge
detection, `abi_native.cpp`. Open issue: a gated clock whose enable is a model output
can shift edges by a delta cycle (`runtime_metadata.cpp:409-411`). Add
`external_clock_output` to regression as PASS.

Design note: `docs/scratch/design-external-output-clocks-sim.md` (DRAFT 2026-12-04, skeptic-reviewed;
awaiting user approval of Q1-Q4). Verilator 5.046 probe `build/snippets/s5/`: gate output and
clk_i are seen in ONE edge-block run, but that is not IEEE-guaranteed: a late-delta clock edge
breaks today's wrapper. Fix: 1-bit `nba_epoch` pre-edge FlopD snapshot, proved in
`build/snippets/s5/epoch/` (today 6/6 mismatches, epoch 0/6, incl. divider + latch gate).
- 3-0 — remove the legacy vector simulator (user, 2026-12-04; scope by explorer, verify):
  delete `tools/mate-vector-simulator/`, `tools/vcd_flatten.py`, `tests/common/{custom-sim,validate,
  vcd-diff}.mk`, per-test `work/{validate,custom-sim,vcd-diff}/` (~272 symlink dirs each + 3
  custom-sim.args), `skills/trace-dfg-runtime/` (already stale: no `--trace-dfg-*` in code). Edit:
  CMakeLists.txt (VECTOR_SIMULATOR_SOURCES, mate-vector-simulator(-lib), mate's include/link),
  `src/main.cpp` (`--simulate`, `--flops-initial`, `--flops-seed`, `--flops-ignore-initial-values`
  if sim-only — verify), `runtime_metadata.h` (`FlopsInitial`, `*_by_top_input` maps,
  `reset_top_input_by_id`), `tools/gen_tb.py` recorder, `tools/new_test.py` scaffolding,
  `tests/common/verilator.mk:247` stimuli mkdir, comments (tracer, mate_model_abi.h), CLAUDE.md,
  skills (run-tests, add-testcase, debug, read-dfg, read-vcd), docs/scratch/sim/*. KEEP: runtime_model,
  runtime_compiler, abi, tracer, vcd-compare, verilator DPI=0 (`TB_VARIANT=rtl-only`,
  sim_perf_ab.sh), regression.py top-level `custom-sim.args` (FAIL-test flags).
  Acceptance: `make dev` clean; full regression + fuzz unchanged; `git grep -n
  "mate-vector-simulator\|custom-sim\|--simulate"` only in intended places (custom-sim.args stays).
  User 2026-12-04: remove `mate --simulate` and its sim-only options; KEEP top-level custom-sim.args. external-output clocks in the DPI model: metadata accepts
  external-output sources, pass-through set covers all Clock/Reset leaves (both twins), Clock-kind
  external outputs become wrapper clocks, nba_epoch snapshot (all DPI tests), loud throw for
  outputed_at-carried clocks until 3b.
  Tests: external_clock_output + _edges_static promoted (gated flops at top outputs), new cross,
  sync_input, feeds_external(+FAIL), divider. Acceptance: tests PASS, negative controls fail, full
  regression + fuzz, dfg/hierarchy diff identical.
- 3b — derived clocks: sidecar `derived_from: <domain>` (own ClockId, synchronous to its root,
  comparisons canonicalise); gate sidecars (prim_clock_gating, ext_clkgate tests) migrate from
  outputed_at; outputed_at kept for forwarded clocks (sim reuses the input's commits). Tests:
  _output_same promoted + derived/forwarded variants. Acceptance as 3a + ibex_top static yaml/infer.

## Log
- 2026-11-25: plan drafted from two analyst reports; decisions above recorded.
- 2026-11-25: Step 1 implemented (uncommitted). Reviewer ACCEPT-with-notes; 14 targeted tests pass
  locally. Deviation accepted: output/internal-sourced domain on a TOP module throws "not yet
  supported" at load (Step 2 must relax/handle). Stale `input_name` rejected loudly. Full
  regression PENDING (build server unreachable). Local ccache: scratchpad not bind-mountable,
  use `MATE_CCACHE_DIR=$PWD/build/.ccache-claude`.
- 2026-11-25: Step 2 implemented (uncommitted; regression 382/382 tree c85167fc). Opus review
  ACCEPT-with-notes: dfg/hierarchy diff vs f1ba8b7 IDENTICAL on 12 domain tests; fuzz
  "21 MISMATCH→PASS" = stale server refs (2026-11-17; HEAD passes them too) → `--update-ref`
  after Step 2. Fix round in progress: F3 emitter per-type union / role conflict, F4 chained
  outputed_at polarity, F5 pass name, tests need a no-reset flop. OPEN (user): F1 flop in the
  gate's own module clocked by the gated wire (flop_resolve "not an input port", pre-existing);
  F2 gate in a wrapper whose clock input only feeds the gate (yaml mode, pre-existing:
  inferClockResetPortFacts ignores external sidecar clock ports); ibex_top next failure
  "no top-level clock domain name resolved for ClockId 1 while classifying top input
  'boot_addr_i'" (infer: top input sampled only on the gated clock).
  Probes: build/snippets/s2/ (p1–p11, run.sh).
- 2026-11-25: fix round done (uncommitted; regression 383/383 tree ec2579b4). F3 union + role
  conflict throw, F4 chained polarity, F5 prefix, no-reset flops, tests
  external_clock_edges_static (static-only, roundtrip.sh) + external_clock_role_conflict_fail.
  Residual: union sidecar interns unused clocks per instance → round-trip hierarchy.json differs
  (extra domains, ClockIds shift); p4 round trip hits F2; p10 infer throws in emit (en_i sync to
  a clock not on any gate port — inexpressible in a per-type sidecar).
- 2026-11-25: user decisions (see Decisions): F1 in Step 2, F2 in Step 2 (not deferred),
  top domains may be sourced at an external instance output. Fix round 2c dispatched
  (F1, F2, extended source rule, lazy interning of external output clocks).
- 2026-11-25: round 2c done (uncommitted; regression 386/386 tree 02afc806). F1/F2/extended
  source/lazy interning in; ibex_top boot_addr_i error gone. Next ibex_top failure:
  "top_io_domains_emit: external module 'prim_ram_1p' port 'rdata_o' is synchronous to a clock
  domain that reaches no port of the module" (RAM on clk_i, rdata_o sampled on
  core_clock_gate_i.clk_o) — needs user decision. Gaps to judge: data use of an external clock
  output not rejected; infer treats external clock/reset INPUTS via flop use only. Final Opus
  review running.
- 2026-11-25: final Opus review ACCEPT-with-notes. dfg/hierarchy diff vs f1ba8b7 IDENTICAL on 13
  domain tests + ibex_core; regression 386/386 on a rebuilt server binary (the implementer's run
  had used a STALE server binary: sync keeps mtimes, --tree SAME ≠ same binary — touch sources in
  jobs). k3 (data use of ext clock) is rejected in sync_domain_propagate; k4 consistent. Fixing
  M1 (top source <inst>.<port> on an outputed_at output must map to the carried clock), M2
  (validate top external-source domains against the sidecar), L1 silent returns at
  global_domain_resolve.cpp:333/336, L2 locations, L3 tests. Probes build/snippets/s3/.
  Pre-existing (not in scope): flop clocked via a wire declared in a generate block fails.
- 2026-11-25: M1/M2/L1-L3 fixed; acceptance ACCEPT; regression 388/388 (rebuilt server binary,
  tree 9f17b0cf). Committed 108acb9. Fuzz refs refreshed at 108acb9 (all 57/100, restricted 100/100
  PASS; the 21 MISMATCH→PASS are the same seeds HEAD f1ba8b7 already passed). OPEN (user): ibex_top infer stops at prim_ram_1p rdata_o (option a = async,
  recommended; b = assume sync to the external's own clk_i).
- 2026-12-03: user redirect: infer mode infers only the top and REQUIRES external sidecars
  (Decisions, Step 2b). The prim_ram_1p rdata_o (a)/(b) question is moot. Step 2b started.
- 2026-12-03: Step 2b implemented (uncommitted; src +97/−418; regression 388/388 tree 4de48a6c with
  recompile; fuzz 0 transitions). ibex_top static INFER_TOP_DOMAINS=1 INFER_SYNCHRONIZERS=1 now
  COMPLETES (one clock clk_i via prim_clock_gating outputed_at). Sidecars committed-to-be:
  ibex_top prim_clock_gating, prim_ram_1p (hand-written; isolated infer of prim_ram_1p fails on
  syntax). Pass 11 split: scanClockResetUses → inferTopExternalClockDomains (infer) →
  resolveGlobalDomains. Opus review running; open question: external INPUTS not checked against
  their sidecar (ibex_top test_en_i async at top vs sync in gate sidecar).
- 2026-12-03: Step 2b Opus review ACCEPT-with-notes (dfg/hierarchy IDENTICAL vs 108acb9 on 10
  tests incl. ibex_core; sidecars fidelity OK; ibex_top sidecars justified). Stale test comments
  fixed. Committed 9227b68. OPEN (user decision, pre-existing gap): an external's declared SYNC
  input is never checked against what drives it (sync_domain_propagate.cpp:706-717 propagates
  from the driver; cdc_check only checks flop D). Probe build/snippets/s4/gap. In ibex_top this
  would flag test_en_i (async at top → gate's sync test_en_i; DFT quasi-static).
- 2026-12-03: Step 2c rule clarified by user: declared domain must match EXACTLY, for top
  outputs AND external inputs. Removing the lenient branches in sync_domain_propagate.cpp
  assignDrivenModuleNode (async propagated → declaration silently wins, from baf3f018 phase 1;
  carriesNoTiming exemption for Async/Static from fcb93dc). Static drivers can't be declared in
  yaml → implementer lists affected tests; user decides. Dispatched.
- 2026-12-03: 2c first run 382/391. User decision: a CONSTANT (Static) driver satisfies any
  declared domain (top outputs and external inputs); everything else exact. Remaining
  lenient branch (non-top declared ports) to be made explicit/erroring. apb_ram failure is
  infer-mode only: infer_top_data_input_domains ignores external inputs' declared domains,
  so PADDR/PWDATA/PWRITE (feeding only u_ram) infer async. Proposed fix (awaiting user):
  count an external input declared sync to X as a sampling point on X (rule 1).
- 2026-12-03: review fixes in (B1 defensive Static-on-empty-leaves, S1 invariant throw, S2/S3
  comments, N1 local→resolved clock in error, 2 FAIL + 1 PASS test); acceptance 7/7 local.
  B1 premise was wrong: `as & 1'b0` is not folded by constant_fold → stays async → now a
  false error under the exact rule. User: it SHOULD fold. Follow-up (after 2c commit):
  constant_fold absorbing identities (v & 0 → 0, v | ones → ones, v * 0 → 0, ...).
  Full regression + fuzz dispatched to server as job step2c-full.
- 2026-12-03: Step 2c DONE, committed 121df6a. Server regression 394/394, fuzz 0 transitions
  (tree 05429a89…, edited sources confirmed recompiled). ibex_top infer static completes.
  Open (user not yet decided): ibex_top yaml-mode alert_major_bus_o declared async vs sync
  (fails at HEAD too); sidecar discovery silently skipped for dir-less source paths
  (systemverilog_pipeline.cpp:93).
- 2026-12-04: absorbing folds + output-port error wording committed (see git log); server
  regression 395/395, fuzz 0 transitions (tree 55f56632…). Still open (user to decide):
  ibex_top.domains.yaml alert_major_bus_o (and likely test_en_i) fix; silent sidecar skip for
  dir-less source paths.
- 2026-12-04: a81e3a0 — bare-filename sidecar discovery fix + ibex_top.domains.yaml
  (alert_major_bus_o, test_en_i → clk_i); regression 395/395. ibex_top static passes in yaml
  and infer modes. Only Step 3 remains (design note first).
- 2026-12-04: Step 3 design note drafted (3 analysts + skeptic). Skeptic: NBA-deferred batch commit
  broken (comb refresh leaks post-edge data), existing tests unobservable (no gated top output),
  case A race unverified. Probe s5 on Verilator 5.046: case B (single edge-block run) -> deferral
  dropped. outputed_at today would commit gated flops on every clk_i edge (silent, in DPI).
  Then case A forced in probe s5/epoch (#0 gate): today's wrapper wrong, nba_epoch snapshot exact;
  note updated (Q2 now: adopt the snapshot). Awaiting user approval.
- 2026-12-04: user decisions: Q2 snapshot yes, Q3 error yes, Q4 remove the legacy vector simulator
  entirely (to be scoped). Q1 decided: gate output = derived clock (`derived_from`), outputed_at kept for forwarded
  clocks.
- 2026-12-04: design note approved with Step 3-0 (remove legacy vector simulator + `mate --simulate`;
  keep custom-sim.args). Step 3-0 dispatched.
- 2026-12-04: Step 3-0 done (uncommitted; 860 files, +40/−3940; also removed --inputs-dir,
  --flops-ignore-initial-values, tests/common/tb/recorder.sv). Server job step30: regression 395/395,
  fuzz 0 transitions, sources recompiled. Reviewer ACCEPT-with-notes: 3 tracked non-symlink
  work/verilator/Makefile copies still list uut_recorder.sv; stale mentions in PLAN.md:201,
  skills/testcase-rules/SKILL.md:33.
- 2026-12-04: Step 3-0 committed 4de6191 (stale mentions fixed, 3 Makefile copies re-symlinked).
  Step 3a started as 3a.1 (nba_epoch snapshot, all DPI tests) then 3a.2 (external-output clocks +
  tests), one full gate at the end of 3a.
- 2026-12-04: 3a.1 committed 7ffed7a (Opus review ACCEPT-with-notes; doc notes fixed; ibex sim A/B full 1.000,
  dpi-only 0.978; snapshot taken also on inactive edges — lazy variant not pursued: riskier).
- 2026-12-04: 3a.2 committed 390a8d1 (Opus review ACCEPT-with-notes; gate before hardening: regression
  403/403, fuzz 0; alias-walk hardening + targeted 10/10). Negative control: late_edge mismatches
  without the snapshot. cross/late_edge/divider use .cdc.yaml for a/b crossings until 3b.
  Pre-existing, unrelated (user to decide): --dpi-lib fails when a parent flop Q drives a submodule
  input ("internal observable 'internal:u.en' is bound to INPUT node 'en_q.q'"), repro
  build/snippets/pfq.sv, also at 4de6191. Step 3b next.
- 2026-12-05: user decision for 3b: declared domains match the RTL domain EXACTLY (ibex_top gated-clock
  ports move to core_clk_gated); the relaxation is in CDC only: clocks with the same derived_from root
  are crossable. A derived clock must have its root's polarity (loader error). 3b committed cd27aed
  (gate: regression 413/413, fuzz 0 transitions, ibex_top static yaml + infer pass). Step 3 DONE.
