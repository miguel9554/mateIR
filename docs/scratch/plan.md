# Plan: casts, parenthesized clocks and struct constants for Cheshire

Written 2026-12-18. Branch `cheshire-finish` (worktree `.claude/worktrees/cheshire-finish`), local only: never push, no
co-author lines. Previous plan (complete): `docs/scratch/plan_unnamed_types.md`. Background: `docs/scratch/cheshire/HANDOFF.md`.

## Status

| Step | State |
|---|---|
| 1. Casts to built-in types | done; job `c3`: regression 770/770, DFG identical, 217/217 config values with the original casts; Opus review accepted. Follow-up: step 2b |
| 2. Event controls and struct constants | done, commit `28350c56`; job `step2-second-review-acceptance`: regression 781/781, DFG identical; Opus review accepted (third round). Codex session `01a28a94-3d77-7b91-b28e-de758453ed15`. Selects on whole packed structs are located errors (signals everywhere, constants in procedural code) until redesign step 2 |
| 2b. Function-call and member cast widths | done, commit `dc88a2d1`; Codex session `01a29e79-8959-7950-b526-e08f79aca133`, job `step2b-cast-width-scope-acceptance`: 789/790 with only a wrong expectation in the new test, corrected and rerun alone; DFG identical; Opus review accepted (second round). Known gap: a struct-pattern key with the same name as a loop variable or formal is wrongly rejected in these forms (`pf(pk::in_t'{a:5})'(s)` inside `for (int a…)`, `constant_eval.cpp:823`); located error, parentheses avoid it. `$bits(sbcs_d.sbasize)'(..)` (`0548:556`) stays an error: survey row 29. Unsupported, found here: `localparam` in function bodies, named and default arguments in constant functions |
| Redesign step 1: one parser | done, commit `7f55f5fa`; Codex session `01a29e8f-e9e8-7cf1-94fb-97c96c00c055`; jobs `indexing-step1-acceptance`, `indexing-step1-dfg-matrix-perf`, `indexing-range-pass-conversion`: 797/797, DFG identical, matrix 547 cells 0 worse 12 better, perf 13.03 s vs 12.90 s; full Opus review accepted (200+ probes). After the review the matrix tool was changed to count error -> MISMATCH as a regression |
| Redesign step 2: static locations | done, commit `7160536e`; Codex session `01a29ec5-1b48-7581-bf77-f5b61da122d7`, middle part by the Sonnet `implementer`; job `indexing-step2-review-accept`: 821/821, matrix 1105 cells 0 worse, perf 12.93 s vs 12.88 s, DFG differences as approved (decision 7); Opus review accepted (second round) |
| Async-reset flops without a reset value are an error | done, commit `89ca2af4`; Codex session `01a29fbf-d1d4-7a02-8319-24bc3484ff91`; job `async-reset-final` 830/830; Opus review accepted. Known gap (message only): for slices the error prints flattened offsets, so the bits are wrong for `[11:4]` or `[0:7]` vectors (`flop_resolve.cpp:113`) |
| Redesign step 3: runtime indices | done, commit `80d1ae08`; Codex session `01a2a017-96eb-7f40-b228-ce48b1d4fb76`; job `indexing-step3-commit2`: 835/835, DFG identical, matrix 0 regressed 140 improved, fuzz 100/100 in both configurations, perf 12.93 s vs 12.87 s, mem1024 5.9 s, b1mem 8.7 s, big1 111.2 s; Opus full review and short re-review (partly out-of-range slices, converted tests; 400 random modules) accepted. User-approved rule: a runtime slice of an unpacked array that is partly out of range accesses its in-range elements, reads give X for the rest; IEEE 7.4.5/7.4.6 does not specify it. Known gaps, deferred: `v[f(0)]` with a constant function counts as runtime for overlap checks (located error); `v[i][j] <= bit` on a packed 128x128 takes 40 s; `[0:0]` and `[1]` unpacked arrays are treated as packed, so a one-element slice cannot be copied to or from one (old); `?:` on unpacked arrays of plain vectors is unsupported (error, old); `Flop must have single driver` has no file and line (old) |
| 3. Cheshire rerun | rerun 2026-12-23 on `80d1ae08` (job `chs-redesign-step3`, script `build/snippets/chs-step3.sh`, log `build/cheshire-probe/redesign-step3-full.log`): the range select at `0583:881` passes; next stop `flat/0582_cheshire_pkg.sv:281:12`, "DIV operation requires constant operands", from `get_llc_size(Cfg)` called in hardware at `0583:1083`. It is survey row 2a: the inliner drops the constancy of actual arguments. Survey: `docs/scratch/cheshire/elaboration-survey.md` (36 rows, ends inside CVA6 `ex_stage`; serial link is a design change). Next: batch 1 |
| Cheshire batch 1: survey rows 2a, 2b, 2c, 3, 4, 6, with type system step 1 (real ranges for predefined types) | done, commit `d7c088e0`; Codex session `01a2a3c5-80a8-71f1-9715-a927753120d6`; job `chs-int-range-final`: 847/847, DFG identical, fuzz clean, perf 12.90 s vs 12.93 s; Opus accepted (fourth round). Cheshire stops at `0294_axi_riscv_lrsc.sv:1047` (row 5, blocking assignment). Known gaps, located errors: computed results of nested calls, `n *= -3`, partial constant writes and task outputs lose constancy. |
| Type system step 2: DFG nodes store a width instead of a `Type` | done, commit `a1e24ff6`; Codex session `01a2a442-6192-74b0-93bc-291b24345990`; jobs `dfg-width-final`, `dfg-width-dpi`, `dfg-width-newtest`: 847/847 plus the new test, DFG, JSON and generated C++ identical on 7 designs, fuzz clean, perf 12.82 s vs 12.89 s; review accepted. Later, optional: most builders (input, output, signal, unary, binary, concat; slice and mux sometimes) leave the width unset until inference, so it is `std::optional<int>`; and the `Signed` parameter of `FixedValue` is always false for DFG values, so it could go if nothing else uses it |
| Type system step 3: packed and unpacked types per `docs/type_system.md` | approved 2026-12-23 as four commits; inventory in `docs/scratch/type_class_inventory.md`. **A** (in progress): rule functions (`indexedType`, `slicedType`, `fieldType`, `width`) over today's struct, fields private, type questions separated from storage questions; output identical. **B**: `PackedType`/`UnpackedType` behind them, JSON format changes and stores identities; generated C++ and errors identical, with today's sign, `[0:0]` and enum range rules imitated in the builder until C. **C**: new meaning (signs, `Scalar`, slices, enum ranges and arithmetic, `int [3:0] x` error, mateq `width` = `$bits`), plus the latent struct-array sites from the inventory, reproduced first. **D**: one `sameType`, `equivalent` and `checkAssign` instead of 8 matching rules; rejects RTL accepted today, so count the cases in Cheshire first |
| Blocking assignments in clocked blocks | approved, after the type system: (a) mate keeps rejecting them, with a clear message naming the register and `<=`; (b) `probe/flatten.py` changes `=` to `<=` for the 7 registers of `axi_riscv_lrsc` and for `ddr_rcv_clk_o` in `slink_phys_layer`. Then rerun Cheshire |

