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
| Type system step 3: packed and unpacked types per `docs/type_system.md` | approved 2026-12-23 as four commits; inventory in `docs/scratch/type_class_inventory.md`. **A**: done, commit `124ca44f`; Codex session `01a2a4d6-06c3-7da1-9eb4-ef4fa77c6f09`; job `type-a-final6`: 848/848, 382 designs with identical DFG and JSON, 465 error outputs identical, 7 with identical C++, fuzz clean, perf 12.88 s in both; Opus accepted (second round). A was: rule functions (`indexedType`, `slicedType`, `fieldType`, `width`) over today's struct, fields private, type questions separated from storage questions; output identical. **B**: done, commit `567b3da5`; Codex session `01a2a89a-eb13-7a51-bca4-5571f5c2e222`, review fixes by the Sonnet `implementer`; jobs `type-b-final2` and `type-b-probes3`: 850/850, 382 DFGs identical, C++ and mateq identical on 7 designs, fuzz clean, perf 12.82 s vs 12.88 s; Opus accepted (second round). JSON format version 3. Two diagnostics changed: oversized unpacked types are an error at their declaration, and an enum with an unpacked base is a located error. Today's sign, `[0:0]` and enum range rules are imitated until C. **C**: done, commit `d003b33b`; Codex session `01a2a979-19fc-7151-8521-0e717f50fcfd`; brief `build/snippets/type_c/brief.md`; jobs `type-c-final` and `type-c-tests-final`: 865/865, DFGs of existing designs identical (debug text of 1-bit flops `[1]` instead of `[0:0]`), C++ differs only in the sign metadata of `int` enum parameters on ibex, fuzz clean, perf 12.82 s vs 12.79 s; Opus rejected once (three regressions, fixed and tested), then accepted. JSON format version 4. Before it, `474fd7c5`: arrays of module instances are an error (they silently built one instance). **D**: done, commit `6aac4828`: one `sameType`, `equivalent` and `checkAssign`. Job `type-d-gate` (full gate, 956 tests, fuzz clean, C++ of 7 designs identical, perf 12.88 s vs 12.86 s), then `type-d-const2` and `type-d-const3` for the last fix: 957/957 with one new test rerun alone, 199 of 200 differing DFGs end with the same structure, `port_select_targets` has one more SLICE. Opus reviews: two rejections and a third one on constants changed in place, all fixed |
| Typed patterns, `?:` and `==` on unpacked arrays, casts to array types | done, commit `25d907c7`; Codex session `01a2abd8-2bc5-73c0-8b44-c3ac0423773e`; brief and follow-ups in `build/snippets/array_patterns/`; job `array-patterns-final4`: 894/894, 470 FAIL outputs and C++ of 7 designs identical, 392 of 394 DFGs identical and two with renumbered nodes only, fuzz clean, perf 12.82 s in both; Opus accepted (fourth review). The "carry lost" case of "Operator findings" is fixed here |
| Operand sizing and `'1` | order approved 2026-12-24: small step after type system step 3 is committed (same files). Findings and scope: "Operator findings" below |
| Spec `docs/operators.md` | after the step above: how operators compute values, shared between constants and hardware. Needs the user's decision on `inside` |
| Blocking assignments in clocked blocks | approved, after the type system: (a) mate keeps rejecting them, with a clear message naming the register and `<=`; (b) `probe/flatten.py` changes `=` to `<=` for the 7 registers of `axi_riscv_lrsc` and for `ddr_rcv_clk_o` in `slink_phys_layer`. Then rerun Cheshire |

Update this table and `HANDOFF.md` after every step.

## Next session: operand sizing and `'1` (written 2026-12-25)

