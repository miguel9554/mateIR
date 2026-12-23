# Plan: unnamed struct types and unpacked-array struct members

Written 2026-12-18. Branch `cheshire-finish` (worktree `.claude/worktrees/cheshire-finish`), local only: never push, no
co-author lines. Previous plan (constant functions, complete): `docs/scratch/plan_constant_functions.md`. Background: `docs/scratch/cheshire/HANDOFF.md`.

## Status

| Step | State |
|---|---|
| 1. Unnamed struct and union types | done; full regression 751/751, DFG identical; Cheshire first stop now `flat/0331_clint_reg_pkg.sv:69:28` |
| 2. Unpacked-array members in unpacked structs | done; full regression 763/763, DFG identical |
| 3. Cheshire rerun, config comparison, closing checks | done: 217/217 config values match Verilator (casts rewritten in a scratch copy); fuzz 0 transitions; perf 12.89 s vs 12.94 s at the merge base; full-suite `--vcd` left for the merge. Next stops, all out of scope, in `HANDOFF.md` |

Update this table and `HANDOFF.md` after every step.

## Goal

Get past the two constructs that stop Cheshire (`chs_top`):

| Construct | First stop (original under `../cheshire/.bender/git/checkouts/`) | Error today |
|---|---|---|
| Unnamed struct as a member type | `axi_vga-*/src/axi_vga_reg_pkg.sv:17` | `anonymous struct declarations are not supported` |
| Unpacked-array member | `clint-*/src/clint_reg_pkg.sv:69`, `clint__msip__out_t msip[2];` | `struct fields cannot be unpacked arrays` |

What Cheshire uses:
- Unnamed members: packed and unpacked parents, two levels deep, also as arrays (`} msip[2];`, `} scratch[16];`). Parameter-dependent
  widths (`cva6.sv:190`, inside a `localparam type`).
- Variables declared directly with an unnamed type and packed dimensions: `cva6_tlb.sv:60` and `:75` (`} [TLB_ENTRIES-1:0] tags_q, tags_n;`).
- Array members: `[N]` only, `[1]` included. Constant, loop and genvar indices, read and written, per-element reset in `always_ff`,
  struct-typed module ports. The survey found no runtime index, whole-array copy or `'{default: ...}` reaching an array member.
- Not found by the survey: unnamed unions, unnamed enum members. (That survey missed `cva6_tlb.sv`, so "not found" is weak evidence.)

## Design

- **One resolver.** `resolveType` (`type_resolve.cpp:244`, `:249`) resolves unnamed structs and unions; the member loop calls it. The
  duplicate member loop for generate-scope typedefs (`generate_elaboration.cpp:504-545`) is deleted in favor of `resolveStructFields`.
- **Identity.** Types are compared by the `type_identity` string. An unnamed type needs one that is non-empty, the same every time that
  declaration is resolved, and different for different declarations:
  - member: the parent's identity plus the first declarator's name (`pkg::t.enable`). Declarators of one declaration share it.
  - direct declaration: the source position of its `struct`/`union` keyword. Two types from one macro expansion must stay distinct.
  - never a pointer: it would change on every run and reaches the IR JSON. `type_name` is readable, since it shows in errors and `mateq`.
- **Dimensions.** The nested type's own packed dimensions (`struct packed {...} [3:0] x`) are applied with `resolveOptionalDimensions`
  and `composeType`. **Trap:** the extractor already lets them through for module variables (`extractor.cpp:168`), so removing the
  throw without applying them gives a silent wrong width.
- **Array members.** The declarator's dimensions are composed onto a per-declarator copy of the member type. The leaf plan
  (`src/mateir/module.cpp:76`) already recurses through fields and dimensions, so storage, ports, flops and IR should follow.
  A `[1]` member stays a one-element array; signals drop `[0:0]` (`hierarchy_elaboration.cpp:45`).
- **Still illegal:** an unpacked member in a packed struct (IEEE 1800-2023 7.2.1; check in `buildStructType`).

## Scope

Supported after this plan:
- unnamed struct and packed-union types: as members at any depth, and directly on variables, ports, parameters and function
  locals/arguments, wherever the same declaration with a named type works today;
- packed dimensions on those unnamed types;
- unpacked-array members (any number of dimensions, `[N]`, `[hi:lo]`, `[lo:hi]`) in unpacked structs, in hardware and constants;
- for array members: `'{default: ...}` (hardware and constants), whole-member copy `s.m = arr` and back, and `.o(s.m)` connections.
  Cheshire does not appear to need these three, but the first is the usual reset idiom and all fail today with misleading errors.

Stay explicit errors, with file and line:
- packed dimensions on a *typedef* struct (`typedef struct packed {...} [3:0] t;`); unpacked, tagged, signed and soft unions;
- an unnamed type on a top-level port in the DPI flow (the wrapper cannot name the type, `dpi_codegen.cpp:605`);
- labels of an unnamed enum used as a struct member; packed dimensions after an unnamed enum (dropped silently today: make it an error);
- runtime-index writes to unpacked arrays, slices of unpacked arrays, `s.m = '{...}`, array-typed function arguments and returns,
  `$size` in constants, `foreach`. These are existing limits of plain arrays or member assignments, not new ones.

- packed dimensions on an unnamed struct/union used as a function/task argument or return type, or as a type parameter's value
  (decided 2026-12-18 after four rounds): the inliner drops the dimensions of struct-typed formals, a pre-existing silent wrong value
  that typedef'd struct arrays also hit. The attempted fix is saved in `docs/scratch/wip-subroutine-packed-types/` (tests, patch) and is
  NOT part of this plan; the user decides.