Update this table and `HANDOFF.md` after every step.

## Scope

The user approved all five constructs on 2026-12-18. The analysis done afterwards found that two are not reachable from `chs_top`:

| Construct | Reachable | Plan |
|---|---|---|
| Built-in casts, `bit'(x)` (117) | yes, current stop | step 1 |
| Parenthesized edges, `@(posedge (__clk))` | yes, through the `FF*` macros (`slink_phys_layer.sv:95`) | step 2 |
| `{(N){pkg::CONST}}` into a packed struct array (`cheshire_soc.sv:604`) | yes | step 2 |
| Bit-selected edges (3) | no: only the testbench instantiates `clk_mux_glitch_free` | deferred |
| Bit selects in combinational lists (51) | no: `fpu_wrap.sv:539` selects `PULP`, not the T-Head dividers | deferred |

Mate interprets event controls at elaboration, so modules that are not instantiated do not matter.

## Decisions (user, 2026-12-18)

1. Bit-selected edges and explicit combinational lists are deferred. They stay errors, with file and line.
2. Parenthesized width casts, `(N)'(x)`, are included in step 1.
3. `time'(x)` is rejected in step 1. Mate's `time` is signed (`type_resolve.cpp:309`), IEEE's is unsigned; the declaration fix goes in
   the later silent-wrong-values plan.

4. (2026-12-22) Indexing redesign steps 1-3 approved with these defaults: a select after a range stays accepted; a constant out-of-range index
   stays an error; `v[i].a = x` claims all of `v`; no mux size limit, but measure the cost. FAIL tests that become legal: the user approves the
   exact list before any is changed.
5. (2026-12-22) Transient errors are allowed during the redesign: a construct may be a located error until the step that supports it, never silently
   wrong. List each one here with the step that ends it.
   - constant `+:`/`-:` on struct arrays; `c ? v[2:1] : w[1:0]`; a one-element range `v[2:2]` used as a single struct; a range constant as a
     parameter override with different numbering: errors before step 1 too, end in step 2;
   - selects on whole packed structs: step 2 (constant index), step 3 (runtime index write);
   - selects on struct-array formals and return variables (silently wrong before): step 4.
