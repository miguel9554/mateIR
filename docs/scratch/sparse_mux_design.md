# Step SM: sparse MUX design

Status: **APPROVED; commits 1-2 DONE.** Note (SM2 review): NQ5 is not a new rejection vs HEAD; HEAD rejected the gap case too ("not assigned in all case selector codes"), and only the text changed. Revised for every Step SM DECISION in docs/scratch/plan_frontend_semantics.md (final, incl.
NQ5/NQ6/NQ7, C5) and both skeptic reviews (second review: 0 blockers, all findings applied).
Written against HEAD a69dfb5; elaboration line numbers are HEAD (`git show HEAD:...`).

Inputs: docs/scratch/plan_frontend_semantics.md "Step SM" and the Step T decisions (DFG ops are SV-agnostic; operands arrive at
final width; node types are becoming width-only, so values are raw bit patterns and only op
variants carry sign).

## 0. Today (verified by reading)

- `MUX` is an exhaustive value table: `DFGMuxPayload { selector; vector<DFGMuxArm{int64 value; data}> }`
  (dfg.h:171-174, :204). `validate` requires exactly 2^w arms, no duplicates, 0 < w < 63
  (dfg.h:1090-1131).
- Producers:
  - case tables (elaboration.cpp HEAD:1162-1288 `mergeCaseBranches`). They are dense over
    `selectorCodeCountOrThrow` (HEAD:1118, cap 26 bits).
  - if/?: binary muxes (HEAD:982, :1022, :2388, :2513; expr_build.cpp:904, :924, :989, :1411).
  - dynamic index reads (expr_build.cpp:512, :602+:627, :727). The truncating paths slice the
    adjusted index to S = ceil(log2 N) bits (:486-488, :703-704), so for a power-of-two N an
    out-of-range index aliases: index 5 with N=4 reads element 1. Codes in [N, 2^S) read 0
    (:504-511). A partly out-of-range `[i +: w]` reads 0 for the whole part (:712-716).
  - constant_fold's EQ rewrite (constant_fold.cpp:365) and vectorize R3a (vectorize.cpp:218).
- Case partial targets build one MUX **per slice interval** (HEAD:1207-1232); if/else does the same
  with binary chains (`buildMergedPartialDriver`, HEAD:962-987). vectorize R3a re-merges such lanes.
- Why the ibex DFG is 182k nodes after dfg_inline: the partial-target merge builds one arm value
  per selector code. `exprForSliceInterval` runs inside the `numValues` loop (HEAD:1211-1224),
  so each code of each interval gets a fresh relative slice (inferred: `buildRelativeSliceExpr`
  creates a node). `mergeWhole` is O(codes x branches x items) through `std::find` (HEAD:1255-1268).
- Codegen evaluates every node eagerly. A MUX is a `switch` over the arms' *already computed*
  values (dpi_codegen.cpp:2568-2593). `muxEmissionPlan` groups arms by value and promotes the
  largest group (first on ties, groups in first-appearance order, CONSTs grouped by value) to
  `default:` when all 2^w arms are present (dpi_codegen.cpp:2233-2262). Every HEAD MUX is full, so
  binary `mux(s,t,f)` (arms {1:t, 0:f}, dfg.h:970-971) emits `case 0: f; default: t`.
  Cost is lines, not arms (:2264-2268).
- Bonus finding, probably the slow `--dump-passes` (T3a.3 follow-up (c)). The dumps are quadratic
  per MUX:
  - dfg.cpp:329-340 calls `node->rawInputs()` three times per edge, and that rebuilds the whole
    input vector (dfg.h:322-338).
  - `dfgInputRole` calls `muxValues()` per edge, which rebuilds the value cache (dfg.h:392-398, :546-551).
  - The dot labels do the same (dfg.cpp:173-176).
  - A 4096-arm MUX therefore costs about 4096^2 x 4 in each dump.
- The only DFG interpreter is `evaluateDFGNode` (dfg_eval.cpp). Its only caller is constant_fold
  (constant_fold.cpp:164). (The former vector simulator, tools/mate-vector-simulator, is removed.)
  No other consumer has DFG op knowledge.
- X is `DFGOp::X`. Codegen emits `zero()` (dpi_codegen.cpp:2448-2450). dfg_eval throws on it
  (dfg_eval.cpp:52-54), so constant_fold never evaluates it.

## 1. Representation

