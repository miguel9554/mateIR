# Handoff: compile Cheshire with mate

Updated 2026-12-24. Branch `cheshire-finish` (worktree `.claude/worktrees/cheshire-finish`), based on `cheshire-frontend`,
local only, not pushed.

## Goal

Analyze the clock domains of the Cheshire SoC (`../cheshire`) with `mateq`. Mate cannot compile
Cheshire yet, so the current work is closing the SystemVerilog frontend gaps that block it.

## State

**Current work: the type system** (`docs/type_system.md`), done (`124ca44f`, `567b3da5`, `d003b33b`, `6aac4828`). Array patterns done (`25d907c7`). Now the expression redesign (`docs/scratch/design_expression_tree.md`): steps 0 and 1 done, next steps in `docs/scratch/plan.md`. After batch 1 (`d7c088e0`) Cheshire stops at
`flat/0294_axi_riscv_lrsc.sv:1047`, blocking assignments to registers (survey row 5). The rest of this section is older.

Extraction reports 0 errors and elaboration starts. `chs_top` does not compile yet, so there is no MateIR.

Casts to built-in integer types and parenthesized width casts work (`docs/scratch/plan.md`, step 1): regression 770/770, DFG of `ibex_core`
and `func_test` identical, and the config wrapper compiles with its original casts, all 217 values equal to Verilator's
(`build/cfgcheck/cfg3` on the server). Found in the review, for step 2b:

- `$clog2(X)'(x)` and `$bits(x)'(y)` without parentheses are still rejected. Cheshire uses them 7 times: `0546_debug_rom.sv:67`,
  `0547_debug_rom_one_scratch.sv:61`, `0548_dm_csrs.sv:297,556`, `0549_dm_mem.sv:313,314,319`.
- `P.b.a'(x)`, a nested struct constant as a bare width, crashes mate (older bug); `(P.b.a)'(x)` works.
- `pk::W'(x)`, `A[1]'(x)` and `type(x)'(y)` are located errors.
- A loop variable or a constant-function argument is accepted as a cast width; it is not a constant expression.

Parenthesized event controls, struct constants in concatenations and package selectors (`pkg::ARR[i]`) work (`docs/scratch/plan.md`, step 2,
commit `28350c56`): regression 781/781, DFG identical. `@(posedge clk iff en)` used to lose its enable silently and is now an error.
Selecting bits of a whole packed struct works since the indexing redesign (constant index: step 2; runtime index: step 3).
Older gap: a localparam that selects a struct field through a union member of a package constant (`p::N.u.w.tag`) is a located error.

Indexing redesign steps 1-3 are done (step 3: commit `80d1ae08`, 835/835). The full `chs_top` compile on that commit passes the struct-array range
select at `0583:881` and stops at `flat/0582_cheshire_pkg.sv:281:12`, "DIV operation requires constant operands": `get_llc_size(Cfg)`, called in
hardware at `0583:1083`, loses the constancy of its argument when inlined (survey row 2a). `docs/scratch/cheshire/elaboration-survey.md` lists 36 further blockers; the survey ended inside CVA6 `ex_stage` and the I2C block, so
expect more. The user approved indexing redesign steps 1-3 (`docs/scratch/indexing-design.md`) before any other Cheshire construct.

User decisions (2026-12-18):

- Support all five constructs under "Next Cheshire stops": casts first, then sensitivity lists, then struct replication.
  An incomplete combinational sensitivity list is an error, never silently treated as `@*`.
- "Known silent wrong values" get their own plan after Cheshire compiles and before merging to `main`.

## History of the finished steps

Step 3a adds the package constant-function interpreter. The full regression reached 726/727. After restoring the
existing generate-block diagnostic, the build and all 49 targeted function tests passed, including the one prior
failure. The Cheshire probe passed `flat/0179_obi_pkg.sv:106` and stopped at `anonymous struct declarations are not
supported`.

Step 3b implements writes through member and select paths. With `macro_only/stubs.sv` supplying
`tc_clk_delay`, the probe again passes `flat/0179_obi_pkg.sv:106`. Its first error is
`anonymous struct declarations are not supported` at `flat/0312_axi_vga_reg_pkg.sv:17`, the nested
packed struct in `axi_vga_reg2hw_control_reg_t`.