Type system commit D is committed (`6aac4828`); nothing is running and nothing in `src` or `tests` is uncommitted. The brief is `build/snippets/sizing/brief.md` (written 2026-12-25), approved by the user on 2026-12-25 with its three decisions: parameter overrides at the declared width, where `'x` and `'z` are errors, and the change to `param_override_types`. It is two commits: A, one type query with no change in behaviour; B, the fixes. Commit A is running in Codex `implementer`, session `01a2b03a-34b8-7ca2-a9b2-aa8cc44dbb86`; first Opus review rejected it (SIGFPE on `{N{unpacked struct}}`, `$bits`/`$high` accepting illegal operands), fixes in `build/snippets/sizing/followup2_review_a.md`; the second review rejected it again for `$bits`/`$high`. Cause: typing depended on its caller (`in_unevaluated_operand`, `checkSelfDeterminedOperands`). Redesign approved by the user 2026-12-26: typing always checks every operand, the builder has no type rules, both flags go; language legality is typing's, hardware support is the builder's. Follow-up: `build/snippets/sizing/followup3_redesign_a.md`; state before it: `commit_a_before_redesign.patch` there. Items 1 and 2 of B (self-determined `'1` is 1 bit, `f('1)` fills its formal) move into A, because one type per expression cannot keep today's two widths (`followup4_fill_in_a.md`). Approved by the user 2026-12-26: `bits_signal_wildcard_located_fail` becomes the PASS test `bits_signal_wildcard_constant` (`$bits` of a signal is a legal constant, 20.6.2), plus a new FAIL test with `$bits(undecl)`; any other affected test is left failing and brought to the user by name (`followup5_go.md`). 2026-12-26 02:14: Codex hit its usage limit in the middle of the redesign (resets 04:42); partial state in `redesign_a_partial_quota.patch`, resumed at 04:45 and finished: job `sizing-redesign-final-ref`, 969/972. Left failing for the user: `const_function_nonconstant_name_fail` and `packed_array_of_structs_unpacked_concat_fail` (message changes); `const_function_xz_fail` must keep its error, Codex has to fix that. Codex says some builder-side checks remain. Full Opus review (2026-12-26): REJECT, probes in `build/snippets/sizing/review_a3/`. Blocking: (B1) the pattern context type reaches operands at any depth (`patternType_`), so `$bits(f8(a + '{default:e}))` compiles; (B2) typing runs support limits, so legal constant code such as `localparam int K = fq('{2{1}}) + 1;` is now rejected; (B3) constants accept x and z (`constant_eval.cpp:2036`, `:2611`, `hierarchy_elaboration.cpp:167`, `expr_build.cpp:1708`). Rules still duplicated: name/select walk, call argument walk, constant patterns and values, some builder argument checks. Unexplained and old: nested-pattern probe `pat1` mismatches Verilator in both builds. Approved by the user 2026-12-26: this round fixes B1-B3 and merges the two type walks (`followup7_review_a3.md`, done: job `sizing-a3-final-ref` 974/975, only the `cast_member_unknown_fail` message, waiting for the user's approval; Opus re-review 2026-12-26: REJECT, fourth time; reproducers in `build/snippets/sizing/review_a4/`; blocking: generate-local `$bits` resolves to the shadowed module signal, `2 ** f(2)` rejected in hardware, typing still runs support limits, non-constants accepted in the unused constant `?:` arm. State saved in `commit_a_after_round4.patch`. No more rounds without the user's choice: park A and do B's fixes on `6aac4828` (recommended), another round, or a smaller A. User's answer: the design was wrong and fixes go case by case; approved 2026-12-26 to write a design first (no code): one analysis walk producing a typed expression tree that evaluator and builder consume, in `docs/scratch/design_expression_tree.md`, challenged by `skeptic` (skeptic: fix first; revised to a per-expression fact table instead of a tree). APPROVED 2026-12-26, all steps; this replaces the sizing brief's commit A. Worktree `src/` and `tests/` reset to HEAD (rejected work: `build/snippets/sizing/commit_a_after_round4.patch`). Step 0 (generate declaration order) is in Codex, brief `build/snippets/sizing/step0_brief.md` plus `step0_followup1.md` (user approved 2026-12-26: one source-ordered declaration pass for typedefs, localparams and signals, shared by modules and generate blocks; not functions, instance names or the NBA scan's outer-name gap), Codex session `01a2b2f7-d744-7413-91dc-3e3af6c9b320`; 2026-12-26 user chose (`step0_followup2.md`): elaborate each generate block once, and the NBA scan and lowering both read that result; review with Opus (flop classification); nested-selector bug confirmed on 6aac4828; `step0_followup3.md`: names and types declared before the scan, roles assigned after it. Gate `step0-shared-tree-gate` passed; Opus rejected once (elaboration $error runs after the error it guards; duplicate port body declarations accepted; body-before-direction rejected), fixes in `step0_followup4_review.md` (done, gate `step0-review-gate` 967/967). Second review REJECT, one finding: a non-ANSI direction with an explicit type (`output wire y; wire y;`) can be declared again, and `nonansi_duplicate_body_fail` expects line 6 instead of 5 (probes in `build/snippets/sizing/step0/review2/`). User chose: fix it, then commit step 0 (`step0_followup5.md`; Codex quota ran out at 14:45, resume scheduled 15:16). Done: `step0-nonansi-complete-quick` 967/967, probes correct. STEP 0 COMMITTED 2026-12-26. Next: brief for step 1 (`analyze` and the fact table) from `design_expression_tree.md`; also pending, user not asked yet: merge the generate flop scan with the module one (`case`/`for` skipped). Later step: merge the two flop scans (`collectNBAFromStatement` skips `case`/`for`, pre-existing); then Opus review, commit with the design doc, then step 1. A's patch stays parked; the worktree still holds it uncommitted), then commit A; the remaining duplicates (constant patterns and values, builder argument rechecks) become commit A2, before B. The two new messages in `const_function_nonconstant_name_fail` and `packed_array_of_structs_unpacked_concat_fail` are approved. Then a full Opus review, commit, and B by resuming the same session. Probe results: jobs `sizing-facts` and `sizing-facts2`, snippets in `build/snippets/sizing/`; `assign s = '1` into a packed struct already works since D.

**Design direction (from the `?:` discussion with the user, 2026-12-25).** One function returns an expression's type and width without building nodes; every operator uses it, then builds. An operator is recursive over its operands' typed values and never looks at what is inside them. The context gives an operand only a width and a sign. `emitContextChain` (`expr_build.cpp`) already works this way since D.

**Lessons from D.** Three reviews found: a `?:` that guessed its arms' types from all operands, a sign bug hidden behind a target no test crossed, and constants changed in place while other expressions read them. A DFG node that may be shared is never changed: make a new one. Cross arm or operand kind, operator and context in one test instead of adding single examples.

**D, result.** Brief and follow-ups in `build/snippets/type_d/`; Codex session `01a2aef3-c756-7ba1-876a-06171bfa8779` (out of quota until 2026-12-28 02:04), finished by the `implementer`. Measured with pyslang before starting: no violation in the RTL that `chs_top` reaches (3047 instances), 2 outside it (`spi_host_reg_top_intf`, `0526:2414-2415`). `checkAssign` does not apply to explicit casts (6.24.3).

**Old bugs found, not planned yet**

- Legal implicit connections rejected, explicit ones work (found in D's review, older than D): `.*` between equivalent packed structs with other field layouts (internal `[dfg-check]` width error), `.*` from a vector to a struct port (`leaf count mismatch`), `.name` or `.*` from a struct to a vector port (`Cannot find signal`).
- `.P(C ? '1 : '0)` into a 40-bit parameter gives 1 (sizing step, with `f('1)`).
- `{x, y} = d` into enums is accepted without a cast.
- `struct packed signed` is rejected at its declaration.
- `tools/gen_tb.py` crashes on `modport m(input a, b)`: a comma inside one direction group.
- Uninitialized 4-state variables in constant functions read as 0 (`constant_function.cpp:408`); IEEE gives X (13.4.3, Table 6-7). `tests/const_function_zero` expects the 0. Can give a wrong known value: `if (!bits) return 1; else return 2;` takes the wrong branch. From reading only.
- A multi-bit `?:` condition fails with `MUX has 1-bit keys`, even for scalars (`array_patterns/review/ok/r2_cw_sc`; probably the same cause as the `if (x)` item below).
- `logic [31:0] v = pk_t'{...}` is rejected (`array_patterns/review/ok/o_pk_w`, `k6`).
- A wrong override on an interface instance is reported at the parameter declaration, not at the override.
- Arrays of module instances are an error since `474fd7c5`; real support is still to be planned.
- Function inputs that are unpacked arrays, `[0:0]` included since C, struct arrays as function inputs and as task outputs: rejected.
- `$high` of a formal bound to a function result (`type_c/sites/bits_ret_arg_one.sv`: 7 instead of 3).
- `.E(p::B)`, an enum member of a package in a parameter override: `Unknown package constant` (`type_c/review/p6/pk_a`).
- `if (x)` on a multi-bit enum in `always_comb`: `MUX has 1-bit keys for selector width 2` (`type_c/review/p4/e_caseint`, cause not isolated).
- A one-element packed struct array assigned to a single struct is rejected.
- Output ports that are unpacked arrays of structs compile but the DPI build fails (`Unknown built-in array method 'x'`, snippet `type_a_review/v/v_x1.sv`).

**Decisions made in the conversation**

- Widths are `int`, computed when a type is built. A type of 2^31 bits or more is an error at its declaration, even if unused. A 64-bit version was tried and dropped: no real design needs it.
- "Not resolved yet" is `std::optional`. `Type` has no default constructor, so an unset type does not compile.
- `comb_loop_union_fail`, `comb_loop_vector_fail` and `comb_loop_alias_instance_fail` print nodes in the order of their memory addresses (`std::set` of pointers, `module.cpp:918`). The user does not want this changed (said of the first; the other two have the same cause): compare with sorted lines, never bend the code to keep that order.
- Slice numbering stays as before C (user, 2026-12-24): a `[l:r]` slice of a multi-dimensional packed array keeps its numbering, vector part-selects and `+:`/`-:` count from 0. Keeping it everywhere changes selects after a range (`x[7:4][1]`), which mate accepts beyond IEEE's grammar and which match Verilator today.
- A typedef or type parameter of `int`, `byte`, ... with packed dimensions is an error (7.4.1), although Verilator accepts it. Watch for it in the Cheshire rerun.
- An existing test changes only after the user approves it by name.
- Check SystemVerilog questions against `docs/1800-2023.pdf` (main checkout) before asking the user.

**Running the gate**

- Server: `export MATE_REMOTE_HOST=miguel@arch-server` (Tailscale; the IP fails outside the LAN), `MATE_RSYNC=/home/miguel/dev/asic/compiler/build/tools-local/rsync`, `MATE_REMOTE_WS=cheshire-finish-49c9f2ab`. Its login shell is fish: put commands in a script file and run it with `bash`.
- Use `tools/gate/gate.sh` (see "Rules for every step"; usage in its header). Old gate scripts, not in git and not to be reused: `build/snippets/type_c/final_gate.sh` and the scripts it calls; `gate_details.py` and `gate_details2.py` classify the differences. Newer copies: `build/snippets/array_patterns/final_gate4.sh`, compared against `d003b33b`; D needs a reference from `25d907c7` (git archive).
- Never delete or overwrite files in `build/snippets/`. A sync deletes files there that exist only on the server, so create them locally.
- `dfg_diff.py` fails on manifest names with a variant (`ibex_top:coremark`) under `--all-pass`: pass a list without the suffix, as `final_gate.sh` does. Tool bug, not fixed.
- Snippets that catch what the test suite does not: `build/snippets/type_a_review/` (246), `build/snippets/type_c/review/` (224, results in `review_results.tsv`) and `review2/`.

**After sizing:** `docs/operators.md`, then blocking assignments and the Cheshire rerun.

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
- Gate (user, 2026-12-25): `tools/gate/gate.sh`, one script for every step; never copy it or add phases per step. `--ref <rev>` once per commit, on the final tree; after a small fix only `--quick` (build and regression). Review probes run once, in the review: those that find a real bug become regression tests, the rest are not rerun. A re-review reads the fix's diff and runs a few targeted probes, no gate and no matrix.
- No existing expected result may change without the user's approval. New tests follow skills
  `add-testcase` and `testcase-rules`. FAIL tests check file and line.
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

## Operator findings (2026-12-24)

Comparison of the constant and hardware implementations of every operator (two read-only Opus analyses), then 27 snippets against Verilator on a clean build of `1e745dc3`. The snippets are in `build/snippets/opcmp/` (not in git; the key line of each is below).
"Tested" items were run; "read" items come only from reading the code.

Declarations used: `e_t` is `enum logic signed [3:0] {N = -7, P = 1, Z = 0}`; `a_e` and `b_e` are two enums of `logic [1:0]`.

**Silent wrong values, tested**

| Cause | Case | mate / correct | Fixed by |
|---|---|---|---|
| signed enum treated as unsigned (`isSigned()` is false for enums) | `16'(e) < 0` | 0 / 1 | type step 3, commit C |
| | `{c ? e : x}`, `x` signed 8 bits | 13 / 253 | C |
| | `m[i]`, `i` an `int` enum equal to -1, `m [-1:2]` | 0 / `m[-1]` | C |
| | `f(i) < 0`, `f` returns `e_t` | 0 / 1 | C |
| array constant keeps the source's sign (also in `HANDOFF.md`) | `localparam logic [7:0] B [0:1] = A`, `A` signed; `int C = B[0]` | -1 / 255; the spec makes it an error | D |
| operand sized on its own, then extended | `case (x8) ~4'h1:` | item 0E / FE | sizing step |
| | `logic [8:0] q [0:1] = '{a + b, 9'd5}`, `a`, `b` 8 bits | carry lost | done, `25d907c7` |
| `'1` stored as 32 bits | `f('1, a)`, 64-bit formal | upper 32 bits 0 / 1 | sizing step |
| | `$unsigned('1)`, `{4{'1}}`, `^'1`, `a << '1` | 32 bits / 1 bit | sizing step |
| shift count over 64 bits is cut to 64 | `a << 65'h1_0000_0000_0000_0000` | `a` / 0 | sizing step |

**Legal code rejected, tested**

- `assign s = '1` into a 64-bit packed struct: `DFG validate: SLICE reads bit 32 outside source width 32`. Sizing step.
- Assigning a function's `a_e` result to an `a_e`; `a_e == b_e`. Type step 3 (check which commit).
- A packed struct assigned to a different packed struct type. Commit D.
- `(W > 4) ? a[W] : 0` with `W = 4`, and `(W != 0) ? 8 / W : 0` with `W = 0`: hardware builds the arm that is never selected, constants do not. Proposed: skip it in hardware too. Not decided.

**Illegal code accepted, tested:** `a = b` between `a_e` and `b_e`; `localparam a_e K = 1` (both commit D); `a & 'x` compiles with no message, `'x` becomes 0 (sizing step).

**Read, not tested**

- A signed enum constant cast to a wider packed struct is zero-extended. C.
- Constant functions accept `e += 1` on an enum without a cast. D.
- Unpacked arrays with elements of different widths are resized in hardware and rejected in constants (also in `HANDOFF.md`). D.
- Duplicate `case` items are an error in hardware; constants take the first match, as 12.5 says.

**Undecided: `inside` with mixed signs.** For signed `sa8 = -1` and items `-1, 4'd3`, mate uses one sign for all items in both forms and finds no match. Verilator finds no match for `case (sa8) inside` but a match for `sa8 inside {-1, 4'd3}`. Constants in mate compare
item by item (read). `tests/compare_case_context` documents today's hardware behaviour. Check 11.4.13 and 12.5.4, then ask the user.

**Order (user, 2026-12-24)**

1. The enum cases go to type step 3; the snippets become its tests.
2. The sizing step, after type step 3 is committed.
3. `docs/operators.md`, with these cases as required behaviour. Can share one implementation: field, slice, patterns, `==`, casts, concatenation, reductions. Only the rule: `?:`, resizing in assignment. Separate: runtime indices. Two rules for it: enum operands become
   their base type before any operator sees them; `'1` has no width until its context gives it one.

The type step's identical-output gates for commits A and B must keep these wrong values; only C and D may change them.

## Array patterns to support (2026-12-24, done in `25d907c7`)

Legal SystemVerilog that mate rejects. The first draft of type commit A accepted part of it by accident; it was taken out because A must not change output, NOT because it is unwanted. The six cases marked (*) already
matched Verilator in clocked copies. Snippets: `build/snippets/type_a_review/` (not in git); each case becomes a PASS test. `arr_t` is `logic [7:0] [0:1]` (unpacked), `ups_t` an unpacked array of packed structs.

- `y = (arr_t'{a, b})` (*), `y = (ups_t'{...})` (*)
- `$bits(arr_t'{...})` (*), `$high(arr_t'{...})` (*)
- `sub u (.b(c ? p : q))` with a `ups_t` port (*); `'{c ? a : b, u, e}` with array items (*)
- `y = c ? a : '{...}` and `y = c ? a : ups_t'{...}`: still an error in that draft, so they need real work
- `arr_t'{...}` as an operand of `==`, in a concatenation, or as a function argument: legal or not depends on the context; check each against IEEE 10.9, 10.10 and 11.2.2

Where: the three guards in `expr_build.cpp` (`buildConditionalExprValueForTarget`, typed assignment patterns, `buildAggregateLeavesFromScalar`).

## After this plan

The known silent wrong values (`HANDOFF.md`) get their own plan once Cheshire compiles and before merging to `main`.