6. (2026-12-22) FAIL tests that become legal: the user approves the exact list before they change. Step 1's six were approved and converted.
7. (2026-12-22) DFG gate for redesign step 2: the only allowed difference is chained constant selects collapsing into one slice (fewer SLICE nodes and
   the CONST nodes that fed them, never more). Any other difference is rejected. Later steps compare against the step 2 commit.
8. (2026-12-22) A flop in an async-reset block that the reset branch does not set to a constant (left out, or `b <= b`) is an INVALID construct: no standard-cell
   flop has an async enable. Located error naming the flop and saying that; never modelled as an enable or a hold. Separate commit after redesign step 2, before
   step 3. Cause: `docs/scratch/cheshire/HANDOFF.md`, silent wrong values. Approved: fix the RTL of `cordic` (`x`, `y`, `z`) and `counter_top` (`done`) by adding reset values;
   add FAIL tests (left out, `b <= b`, active-high, a slice of a flop, no reset sibling).
   Behaviour changes in redesign step 2: two drivers in one `assign` list, an array output port with another element width, and an unpacked array override whose
   elements differ in sign are now errors; a narrow port or task output is extended to its packed struct target.
10. (2026-12-23) Registers must use nonblocking assignments; blocking ones are only for combinational values read in the same or another block on the same clock edge. Mate does
   not support them, because that needs tracking the readers. Audit of all 388 clocked blocks in Cheshire: all 11 synthesizable cases are registers.
11. (2026-12-23) Type system: `docs/type_system.md`. Docs convention: specs in `docs/`, plans and notes in `docs/scratch/` (`docs/README.md`).
9. (2026-12-22) Still open, not blocking: serial link clocks; undriven bits, real latches and blocking assignments in `always_ff`; enum arithmetic.

## Rules for every step

- Implementation: Codex `implementer`. Review: `reviewer` with `model: opus`. One commit per step.
- Builds and tests only on the build server through `scripts/remote.sh`, one `--job` and one `--wait`, no polling; workspace
  `cheshire-finish-49c9f2ab`; `export MATE_RSYNC=/home/miguel/dev/asic/compiler/build/tools-local/rsync`; touch edited sources
  inside the job; `/usr/local/bin/wake-server` if unreachable.
- Plain `tests/regression.py` once before each commit; no existing expected result may change. New tests follow skills
  `add-testcase` and `testcase-rules`. FAIL tests check file and line.
- `tools/dfg_diff.py --tests ibex_core,func_test` against the previous commit is identical.
- A failure in an unrelated construct is reported, not fixed.

## Step 1: casts to built-in types

Files: `constant_eval.cpp` (`resolveCastTarget`, the throw at ~913), possibly `expr_build.cpp:2304`, tests.

Do: send the integer keyword types (`bit logic reg byte shortint int integer longint`, with signing) through `resolveType`, so they
share the named-type conversion. Do not add a second conversion. `real'`, `string'` and `time'` are located errors. A parenthesized
target is a constant width expression, with the same positive-width and maximum checks as a literal width.

Semantics (the rule `named_cast_conversion` already tests): the operand is evaluated at max(target width, own width) with its own
sign, then truncated. The result's sign is the target type's. `bit'(2)` is 0.

PASS tests, in constant and hardware contexts: `bit'(2)`, `bit'(3)`; `int'` of signed and unsigned narrow operands; the carry in
`int'(a8 + b8)`; `shortint'` truncation; `logic'(a > b)`; `int'(x) < 0`; a `'1` operand; `$bits(int'(x))`; a package struct
constant, a generate bound and an index. Also `(N)'(x)`, `(P.W)'(x)`, `(A+B)'(x)`.
FAIL tests: `real'(x)`, `string'(x)`, `int'(2.5)`, `time'(x)`, `(0)'(x)`.

Accept: new tests and full regression pass, DFG diff identical, and the config wrapper (`step4_config.sv`) compiles without rewritten
casts with its 217 values equal to Verilator's.

## Step 2: event controls and struct constants

Files: `elaboration.cpp` (~4960-5015, 5053), `expr_build.cpp` (`scalarizeExprValue`, ~2695), tests.

Do:
- strip parentheses around an edge expression, at any depth;
- give every event-control error a file and line, with specific messages for bit-selected edges and lists without edges;
- make `iff` an error: no frontend code reads the clause, so `@(posedge clk iff en)` appears to lose its enable silently. Confirm
  with the FAIL test before the fix;
- in `scalarizeExprValue`, a packed struct that has a scalar and no leaves returns that scalar as an unsigned integer of its width.
  Unpacked structs and arrays stay errors.

PASS tests: parenthesized clock and reset, also through a macro; `{N{pkg::C}}`; `{pkg::A, pkg::B}` with distinct fields into
ascending and descending targets (identical elements cannot expose an order bug); N=1; a different typedef with the same layout.
FAIL tests: `iff`, a bit-selected edge, a mixed edge and level list, a combinational list, a package unpacked-array constant in a
concatenation, a concatenation narrower than its struct-array target.

