# Plan: constant functions

Written 2026-12-17. Branch `cheshire-finish` (worktree `.claude/worktrees/cheshire-finish`), local only: never push, no
co-author lines. Background: `docs/scratch/cheshire/constant-functions-context.md`, `docs/scratch/cheshire/HANDOFF.md`, IEEE 1800-2023 13.4.3.

## Status

| Step | State |
|---|---|
| 1. Evaluator: conversion to the declared type, aggregate expressions | done (2dd79a15, c2278e88); full regression 685/685 |
| 2. Inliner: early `return` | done (494f131e); full regression 691/691 |
| 3. Interpreter for package functions | 3a done (7942b1d7; full regression 729/729); 3b done (738/738 in `step3b-lvalue-paths-final-20261218`; Cheshire stops at `flat/0312_axi_vga_reg_pkg.sv:17`) |
| 4. Module and interface functions; Cheshire rerun | done; full regression 743/743 after the declaring-instance value fix in `step4-lexical-values-20261218`; Cheshire first stop at `flat/0312_axi_vga_reg_pkg.sv:17:5`, independent config wrapper blocked at `flat/0331_clint_reg_pkg.sv:69` |

Update this table and `HANDOFF.md` after every step.

## Goal

User functions called where a constant is required (package constants, localparams, parameter defaults and overrides, type
dimensions, generate conditions, enum values) are evaluated at elaboration. First Cheshire stop:
`flat/0179_obi_pkg.sv:106:43: Unsupported aggregate package constant expression: InvocationExpression`.

## Design (agreed with the user 2026-12-17)

A statement interpreter over `ConstantValue`, separate from the inliner (`inlineSubroutineCall`, `elaboration.cpp`).

- **Expressions are not reimplemented.** The interpreter runs statements, keeps a frame of locals and writes lvalues. Every
  expression goes through the existing `ConstEvaluator` / `evaluateConstantValue` (`constant_eval.cpp`), whose operators sit
  on `BitVectorValue` (`src/util/bit_vector_value.h`). Locals are found through `ConstScope` (`elaboration_internal.h:46`),
  which every evaluator call already receives: add a frame pointer to it. Locals are keyed by `SymbolId`, not by bare name
  (`ctx.values` is keyed by name; shadowing in inner blocks would break).
- **One conversion function** turns a value into a declared type (IEEE 10.7 / 10.8: truncate, or extend by the SOURCE
  signedness; aggregates need an assignment-compatible type). Every assignment, argument, return and constant declaration uses it.
  Compound assignments evaluate `a op b`, then convert; `++`/`--` are `+ 1`/`- 1`.
- **Only where a constant is required.** Calls in hardware code stay inlined. The probe sites that catch `NotConstant` and take
  the dynamic path (`select_path.cpp:20`, `elaboration.cpp` ~1642, ~3966) must not start running the interpreter.
- **Errors are hard.** Anything unsupported or illegal inside a body is a `CompilerError` with file:line plus a note per call
  frame ("in call to f at file:line"), never `NotConstant`, so it can never fall back to the inliner. `main.cpp` prints the notes.
- **Uninitialized locals are 0** (user decision 2026-12-17, replaces "unassigned reads are errors"): a local without an
  initializer, and the function result, start as all-zero of their type. Exact IEEE for 2-state types (6.8); for 4-state types
  IEEE gives X, mate gives 0 (as Verilator does). No per-bit assignment tracking. This applies to the constant interpreter only;
  the inliner keeps rejecting reads of unassigned variables.
- **Names** resolve in the function's declaring scope, limited to its declaration position (`packageFunctionScope`). Calls to a
  function declared later in the same scope are allowed (the IEEE 13.4.3 example does it). A parameter the body uses must
  already be evaluated when the call is evaluated; otherwise an error.
- **13.4.3 rules enforced as errors:** output/inout/ref formals, hierarchical references, identifiers that are not parameters,
  functions or locals, calls to non-constant functions, a constant function declared inside a generate block, a function
  call inside the body in a context that requires a constant expression.
- **System tasks:** ignored, except `$fatal`, `$error`, `$warning`, `$info`, which act when reached, with the same
  behavior and messages as module-level elaboration tasks (`resolveElabSystemTask`, `generate_elaboration.cpp:675`).
