# Step 5 — one write state per target (design, 5a)

Status: APPROVED (USER 2026-11-18): D1-D6 as recommended; do 5b-5e.
Evidence caveat: traced with the stale Nov-16 `build/dev/mate` on build/fuzz/fuzz_{10,55}; re-check on HEAD.

## 1. Current model

| Map | Stores | Key | Lifetime |
|---|---|---|---|
| `combDrivers` (elaboration_internal.h:149) | comb read-cache; subroutine locals/formals/return var | name as written | cleared per comb block/assign (elaboration.cpp 4041, 4808); copied back by loops (3858) and named generate blocks |
| `block_drivers` (:221) | whole-value env of the current procedural block | elaborated name (`x.d`, `x[2].f`) | per block; `commitBlockDrivers` (433) connects to the DFG |
| `partial_drivers` (:173) | disjoint slices {lo,hi,expr,origin,loc} | elaborated name, base as seen from current scope | per module; comb entries persist; flop `.d` erased at seq block end (519); generate-scope retired by base name (601); fully-driven check at module end (4856) |
| `write_states` (:193) | full_origin, block_written, committed_slices | canonicalTargetKey | per module; block_written per seq block; cleared in subroutine contexts (2997), never copied back |

- Branches: `snapshotDrivers` copies 3 maps; `write_states` excluded on purpose (block_written = union over arms).
- Merge: partial if any arm / fallback / baseline has partial state (1141), else whole. `modifiedDriversSince` hides a
  `block_drivers` entry whenever partial state exists (707).
- Seq: flop write reads `q` as baseline; block end `combineSequentialFlopWrites` (459) cuts slices to block_written,
  stamps origin, appends q holds, materializes D.
- Async reset: not represented; flop_resolve recovers it from D's shape (flop_resolve.cpp 89-226) without checking
  that part widths sum to D's width.

## 2. Root causes

**Bucket A (verified, seed 55).** Dynamic-bit LHS commits via `connectNode(outputName, result)` (elaboration.cpp:2692),
updating only block_drivers; `modifiedDriversSince` then skips the name (it has partial state) and the stale partial
state equals the baseline, so the write vanishes.
```sv
always_comb begin y[1:0] = x[1:0]; y[3:2] = x[3:2]; if (s) y[k] = 1'b0; end
```
Seq form `q[7:4] <= a; q[k] <= b;` is the same bug (already logged under 4c).
Inferred same class: `inlineSubroutineCall` copies back only block_drivers/combDrivers (3225-3246).

**Bucket B (on Nov-16 binary, not write merging).** Seed 10: reset_value wider than the flop; type_propagation
retyped a 1-bit retained SLICE to a 12-bit element type. Probably fixed by T3c.7b (width-only SLICE types).
Remaining: flop_resolve's missing width-sum check (silent hole); reset shape stays fragile.

## 3. Proposed WriteState

- Key: `TargetKey{SymbolId, leaf, role}` from `SymbolTable::resolveTarget` (needs operator<). Not a Module node
  (locals have none). Fixes the 3e shadowing bug; removes `retireScopePartialTargets`.
- ```
  struct WriteState { Type type; std::vector<Run> runs; std::vector<Owned> owned; std::vector<WrittenRange> block_written; };
  // Run{lo,hi,expr,origin,loc}, disjoint; runs hold only written bits; holds (q / storage / X) made at materialize.
  ```
- Whole write = one full-width run (removes the dual whole/partial merge path; one full run materializes bare).
- Branch merge: union of run boundaries; an arm missing a bit uses the baseline run, else the base value.
  `sliceIsRetained` goes.
- Block commit: ownership check, fold into `owned`, connect one driver to the node resolved through `Symbol.target`
  (Module stays the source of truth). Never read committed drivers back from the DFG (today `envDriver`, 419).
- Dynamic writes: both forms build `f(readCurrent(key))` and `writeWhole`. No bypass.
- Reset: unchanged (flop_resolve recovers it) plus a width-sum throw.
- Locals / return var: WriteStates with no Module target, never committed; `combDrivers` becomes `readCurrent`.
- Struct/array: one key per leaf; run expr must be exactly hi-lo+1 wide (throw otherwise).

## 4. Migration (each: full regression, fuzz no seed leaves PASS, dfg_diff --tests ibex_core)

1. 5b [FIX, low risk]: dynamic-bit write through `writeTarget`; copy partial + write state back after subroutine
   inlining; flop_resolve width-sum check; tests for A (comb, seq, task forms). Optionally the T3c.2 signed-window gap
   (~2759). ibex dfg_diff identical.
2. 5c [FIX per D4, medium]: fold block_drivers into runs (whole write = one run); delete modifiedDriversSince skip and
   isPartialMergeTarget; runs hold written bits only.
3. 5d [REFACTOR + 3e fix, medium-high]: re-key by TargetKey, merge write_states into WriteState; shared environment
   with explicit branch snapshots instead of copy-back (loops 3858, generate 625-797).
4. 5e [REFACTOR, medium]: replace combDrivers with readCurrent + local WriteStates.

## 5. Decisions (recommendations)

- D1 key = TargetKey. Rec: yes.
- D2 cross-block ownership ledger: frontend-private (dies after resolveModule) vs on Module. Rec: frontend-private.
- D3 reset: keep shape recovery in flop_resolve vs elaboration records reset runs (FlopInfo interface change).
  Rec: keep for Step 5.
- D4 runs store written bits only (removes MUX(c, SLICE(q), SLICE(q)) on unwritten intervals; changes DFG). Rec: yes,
  in 5c, labelled FIX.
- D5 shared environment instead of copy-back. Rec: yes.
- D6 re-bucket fuzz MISMATCHes on HEAD before 5b. Rec: yes.
