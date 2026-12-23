# Plan: consolidate the SystemVerilog frontend's semantic layer

## Mate 0.0.x local deployment (0.0.1 complete)

0.0.2 complete. Claude Code and Codex share the active skill. LAN job mate-dist-002, seven installer tests, isolated smoke, upgrade and rollback passed. Install on the host with build/dist/mate-0.0.2-linux-x86_64/mate-use install. Previous activation checks ran inside the container only.

LAN job mate-dist-001-final passed. Installer tests (5), outside-checkout smoke and activation checks passed. User installation active at 0.0.1, src-95b183516e32, format 2, dirty worktree. See README.md for subsequent releases.

1. Add separate release metadata and --version to both tools, CMake install rules and make dist VERSION=0.0.1. Preserve IR identity. Verify unpacked bin/{mate,mateq}, skills/mateq, manifest and installer, and compare versions with emitted IR.
2. Implement scripts/mate-use for per-user install, list, activation and removal under ~/.local/opt/mate, ~/.local/bin and ~/.agents/skills. Verify isolated HOME, rollback and collisions, never overwrite unmanaged paths.
3. Make skills/mateq/SKILL.md usable on PATH outside this checkout. Validate frontmatter and run a register query in a temporary project.
4. Verify on the host, install 0.0.1 for this user, document commands and limitations. No remote publishing or tags.

> Separate active plan: DPI wrapper commit/comb redesign → `docs/scratch/plan_dpi_wrapper.md`.
> Separate active plan: report all extraction errors in one run → `docs/scratch/plan_multi_error_extraction.md`.
> Separate active plan: compile Cheshire with Mate → `docs/scratch/plan_cheshire_frontend_gaps.md`.
> Separate plan (not started): one write-state model for procedural blocks and subroutines (static functions, initializers, read-before-write) → `docs/scratch/plan_function_lifetime.md`.
> The mateq CLI is complete. See `docs/scratch/plan_mateq.md` and `docs/mateq_spec.md`.
> Skill refresh complete. `skills/mateq/SKILL.md` maps questions to queries and separates structural evidence from agent interpretation. Validated and deployed with 0.0.1.

Status: APPROVED v2 (2026-11-12). IN PROGRESS.
Branch `external-modules`.

Side plan: `docs/scratch/plan-ibex-top-programs.md` (real programs on ibex_top; DONE).

Side plan in progress: `docs/scratch/plan-external-clocks.md` (clocks sourced from external-module
outputs, `source` field in domains yaml).

Goal: remove the structural causes of recurring silent miscompiles in
`src/frontends/systemverilog/` by giving mate one implementation per semantic
concern. Evidence: `docs/scratch/frontend_semantics_survey.md` (read it first) and the
fuzzer (`tools/fuzz/`, commit 5ccd9a3).

## Decisions (user)
- Never lower from slang's semantic/elaborated AST. mate owns SV semantics over
  the syntax tree; slang may later be replaced by a plain AST. New code must
  not add dependencies on slang semantic APIs; keep slang syntax access behind
  thin adapters.
- Fuzzer stays out of the regression gate for now (later: pinned seeds +
  xfail list, frozen repros, minimizer).

## Rules for every step
- Heavy runs go to the build server via `scripts/remote.sh` (user, 2026-11-16: don't overload the
  laptop). Server perf baseline: ibex `scripts/perf_ibex.sh` median 21.79 s at
  4336288 (idle, 5 runs, 2026-11-16); accept within 10% (≤ 24.0 s). perf_ibex.sh still prints
  the laptop reference 13.34 s — ignore it on the server.
- No sanitized builds/regressions in acceptance (user, 2026-11-14: too costly). Dev regression + fuzzer diff only.
- Build/test via `scripts/docker-run.sh`; binary `build/dev/mate` (`build/mate`
  is stale). Docker clock skew can hide stale builds: touch edited .cpp files.
- Full parallelism allowed (user, 2026-11-12). Never leave a simulation
  without `$finish` (a runaway TB hung the host at ~25 GB).
- Full regression `scripts/docker-run.sh python tests/regression.py` stays
  green (200/200 at plan start). Unrelated failure → stop and report.