Step 4 adds module and interface constant calls. The full compile in `cheshire-finish-49c9f2ab`
with `tc_clk_delay` stubbed stops with one reported error at
`flat/0312_axi_vga_reg_pkg.sv:17:5: anonymous struct declarations are not supported`
(`build/cheshire-probe/step4-full.log`). `resolveStructFields` previously threw this error
without a location. It now attaches the nested member's location.

The build and full regression passed 743/743 in job `step4-lexical-values-20261218`.
Module and interface constant functions read values from the declaring instance.
`const_function_module` checks shadowing by generate localparams and genvars, including
nested actual arguments and package function calls.
Module headers skip body imports, preserving the original diagnostic in
`body_import_header_leak_fail`. The Step 3a placeholders are covered by the
`const_function_module` and `const_function_interface` PASS tests.

The independent config wrapper is `build/cheshire-probe/step4_config.sv`, with its package list
in `step4-config-sources.txt`. The wrapper uses `DefaultCfg` and copies the two map functions
from `cheshire_soc`. The mate run uses copies of the package inputs in
`step4-config-sandbox/` to avoid picking up unrelated external-module sidecars in `flat/`.
It stops while resolving `clint_reg_pkg::clint__out_t` at
`flat/0331_clint_reg_pkg.sv:69` (`msip[2]`) with
`struct fields cannot be unpacked arrays`. GDB identified the typedef at the unlocated throw.
Verilator 5.046 ran the same wrapper declarations with hexadecimal field displays. Its output is
`step4-config-sandbox/step4-config-fields-values.log` and includes all seven requested constants,
including all 14 elements of `Cva6IdMap`. The mate run produced no IR for the comparison.

Unpacked-array members in unpacked structs (unnamed-types plan, step 2) work: `[N]`, `[hi:lo]`, `[lo:hi]`, `[1]` and
multi-dimensional members, per-element reset, `'{default:}` (also with named items, hardware and constants), `s.m = arr` and
`arr = s.m`, `.o(s.m)`, whole `P.m` of a constant, and the constant bits-to-struct cast. Full regression 759/759, DFG of
`ibex_core` and `func_test` identical to HEAD, `--vcd` on the three new PASS tests passes. Both the config wrapper and the full
Cheshire compile now stop at `0335_cv64a6_imafdchsclic_sv39_wb_config_pkg.sv:100:12` (`bit'(CVA6ConfigRVF)`):
`Only named-type and width casts are supported`. Left as clear, located errors: copies between a `[1]` member and a `logic x[1]` signal (`s.m = x` reports a shape mismatch,
`x = s.m` reports "Array-valued expression used for scalar assignment"), and a member copied to an array declared with the
opposite bounds (`[1:0]` vs `[0:1]`), which reports a shape mismatch. Verilator 5.046 miscompiles a non-zero
`'{b: 4'h7, default: 4'h3}` that reaches array members (gives `m = {3,0}`; IEEE 10.9.2 says `{3,3}`), so `struct_array_defaults`
uses hand-derived literals on the Verilator side (`ifdef VERILATOR`).

Known issue (pre-existing rule, now reaching members): a whole-array copy does not compare element widths; `logic [7:0] m[2]`
= `logic [3:0] x[2]` compiles, while IEEE 7.6 requires equivalent element types.

Step 3 results so far: in a scratch copy (`build/cfgcheck/` on the server) where the `bit'`/`logic'`/`int'`/`shortint'` casts are
rewritten as equivalent casts to typedefs, all 217 values of AxiIn, AxiOut, RegOut, Cva6Cfg, AxiMap, RegMap and Cva6IdMap equal
Verilator's; a control with one wrong value fails as it should.

Next Cheshire stops, found by rewriting each one in the scratch copy (plan: `docs/scratch/plan.md`). Checked against the sources on
2026-12-18: the bit-selected edges and the combinational lists are in modules that `chs_top` does not instantiate
(`clk_mux_glitch_free` only in its testbench; the T-Head dividers are off, `fpu_wrap.sv:539` selects `PULP`):
- casts to built-in types: 117 of them, first at `flat/0335_...config_pkg.sv:100`;
- sensitivity lists: `@(posedge (__clk))` (12 blocks in `flat/0019_credit_counter.sv`), `@(posedge clks_i[i], negedge
  s_reset_synced[i])` (3, `flat/0064_clk_mux_glitch_free.sv`), and bit selects in combinational lists (51, `pa_fdsu_*` and
  `ct_vfdsu_*` files); the last error has no file or line (`elaboration.cpp` ~4999);