**Decision: keep the single `MUX` op and replace its payload. Do not add a new op.**

```cpp
// One match key: matches iff (sel & mask) == value. Raw bit patterns at the selector's
// width (no sign). mask all-ones = exact value; value & ~mask must be 0.
struct DFGMuxKey  { BitVectorValue value; BitVectorValue mask; };
struct DFGMuxArm  { std::vector<DFGMuxKey> keys; DFGOutput data; };   // keys non-empty
struct DFGMuxPayload {
    DFGOutput selector;
    std::vector<DFGMuxArm> arms;          // ORDER-FREE: all keys pairwise disjoint
    std::optional<DFGOutput> default_data; // "others"; absent iff the keys cover every value
};
```

Inputs are `[0]=selector, [1+i]=arm i, [1+n]=default` (if present); roles `selector`, `arm[i]`,
`default`. At least 2 data inputs (arms + default), as dfg_types.cpp:229 requires today. With no
default this is exactly HEAD's input order (`[sel, arm data in arm order]`), so DFS order is unchanged.

- One op, not SELECT/CASE plus MUX: every consumer already special-cases MUX (section 4).
- Keys are BitVectorValue; no width cap (the 63-bit cap goes).
- **Coverage.** Disjoint keys make `C = Σ 2^(w − popcount(m))` exact. No default ⇒ `C == 2^w` is
  required (uint64 for w ≤ 63, else `unsigned __int128` / BitVectorValue). With a default, any C.
- **Invariant: no selector value matches two keys, in the same arm or in different arms.**
  Overlap iff `(v1 ^ v2) & m1 & m2 == 0`.
- `validate` (replaces dfg.h:1090-1131): each arm ≥ 1 key; equal key widths (== selector width if
  typed); `value & ~mask == 0`; pairwise disjoint (exact keys in a hash set, masked keys tested
  against all: O(K + M*K)); coverage as above. Elaboration's checker throws located (`node->loc`).
- **Binary (C4).** `isBinaryMux()` = 1-bit selector and exactly 2 data inputs, in any shape: one arm +
  default, or two exact arms `{0}`, `{1}`. Users read `muxDataForValue(1)` / `muxDataForValue(0)`, never
  positions: vectorize R3b (vectorize.cpp:231), condition_normalization (:112), flop_resolve (:146,
  :181, :259).
- dfg_types (dfg_types.cpp:227-247): `mergeDataTypes` over arms + default; key width ≠ selector width
  is `rejected(...)`.

**X is never don't-care (M6).** `DFGOp::X` is a value (codegen emits zero). No pass may treat an X
input as "any value": constant_fold, cse, vectorize and canonicalization must not merge an X arm into
another arm or the default, drop it, or pick it as the promoted group because it is X. An X arm is
an ordinary data input that happens to be X; equal-data merging compares node identity only.

Dumps:
- JSON (dfg.cpp:300-308): `mux_selector_values` → `"mux_arms": [["'h340", "'h300/'hf0f"], ...]`, one
  key list per arm, plus `"mux_has_default"`. `'h` avoids `tools/dfg_diff.py:40`'s `0xPTR` rewrite.
- Dot (dfg.cpp:173-176): `sel`, `dflt`, `k=<key>` for a single-key arm, else `a[i]`.
- Quadratic fix (commit 1): hoist `rawInputs()` once per node in dfg.cpp:329-340; `dfgInputRole`
  (dfg.h:546) indexes the payload instead of rebuilding `muxValues()` per edge.

## 2. Semantics and elaboration

The op: the data of the one arm with a matching key, else the default. Keys are raw patterns, so
no sign (the signed re-slice at expr_build.cpp:593-598 goes). X is a node kind, never a key.
casez `z`/`?` become mask zeros; `casex` stays rejected.

**No-match value (the default slot).** In order: the `default` item's state; X for `unique` without
`default` (`uncoveredToX`, HEAD:3280); the retained state (plain and `priority`, unchanged). If none
exists, no default is allowed only when coverage is exact; otherwise keep HEAD's located throw
("not assigned in all case selector codes and has no default/fallback", HEAD:1222-1224).

**Exact coverage drops the default (B1), in `mergeWhole` and `mergePartial` alike (commit 3).** When
the items' keys cover every selector value, the MUX has no default even if a no-match value exists
(it is unreachable). Codegen then promotes the largest group (section 3), as HEAD does.