Accept: new tests and full regression pass, DFG diff identical.

## Step 2b: function-call cast widths

Files: `constant_eval.cpp` (`resolveCastTarget`), tests.

Do: accept a system or user function call as a cast width without parentheses (`$clog2(X)'(x)`, `$bits(x)'(y)`, `f(N)'(x)`), and a struct-constant member (`CVA6Cfg.XLEN'(x)`, `0355:624`, 60-73 uses), through the same
`resolveWidth` as the parenthesized form. Fix the crash on `P.b.a'(x)`, a nested struct constant as a bare width. Cheshire uses the call form
at `0546_debug_rom.sv:67`, `0547_debug_rom_one_scratch.sv:61`, `0548_dm_csrs.sv:297,556` and `0549_dm_mem.sv:313,314,319`.

Not included: accepting a loop variable or constant-function argument as a width (too lenient, goes to the later plan), and `type(x)'(y)`.

Accept: new tests and full regression pass, DFG diff identical.

## Step 3: Cheshire rerun

Full `chs_top` compile with the `tc_clk_delay` stub. Record the next stops in `HANDOFF.md`.

Expected next blocker (inferred, not run): the serial link, on in `DefaultCfg`. `slink.sv:357` connects `ddr_rcv_clk_i[i]` as a
child clock, and `clk_slow` (`slink_phys_layer.sv:78`) is a flop output that clocks other flops. Clock identity is stored by name, with
no bit, and clocks must end at an input port or an external module's output, so supporting either is a design change: go to the user.

## Redesign step 3: runtime indices (done)

Implementer brief; code reference `89ca2af4`. Design: `docs/scratch/indexing-design.md`, the revision first (items 1, 3, 5, 6), then sections 2-3.

Goal: a runtime index works for every type, for reads and writes, through `resolvePlace()`/`segments()` (`select_path.*`). A runtime index means "for each index value, static segments plus a condition". `DynTerm` carries direction and
base (`+:`/`-:`, ascending dimensions); one mux per touched leaf. Delete `selectDynamicElement`, `selectDynamicPackedElement`, `lowerDynamicIndexedPart` and the old walker kept in `resolveWriteSelection`; no parallel path stays.

Becomes legal: `mem[i] = x` on unpacked arrays and struct arrays, `v[i].a = x`, `v[i][3:0] = x`, `x[i][j]`, runtime bit and `+:`/`-:` selects on whole packed structs (read and write), runtime `+:`/`-:` on struct and unpacked arrays, runtime writes to
multi-dimensional packed arrays with `+:` and to members below arrays. Cheshire: survey row 7 (about 50 statements), rows 8 and 10.

Must hold:
- `v[i].a = x` claims all of `v` for driver conflicts (IEEE longest static prefix), through a claim-only operation in write state, though it writes only the `.a` leaves.
- Out of range at run time: a read is X or today's value, a write does nothing. Verilator wraps instead, so it is not the oracle there.
- Latch, read-before-assigned, partial-reset and overlap checks stay right; flops hold unselected elements. An async-reset flop still needs a constant for every element (decision 8).
- Existing designs: the DFG is identical to `89ca2af4` (reads keep today's muxes). Runtime packed writes that work today keep value and DFG.
- What works stays, errors stay unless listed, silent wrong values become right or an error (decision 5). Element signs and struct-array formals and returns are step 4.
- FAIL tests that become legal (likely `struct_array_member_dynamic_write_fail`, `struct_whole_dynamic_select_write_fail`, `union_dynamic_member_write_fail`) stay untouched until the user approves the exact list.

Gates: full regression; `dfg_diff` on `ibex_core`, `ibex_top`, `apb_gpio`, `func_test`; `tools/indexing_matrix.py --baseline <mate of 89ca2af4>` with 0 regressed; `tools/fuzz/check.py`; `scripts/perf_ibex.sh` within 10%; compile time of a 1024-entry memory
written under nested branches, and of the snippets `build/snippets/rvidx2/{b1mem,big1}.sv` (8.5 s and 112 s), reported. Full Opus review. Stop and report if WriteState needs more than the claim-only operation.

Lessons for briefs: say that "errors stay errors" means only what is an error today; Codex stops on contradictions. If Codex is out of quota, switch to the Sonnet `implementer` right away (user, 2026-12-22).
`scripts/ref_build.sh` cannot resolve a synced worktree's git metadata: build the reference from `git archive`.

Step 3 and the Cheshire rerun are done. Next: the other survey rows in batches; the user still has to decide decision 9's items.

## After this plan

The known silent wrong values (`HANDOFF.md`) get their own plan once Cheshire compiles and before merging to `main`.