- replication of a struct constant in a concatenation assigned to a struct array (`flat/0583_cheshire_soc.sv:644`):
  "Array-valued expression used where scalar expression is required".

On `cheshire-finish`, constant-functions plan step 2 implements early return in hardware inlining for functions and module
tasks. Job `step2-early-final-20261217` passed the 12 targeted probes and the full regression (689/689). The `ibex_core`
DFG remained at 4,179 nodes. The Opus follow-up preserves unassigned-bit diagnostics through return merges.
Job `step2-return-coverage-20261217` passed all eight function and task tests and the full regression (691/691).

| Commit | Contents |
|---|---|
| `1969841` | `mateq` skill: inputs mate needs |
| `09f6837` | All extraction errors in one run, write-state model for procedural blocks, static functions |
| `1375b2e` | `translate_off` pragmas, non-ANSI ports, typedef aliases, `localparam type` |
| `ebb4bd1` | Merge of `main`: canonical VCD and FST replay, `regression.py --vcd`, old tracer removed, unpacked structs |

After the merge: regression 528/528, `regression.py --vcd` 271/271 and the same 29 Cheshire errors.
The paragraph below describes the state before it.

Full regression on the source and tests of `1375b2e`: 506/506 (server workspace
`cheshire-frontend-gaps`, job `finish2`). `09f6837` was not run on its own on top of the DPI
recording commits; its frontend passed 496/496 before them.

Cheshire extraction errors: 1010 → 980 → 295 → 130 → **29** (measured 2026-12-17 with the
`1375b2e` sources and `probe/defs.svh`). Part of the drop from 295 comes from the defines
`SYNTHESIS`, `HPDCACHE_ASSERT_OFF` and `COMMON_CELLS_ASSERTS_OFF`, not from compiler changes.
Mate has never reached elaboration on Cheshire, so expect more errors once these are gone.

## The 29 extraction errors (all resolved)

Interface parameters (11), packed unions (8), elaboration tasks (2), a package import (1), assertions (6) and one `initial`
block (1). The progress table below has the result of each item.

The assertions and the `initial` block have no guard around them in the source. User decisions (2026-12-17):

- **Assertions:** skip concurrent and immediate ones, with one warning per assertion (file and line). No assertion support.
  A branch that contains anything but message or stop tasks is an error.
- **`initial`:** mate keeps rejecting it. `probe/flatten.py` must guard this one out.
- **Undriven struct members** (Known issues): make them an error. Count the affected tests and Cheshire modules first, and
  ask the user only if something breaks.

## Scopes the user approved

- **Interfaces:** header type parameters, body value parameters, modports, defaults. Type-parameter
  overrides can come later.
- **Unions:** packed, untagged, equal width only. Reject the others with a clear message.
- **Elaboration tasks:** `$fatal`, `$error`, `$warning`, `$info` with constant arguments. Fatal and
  error stop compilation; warning and info print and continue.
- **Package imports:** `pkg::name` and `pkg::*`, inside packages and modules.
- No class support: the CVA6 tracer classes are guarded out.

## Progress on `cheshire-finish` (worktree `.claude/worktrees/cheshire-finish`)

Server workspace `cheshire-finish-49c9f2ab`, Cheshire sources in `build/cheshire-probe/`. Baseline there: the same 29 errors.

Unnamed aggregates (Step 1) pass the VGA register package in the full `chs_top` probe with
`flat/tc_clk_delay.sv` supplying the stub. The first error is now
`flat/0331_clint_reg_pkg.sv:69:28: struct fields cannot be unpacked arrays` on `msip[2]`.
See `build/cheshire-probe/unnamed-full.log`. The 11 targeted checks passed in `unnamed-target-2`.
Job `unnamed-accept-final` passed the dev build and all 746 regression cases. The DFGs for
`ibex_core` and `func_test` were identical to HEAD (`87c3a7d0`). The two-stage DPI check
reported the unnamed top-level port at its source location after loading the IR.

The Step 1 review located the DPI error for a port typed by an unnamed default type parameter
and rejected dimensions after enum bodies. The flattened Cheshire scan found no typedef enum
with that form. Unnamed struct and union types with packed dimensions are rejected as subroutine
formals, return types, and type parameter defaults or overrides.
The guard build passed 14/14 targeted checks after correcting the override probe syntax
and 751/751 full regression cases. Both DFGs matched HEAD. The full Cheshire probe stopped
at `flat/0331_clint_reg_pkg.sv:69:28` with no new dimension diagnostics.