- **Each call starts fresh** (13.4.3: no effect "among multiple invocations"), static functions included.
- **Limits:** a step limit per top-level constant (2^24 statements, the inliner's loop limit) and a call-depth limit (256);
  exceeding either is an error naming the function.

## Scope (agreed)

Supported: `if`, `case`/`casez`/`casex`/`case inside` (all `unique`/`priority` forms), `for`, `while`, `do ... while`,
`repeat`, `return`, `break`, `continue`, blocks, `=` and compound assignments, `++`/`--` as statements and in `for` steps,
locals with and without initializers, assignment to the function name, writes to members, elements, bit-selects and part-selects,
nested dynamic indices (`ret[IdMap[i][0]] = ...`), assignment patterns, nested calls, recursion.

Explicit errors: `foreach`, default and named arguments, `real`, `string` variables, static locals with initializers, out-of-range
index reads AND writes, `x`/`z` values.

## Rules for every step

- Implementation: Codex `implementer` (compiler semantics: not `implementer_light`). Review: `reviewer` with `model: opus`.
- Builds and tests only on the build server via `scripts/remote.sh`, one `--job` and one `--wait`, never polling; workspace
  `cheshire-finish-49c9f2ab`; `export MATE_RSYNC=/home/miguel/dev/asic/compiler/build/tools-local/rsync`; touch edited sources
  inside the job; `/usr/local/bin/wake-server` if unreachable.
- Each step: PASS and FAIL tests (skills `add-testcase`, `testcase-rules`), plain `tests/regression.py` before the commit.
  `--vcd` only as the gate for merging to main. Never change an expected result or `tests/dpi_replay_exceptions.cfg` without
  asking the user (the one approved change is in step 3).
- **Checking constants:** Verilator deviates from IEEE in places, so the DPI comparison is not enough. PASS tests check each constant
  against a value derived by hand from the standard, with a generate-level `if (K != <literal>) $fatal(1, ...);`, and also drive
  it to an output for the DPI comparison. Where a function is legal in hardware code too, the same test also calls it with
  runtime inputs (inlined), so the two paths are compared.
- A new `.cpp` must be added to `SYSTEMVERILOG_FRONTEND_SOURCES` (`CMakeLists.txt:117`).
- Out of scope: lazy package evaluation, constant-evaluating calls in hardware code, the other known issues in `HANDOFF.md`.

## Step 1: evaluator, conversion and aggregate expressions

Prerequisite for the interpreter, and fixes plain localparams. Files: `constant_eval.cpp`, `type_resolve.cpp`,
`hierarchy_elaboration.cpp`. Two commits (1a, 1b), each with an Opus review; regression once at the end of 1b.

**1a: conversion to the declared type.** Add the conversion function (Design). Today `evaluateConstantValue` returns the stored
value as is (`constant_eval.cpp` ~1744, `return *resolved.value();`): `localparam int Y = 300; localparam logic [7:0] X = Y;` gives
`X = 300`, `$bits(X) = 32` (verified with `build/dev/mate` of 2026-12-14). Every constant declaration (package constant,
parameter default, override, localparam, struct member in a pattern) converts its value. Also fixes `'{N: K}` with `K` an `int` and
`N` an `int unsigned` member ("element type does not match").
Tests: PASS for truncation, signed and unsigned extension, enum targets, struct members in named and positional patterns; FAIL
for an aggregate of another type.

**1b: aggregate expressions in constants.** Each is an explicit error today:
- member chains on constants (`D.a.N`), and indices into unpacked array constants (`A[1]`, `FP_ENCODINGS[fmt].exp_bits`);
- `?:` with aggregate operands of the same type; `==`/`!=` on aggregates;
- casts to a packed struct type in a struct context; `$unsigned`/`$signed`;
- `.P(C.N)` overrides: `hierarchy_elaboration.cpp` ~157-183 takes `.` for `::` ("Unknown package: C");
- unpacked-array concatenation `localparam int A[5] = {..}` (IEEE 10.10; `slink`, flat `0567:88`).
Tests: PASS for each, FAIL for type mismatches and out-of-range indices.

Acceptance: new tests pass, regression green, the Opus review finds no silent wrong value.

## Step 2: inliner, early `return`

Hardware fix, one commit; `main` probably needs it too. `executeConditionalBranch` (`elaboration.cpp` ~964) catches
`ReturnValue`, writes the result and keeps executing, so the last `return` wins. Verified with `build/dev/mate` (2026-12-14):
`if (1'b1) return 8'h33; return 8'h44;` gives 8'h44; `g = 8'h55; if (x == 1'b1) return 8'h11; return 8'h22;` always gives
8'h22. Required: statements after a `return` that may have executed run only on the paths that did not return (in `if`, `case`
and unrolled `for` bodies, nested), and output arguments and other writes follow the same rule.
Tests: PASS (DPI vs Verilator, runtime inputs) for return in `if`/`else`, `case`, inside a loop, nested, with a prior
assignment to the function name, with an output argument written after a conditional return. Acceptance: tests pass,
regression green, Opus review.

Implementation uses an anonymous per-call return flag in the write-state merges. When a path returns, subsequent statements
and unrolled iterations retain its result and writes. Job `step2-early-final-20261217` passed all 12 probes and all 689
regression tests. Final `ibex_core` DFG size is 4,179 nodes, equal to the baseline.
The existing branch-fallback diagnostic still applies when a module-scope target's first writes are split between a returning
arm and the continuation.
The Opus follow-up preserves unassigned-bit diagnostics through return merges. Job `step2-return-coverage-20261217`
passed all eight function and task tests and the full regression (691/691).

## Step 3: interpreter for package functions

New `constant_function.{h,cpp}` under `src/frontends/systemverilog/elaboration/`, following the Design above. Hook
`InvocationExpression` in `ConstEvaluator` (self type = the declared return type only; `selfType()` must never run a body) and in
`evaluateConstantValue` (aggregate results). Extract formal parsing, argument matching, `lookupSubroutine`/`declScopeOf` and
`subroutineIsStatic` from the inliner and share them, without changing the inliner's behavior. Package functions only: a module or
interface function in a constant context stays an explicit error until step 4. Two commits, each with an Opus review:
3a statements, locals, frames, conversion, errors with call notes; 3b lvalue paths (members, elements, bits, part-selects,
nested dynamic indices).

Approved test change: `iface_instantiated_function_param_fail` becomes a PASS test (`W = 4`), renamed
`iface_instantiated_function_param`. Tests: one PASS per supported construct, including reduced copies of the Cheshire shapes
(`obi_default_cfg`: struct argument, result through the function name; `gen_axi_in`/`gen_reg_out`: initialized locals, `i++`,
dynamic `ret.map[r] = '{...}` and `ret.apb_mask[i] = 1'b1`; `ceil_div`: function name as the loop variable;
`get_conv_lane_formats`: bitwise build of an uninitialized local; `gen_cva6_id_map`: `case` with returns of nested and replicated
patterns; `get_first_enabled_multi`: return inside a loop), forward calls, recursion. One FAIL per error in Design and Scope, each
checking file:line and the call note.

Acceptance: tests pass, regression green, the Cheshire run gets past `0179_obi_pkg.sv:106` (record the next stop).

## Step 4: module and interface functions; Cheshire

Module functions are declared at `elaboration.cpp` ~5666, after header parameters, body localparams (~5464) and the generate
pre-scan (~5473). Declare module and interface functions before any of their parameters are evaluated, so that
`gen_axi_map`, `gen_reg_map` (`cheshire_soc`), `map_slv_ids` (`axi_id_serialize`) and `max_size`/`max_width` (iDMA, static)
work: bodies read module parameters and localparams, and return types depend on them (`addr_rule_t [AxiOut.num_rules-1:0]`).
Evaluation happens per instance, with the instance's parameter values. Tests: PASS for those shapes, including a parameter
override that changes the result and a module function called before its declaration; FAIL for a body reading a localparam
declared after the call.

Then rerun Cheshire (HANDOFF.md, "Rerunning the Cheshire compile"; the `tc_clk_delay` stub in `probe/sidecars/` is still
needed). Check the computed configs against Verilator: a wrapper prints `AxiIn`, `AxiOut`, `AxiMap`, `RegOut`, `RegMap` and
`Cva6Cfg` of the `cheshire_soc` instance with `%p`; compare them with the localparam values in mate's IR
(`mateq`, or the `localparams` of the module in the IR JSON). Every difference is resolved against the standard before
continuing. Record the error count and kinds in `HANDOFF.md`. Constructs outside the approved scopes: stop and ask the user.