**Degenerate MUXes (M1).** Zero arms (only `default:`, `case (1'b1)` with only default, every item
dropped, or a dynamic read whose every index is unrepresentable/out of range): the target takes the
default value directly (for dynamic reads, the X node), no MUX. One data value left (one arm and no
default): its data directly. Dropped items' writes still count for `collectAssignedSignals`.

**Arm data once per source state (C6).** Each source state (each branch, the default slot, the X
state) builds its arm data exactly once; every key of that state points at the same node. HEAD builds
a value per selector code (HEAD:1211-1224, :1255-1268); commit 2 removes that already for its dense
tables (one data node per state, referenced by each code's arm).

**First match → disjoint keys.** Items in source order; for item j subtract every earlier key i of
a different branch that overlaps it; same-branch keys: drop a subsumed key, else subtract.
Subtraction `j − i`: `D = m_i & ~m_j`, `k = popcount(D)`. k = 0: j is empty. Else for t = 1..k over
D's bits b_1..b_k: `value = v_j | (v_i & D_{<t}) | (~v_i & b_t)`, `mask = m_j | D_{<t} | b_t`. The
pieces are disjoint, avoid i, and union to j − i (≤ k keys).
- Disjoint items cost nothing (plain `case`; duplicates still throw, HEAD:3366-3379).
- Specific-before-general (`32'h13` before `INSN_ADDI`, 10 care bits) costs 22 keys.
- ibex_core has one casez (ibex_compressed_decoder.sv:552, 5 disjoint keys); the `INSN_*` casez
  decoders are in ibex_tracer.sv, which is sim-only (inferred from the filelist).
- **Key budget.** More than 2^16 keys in one case MUX is a located resource-limit error. **The count
  runs during subtraction (M-c):** a running total is checked as each piece is emitted, and the throw
  happens at the budget, before the full key set exists. Debug stat: max keys per MUX, total keys.
- **The budget does not apply to dynamic reads (M6 decision: exempt).** Their keys are one exact key
  per element, never produced by subtraction, so the count equals the array size that the design
  already declares. HEAD accepted arrays larger than 65536 (dense tables up to the 26-bit cap);
  a budget there would reject designs HEAD compiles. Counting elements instead would be the same
  number under another name. The budget exists to stop casez subtraction blowup, which cannot occur
  in a dynamic read.

**unique (X).** Overlap between items of different branches (casez, `case (1'b1)`): one X arm placed
first, keys `I_ij = (v_i | v_j, m_i | m_j)`, then the same first-match subtraction over [X arm,
branch arms...]. Reproduces HEAD's per-code X (HEAD:3537-3557).

**case (1'b1) (HEAD:3281-3348).** Branch bit = OR of the branch's item matches (HEAD:3295-3306);
selector `CONCAT(c_{n-1} .. c_0)`, branch i = bit i.
- Plain/priority: branch i key `(1<<i, (1<<(i+1))-1)`: n disjoint keys, no subtraction.
- unique: branch i key `(1<<i, all ones)`. Multi-hot and zero-hot fall to the default (X, or the
  `default` item for zero-hot via an extra arm `{0 -> default item}`). n or n+1 keys.
- ibex: the 14 `unique case (1'b1)` have n ≤ 6 (ibex_controller.sv:757 n=6, others ≤ 4).

**Item values (M5).** Items stay int64 (`CaseItemValue`, elaboration.cpp:312-315), casez patterns
≤ 63 bits (constant_eval.cpp:487-488, :507-508). Selectors wider than 64 bits work only with int64
items (sign/zero-extended to W). Moving items to BitVectorValue is T3a.4.

**Selector and keys (M4).** A bare leaf keeps its self width; otherwise the selector is built at the
context width W (T3a.2), keys from `itemAtContext`.
- **Non-wildcard items (every `case` item; casez items that are not wildcard literals):** keep HEAD's sign-aware leaf-representable
  drop: an item v is kept iff `v.resized(w, contextSigned).resized(W, contextSigned) == v`
  (HEAD:3456-3459, :3528-3530; comment HEAD:3382-3385), key = `v.slice(w-1, 0)`, exact. So
  `case (s4signed) -1:` matches `4'b1111`.
- **Wildcard (casez) patterns only:** an unsigned literal of its own width (HEAD:3229-3230),
  zero-extended: bits above the pattern width are **cared with value 0**. Narrowing to a bare leaf of
  width w drops the key iff a cared bit ≥ w is 1; otherwise value and mask are truncated to w.
- Pre-existing bug: a leftmost `?`/`z` does not pad the upper bits with `?` (IEEE 5.7.1); the parser
  masks to the width (constant_eval.cpp:483-504, :531-536), so `8'b?1` cares bits 7:2. Fixed in
  commit 3 as a listed FIX with a test.

**One MUX per target (USER decision).** `mergeCaseBranches` `mergePartial` (HEAD:1177-1235) changes;
the partial-state machinery does not.
- Arm states as today: the default slot (`fallbackPartialStateValue` / `buildXPartialState` /
  retained), the X arm state, and `branchPartialStateValue` per branch (HEAD:1182-1206). Only states
  that participate (arms with keys, plus the default slot unless coverage is exact) enter
  `computeSlicePartition`.
- **The MUX spans one interval `[lo, hi]` = the union of bits driven by any participating state.
  Every participating state must drive every bit of it (NQ5, USER).** Otherwise a located error:
  `case leaves bits [h:l] of 'y' undriven in some branch` (h:l = the first undriven interval). This
  replaces HEAD's "not assigned in all case selector codes" text for the partial path; the condition
  HEAD throws on (an interval missing from some state) still throws. Flops are seeded with the whole
  `.q` (`ensurePartialTargetState` → `currentWholeDriverForTarget`, HEAD:1356-1361, :1424-1426) and
  comb targets with a prior whole write are seeded, so they always satisfy it. **New error vs HEAD:**
  an unseeded comb target whose branches all write `x[7:6]` and `x[1:0]` (gap `[5:2]` in every
  branch) was accepted per interval by HEAD and now throws; commit 2 lists any test that hits it.
- Why not fill gaps with `SLICE(target)` (as `materializePartialTarget` does): it stamps those bits
  with this block's origin, giving false multi-driver errors when another block drives them, **and**
  it reads the comb target inside its own driver, a combinational cycle (M-b).
- Each arm's data = its own state slices over `[lo, hi]`, MSB first: the slice's `expr` when one slice
  covers it, else one `CONCAT` whose **type is set explicitly to `state.type`** (the target's type
  over `[lo, hi]`; M-d), never inferred. No new SLICE nodes. One MUX, one slice `{lo, hi, mux}` in the
  merged state. `applyMergedPartialTarget`, origin stamping, `write_states`, `partial_drivers`,
  `materializePartialTarget` are unchanged.
- `mergeWhole` is already one MUX per target; it gains C6 (commit 2) and B1 (commit 3).
- Downstream (verified by reading unless noted): `combineSequentialFlopWrites` (HEAD:446-510) slices
  by the block's written ranges, so a case writing `q[3:0]` of an 8-bit flop gives
  `D = CONCAT(q[7:4], SLICE(mux, 3, 0))` with `q[7:4]` riding in every arm (NQ6, accepted). Later
  writes split the MUX slice via `setPartialSlice` (HEAD:1383-1409). flop_resolve's reset MUX comes from
  the reset `if`, unaffected. Domain passes, dce, dfg_inline traverse inputs only (inferred).
- **Wide targets (C5, USER).** Per-target arms on wide targets are accepted and measured by commit 2's
  wide-target probe. Contingency, only if that probe regresses: lazy arm evaluation in codegen
  (compute an arm's CONCAT inside its `case`). Not designed here.

**if/else (NQ7, USER).** `buildMergedPartialDriver` (HEAD:962-987) keeps one binary MUX chain per bit
interval. flop_resolve's CONCAT-of-reset-MUX path depends on that shape.

**vectorize R3a (C2).** Cases no longer produce lanes. R3a still merges per-interval if/else chains,
per-leaf dynamic-read MUXes on one shared selector (expr_build.cpp:495-515), and lanes from separate
case statements on one selector (generate/for loops).
- Commit 1-2: R3a as HEAD (same selector, equal key lists arm by arm).
- **From commit 3: R3a pairs lanes over the common refinement of their keys, not by position.** For
  lanes with the same selector, intersect every key of lane A with every key of lane B (masked
  intersection `(v_a | v_b, m_a | m_b)` when they overlap); each nonempty piece becomes one arm whose
  data is `CONCAT(dataA(piece), dataB(piece), ...)`; the default is the CONCAT of the defaults (present
  iff some lane has one; a lane with exact coverage contributes nothing to it). No size cap (USER
  2026-11-17: no thresholds). The refinement is at most the product of the lanes' key counts and is
  subject to the MUX key budget (located throw). Report R3a refinement sizes in commit 3.

**Dynamic reads (commit 5).** `MUX(sel, X, {key(idx) -> elem})` on the self-determined index, without
the truncation slice or GE/LE/AND guard (expr_build.cpp:486-512, :560-627, :700-727).
- Keys: each in-range index idx whose value the selector can represent: unsigned w-bit selector,
  `0 ≤ idx < 2^w`; signed, `−2^(w−1) ≤ idx < 2^(w−1)`; key = idx mod 2^w, exact. Others are dropped.
  The `indexBase` subtraction moves into the keys (key = the source index, not the offset).
- `[i +: w]` / `[i -: w]`: one key per start whose window intersects the range. Partly out of range:
  in-range bits kept, the rest X (zero in DPI; IEEE 11.5.1): arm = `CONCAT` of X and the in-range SLICE.
- Every key out of range or unrepresentable: the X node directly, no MUX (M1).
- If the keys cover every selector value, no default (B1).
- Behaviour changes (FIX, list the tests): aliasing (index 5 → element 1 for N=4), zeroed partial windows.

## 3. Codegen

- Exact keys → `switch` labels; masked keys grouped by mask, `switch (sel & M)` per group; then the
  default. Single exact key: ternary.
- **No default (exact coverage): promote the largest group to `default:`** using HEAD's
  `muxEmissionPlan` rule (group by data node, CONST by value, first on ties, groups in first-appearance
  order; dpi_codegen.cpp:2233-2262). With one single-key arm per code (commit 1) this reproduces HEAD
  byte for byte: `mux(s,t,f)` = arms `{1→t},{0→f}` emits `case 0: f; default: t`.
- **[M3] Masked-key grouping, no thresholds (USER 2026-11-17).** Subtraction pieces each carry their
  own mask, so per-mask grouping can degrade into one single-label switch per piece. There is no
  label-enumeration threshold. Emit one `switch (sel & M)` per distinct mask. Commit 3 measures it (the
  ibex casez is 5 keys with no overlap). If a real design regresses, bring the data to the user;
  no tuning knob.
- Labels ≥ 2^63: `uint64_t` selector, `ULL` labels. Wider than 64: `sel & M` from a 64-bit window when
  M fits, else a FixedValue `bitwiseAnd().eq()` chain. The no-match trap (dpi_codegen.cpp:2589) goes.

## 4. Consumers to change

| Where | Change |
|---|---|
| dfg.h:41, :171-174, :204 | new payload structs |
| dfg.h:322-338 `rawInputs`, :509-515 `replaceInputAt` | input order sel, arms, default |
| dfg.h:392-438 accessors | drop `muxValues`, `muxArmValue`, `swapMuxArmData`, `muxArmIndexForValue` (callers condition_normalization.cpp:122-123, dfg_eval.cpp:115). Add `muxDefault()` (nullable), `muxArmKeys(i)`, `muxSelectIndex(BitVectorValue)` (−1 = default), `swapMuxData(a, b)` (data only, keys stay), `canonicalMuxArms()` |
| `muxDataForValue(v)`, `isBinaryMux()` | order-free match, else default; binary per C4 (section 1) |
| dfg.h:546-551, dfg.cpp:132, :173-176, :300-308, :329-340 | roles, labels, JSON; quadratic fix |
| dfg.h:948-972 builders | `mux(sel, arms, default?)` validates. `mux(s,t,f)` = arms `{1→t},{0→f}`, no default, inputs `[sel,t,f]` (HEAD). `denseMux(sel, codes, data)` = one single-key arm per code, codes in the given order, no default (transliteration; removed in commit 6) |
| dfg_types.cpp:227-247 | ≥ 2 data inputs; merge arms + default; key width check |
| dfg_eval.cpp:111-122 | matching key (any order), else default |
| dpi_codegen.cpp:2204-2270, :2568-2593 | section 3 |
| constant_fold.cpp:299-375 | constant selector → `muxSelectIndex`; all data equal → redirect. EQ rewrite (:319-373) ported in commit 1, deleted in commit 5. Commit 6 canonicalization: merge equal-data arms (node identity; X is not a wildcard); drop arm whose data == default; exact coverage, no default → largest group becomes default |
| cse.cpp:80-88 | new MUX key: selector id + sorted (sorted keys, data id) pairs + default id or "none" |
| vectorize.cpp:195-222 (R3a) | commit 1: equal key lists per arm; commit 3: common refinement (C2) |
| vectorize.cpp:231 (R3b), flop_resolve.cpp:146, :181, :259 | `isBinaryMux` per C4; data via `muxDataForValue(0/1)` |
| condition_normalization.cpp:110-125 | rule 3 (C3): swap the two data inputs with `swapMuxData`, keep the keys (as HEAD's `swapMuxArmData`); binary-only |
| static_analysis.cpp:103-106; tools/dfg_inspect.py:345-463, :491 | role label; `mux-case` over `mux_arms` |
| tools/dfg_diff.py | normalizer: HEAD's `mux_selector_values` → `mux_arms` with one key per code, no default, so commit 1 diffs empty |
| tests/check_dfg_api_surface.py | ban `muxValues(`, `muxArmValue(`, `muxArmIndexForValue(`, `swapMuxArmData(`; `denseMux(` from commit 6 |
| tests/unit/constant_fold_test.cpp:185-192, :381-396 | port to `denseMux`; add masked, > 64-bit, subtraction, overlap-reject, coverage cases |

## 5. Perf protocol and risks

**`scripts/sim_perf_ab.sh` (built in commit 1; reused by every later commit).**
- Usage: `scripts/sim_perf_ab.sh --a <rev|BIN> --b <rev|BIN> [--test ibex_core] [--pairs 4]
  [--seed N] [--cycles N] [--cpus LIST]`. Run on the server via `scripts/remote.sh`.
- Build both mates and both DPI libs first, in one job (`scripts/ref_build.sh` for revs), before any
  timed run.
- ABBA order × pairs (default 4 → 8 runs): A B B A A B B A. `rm -rf obj_dir` before every run; same
  seed and cycle count for all runs; `taskset -c <cpus>` pinning; the perf_ibex.sh load guard
  (`MATE_PERF_MAX_LOAD`, no other mate-dev containers) before each run; every run under `timeout`, and
  on timeout `docker kill` the run's container before failing.
- Two passes: (1) full `make simulate DPI=1`; (2) the DPI model alone: `TB_VARIANT=dpi-only
  DPI_OBSERVABLES=0 WAVES_ENABLE=0` (= `mate --dpi-lib --dpi-no-observables`, no Verilator `--trace`;
  tests/common/verilator.mk:16-28, :76-105).
- Parse `[SIM SPEED] ... speed=<us/s>` (tests/common/tb/tb_pkg.sv:86). Per pair ratio = B/A. Report
  median, min, max of the ratios per pass, plus each side's spread ((max−min)/median).
- Verdict: accept if median ≥ 0.90 (≥ 1.00 for [PERF] commits) in both passes. If A's spread > 15%,
  print RERUN and exit nonzero-but-distinct (exit 2), not FAIL.

Other gates: `scripts/perf_ibex.sh` (compile ≤ 24.0 s server); op histograms; `spill_words_count`;
`compare_case_context --dump-passes` time.

Risks: several mask groups per MUX (M3 mitigation); casez blowup (budget error); OOB read changes;
wide CONCAT arms and unwritten bits in arms (NQ6, C5 probe); R3a misses (C2 refinement); the new
NQ5 error on unseeded gapped comb targets.

**Test-plan rule (M-e).** Stimulus for new tests never drives a `unique`/`unique0` case into overlap or
no-match, where Verilator's behaviour differs from mate's X (zero in DPI). Those semantics are covered
by DFG/unit tests and by FAIL/inspection tests, not by Verilator comparison.

## 6. Commits (each green on its own)

Common gates ("std"): `python tests/regression.py` all PASS (changed tests listed with the reason);
`tools/fuzz/check.py` 0 seeds leave PASS; `scripts/perf_ibex.sh` ≤ 24.0 s; `scripts/sim_perf_ab.sh
--a HEAD~ --b HEAD` verdict accept (both passes). All heavy runs via `scripts/remote.sh`.

1. **[REFACTOR][M7] New payload, exact transliteration of HEAD; dump writer linear; perf script.**
   Goal: every MUX HEAD builds becomes one single-key exact arm per code, no default, arms in HEAD's
   order (code order for tables; `{1→t},{0→f}` for `mux(s,t,f)`), inputs `[sel, data...]` as HEAD.
   Files: dfg.h, dfg.cpp, dfg_types.cpp, dfg_eval.cpp, dpi_codegen.cpp, constant_fold.cpp (EQ rewrite
   ported), cse.cpp, vectorize.cpp (R3a equal keys, R3b C4), condition_normalization.cpp (C3),
   flop_resolve.cpp (C4), static_analysis.cpp, tools/dfg_inspect.py, tools/dfg_diff.py (normalizer),
   tests/check_dfg_api_surface.py, tests/unit/constant_fold_test.cpp, new scripts/sim_perf_ab.sh.
   Accept: std; `mate-pass-unit-test`; ibex_core generated C++ identical to HEAD except the trap line;
   `tools/dfg_diff.py --tests ibex_core` empty; report `--dump-passes` time before/after.
2. **[PERF] One case MUX per target, still dense; arm data once per state.** Prerequisite (no code):
   attribute ibex's 182k dfg_inline nodes by op and origin with `tools/dfg_inspect.py` and record it
   (M-f). Goal: `mergePartial` per section 2 (single interval, NQ5 error, typed CONCAT); C6 in
   `mergePartial` and `mergeWhole`, still on HEAD's 2^w tables. Files: elaboration.cpp
   (`mergeCaseBranches`), new PASS tests (flop and comb partial case targets), one FAIL test for the
   NQ5 gap. Accept: std; ibex dfg_inline node count vs the attribution; op histograms; R3a fire count
   before/after; C5 probe `logic [255:0] r_q; always_ff ... case (a) k: r_q[8*k +: 8] <= d;`
   (32 items) via `tools/probe.py` PASS plus node count and sim_perf_ab vs HEAD (regression there
   triggers the lazy-evaluation contingency, a separate commit).
3. **[FIX/PERF] Every case form lowers to one sparse MUX per target.** Goal: first-match subtraction
   with in-flight budget count (M-c), X arm, one-hot encodings, B1 default drop in both merges, M4 key
   rules, casez leftmost-`?` padding fix, R3a common refinement (C2), M3 codegen. Delete
   `selectorCodeCountOrThrow`/`normalizeSelectorCode` (HEAD:1118-1139), `kMaxCaseTableBits*`, flag-bit
   narrowing (HEAD:3398-3442), `priorityChain` (HEAD:3443-3510), casez expansion (HEAD:3223-3250), the
   2^n loop (HEAD:3332-3348). Files: elaboration.cpp, vectorize.cpp, dpi_codegen.cpp, constant_eval.cpp,
   tests. New PASS tests: 16-bit sparse case; 72-bit selector with int64 items and a default; casez
   specific-before-general; casez `8'b?1`; signed `case (s4signed) -1:`; `case (1'b1)` > 26 branches,
   plain and unique, ± default; multi-item unique `case (1'b1)` branch; full coverage without default;
   budget overflow (FAIL). Stimulus per M-e. Accept: std; ibex dfg_inline count; `--dump-passes` time.
4. **[FEATURE] unique0.** No match → `default` item / retained; overlap → X arm. Files:
   elaboration.cpp; tests/unique0_case_fail and tests/casez_unique0_fail become PASS (stimulus per
   M-e). Accept: std.
5. **[FIX] Dynamic reads sparse with an X default; delete the giant-MUX→EQ rewrite.** Goal: section 2
   dynamic reads (no budget, M1 all-out-of-range → X, B1). Files: expr_build.cpp, constant_fold.cpp,
   tests. Accept: std; tests whose OOB results change listed; an array > 65536 elements still compiles.
6. **[PERF] Canonicalization; remove `denseMux`.** Goal: constant_fold canonicalization (section 4),
   X never a wildcard; ban `denseMux(`. Files: constant_fold.cpp, dfg.h, check_dfg_api_surface.py,
   unit tests. Accept: std; op histograms, spill words, R3a fire count before/after.
7. *(optional, measured)* shared dispatch per (selector, keys) group; `ctz` emission for one-hot.

## 7. Questions

All closed (USER 2026-11-17): Q1-Q7, B1, NQ1-NQ7, C5; second skeptic review applied (B1, M1, M3, M4,
M6, M7, C1-C6, M-a..M-f). Open items for the user are listed in the reply, not here.