### Known silent wrong values

- For a typedef'd packed struct array (`typedef b_t [3:0] ba_t;`), `v[2]` in a function
  or task with `input ba_t v` reads one bit. `elaboration.cpp` substitutes the flattened
  actual type at `boundType = actualValue.type` and flattens struct-array return variables too.
  The same happens when the formal adds the dimensions (`input T [3:0] v`, `T` a struct type parameter or typedef).
  A text scan of the Cheshire sources (2026-12-18) found no hardware function or task that does either.
- A nested `?:` with mixed signedness can extend an inner arm too early when assigned to a struct.
- With `typedef logic signed [7:0] s8; typedef s8 [3:0] sm_t;`, `s[1]` loses its sign.
- A packed array of a signed enum is treated as signed as a whole.
- Found 2026-12-22 in the review of redesign step 1 (older bugs; probes in `build/snippets/rvidx1/`):
  - `localparam p_t [1:0] L = AG;` with `AG` a 4-element pattern constant keeps all 4 elements (`convertConstantToType`, `k05.sv`).
  - Fixed in `89ca2af4`: an async-reset flop without a constant in its reset branch did not hold during reset. It is an invalid construct (user) and a located error. In Cheshire `tc_sram.sv:130` has it (external module in the probe
    setup), `hwpf_stride.sv:155` (HPDcache, not used with `WB`) and `issue_read_operands.sv:1024` (`ZKN` off); `generic_fifo.sv:258` was not checked.
  - With `--infer-top-domains`, `if (clk) b <= 0; else b <= d;` under `@(posedge clk or negedge rst_n)` compiles silently with `clk` as the reset.
  - `localparam int unsigned A[2] = G;` with a signed `G` keeps the sign of the source, so `A[0] > 1` is wrong for negative values (`rvidx2b/l1.sv`).
  - `logic [7:0] r[0:0]` gives a false "Undriven bits [7:1]", and unpacked arrays with different element widths can be assigned (IEEE 7.6 forbids it).

Since redesign step 1 the struct-array formal and return cases above are located errors, not silent.

The saved subroutine patch in `docs/scratch/wip-subroutine-packed-types/` over-rejects `?:` with
assignment-pattern arms.

| Item | Regression | `--vcd` | Cheshire errors |
|---|---|---|---|
| 1. `$bits` operand unevaluated | 531/531 | 273/273 | not rerun (no error of this kind in the 29) |
| 2a. Assertions skipped, `initial` guarded | 541/541 | 274/274 | **22** (22 assertion warnings) |
| 2b. Undriven struct members; `always` segfault | 550/550 | 275/275 | 22 |
| 3. Package imports, position-aware names | 594/594 | not run (merge gate only) | **21** |
| 4. Interfaces: type/body parameters, typedefs, `.name`, `.*` | 616/616 | not run | **10** (8 unions, 2 elaboration tasks) |
| 5. Struct dimension error; packed unions | 650/650 | not run | **2** (elaboration tasks) |
| 5b. Reversed part selects; combinational loop crash | 667/667 | not run | 2 |
| 6. `case inside`; elaboration tasks | 678/678, then 42 targeted tests after the review fix | not run | **0**, elaboration starts |

**State 2026-12-17, night.** Items 1 to 6 are reviewed and committed. Elaboration stops at:

1. `Module 'tc_clk_delay' is declared external, but is not declared in any source file`: `SYNTHESIS` compiles the module out, while
   `probe/sidecars/` still lists it. A setup problem, to fix in `probe/`, not in mate.
2. With a stub for it: `flat/0179_obi_pkg.sv:106:43: Unsupported aggregate package constant expression: InvocationExpression`, a user
   function in a package constant. The user will work on constant functions with another agent: `constant-functions-context.md`.

Left after that: `tools/fuzz/check.py` and `scripts/perf_ibex.sh` once, `--vcd` before merging to main, and the domain analysis.

User decisions added 2026-12-17:

- **Constant evaluation of user functions** (`localparam X = f(Cfg)`, `cheshire_soc.sv:240,241,343,629`) is deferred. It
  will probably block elaboration after the 29 errors. Report what it blocks; do not implement it.