## Expected results that change (approved by the user 2026-12-18)

| Test (`tests/regression_tests.txt`) | Change |
|---|---|
| `anonymous_nested_struct_location_fail`, `union_anonymous_member_fail`, `struct_dims_member_fail` | the construct becomes legal: replace with PASS tests |
| `struct_anonymous_decl_fail`, `struct_dims_signal_fail` | same, for direct variables |
| `struct_port_decl_phase2_fail`, `struct_dims_port_fail` | unnamed type on a top port: becomes legal for the frontend; move to a child-module port as PASS, keep one test for the DPI error |
| `struct_unpacked_field_fail` | stays FAIL (packed parent); message becomes `has an unpacked type (IEEE 1800-2023 7.2.1)` |

No other expected result may change.

## Rules for every step

- Implementation: Codex `implementer`. Review: `reviewer` with `model: opus`. One commit per step.
- Builds and tests only on the build server through `scripts/remote.sh`, one `--job` and one `--wait`, no polling; workspace
  `cheshire-finish-49c9f2ab`; `export MATE_RSYNC=/home/miguel/dev/asic/compiler/build/tools-local/rsync`; touch edited sources inside
  the job; `/usr/local/bin/wake-server` if unreachable.
- Plain `tests/regression.py` once before each commit. New tests follow skills `add-testcase` and `testcase-rules`.
- Hardware unchanged for existing designs: `tools/dfg_diff.py --tests ibex_core,func_test` against the previous commit is identical.
- Constants in PASS tests are also checked against hand-derived literals with a generate-level `$fatal`.
- A failure in an unrelated construct is reported, not fixed. Known candidates in `HANDOFF.md`: patterns assigned to a nested struct
  member, struct output ports connected to a struct member, `'0` into packed structs wider than 32 bits.

## Step 1: unnamed struct and union types

Files: `type_resolve.cpp`, `generate_elaboration.cpp`, `passes/extractor.cpp` (dimension check), tests.

Do: the resolver, identity and packed-dimension parts of the design. Remove the duplicate generate-scope loop. Widen the extractor's
dimension exemption to every unnamed struct and union (not typedefs), and only together with applying the dimensions. Attach
file and line to the member errors in `resolveStructFields` that lack them.

PASS tests:
- members in packed and unpacked parents, two levels deep, and an unnamed packed union member; member reads, writes, whole copy, flops with reset;
- scopes: package, `$unit`, module, interface, generate block, and `localparam type`;
- a parameter-dependent member width in a module instantiated with two different widths in one design;
- `struct packed {...} [N-1:0] a_q, a_n;` at module level with `a_q <= a_n` and `a_q[i].f` (the `cva6_tlb.sv` form), checked with `$bits`;
- a child port and a function local of unnamed type; a package constant of a type with unnamed members.

FAIL tests: two separate unnamed declarations with the same fields, unpacked, are not assignment compatible (7.6, 6.22); dimensions
after an unnamed enum; a typedef struct with dimensions still fails.

Accept: new tests pass, full regression passes with only the approved expectation changes, DFG diff identical, and Cheshire passes
`axi_vga_reg_pkg.sv`.

## Step 2: unpacked-array members

Files: `type_resolve.cpp` (`resolveStructFields`), `expr_build.cpp` (`buildDefaultField` ~2761, `P.m` ~2211), `elaboration.cpp` (~2974),
`hierarchy_elaboration.cpp` (~1064), `constant_eval.cpp` (~1398, ~2100, ~2500), tests.

Do: compose the dimensions (Design), then fix the consumers that reject them:
- `'{default: v}` descends into array members, also mixed with named items (`'{a: x, default: '0}`), in hardware and constants;
- `s.m = arr` and `arr = s.m` for integral and enum elements (the branch is gated on `typeContainsStructValue`);
- `.o(s.m)` with an array output port;
- whole `P.m` read of a module-scope constant, and a constant cast of bits to such a struct.

PASS tests:
- `[N]`, `[hi:lo]`, `[lo:hi]`, `[1]` and 2-D members, with scalar, packed-struct and unpacked-struct elements, and unnamed element types;
- constant, loop and genvar writes, bit writes into an element, runtime-index reads, `a[j].m[i]`;
- flops reset per element and with `'{default: '0}`; whole-struct and whole-member copy;
- struct-typed top and child ports, interface members, function arguments and returns of the struct type;
- constants and constant-function writes; bit-stream casts checking element order;
- a generate-scope typedef; one test in the shape of `clint_reg.sv` (`field_storage.msip[i].pending.value`).

FAIL tests: packed parent; out-of-range constant index; array shape mismatch in `s.m = arr`; runtime-index write keeps its error.

Accept: as step 1, plus `regression.py --vcd` on the new tests only (the signal naming of `s.m[0]` against Verilator is unconfirmed),
and the config wrapper gets past `clint_reg_pkg.sv:69`.

## Step 3: Cheshire rerun and closing checks

1. Run `build/cheshire-probe/step4_config.sv` through mate and compare AxiIn, AxiOut, RegOut, Cva6Cfg, AxiMap, RegMap and `Cva6IdMap`
   field by field with `step4-config-sandbox/step4-config-fields-values.log` (Verilator). Any difference is a blocker: the
   IEEE-derived value decides who is right.
2. Full Cheshire compile. Record the next stops in `HANDOFF.md`; anything outside the approved scopes goes to the user.
3. Once, covering the constant-functions work too: `tools/fuzz/check.py`, then `scripts/perf_ibex.sh` alone on the server (within 10% of baseline).
4. `regression.py --vcd` only when the user asks to merge.
