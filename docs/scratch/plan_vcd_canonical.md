# Plan: one VCD, comparable with Verilator  [DRAFT 2026-12-15, awaiting user review of step 0 output]

Context: recording + replay + query merged to main (d5d5a57); docs/scratch/plan_dpi_recording.md.
Today: MATE_DPI_TRACE (in-sim, grouped/hierarchical or flat), mate-replay vcd (flat/hier),
Verilator RTL waves. Regression compares ports only; VCD compares are separate scripts.

## Principles (user 2026-12-15)
- ONE VCD writer (mate-replay), ONE layout: the plain RTL-net layout (today's "flat" mode).
  MATE_DPI_TRACE and the grouped/hierarchical layout are retired.
- The VCD is a faithful serialization of the MateIR: its hierarchy, nets and names come from
  the IR. It must not become "its own world" with a hierarchy invented to look like Verilator.
- Normalization is allowed ONLY for conventions: the same information written differently
  (spelling of generate scopes, escaping, range notation, declaration keyword, packed aggregate
  written as one vector vs fields when the IR has the layout). Each normalization rule is listed,
  justified, and approved by the user.
- Content differences (a net that exists on one side only, a different hierarchy shape) are NOT
  normalized away. Each is either fixed at the source (IR/frontend carries the info) or listed
  as an explicit, reasoned exclusion. User decides per class.
- Aliased names (same value source) share one VCD id.
- Time 0 (user 2026-12-15): values at t=0 are initial values, never edges. --x-initial-edge was
  considered and DROPPED (it would create clock edges at t=0). TBs follow skills/testcase-rules:
  resets start unasserted and assert at 1 ns, so Verilator and the DPI model agree.

## Skeptic findings (2026-12-15) folded in
- B1: --x-initial-edge interacts with the DPI wrapper (edge processes gated by `initialized`, set
  after #0, dpi_codegen.cpp:2812-2820, 2967) and the checker (posedge at t=0 before DPI outputs are
  published, gen_tb.py ~865); flag support in the mate-verilator image unverified; it only fires on
  an X->0/1 assignment (axi_spi_slave never assigns reset at t=0). -> new step 1a probe matrix.
- B2: the writer only sees GeneratedObservableMetadata (full_path, leaf_name, width, is_signed,
  storage_index, domain; generated_model_metadata.h:87-95); no ranges/struct layout/generate
  structure; dotted generate names are ambiguous. -> step 0 must name the carrying field
  IR -> RuntimeObservableMetadata -> generated metadata -> writer for every rule (adding fields
  changes the generated model / layout hash).
- B3: flat layout drops flop D (replay_engine.cpp:292) -> explicit content decision (below).
- B4: retirement dependencies: replay includes tracer/signal_names.h; format doc references
  parseFullPathFlat; scripts/perf_ibex_sim.sh mode 4 uses MATE_DPI_TRACE; MATE_DPI_EVAL_LOG shares
  mate_dbg[0]/_full; trace_active drives settle-on-non-committing-edge (dpi_codegen.cpp:2748-2753);
  read-vcd skill, tools/debug_tooling_wishlist.md, docs; comparator selftest tampers the trace
  oracle; trace oracle is the only check of flop D + Verilator-unmapped names.
- S1: replay already shares ids per snapshot word; duplicates are different (node, kind) slots
  (seed copies of INPUT/CONST dpi_codegen.cpp:503-509, Q slot vs internal slot), refreshed at
  different times; replay cannot prove equality without node ids.
- S2: exact change streams unachievable for most TBs (ibex drives at negedge / #1ns) -> default
  compare at sample points; "exact" only for TBs shown to drive at edges, listed.
- S3: Verilator trace config differences (no --trace-structs, default --trace-max-array 32,
  --trace-max-width 256) and nets mate DCEs are a separate class, not mate content gaps; record the
  reference flags used.
- S4: declaration diff on ALL PASS tests (cheap); value diffs on 5-8 tests.
- S5: budgets: cycle cap per test for the --vcd flavour (case_overrides), wall-time budget,
  regression.py 300 s subprocess timeout, replay throughput gate.
- Nits: split step 2 into standalone briefs after step 0; step 4 names FST library (Verilator's
  bundled fstapi, MIT), segment merge into one stream, and the value-equality reader; record the
  step-1 baseline result list.

## User decisions on the skeptic findings (2026-12-15)
- Time 0 rule: values at time 0 are initial values, NEVER edges. They can assert an async
  set/reset (by level) but never clock a flop. The DPI model already does this
  (initialized gating + abi_native.cpp power-up reset).
- B2: extra info passed to the VCD writer is expected, but the user approves the exact list.
- D1/B3: flop D pin is excluded from the VCD.
- D3: already decided 2026-12-14: sync signals are compared only at their clock edge (pre-edge
  value), async signals at their change times. No "exact stream" mode.
- D4: losing the trace oracle's extra coverage (flop D, unmapped names) is accepted.

## Corrections found while answering (2026-12-15, checked in the local source)
- Skeptic was wrong on ibex_top: its data inputs are driven with NBAs at posedge; only the reset
  release is at a negedge. axi_spi_slave DOES assign axi_aresetn=0 at t=0.
- TBs driving sync DATA at negedge with blocking assigns: rr_arb_tree, fifo_v3, cdc_2phase.
  This violates skills/testcase-rules (posedge + NBA).
- The same skill already requires resets to start unasserted and assert at 1 ns. A text scan finds
  ~16 TBs asserting reset at t=0 instead (plus dpi_async_reset_same_pass, deliberate).
- D2 premise was wrong: names on the same (DFG node, kind) ALREADY share one storage slot
  (dpi_codegen.cpp storageIndexForObservable) and replay ALREADY shares ids per slot. The 63%
  duplication was measured on the old tracer. (Superseded: see Step 0 result.)

## Step 0 result (2026-12-15; jobs vcdinv, vcdinv_an, vcdinv_val; 240 PASS cases, 0 unclassified)
Scripts + headers + IRs: .claude/worktrees/dpi-record/build/snippets/vcdinv/ (classify.py = table).
10,529 replay vars already match Verilator in scope/name/width. No net of mate-compiled RTL is
missing from replay. Remaining classes (vars/tests). USER 2026-12-15: N1-N7 APPROVED; mate-replay
reads the IR file APPROVED; C1-C6 APPROVED. Order: C2 (own commit, new tests + regression + fuzz), C1, C3:
CONVENTION (writer, info already in the IR JSON):
- N1 packed struct/array split in fields (1293/42) -> one vector, fields MSB first.
- N2 output port + its flop declared twice (992/176) -> declare once, value stream of Q.
- N3 generate scope flattened g_gw -> scope g, name gw (301+119/22+9).
- N4 interface member flattened bus_data -> scope bus (31/3).
- N5 external pin repeated at top (163/15) -> keep only u_ram.rdata.
- N6 negative index smem[_3] -> smem[-3] (3/1).
- N7 print declared ranges (replay prints none on 8033 multi-bit vars).
CONTENT (frontend/IR lacks or has wrong info):
- C1 flops lose their declared struct type: flop_resolve.cpp:601 emits one FlopInfo per leaf (46/7
  packed, 10/2 unpacked) -> IR keeps the declared type.
  DECIDED (user 2026-12-15, option A): flops stay split per leaf; each leaf records its declaration
  (base name, declared type, path). Not a struct-typed flop.
- C2 is_packed is true for unpacked structs too (type_resolve.cpp:700, generate_elaboration.cpp:544;
  545/545 struct entries true in the saved IRs although RTL has plain "typedef struct {") -> bug fix.
- C3 interface arrays: instance dims not in the IR, the index sits on the member (17/3).
- C4 [0:0] indistinguishable from scalar (27/9).
- C5 black-box internals, Verilator only (40/13) -> exclude.
- C6 top-level interface port, replay only (6/2) -> exclude from comparison.
Extra info the writer needs: scope segments + base name; element path per leaf; declared type;
alias root per leaf; external flag (all in the IR today); plus C1-C4 if fixed. Proposed delivery:
mate-replay reads the IR file (checked against the recording header's ir_hash); generated model
unchanged.
SIZE (ibex 50k cycles): replay flat 292.7 MB vs Verilator uut 138.5 MB (2.11x), whole Verilator VCD
244.3 MB. Cause: aliases. The IR binds one name per DFG node (module.cpp validateBoundLeafInvariants),
so each port/wire alias has its own node, slot and id; NO id is shared today (the 2026-12-15
"Corrections" note that ids are already shared is wrong in practice). Merging by alias root in the IR
(D2, in replay, no codegen change) -> ~125.7 MB, 0.91x (computed, not built).
Merged ids must use the Q stream: 9 of 352 groups differ at the run's ends, where sync comb values
are shown before the first reset event / miss the cycle after the last edge (display-rule limits).
To check in step 1b: 4 scalars differed in external_clock_edges_static and
global_domains_opposite_edges (probably sampled on the wrong clock edge; inferred).

## Steps (each: edit + diff-only reviewer acceptance + commit; one full gate at the end)

### Step 0 — inventory + classification (read-only; output reviewed by user before step 2)
Diff the declarations (scope, name, width, range, kind) of Verilator's uut subtree against
mate-replay's flat VCD on ~5 tests (ibex_top, axi_spi_slave, a packed-struct test, a generate
test, a parameter test), plus value streams on the matched names. For every difference class:
count, examples, and classification: CONVENTION (same info, different writing -> proposed
normalization rule and on which side it applies) or CONTENT (info missing/extra on one side ->
where it comes from in the IR/frontend, and the options: fix at source / explicit exclusion).
Also: which IR data each convention rule needs (struct layouts, declared ranges, generate scope
structure) and whether the serialized IR has it.
Acceptance: a classification table in this file; user approves rules and per-class decisions.

### Step 1a — fix the TBs (tests only, no compiler or flow change)
Resets asserted at t=0 -> start unasserted, assert at 1 ns. Sync data driven at negedge / with
blocking assigns in rr_arb_tree, fifo_v3, cdc_2phase -> always @(posedge clk) with NBAs.
dpi_async_reset_same_pass and dpi_comb_post_nba_visibility are deliberate exceptions: leave.
Acceptance: regression same pass count as main; replay suite green; axi_spi_slave time-0 entries
removed from tests/dpi_replay_exceptions.cfg.

### Step 1b — regression VCD flavour
tests/regression.py --vcd: for every PASS test record -> replay -> compare against the Verilator VCD
with today's mapping (reuse check_dpi_replay.py logic); written exceptions only; cycle cap per test
and wall-time budget stated.
Acceptance: green; port regression unchanged.

### Step 2 — approved normalizations + alias ids
Implement exactly the step-0 rules the user approved, in the writer when the rule is how mate
writes the IR's information, in the comparator when it is a Verilator convention to read; content
fixes at the source if approved. Shared ids for aliases. Comparator: declaration-set equality on
the uut subtree minus approved exclusions + value equality (exact change streams where the TB
drives sync inputs at edges; sample points otherwise, per test).
Acceptance: VCD flavour green with only approved exclusions; ibex VCD size reported (expected
~halved by alias ids).

### Step 3 — retire MATE_DPI_TRACE + grouped/hierarchical layout
Remove the in-sim tracer path, MATE_DPI_TRACE(_FLAT) plusargs, dpi-vcd-compare, hierarchical
replay/compare modes and trace-based checks; replay suite reduced to the Verilator comparison.
Acceptance: regression (ports + VCD flavour), fuzz, perf_ibex, perf_ibex_sim unchanged.

### Step 4 — FST output in mate-replay
Acceptance: FST equals the VCD (value-equal), size and time reported on ibex coremark.

## Open items outside this plan (user to decide)
- TBs with other driving-rule violations (pass today): uart (#1ns in a sync block); axi_spi_slave,
  func_test, generate_test, casez_variable_expr, ibex_compressed_decoder (wait/repeat(@) inside sync
  drivers); global_domains_{clock,chained_clock,wrapper_clock}_alias never assert reset.
- fifo_v3 (confirmed), rr_arb_tree, cdc_2phase (assumed) do not compile in mate ("Disallowed module
  member: InitialBlock", assertion macro), so they are not in the regression list.

- Unpacked-struct limitations left after C2 (none compiled before C2 either): case on a struct; runtime
  ===/!==; L.p.x on a nested struct localparam; pkg::C.x and T[i].x in constants; a constant struct
  array element as a constant; nested selects (PP.x[1]) in a constant ?:; packed localparam from a cast
  of an unpacked struct; $bits((LP)), $bits(CO.p), #(.P(CO.p)) in constants; pair_t'{...} as a constant
  operand, untyped localparam, override, or assigned to a member or array element; arr[0] <= '{...}.
  Still accepted although illegal: localparam rev_t L = pair_t'{...} (type prefix ignored).
  Cosmetic: 3 checks spell out isStruct() && !isPackedStruct() instead of isUnpackedStruct()
  (elaboration.cpp:2476, :2537, hierarchy_elaboration.cpp:815); misleading $clog2 message for user
  functions in constants; constant wrong-size casts have no FAIL test.

## Status
- [x] user review of plan (2026-12-15) · [x] skeptic (2026-12-15: 4 blocking, 5 should-fix, folded in above)
- [x] user decisions D1, D3, D4 · D2 deferred to step 0 measurement · [x] flag dropped, fix TBs (user 2026-12-15)
- [x] step 1a (3ed7af3 on branch vcd-canonical, reviewer ACCEPT) · [x] C2 (5861449, reviewer ACCEPT WITH NITS) · [x] C1 + C3 (887d99f, reviewer ACCEPT WITH NITS, nit fixed) · [x] step 0 (2026-12-15) · [x] user approved N1-N7 + IR-file delivery · [x] user approved C1-C6 (2026-12-15): step 2 unblocked, starts with C2 after step 1a is committed
- [x] step 1b + step 2 (e2b8fb9, Opus ACCEPT WITH NITS) · [x] step 3 (fdc1328, Opus ACCEPT WITH NITS, gate green) · [x] review nits (f80a347; review found one gap: unverified C6 lookups only print; fixed in f2dd19d, reviewed) · [x] step 4 (FST, 2c2e5fa, Opus review REJECT 2026-12-16, 7 fixes done (worktree docs/scratch/step4_fst_fixes_brief.md, job accept2 green), re-review ACCEPT WITH NITS (C6: ACCEPT); job finalgate: regression 450/450, fuzz, perf ok, one FST signal check failed in --vcd (11/12, suspected test race); last fixes done (worktree docs/scratch/step4_fst_nits_brief.md, jobs final7 + final10 green), accepted and committed, brief: worktree docs/scratch/step4_fst_brief.md) · [x] final gate (finalgate + final7 + final10) · [x] merged into main (fast-forward to 2c2e5fa, user 2026-12-17, not pushed)