- `package_import_fail` changes to `export imported_pkg::*;`; its current `import` snippet moves to a PASS test.

Package imports are done (`package-imports-design.md`). Interfaces and unions follow `interfaces-unions-design.md`, whose end
has the user's decisions. Order: interfaces; error on a trailing dimension after a packed struct typedef; unions;
`case ... inside`; elaboration tasks; then the elaboration errors.

**Constant functions: done 2026-12-18** (`2dd79a15`..`de2e91c1`, full regression 743/743). Decisions (user):
a separate interpreter over `ConstantValue` (`constant_function.cpp`), expressions through the existing evaluator; it runs only
where a constant is required, hardware calls stay inlined; uninitialized locals and results are 0 in the interpreter (the inliner
still rejects unassigned reads); recursion allowed, each call starts fresh (static functions too); out-of-range reads and writes
are errors. `docs/scratch/plan.md` (git-ignored) has the full design.

**Constant functions (2026-12-17):** scope, design and steps are agreed and written in `docs/scratch/plan.md`, which also holds
the step status. This supersedes the earlier "deferred" decision above.

## Elaboration tasks: design notes (implemented in `2208952e`)

- Allow `ElabSystemTask` in `extractor.cpp` and push it into `UnresolvedModule::generateBlocks`.
- Handle it only in `resolveGenerateMemberInPlace`, so it fires only for selected generate branches
  and instantiated modules.
- The CVA6 `$error` string uses backslash-newline, which `constant_eval.cpp` does not handle.
- Both Cheshire uses look unreachable from `chs_top` in the default configuration, so they should not
  fire.

## Known issues

- Replay comparator rule C7 (src/replay/compare.cpp, src/replay/replay.md) is a workaround: oracle-only `unnamedblk<digits>` scopes and `<subroutine>__Vstatic__<var>` variables are excluded. The goal is for MateIR to keep procedural block / static subroutine scopes in the hierarchy with their internal signals living there, so that they are recorded and compared, and C7 can be removed.
- Fixed on main (merged): a plain `typedef struct { ... }` used to be recorded as packed
  (`is_packed: true`), because `!syntax.packed.isMissing()` is true for an absent keyword (slang gives
  an empty token). `buildStructType` now tests for the keyword (`packed.kind == TokenKind::PackedKeyword`) and every
  struct type goes through it, including file-scope typedef aliases. Type localparams still reject
  unpacked structs ("Unpacked structs in type localparams are not supported").
- `$bits` (fixed on `cheshire-finish`): the operand is unevaluated, so it is no read, and a call in it is not inlined and
  writes nothing. Consequence: errors in the body of a function called only inside `$bits` are not reported, as for a
  function that is never called.
- Skipped assertions: assignments, `++`/`--` and system calls that write an argument (`$cast`, ...) inside one are errors. A
  call of a user function that writes an output argument or a module variable is NOT detected: the write is dropped with
  only the skip warning. `expect` is an error. `tests/check_assertion_warnings.py` checks the exact warnings.
- `if (c) assert (x); else s;`: the else binds to the `if` (LRM, slang, mate); Verilator binds it to the assertion.
- `always` without timing control: segfault fixed, normal error now.
- Older limits found while reviewing imports, all explicit errors: ordered parameter overrides on module instances; a body
  `parameter` of a non-ANSI module cannot be overridden; a non-ANSI output redeclared as `wire`, or as a combinational `reg`
  ("duplicate named-value node"); `$unit` functions.
- Interface limits, all explicit errors, not needed by Cheshire as far as known: `.clk` or `.*` on an interface INSTANCE, array
  element connections (`.b(a[i])`), interface instances in generate blocks, nonblocking writes to interface port members, and
  `a.K` in dimensions, localparams, generate conditions or instance parameters of the module that instantiates interface `a`.
- Older bugs found while reviewing unions, NOT fixed (none came from Cheshire so far):
  - Segfault on `s.e.name()` / `s.e.next()` of an enum struct member.
  - Errors on legal code: `'0` assigned to a packed struct wider than 32 bits; a struct output port connected to a struct or union
    member; bit/part select reads on a packed struct; patterns assigned to a nested struct member; `union soft`.
- Bit-disjoint feedback through one vector (`assign o[15:8] = f(o[7:0])`, or members of one union) is legal, but mate reports a
  combinational loop, because the DFG has one node per vector. Supporting it needs bit ranges in the DFG (signals, flops, loop check,
  domain propagation). Ask the user if Cheshire needs it. The old crash on it is fixed.