- PASS = `PASS: 100% match` sentinel (make exit code doesn't reflect mismatches).
- Each step is labelled REFACTOR (no test output may change; a change is a
  finding to report) or FIX (intended behaviour change; list every test whose
  output changed and why).
- Fuzzer check after each step: seeds 0:100, two configs (all features; and
  `--disable dynamic,dynpart,struct`), `--jobs 8`. Save the per-seed class list
  and diff it against the baseline. Forbidden: any seed PASS → anything else
  (MISMATCH, MATE_REJECT, CRASH, BUILD_FAIL). MISMATCH → MATE_REJECT is not an
  improvement unless the error is a legitimate, clearly-worded rejection.
  If a CRASH is a timeout, re-run that seed alone before counting it.
  `tools/fuzz/gen.py` must not change during this plan (else re-baseline).
- Tests follow `skills/add-testcase/` + `skills/testcase-rules/`; stimulus via
  `tb_pkg::next_lfsr`. Each fixed bug gets a minimized test in `tests/`.
- Never fail silently: `CompilerError` with source location. No
  catch-and-fallback.
- No `git stash/checkout/reset`. Don't commit; orchestrator commits after review.
- Stop and report if a step needs restructuring beyond its stated scope.

## Baseline  [DONE, step 0]
- Regression 200/200. ibex_core `mate --dpi-lib` median 13.34 s
  (`build/perf/ibex_mate_time.sh`).
- Fuzzer seeds 0:100 (per-seed: `build/fuzz/baseline_{all,restricted}.txt`):
  - all features: 0 PASS, 1 MISMATCH (62), 99 MATE_REJECT (42 "Dynamic packed
    indexing ... single bit", 40 "requires a typed selector", 11 "Member access
    on non-struct LHS", 6 other).
  - restricted: 78 PASS, 22 MISMATCH (2 5 9 11 14 17 21 25 28 34 39 42 46 56
    61 64 85 90 92 93 94 98).

## Steps (order: 0, 1a, 1b, 2, 3, 3i, 4, 4.5, T0-T4, 5, rest of 6/7; 8 absorbed into T3)

### Step 0 — baseline  [DONE]
- Run both fuzzer configs on seeds 0:100; save per-seed classes to
  `build/fuzz/baseline_{all,restricted}.txt` and record counts + MISMATCH seeds
  here. Record `ibex_core` compile time (mate only) as a perf baseline.
- Accept: counts, seed lists and time recorded.

### Step 1a — narrow constant-probe catches  [FIX, DONE, 4 review rounds]
- Problem: ~12 `catch (const std::runtime_error&)` probe sites; `CompilerError`
  derives from `std::runtime_error` (`src/util/source_loc.h:21`), so every real
  error is swallowed and the code falls back to the dynamic path.
- Change: add a dedicated `NotConstant` exception type thrown only at the
  evaluator's "symbol is not a constant / unknown in constant context" throws.
  Narrow every probe catch to `NotConstant`. Do not change the 116
  `evaluateConstantExpr` call sites' API. At the constant-`if` site
  (`elaboration.cpp:2882-2894`): evaluate the predicate in the narrowed try,
  then run `executeConditionalBranch` outside any try.
- Expected fallout: names the evaluator can't resolve today (enum members —
  `ctx.enumMemberValues` is not passed in —, genvars, constant functions,
  imported names) may now error. For each regression/fuzzer change: decide
  whether the evaluator should know that name (fix the evaluator input) or it
  is truly non-constant (throw NotConstant). Report each exposed hidden error.
- Tests: FAIL `rhs_bit_select_oob_fail` (`a[9]` on 8-bit a: clean error, not
  bad_alloc); FAIL for an error inside a constant-condition branch.
- Accept: regression green; fuzzer rule; list of every narrowed catch site.

### Step 1b — evaluator inputs and `.*` binding  [FIX, DONE]
- Change: remove the `ctx.params`-only evaluator overloads so package registry
  (and enum values) are always available (`elaboration.cpp:1962` and 3 other
  sites). `.*` binding: the per-input lambda's `if (!driver) return;` and
  `catch (const CompilerError&) {}` (`hierarchy_elaboration.cpp:870-881`)
  silently leave an input unbound → error.
- Tests: PASS `lhs_package_const_index` (`r[P::I] = d`); FAIL `.*` with an
  unmatched input.

### Step 2 — one child-scope constructor  [DONE b85aee5 — 217/217, fuzzer identical to baseline, reviewer accepted]
- Problem: child `ResolutionContext`s built by positional aggregate init in 3
  places drop fields (`generate_elaboration.cpp:654` omits
  `subroutineRegistry` → "Unknown function").
- Change: `ResolutionContext::child(...)` used at all child-creation sites;
  omission impossible by construction.
- Tests: PASS `generate_for_module_function`.
- Accept: no positional init of ResolutionContext remains.

### Step 3 — scoped symbol table  [DONE 2026-11-14]
- Problem: names string-keyed and re-derived; `lookupDeclaredType`
  (`expr_build.cpp:170`) tries 5 sources incl. DFG node types; two
  generate-prefix rules (`elaboration.cpp:104` vs
  `hierarchy_elaboration.cpp:797,818`); `.d`/`.q` suffix stripping
  (`elaboration.cpp:757`).
- Comes before select path and write state because both key on it.
- 3a DONE: design note `docs/scratch/symbol_table_design.md`. USER APPROVED (2026-11-13)
  option A + order 3b..3h: the table owns name resolution (kind, declared type,
  scope, canonical key); `Module` keeps owning storage (nodes/flops/bindings);
  `Symbol.target` is the only link (flop by index, never pointer); a symbol
  without its Module entry throws. `ResolutionState` holds only
  `SymbolTable*` + `ScopeId current_scope`. Step 5 lands after 3e.
- 3b [DONE b4512e0; 217/217 dev+sanitized, fuzzer identical, ibex 13.30 s; cross-check ~21.7k comparisons, but none in GenIter/Block scopes and none for params/genvars — 3c must add tests covering generate-loop-local and block-local lookups] shadow table, no behaviour change: build per-module SymbolTable/Scope/
  Symbol (design note §2) during elaboration; scopes created where child ctxs
  are; in dev+sanitized builds cross-check table type vs `lookupDeclaredType`
  and throw on mismatch (any mismatch = report, don't paper over). Measure
  ibex_core compile time.
- 3c [DONE 50f4569; 220/220, fuzzer identical, ibex 13.12 s] `lookupDeclaredType`/`...WithSuffix` read the table; drop DFG sources.
- 3d [DONE f66627b; 222/222, fuzzer identical, ibex 13.57 s] `TargetKey{sym, leaf path, role}` for target types; delete
  `stripDQSuffix`/`qNameForTarget`. Fixes d/q struct-field collision.
- 3e [DONE f553072; 229/229, fuzzer identical, ibex 13.59 s] canonical keys from symbols; remove `generate_scope_names` and the
  `local_nodes.count` prefix rule (hierarchy_elaboration.cpp:799,820); stop
  named-block local leak into parent (generate_elaboration.cpp:568-577).
- 3f [DONE 571fc38; 241/241, fuzzer identical, ibex 13.17 s] one identifier resolver (merge expr_build.cpp:419 and :2263); test
  shadowing of param/enum by local/genvar.
- 3g [DONE 0ac8851; 250/250, fuzzer identical, ibex 13.04 s] Function/Typedef symbols, Package scopes, explicit + lazy wildcard imports on scopes ($unit scope is the module's parent), located unknown-package/conflict/ambiguity errors. Residual: constant_eval/type_resolve still read registry copies of imported names (applyImports mirrors them), because they cannot see the table.
- 3g2 [DONE 5725945; 266/266, fuzzer identical, ibex 12.71 s] constant_eval and resolveType read names through the symbol table
  (scope-aware), removing the `applyImports` mirror into namedTypeRegistry /
  enumMemberValues / localCtx (type_resolve.cpp ~543-596). Fixes the 3g-review
  residuals: ambiguous wildcard in constant context gives unlocated "Parameter
  'W' not found"; `import pa::*; logic [7:0] W; logic [W-1:0] x;` uses pa::W
  for the width (IEEE error); port inline enum member hidden by a wildcard
  (elaboration.cpp:4195); referenced-then-declared wildcard name accepted
  (§26.3). Also covers 3f finding: constant_eval param-only lookups ignore
  shadowing signals.
- 3h [DONE 436e6b8; 267/267, fuzzer identical, ibex 12.25 s] remove `local_flop_names`, `flopNames` lookups, `local_declared_types`.
- Accept: ibex_core compile time within ~10% of baseline.

### Step 3i — generate-block declaration order  [DONE 78380e3 — 272/272, fuzzer identical, Opus review accepted]
- Generate blocks register typedefs before localparams
  (generate_elaboration.cpp ~555) → `localparam W=4; typedef struct
  {logic[W-1:0] f;}` uses outer W; `localparam K = V; localparam V = 2;`
  silently takes outer V. Process generate-block members in member order
  (same key as module body, commit 5725945); use-before-declaration of a name
  declared later in the same scope is a located error (IEEE §6.20).

### Step 4 — one select path  [DONE 2026-11-15: 1ce1125, dda3dac, 4d1c6bc, 9825da8, f0e2a9e]
- Problem: 4 select walkers; `packedStaticSelect` (36095b3) unified only
  range/indexed offsets; RHS select after range indexes from 0 (`v3[2:1][1]`).
- `resolveSelectPath(symbol/baseType, selectors, ctx) -> SelectPath`: typed
  steps {static lowOffset,width | dynamic index expr, stride, bound}, the type
  after each step keeping original index ranges. Lowering stays per consumer;
  offsets and types come only from SelectPath.
- Before 4b: probe — fix rebasing temporarily, run regression, list changed
  tests (the earlier attempt broke ibex_core via function-arg binding; that
  may require pulling step 6's formal typing forward — report).
- 4a: SelectPath type + `applySelector` (`expr_build.cpp:678`).
- 4b: DONE dda3dac (re-scoped 2026-11-15: the RHS identifier loop was already removed in 3f/571fc38; all RHS
  selects go through applySelector.) Move the remaining offset arithmetic in
  `selectDynamicPackedSingleBit` / `lowerDynamicIndexedPart` into SelectPath; add chained-select
  coverage through unpacked-array elements, struct members, generate-local and flop bases.
- 4c: DONE 4d1c6bc (293/293, restricted fuzz 9 MISMATCH→PASS, Opus review accepted).
  USER 2026-11-15: keep LHS members/selectors applied in source order (s.b[15]=, s.c[k]=
  now accepted). 4c2 DONE 9825da8: multi-bit dynamic element write `p[k] = x` (mirror of 4b RHS;
  arms only for valid indices, out-of-range write ignored per IEEE).
- 4c: LHS selects in `resolveAssignImpl` (`elaboration.cpp:1448-2512`).
- 4d: output-port targets (`hierarchy_elaboration.cpp:740-850`).
- 4d: DONE f0e2a9e (310/310, fuzz identical to post-4c refs, perf 13.08 s). Single offset core
  packedStepFromConstant used by resolveSelectPath and constant_eval.
- Tests: chained RHS selects (`v3[2:1][1]`, `va[1:2][2]` ascending), LHS
  equivalents; packed_nd_select_* keep passing.
- 4e (PROPOSED, awaiting user): concatenation / replication bases get type logic [W-1:0]
  unsigned so `{a,b}[k]` (legal per primary ::= concatenation [range_expression]) is supported;
  the three *_untyped_*_fail tests become PASS tests.
- Accept: no other site computes packed offsets; perf check.
- Probe (2026-11-15): `applySelector` static branches `sel.rebased`→`sel.narrowed` fixes RHS
  range chains; 274/274, ibex_core unaffected → step 6 NOT needed first. Probe diff in tree +
  build/step4_probe.patch; tests packed_chain_select_read/_write (uncommitted).
- Semantics (USER DECISION 2026-11-15; IEEE §7.4.5/§11.5.1 ambiguous): a range slice of a packed
  array is a packed array keeping the ORIGINAL index numbering (`v3[2:1][1]` == `v3[1]`); an
  indexed part-select (`+:`/`-:`, static or dynamic) yields a FLAT unsigned vector [w-1:0]
  with no array dims, so a following select is a bit select (matches Verilator).
  Corollary (orchestrator, from the same rule; Verilator agrees): a range select on a
  single-dimension vector is a part-select → flat [w-1:0] (`x[7:4][1]` == `x[5]`; `x[7:4][5]` OOB).
- 4a: DONE 1ce1125 — 285/285, fuzz identical except seed 62 MISMATCH→PASS, perf 13.46 s.

### Step 4.5 — review tooling  [DONE aa2a4ac]
Goal: stop agents re-deriving verification plumbing each review. No compiler source changes.
- `scripts/ref_build.sh <rev>` → cached `build/ref/<rev>/mate` (+ libs needed for DPI).
- `tools/probe.py <file.sv> --top <m> [--mate <bin>] [--ref <rev>]`: scratch test under
  build/probe/, generated random-stimulus TB (tb_pkg::next_lfsr, $finish) + domains yaml,
  DPI-vs-Verilator; prints PASS / MISMATCH / MATE_ERROR <msg> / BUILD_FAIL per binary.
- `tools/dfg_diff.py --a <bin> --b <bin> [tests…]`: --dump-passes with both, anon-enum/pointer
  names normalized; per test: identical or first differing pass + node summary.
- `tools/fuzz/check.py [--update-ref]`: both configs, seeds 0:100; diff vs
  build/fuzz/ref_{all,restricted}.txt; prints transitions; nonzero exit if any seed leaves PASS.
- `scripts/perf_ibex.sh [--mate <bin>]`: 3 runs, prints median, warns if loadavg is high.
- Docs: "Verification tools" section in project CLAUDE.md + `skills/verify-change/SKILL.md`.

### Step 4.6 — deterministic CSE  [DONE 4336288]
- CSE representative choice / hashing must not depend on node addresses or allocation order;
  use stable node ids. Acceptance: same input → byte-identical per-pass DFG across builds with
  different allocation patterns; regression, fuzz, perf.

### Step T — every expression has a type  [USER APPROVED 2026-11-15 (direction); skeptic reviewed; decisions recorded]
Decision (user): every expression carries a type, no exceptions. DFG ops are language-neutral
(operands arrive at their final width/signedness); SystemVerilog sizing/sign rules (IEEE
1800-2023 §11.6, §11.8) live in elaboration. Placement: after Step 4 (4c/4d), before Step 6.
Absorbs Step 8, the core of Step 7 (T0) and the binding points of Step 6 (T3a).

Facts (analyst, 2026-11-15):
- `passes/type_propagation.cpp` (470 l.): `inferNodeType` (l.113) one switch on DFGOp,
  bottom-up; skips nodes already typed (l.119), so early types are never checked; SUB always
  signed (l.143, not IEEE); backward pass (l.381) widens only ADD/SUB/MUL from SIGNAL/OUTPUT
  (partial §11.6, no operand extension for compare/bitwise/shift/MUX, no sign context);
  final untyped check (l.423) is the only validation. Called once (pipeline.cpp:338).
- Other callers of its rules: `resolveNodeTypeNow` (elaboration.cpp:1115, :1307),
  `constant_fold.cpp:88,157,193` (`inferNodeType`, pass 2 runs before pass 3).
- Later passes type new nodes by hand (`vectorize.cpp:67-270,353`, `constant_fold.cpp:356-365`).
- Elaboration duplicates: MUX merge (`expr_build.cpp:825-838`), `computeKnownWidth`
  (l.1243/1327, "0 if width cannot be determined without type_propagation"), CONCAT/MUX widths
  (l.1291/1375), cast SIGNAL sign-override workaround (l.1394-1405),
  `coerceAssignmentExprToWidth` (l.1086-1175) stamps untyped exprs with the target type,
  zero-extension at elaboration.cpp:2454, expr_build.cpp:1850/1861.
- INPUT/CONST/X must be typed at construction; `DFG::constant()` stamps 32-bit UNSIGNED (dfg.h:777-778).
- Operators/concats are built untyped; `ExprValue{Type{}}` for them (expr_build.cpp:1686).

Skeptic findings (2026-11-15) that shape the parts:
- Typing at construction is NOT output-neutral: elaboration branches on hasType()
  (expr_build.cpp:1104 stamps untyped MUX/bitwise with target type+sign → arms sign-extended by
  dpi_codegen resizeExpr; :796 named-cast width check skipped for untyped; :1316/:1404
  placeholder casts; :1859; `inside`), plus 82 hand-set `->type =` in elaboration.
- Interpreters extend inside ops: dfg_eval.cpp:69-74 (ADD/SUB/MUL by bothSigned), :199 result
  resize; BitVectorValue eq/bitwiseAnd extend each operand by its OWN sign
  (bit_vector_value.cpp:240-243, :331-333; FixedValue fixed_value.h:270-271); dpi_codegen ADD
  operands and MUX arms; constant_fold.cpp:38-40 states that contract.
- §11.6 is two-phase; DFG is emitted eagerly bottom-up → needs a sizing pass over the syntax
  tree before DFG emission, not retyping built nodes.
- Context sources: assignments, continuous assigns, port connections (§23.3.3), formals/returns,
  parameter values, case expr+items sized together (§12.5; items are int64 at
  elaboration.cpp:3134-3141), `inside` (§11.4.13, built pairwise :2640-2648). Self-determined:
  ?: condition, relational operands (vs each other), shift counts, concat operands. LHS sign
  must not set expression sign (§11.8.1).
- constant_eval (int64) is a second copy of sizing rules; div/mod/pow exist only there.
- Fuzzer (gen.py:288-314, frozen) has no signed types, $signed, >>>, mixed widths, or
  non-literal shifts → it cannot validate T3. Needs a Verilator-oracle conformance matrix.
- Later passes break invariants: condition_normalization.cpp:73 (EQ→BITWISE_NOT in place),
  :80; vectorize compares lane result widths only (vectorize.cpp:157-160, :78).

Parts (each a standalone brief; regression + fuzzer + perf after each):
- T0 [FIX, = Step 7 core]: literals get IEEE types (unsized decimal signed 32; sized per
  base/'s; '0/'1/'x/'z fill pending context). constant_eval keeps width/sign
  (ConstantValue) and shares the sizing rules. Probe first; list changed tests.
- Decision 2 (USER 2026-11-15): signedness moves into the ops (SLT/ULT etc., ASR/SHR, sign- vs
  zero-extend chosen by elaboration); DFG node types become width-only. Module types
  (NamedValueBase::type, FlopInfo::type, AggregateLeafBinding::leaf_type, module.h) keep full
  SV types incl. signedness/enum/struct/dims — Module stays the source of truth.
  Prerequisite (T1 analysis): list every reader of DFG node sign/enum/dims outside elaboration
  (abi_native, tracer, static_analysis, dpi_codegen, cse, vectorize, constant_fold,
  condition_normalization, dfg_eval, bit_vector_value) and its Module-type replacement; move
  port/flop reads to Module before the flag is removed (removal lands in T3c).
- T0: DONE 041aa12 (311/311, fuzz 0 transitions, perf 13.18 s). History: first Opus review REJECTED (15 HEAD-PASS constructs broke).
  Causes (pre-existing, exposed): type_resolve.cpp:304/:460 type every ImplicitType/untyped
  parameter as 32u (drops `signed [7:0]`); int64 constant evaluator sign-extends signed
  literals with no unsigned context. Fix in progress: parameter typing pulled forward from
  Step 6 (ImplicitType → declared type; untyped → value type, §6.20.2); int64 evaluator keeps
  HEAD bit-pattern values until T3a; 's unsized >32 bits gets sign bit; case(1'sb1) accepted.
  T3 case to log: signal-form `p + q + u` (signed p, int q, unsigned u) — pairwise bothSigned,
  fails on HEAD too. Verilator deviates from IEEE on oversized unsized decimals (avoid in tests).
  T0-fix result (2026-11-15): params typed per above; case selector check removed (dead for
  1-bit selectors; test case_constant_expr_nonbinary_selector_fail removed); PASS test
  param_literal_types added. Known T3 residual: `localparam signed [7:0] P = 8'sd200; localparam
  int Q = 'hFF+3; y = P + Q + u;` (build/t0fix/p_a8.sv) passed on HEAD only because P was typed 32u;
  now P is correctly signed and the pairwise bothSigned bug shows (mate 202+u, IEEE/Verilator
  458+u: whole expression is unsigned, so P zero-extends). Same root as signal-form (build/t0fix/q_sig.sv).
  Also not fixed by T0: `localparam X = 4'shF+1` (int64 evaluator, T3a): HEAD and T0 both mismatch.
- T0 decision (USER 2026-11-16): accept the a8 regression (`localparam signed [7:0] P;
  localparam int Q; y = P + Q + u` HEAD PASS only via mistyped P) — T3 conformance case,
  same bug as the signal form.
- T1a inventory (analyst 2026-11-16; elaboration-internal readers not covered → T2): no ABI /
  tracer / hierarchy-JSON / domain-pass reader of DFG node sign (they use Module types).
  Op-semantics readers (→ op variants): dfg_eval.cpp:40,71-73,91-93,199; dpi_codegen.cpp:2301,
  2502,2393,292 (fixedValueType FixedValue<W,Signed>),2242; dfg.h:388 constValue;
  constant_fold.cpp:44,48,90,252-266,340,355; cse.cpp:35-36; vectorize.cpp:111;
  condition_normalization.cpp:26; bit_vector_value.cpp:174,217,235-333 (eq/bitwise/shr extend
  by OWN sign); fixed_value.h:270-271; type_propagation.cpp (rules). Debug/validation (drop or
  width-only): dfg_eval.cpp:26,186; dfg.h:1137; dfg.cpp:16-50,152-156; static_analysis.cpp:124,
  141,549,564; cse.cpp:59. Move to Module type: sim/runtime_metadata.cpp:28 (prefers node type
  over AggregateLeafBinding::leaf_type). Sign-dependent ops today: ADD/SUB/MUL (bothSigned),
  LT/LE/GT/GE, EQ/NE/bitwise (own-sign extension), SHR/ASR, MUX arm resize, CONST payload,
  every result resize. Internal DFG nodes have no back-pointer to Module types (only
  INPUT/OUTPUT/flop leaves via bindings). DECISION (USER 2026-11-16): DFG values carry no sign —
  raw bit patterns (FixedValue/BitVectorValue sign removed for DFG values); only op variants
  carry sign (signed compare, sign-extend SLICE, ASR). ConstantValue (elaboration) keeps sign.
  Check before T3c: any DPI port-boundary use of FixedValue's Signed must read the Module port
  type (ABI tables' is_signed), not the node.
- T1: DONE 4261f1a (dfg_diff 164/164 identical, 311/311). Original brief:
  T1 [REFACTOR, check-only]: `dfgResultType(op, operand types, payload)` in mateir; dev-build
  checker after every pass LOGS disagreements with current node types. No builder or
  elaboration change.
- T1 disagreement map (2026-11-16; build/t1/type_check_summary.txt): 526 nodes first-disagree
  (elaboration 324, dfg_inline 108, type_propagation 49, constant_fold 31, vectorize 10, ...).
  Top patterns: SLICE rule inherits source sign vs node unsigned (elaboration correct);
  SIGNAL driver sign ≠ declared sign (implicit extension needed); SUB-signed rule vs unsigned;
  ADD narrower than rule 32→8 (unsized literal; context sizing); EQ integer vs enum rejected
  (ibex csr_num_e); SLICE integer→Enum (enum element peel); CONCAT typed signed; MUL/ADD wider
  than rule (backward pass). 87,668 extra records are packed-dim spelling only ([31:0] vs [32]).
- T2 design (Opus analyst 2026-11-16): ExprValue.type from an elaboration-side IEEE
  self-determined table (Table 11-21, §11.8.1); differs from dfgResultType only in SUB sign,
  size-cast sign (§6.24.1: N'(x) keeps sign; mate makes it unsigned, constant_eval.cpp:770) and
  '0/'1 (keep as-is until T3a). Option (a): leave node->type alone until T3c; every elaboration
  reader switches to ExprValue.type. Hazards when stamping is removed: partial target
  `z[8:0] = a+b` loses carry (ADD stays 8); materializePartialTarget (elaboration.cpp:651-662)
  concatenates narrower parts unpadded (pre-existing misplacement, likely the 4c2 `des[2]` report).
  → T2.4 lands with a minimal T3a piece: coerce widens ADD/SUB/MUL chains to target width and
  explicitly extends others (CONCAT(0,x) / repeated-MSB SLICE) when IEEE width < target.
  T2.3: DONE 35366fa (317/317; dfg_diff 168 IDENTICAL, 5 DIFF all SIGNAL→SLICE; fuzz 0
  transitions; perf 22.6 s). Widening N'(x) still builds placeholderSignal (expr_build.cpp ~1343)
  → remove in T2.4 with the explicit extension (CONCAT(0,x) / repeated-MSB SLICE).
  NEXT: T2.4, design (Opus analyst 2026-11-17). Do not re-type built nodes; instead add
  one syntax-driven `buildScalarInContext(expr, W, ctx)`. Chain kinds: Add/Sub/Mul,
  unary -/~/+, &|^~^, and scalar non-enum ?:. Leaves are built once at self width, then
  convertScalarWidth to W by the CHAIN sign (§11.8.2). Ops are emitted at W. Shifts stay leaves (T3b).
  Why not in-place: unary + returns its operand node; replaceInputNode rewires every use.
  Today the result resize extends by the DEST node sign (dfg_eval.cpp:197, dpi resizeExpr),
  which is the root of the `int ki = in[33:32]` bug.
  T2.4a: explicit leaf conversion. In coerce, convert a typed narrower node by its own sign
     (expr_build.cpp ~1180-1232 gap). Build a fresh CONST instead of retyping in place (~1166).
     Coerce return to the return-var type for all types (elaboration.cpp ~3428). Replace the
     widening N'(x) placeholder with convertScalarWidth.
  T2.4a: DONE 6902547 (318/318; dfg_diff 6 DIFF explicit extension only; fuzz 0 transitions;
     perf 22.7 s). ExprValue::fill_literal marks '0/'1 (set at UnbasedUnsized, cleared by casts).
     New guard: widening N'(x) of a context-determined operand keeps placeholder (→ T2.4b).
  T2.4b: buildScalarInContext wired into the assignment RHS (elaboration.cpp ~2184/2274),
     buildValueForTargetType, compound `x op= y` (~2939, node-level twin), named/size casts and
     input actuals. Drops both T3a guards. Split buildConditionalExprValue into arms+combine.
  T2.4b: DONE (see git log; 319/319; fuzz restricted 87→89, 0 left PASS; perf 23.1 s; dfg_diff
     127 DIFF = type annotations + extension nodes). Gaps: bare `c ? x : y` into a packed struct
     keeps the old path (`p = c ? a+b : a` fails validate on HEAD too, elaboration.cpp ~2224);
     non-literal constant leaves (params, folded) still leave a dead 32-bit CONST; struct-cast
     guard still uses operandWidthIsContextDetermined (shifts, T3b).
  T2.4c: DONE (see git log; 319/319; fuzz restricted 90/100, 0 left PASS; perf 22.6 s; dfg_diff
     108 DIFF, 96 type-annotation only). scalarValue types fresh untyped nodes; sharedScalarValue for
     nodes owned elsewhere. Residual: merge MUX for subroutine locals takes the first arm's type
     (locals are not resolvable via lookupTargetType); a ctx map of local types would be cleaner.
  T2.4 DONE. NEXT: T3a.
  T3a RE-SCOPED (Opus analyst 2026-11-17). No separate sizing pass: ContextChain is already
  two-phase (collect = self widths + sign, emit at W). Remaining = apply it to every context source:
  T3a.1 self-sized chain roots + shifts. buildScalarExprValue's chain-root kinds go through
     buildScalarInContext at their own chain width (`selfChainType` = collect only), so nested
     chains like `{(a8+b8)+c9}`, `if (x-z)` and index expressions size correctly. SHL/SHR/ASR join
     the chain (left operand in context, count self-determined). Drop the shift part of the
     struct-cast guard (expr_build.cpp ~1636). Optional: bare ?: into a packed struct.
     Probes: `{(a8+b8)+c9}` (0x100), `{(sa4+sb4)+ub8}` (0x10), `z9=a8<<1`, `(a8<<1)+b8`,
     `y8=sa4<<<1` (0xF8), `y8=ua8>>>1` (0x40).
  T3a.1: DONE (see git log; 323/323; fuzz 0 left PASS; perf 22.1 s; dfg_diff 18 DIFF incl.
     ASR→SHR for >>> on unsigned selects). Residual: `(a8+b8) > 9'd255` → T3a.2. Self-determined
     `'1` outside a chain is still 32u (T3a.2). Still uses operandWidthIsContextDetermined for / % **.
  RULE (USER 2026-11-17): no `dfg_diff --all-pass` in routine acceptance (20 min, mostly noise). Use it only for
     behaviour-neutral refactors or on request; otherwise `--tests ibex_core` plus the targeted tests.
  T3a.2: DONE (see git log; 324/324; fuzz 0 left PASS; perf 23.0 s). Residuals: ibex +178 dead
     CONSTs after dfg_inline (likely compare/inside constant leaves rebuilt at W, T3d); unique case
     no-default X arm not checked against Verilator (Verilator asserts); non-flop declaration
     initializer `logic x = e;` rejected (pre-existing).
  DONE (see git log 'scripts: detached server jobs'): remote-flow tooling.
     (1) Job logs go to a server-only dir that is never synced (build/jobs/<name>/), so rsync --delete can't wipe them.
     (2) `remote.sh --job <name> <cmd>` starts a detached job; `remote.sh --wait <name>` blocks over
         one SSH session and prints the summary. No agent polling loops.
     (3) Persistent CCACHE_DIR under /mnt/ssd, mounted by docker-run.sh.
     (4) perf_ibex.sh refuses or waits while other mate-dev containers run or load > ~2.
     (5) Job results record the tree hash (HEAD + diff hash). The reviewer reruns only on a hash
         mismatch and keeps its own targeted probes. Log per-phase durations.
     Update AGENTS.md, skills/verify-change and build_server.md notes, and the agent briefs pattern.
  T3a.2 shared context for compare/inside/case. W = max self width, sign = all signed. Applies to
     relational/eq operands (expr_build.cpp ~2740-2815), inside (~2928), and case selector+items
     (elaboration.cpp ~3118-3381; items as ConstantValue converted to W; a leaf selector may stay
     self-width if never-matching items are dropped and duplicates are checked at W). Wrong today:
     `sa4==ub8` (EQ extends by own sign), `(a8+b8)<c9`, `a8=='1`, `case(ua4) -1:` matches,
     `case(a4) 0:..16:` duplicate error, `case(sa4) 8'hFF:` matches -1, `case(a8+b8) 9'h100:`,
     `sa4 inside {8'hFF}`. Perf: ibex case items are 32s; avoid widening selectors.
  T3a.3 port connections (§23.3.3). Input actual built for port->type (hierarchy_elaboration.cpp
     ~699); output converted to the net type by the port's sign (~769-797). Wrong today:
     `.x9(a8+b8)`, `.x4(a8)`, `.x8(sa4)`, `output signed [3:0]` into `.q(u8)`.
  T3a.3: DONE (see git log; 327/327; fuzz 0 left PASS; perf 22.8 s; ibex ops identical). Positional
     connections unsupported (unchanged). A logic output into an enum net now errors (IEEE, was accepted).
  DECISION (USER 2026-11-17): no density/threshold tuning of case lowering; it was the wrong
     structural conversion. Discarded. Replace with a SPARSE MUX (Step SM, now, before T3a.4).
  Step SM DECISIONS (USER 2026-11-17):
     shape: MUX(sel, {k1,k2,...} → arm, ..., others → arm). One input per distinct value; each
       arm holds a key list.
     `others`/default is OPTIONAL (USER 2026-11-17, revises "mandatory"). Without a default, the keys
       must cover every selector value, i.e. sum of 2^(w - popcount(m)) == 2^w (exact, because keys
       are disjoint). The validator throws a located error otherwise.
     ONE MUX PER TARGET, never per slice interval (USER 2026-11-17). Each arm holds the full target
       value in its branch (a CONCAT of written and retained slices). Cases never produce lanes for vectorize.
     A partly out-of-range dynamic read keeps the in-range bits; out-of-range bits read 0 (IEEE 11.5.1, X→0).
     NQ5 (USER): a comb target whose case leaves bits with no driver in some branch and no earlier
       value in the block raises a located error (unsupported). No per-run MUXes, no self-fill.
     NQ6 (USER): accept unwritten flop bits riding in every arm; measure, narrow later if costly.
     NQ7 (USER): if/else merges keep the current one-MUX-per-bit-interval form.
     C5 (USER): accept per-target arms on wide targets and measure. Commit 2 acceptance includes a
       wide-target probe (e.g. `logic [255:0] r_q; case (a) k: r_q[8k+:8] <= d`). Do lazy arm
       evaluation in codegen only if that probe regresses.
     FINAL REVIEW (USER 2026-11-17): keep the NQ5 error, including cases whose branches all write the same
       non-contiguous slices (HEAD accepted these). NO R3a refinement cap and NO codegen label-enumeration
       threshold. The sim_perf_ab RERUN on HEAD spread > 15% stays (measurement hygiene).
     Key budget: about 2^16 keys per MUX, above that a located error (resource limit). unique0 gets its own
       commit after commit 2. priority with no match is unchanged (retains). Keys are disjoint within an arm too.
     Key lists are disjoint (elaboration resolves first-match priority and casez overlap).
     Keys fit the selector width. A fully covered dense MUX is the same op, with `others` matching nothing.
     KEYS ARE (value, mask) (USER 2026-11-17, revises "exact only"): match iff (sel & mask) == value.
       An exact value is mask = all ones. A mask is just shorthand for a MUX; no ranges.
       Disjoint across arms (masked overlap test: (v1^v2) & m1 & m2 == 0).
     A single case must NEVER lower to a chain of MUXes. Every case, including casez and case (1'b1),
       becomes ONE MUX per target.
     Codegen emits a switch. The checker enforces the invariants (located throw).
  Step SM commit 1: DONE (see git log 'mateir: MUX payload of keyed arms'; 327/327, ibex C++ identical,
     sim 1.00x, perf 23.35 s, dump ibex 292→14 s). DONE.
  Step SM commit 2: DONE (see git log 'one case MUX per target'; 331/331; ibex 182k→10.5k nodes,
     compile 18.4 s, sim 1.12-1.18x; wide reset values). DONE.
  Step SM commit 3: DONE (see git log 'every case lowers to one sparse MUX'; 340/340; ibex keys
     215956→3232; sim 0.99x; compile 17.2 s). Arms equal to the default are dropped at build time (pulled
     forward from commit 6). DONE.
  Step SM commit 4: DONE (unique0; 340/340, sim 1.00x). DONE.
  Step SM commit 5: DONE (sparse dynamic reads; 341/341; sim 1.00x; perf 17.3 s). DONE.
  Step SM commit 6: DONE (canonicalization, denseMux removed; sim 1.01x).
  Step SM: DONE (commit 7 is optional and not needed per measurements). ibex vs pre-SM: nodes after inline
     182k→10.4k, compile ~23→16.8 s, DPI sim ≈1.13-1.18x (commit 2), dump 292→~4 s. NEXT: T3a.4.
     USER 2026-11-17: proceed through all Step SM commits without asking at each step. Still ask on
     design-changing decisions and on unrelated pre-existing bugs.
  Step SM [design → approve → implement]: DFG select form MUX(sel, default, {key(s)/range → arm})
     whose size follows the item count, not 2^bits. Codegen emits a C++ switch. Language-neutral.
     Every case lowering uses it (no table-vs-chain choice), and it replaces the dense 2^N MUX
     built for cases. Touches dfg.h/dfg.cpp, dfg_types, dfg_eval, dpi_codegen, constant_fold, cse,
     vectorize, dce, condition_normalization, dumps, the vector simulator, and elaboration
     case/if lowering. Acceptance: regression, fuzz, ibex compile ≤ 24 s, ibex DPI sim speed
     ≥ HEAD (−10% max), compare_case_context --dump-passes fast.
  Step SM input (from the discarded tuning, 2026-11-17). EQ chains were slower than HEAD's tables even
     with tables kept for selectors of 8 bits or fewer: about 0.92x HEAD sim (full run) and 0.80x (DPI alone).
     The residual is the 12-bit CSR cases (ibex_cs_registers.sv:335 with 145 items, :610 with 75), so a switch must beat
     a priority chain there. HEAD sim speed is noisy (128-162 us/s across rounds); measure HEAD
     and work interleaved in the same job. A timed-out mate under docker left a container running,
     which stalled perf_ibex's load guard and reused stale libs. Kill containers on timeout.
  T3a.3 follow-ups (queued 2026-11-17, in order): (a) DONE; (b) SUPERSEDED by Step SM; (b-old) T3a.2 residual: case lowering chooses the EQ
     chain by density, not just >16 code bits (a 16-bit sparse case built a 65536-arm table MUX);
     (c) USER-approved: the --dump-passes JSON/dot writer is ~30 KB/s (12.4 MB for 457 nodes took
     400 s), probably quadratic. Profile it and make it linear.
  T3a.4 RE-SCOPED (Opus analyst 2026-11-18). A ConstantValue evaluator mirroring mate::ieee: the
     operand-role table (context- vs self-determined) moves into mate::ieee and is shared with
     ContextChain; types come from ieee::self*; op semantics come from BitVectorValue (add udiv/sdiv/
     umod/smod/pow, used by dfg_eval too). Building DFG nodes and folding them is rejected, because
     params resolve before any graph exists and there are no DIV/POW ops.
     T3a.4a evaluator core (self type, then context type): 4'shF+1→0, (4'hF+4'h1)==0→1, -1<4'd1→0,
       -1/2'd2→2147483647, -7%2→-1, 4'(-1)→-1, 128'h1<<100, {4'h1+4'h1,4'h0}→8'h20.
     T3a.4b param typing and overrides: overrides converted to the declared type (type_resolve ~396);
       untyped params typed by value; CLI --params the same.
     T3a.4c genvars 32s, loop vars at their declared type, generate localparams through resolveParameter,
       enum members converted to the base type (one helper replaces 5 copies).
     T3a.4d DFG consumers: DIV/MOD/POW at chain context; case items and casez patterns as BitVectorValue
       plus mask; unsized literals max(32, digits); '1 built with ones(target) (fixes the wide reset fill);
       FlopInfo::initial_values as BitVectorValue.
  T3a.4 DECISIONS (USER 2026-11-18), all as recommended:
     (1) a typed param default is evaluated in assignment context with the declared type;
     (2) unsized literals are max(32, digits) wide;
     (3) an int64 fast path for values of 64 bits or less is OK (internal only, no semantic change);
     (4) enum member values become arbitrary-width ConstantValues (Type model change approved);
     (5) constant indices are self-determined (a[4'hF+4'h1] indexes 0).
     Old bugs: the wide '1 reset fill and casez >32-digit wildcards fold into T3a.4d; `always_comb o=expr;`
     without begin is a small separate fix; generate-scope param lookup becomes its own step later.
     Proceed through T3a.4a-d without asking at each step.
  T3a.4a: DONE (see git log 'constant evaluation follows IEEE sizing'; 343/343; perf 17.3 s; sim 0.99x).
     Pulled forward from 4d: constant / % ** fold at the context width. Side effect for 4d: a case item or
     if-predicate constant wider than 64 bits is now a located error (it used to fall back to the dynamic
     path silently); 4d makes case items BitVectorValue. Note: (4'hF+4'h1)==0 is 0 per IEEE (shared 32-bit
     context), not 1 as first planned. DONE.
  T3a.4b: DONE (overrides converted to the declared type; untyped params take their value's type;
     --params parsed as SV constants; 344/344; perf 17.25 s; sim 1.00x). DONE.
  T3a.4c: DONE (genvars 32s, loop vars typed, enum members BitVectorValue with range errors, loop guard;
     352/352; perf 17.24 s; sim 0.99x). DONE.
  T3a.4d: DONE 3d05ebb (353/353, fuzz clean, perf 17.28 s, sim 1.00x, dfg_diff ibex IDENTICAL; reviewer
     accepted 2026-11-18 after the commit: regression rerun 353/353 as job rv3d05, 4 wide-constant probes PASS). Open: an untyped
     `#(.Q('1))` override should be 1-bit 1 (Verilator); mate gives 32s -1 (hierarchy_elaboration.cpp:205); needs a
     fill marker in ParameterContext (module.h). DECISION (USER 2026-11-18): leave it alone for now (known
     deviation; no module.h change). Param-override errors follow-up: DONE (359/359, fuzz clean, reviewer
     accepted). Overriding a body `parameter` (no #(...) list) is a located error: NOT SUPPORTED (USER 2026-11-18);
     its message still says "localparam". NEXT: T3c.
  T3a.4 (orig, after Step SM; largest, maybe its own step) typed constant evaluation: ConstantValue evaluator on
     ieee rules; overrides converted to the declared type; untyped defaults typed by value;
     DIV/MOD/POW; width cast keeps sign; genvar/generate localparam int. Files: constant_eval.cpp,
     type_resolve.cpp ~296, hierarchy_elaboration.cpp ~206, generate_elaboration.cpp ~181/202/676.
  Out of T3a: struct formals/returns/member access → Step 6. Unary plus on enum guard exists
  because mate rejects enum==integer, which IEEE allows. DECISION (USER 2026-11-17): accept
  enum vs integer compares per IEEE (an enum operand is its base integral type, §6.19.3); lands in T3a.2
  together with removing the unary-plus-on-enum guard. Enum vs a DIFFERENT enum type: keep current behaviour unless IEEE says otherwise. T3b shrinks to the
  conformance matrix; fold it into each T3a sub-step's acceptance. The fuzzer covers none of
  this, so probes and new PASS tests are the evidence.
  T2.4c (orig): remove stamping (expr_build.cpp ~1172-1178) → [BUG] throw. Struct-leaf target
     typing (elaboration.cpp ~1937, ~2236): throw on an untyped or narrower leaf.
  Expected value fixes: narrow RHS into a wider target of a different sign; ?:/&/~/- in a wider
  context; ADD under MUX (`c ? a+b : d` carry); `return a+b` in a wider caller context (IEEE
  drops the carry); partial parts narrower than their slice. Known residual: `z9 = a8 << 1`
  (shift, T3b).
  T2.2: DONE 729886b (317/317; fuzz all 1→46/100 PASS, 11 seeds MATE_REJECT→MISMATCH, all
  pre-existing Step 5 partial-write bugs per review). Guards (→T3a): named cast and input actual
  with a narrower context-determined operand keep the pre-T2 binding; struct formals and struct
  return variables bound flattened; unary plus on enum keeps operand type. Formal binding = Step 6
  formal half (done). Server perf 22.8 s.
  T2.1: DONE 018b7f5 (312/312, DFG identical except new test).
  Sub-steps: T2.1 ieeeSelfType + type every ExprValue (no output change); T2.2 readers →
  ExprValue.type, delete computeKnownWidth/resolveNodeTypeNow ({a,b}[k], x[i+1] work);
  T2.3 retag SLICE replaces cast placeholder SIGNAL; T2.4 remove stamping + minimal context
  step, probe matrix {SIGNAL, partial, struct leaf} × {wider, narrower} × sign × {ADD, MUX, bitwise}.
  DECISION (USER 2026-11-16): drop mate's named-type cast width-equality rule; casts follow
  IEEE §6.24.1 (truncate, or extend by the operand's sign). Lands in T2.2.
- T2 [FIX]: every ExprValue typed; delete computeKnownWidth, MUX-merge copy, cast workaround,
  untyped stamping. List each test changed by losing the stamping (MUX sign, named-cast width).
  `{a,b}[k]` tests become PASS.
- T3a [FIX]: syntax-tree sizing pass (self-determined type, then context type) +
  `coerceToType(expr, target)`, wired to every context source above (absorbs Step 6 formals,
  returns, parameters; case/inside per §12.5).
- T3b [FIX]: emit DFG at final width/sign with explicit extends (USER 2026-11-15: no new ops;
  zero-extend = CONCAT(CONST 0, x), sign-extend = SLICE with repeated MSB index, dfg.h:33
  allows repetition). One commit per operator class: arith/neg; bitwise/not; compare/eq; shifts;
  ?:/MUX; concat/replication. Each with a conformance test matrix vs Verilator: class ×
  {wider, narrower, equal context} × {sign mix} × {assign, port, formal, case, parameter}.
- T3c [FIX]: interpreters strict (dfg_eval, dpi_codegen, FixedValue/BitVectorValue call sites,
  constant_fold rules): equal-width contracts, throw otherwise. Remove the backward pass,
  SUB-signed, SLICE element-peel (SelectPath authors SLICE types). List changed outputs
  (e.g. `(a-b)>>>k`, `(a-b)<c`).
  T3c SCOPED (Opus analyst 2026-11-18). No prerequisite done yet. Acceptance for every sub-step: regression
     all pass, fuzz 0 seeds leave PASS, perf_ibex <= 24.0 s (server), plus the dfg_diff noted.
     T3c.1 [REFACTOR, check-only] T1 checker log mode gains operand contracts: binary operand widths vs each
       other/result; MUX arms and SHL/SHR/ASR lhs vs result; SIGNAL/OUTPUT vs driver; nodes typed by pass 3 /
       backward pass. Files dfg_types.cpp, systemverilog_pipeline.cpp. dfg_diff ibex_core identical. Output: the
       offender map; probe (a-b)>>>k, (a-b)<c, z9=a8-b8 on HEAD.
     T3c.2 [FIX] producers found by T3c.1 emit equal widths and type at build (likely dfg_inline, vectorize.cpp
       67-270, constant_fold 356-365, untyped SLICEs elaboration.cpp 506/645/662); propagateTypes throws on untyped.
     T3c.3 [FIX] remove backward pass (type_propagation.cpp 93-132) and SUB-signed (dfg_types.cpp 172-181).
     T3c.4 [REFACTOR] signed compare ops (elaboration picks by chain sign instead of retagFullWidth,
       expr_build.cpp 1750-1760); ASR always arithmetic (fixed_value.h 228, BitVectorValue::shr). Needs D1.
     T3c.5 [REFACTOR] runtime_metadata.cpp:28 reads Module leaf types for ABI is_signed (needs D3); metadata
       byte-identical.
     T3c.6 [FIX] strict interpreters: dfg_eval / constant_fold throw on unequal widths; dpi_codegen drops
       resized<> (2508-2518, MUX 2580-2673, 2774); FixedValue binary ops static_assert RWidth==Width;
       BitVectorValue keeps extending ops for ConstantValue (D4).
     T3c.7a [REFACTOR] elaboration node-type readers -> ExprValue.type (expr_build.cpp 1451, 1803-1925
       coerceAssignmentExprToWidth 15 callers, expr_types.cpp 162).
     T3c.7b [FIX, output format] node types width-only (needs D2): drop SLICE peel (dfg_types 138-147), width-only
       CONCAT/MUX rules, FixedValue<W,false>, raw CONST payload (dfg.h 227/492), cse key width-only, dumps drop
       "signed" (update tools/dfg_inspect.py). High risk; split if large.
     PROCESS (USER 2026-11-18): sub-steps are edit + diff-only acceptance review + commit; implementer runs only a
       dev build and a few targeted tests. Full gates (regression, fuzz, perf, dfg_diff ibex) run ONCE after T3c.7b,
       then one Opus full review of the whole T3c range. If the final gate fails, bisect over the sub-step commits.
     T3c.1 DONE (log-only checker, --check-dfg-types=log; full gates passed: 359/359, fuzz clean, dfg_diff ibex
       identical, 17.16 s). Offender map docs/scratch/t3c1_offenders.md: untyped SLICE 2569 / MUX 1924 at pass 3 (apb_gpio
       3680), EQ/GE/ADD vs 32-bit unsized index const (elaboration.cpp 2584/2673/2691/2694); backward pass retypes
       nothing; (a-b)>>>k, (a-b)<c, z9=a8-b8 PASS on HEAD.
     T3c.2 DONE (collector 0 offenders / 199 tests, 8 targeted tests PASS; full gates deferred). KNOWN GAP (USER
       2026-11-18: commit as is, fix later): partially-OOB dynamic part-select write with a negative signed base
       (`r[-1 +: 2] = d`) writes nothing; IEEE 11.5.1 wants r[0]. Cause elaboration.cpp ~2759: window constants are
       unsigned vs signed rangeBase, so GE/LT compare unsigned. Fix = type the constants signed when the base is
       signed (already widened need+1). HEAD also wrong (aliases -1 to 7). Fully-OOB and in-range are correct.
     T3c.3 DONE (backward pass + SUB-signed removed; probes, 7 tests, 0 offenders).
     T3c.4 DONE (SLT/SLE/SGT/SGE; ASR by op; 13 tests, probes, dfg_diff ibex identical). Node-sign readers left
       for T3c.7a/7b: elaboration.cpp ~3277 (`>>>=` picks asr/shr from LHS node sign -> use declared type),
       dfg_eval.cpp:71 and constant_fold.cpp:295/305 (bothSigned on ADD/SUB/MUL), dpi_codegen.cpp:2506 compareIsSigned.
     T3c.5 DONE (leaf_type on Module leaf refs; DPI output byte-identical on 6 tests). Remaining internal node-sign
       readers in dpi_codegen: 2248-2249 (CONST MUX arm key), 2297-2306 (checkedType) -> T3c.6/7b.
     T3c.6 DONE (strict interpreters; no producer needed fixing; 15 tests, probes, dfg_diff ibex/apb_gpio identical,
       199 tests compile). Left for 7b: dfg_eval operand() sign relabel check, dpi_codegen final per-node resized<W,S>.
     T3c.7a DONE (dfg_diff 10 tests identical). 7b PREREQS found (must land first in 7b): aggregate leaves read node
       types for sign/enum: elaboration.cpp ~2213 (`leaf->hasType() ? *leaf->type : Type{}`, also a silent fallback ->
       throw), ~2245, ~2580, expr_build.cpp ~889-960 -> give ExprValue.leaves per-leaf IEEE types (parallel leaf_types);
       buildChain leaf ~1451 retag depends on node type (+3 ibex nodes if switched; accept/explain in 7b);
       mux result takes arm 0 node type (elaboration.cpp ~1471; expr_build 334/425/2331 copy node types).
     T3c.7b DONE + T3c DONE (USER 2026-11-18: commit, accept the sim drop). Final gate: regression 360/360, fuzz 0
       seeds leave PASS (15 MISMATCH->PASS), ibex compile 17.45 s, sim full 0.946x / DPI-only 0.8965x vs d6ef63d
       (ACCEPTED; T3d should recover it: likely per-bit codegen of sign-extend SLICEs). Opus full review accepted
       after fixes (?: arm widths, CONST payload truncation, signed CONST into packed struct throws).
       Open: x += e (int x, enum e) rejected though IEEE 6.19.4 allows it (pre-existing policy, same as x = x + e);
       new test lacks whole-struct ?: and both-signed ?: cases; operand checker is log-only until T4.
     T3d DONE (USER: continue). Cause was NOT the extends (op histogram unchanged vs d6ef63d): FixedValue::maskTopWord
       called wordops::maskTopWord (throw edge) and blocked -O1 inlining of fromU64/fromWords. One-line fix in

[Showing lines 1-609 of 1022 (50.0KB limit). Use offset=610 to continue.]