- A selected generate branch that is a bare `always_ff` (`if (P) always_ff ... q <= d;`, or a `case` item) without `begin`/`end` is
  rejected: "q NOT a flop and assigned on seq. block". Legal code, older than this branch, not fixed. With `begin`/`end` it works.
- `%m` in elaboration tasks uses mate's instance path: unnamed loops print `genblk[1]`, not the standard's `genblk1[1]`, and unnamed
  `if`/`case` blocks are left out.
- Enum base ranges must be `[N-1:0]` (explicit error): the enum type keeps only the width.
- `localparam A = B` with `B` declared `[0:7]`: mate keeps the range, Verilator uses `[7:0]`, which is right (6.20.2). Probably fixed by `2dd79a15f`; not tested.
- Verilator resolves some names declared or imported after their use differently from the standard (it takes the later one), so
  a DPI comparison does not catch mate doing the same. Those cases are FAIL tests.
- Legal code mate rejects, found while reviewing `$bits` (not fixed): `v ? u : v` with a multi-bit condition (DFG validate
  error, 1-bit MUX keys), default subroutine arguments, output actuals that are not a simple identifier.
- Struct members that are never driven are errors, read or not, like plain signals (`passes/undriven_struct_members.cpp`).
  Gaps, all older and never a silent value: in an unnamed `if` generate an unread one is not reported and a read one gives
  the `DFG validateStrict` message without a location; output-port members also give that message. Count on Cheshire: 119 of
  691 modules compile standalone and none breaks, but none of them has an internal struct signal, so recount when `chs_top`
  elaborates (script idea: each module as `--top` with the packages it needs; default parameters).
- `tools/gen_tb.py` makes top-level ports with a `$unit` typedef 1 bit wide. Keep test top ports
  explicit.

## Rerunning the Cheshire compile

Mate takes no include paths or file lists, so a script expands the includes of each source into
numbered files. `probe/` holds what is needed:

- `flatten.py <work dir> <flist>`: writes `<work dir>/flat/` and `flat.txt`. Make the flist in the
  `../cheshire` checkout with `bender script flist-plus -t rtl -t cva6 -t cv64a6_imafdchsclic_sv39_wb`.
  Bender is not installed on the laptop; the local Docker image `cheshire-mate:local` has it.
- `sources.txt`: the flattened files to compile. `stream_intf.sv`,
  `axi_stream_intf.sv` and `pad_functional.sv` are left out.
- `chs_top.sv`: wrapper with `cheshire_pkg::DefaultCfg`. `defs.svh`: the defines.
- `sidecars/`: external-module files for memories and clock cells. Copy them into `flat/`.
- `run.sh <mate> <defs> wrapped`: run it from the work directory.

The flattened sources are already on the build server, in workspace `cheshire-frontend-gaps` under
`build/codex-cheshire-probe/`. The defines file is called `defs_cva6_synth.svh` there. After building
mate in that workspace:

```bash
export MATE_REMOTE_WS=cheshire-frontend-gaps
scripts/remote.sh --no-sync scripts/docker-run.sh bash -c \
  'cd build/codex-cheshire-probe && bash run.sh ../dev/mate defs_cva6_synth.svh wrapped > out.log 2>&1; tail -1 out.log'
```

The run uses `--infer-top-domains` and `--infer-synchronizers`. With the second flag `mateq crossings`
cannot reveal an unsynchronized crossing, and the clock gates are external, so the final domain
analysis needs reviewed sidecars.

## Working rules

- Builds, regressions and probes run only on the build server, through `scripts/remote.sh`.
- Tests (user, 2026-12-17; replaces "both regressions before every commit"): plain `tests/regression.py` once before
  committing a change of at least mid size, not for small ones. `--vcd` only as the gate for merging to main.
- Do not push. Do not add a co-author line to commits.
- The other untracked files in the checkout are unrelated to this task.

## Next steps

1. The remaining survey rows in batches agreed with the user, starting with 2a and 2b. Rerun the Cheshire compile after each batch and record the next stop here.
2. Deal with the elaboration errors that appear. Anything outside the approved scopes goes to the user.
3. Once `chs_top` compiles: a separate plan for the known silent wrong values, then `regression.py --vcd` and the merge (ask first).
4. The clock-domain analysis, with reviewed sidecars.
