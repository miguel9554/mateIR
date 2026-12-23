# Plan: close Cheshire frontend gaps

Status: approved 2026-12-16. Pi implemented the first pass on translate
pragmas, non-ANSI ports, and module and package typedef aliases. Codex
resumed from that worktree and verified the baseline on the LAN server
(`cheshire-frontend-gaps`, job `codex-baseline`, 501/501).
Rule for every step: build, regression and repro runs happen on the LAN build
server (`build_server.md`, `scripts/remote.sh`), never locally. No commits
without explicit approval.

## Background

Cheshire compilation with mate stops at 980 extraction errors. The previous
plan (`docs/scratch/plan_function_lifetime.md`) fixed static functions and the
procedural write-state model, dropping errors from 1010 to 980. This plan
closes the remaining frontend gaps so elaboration can run and the clock-domain
analysis can proceed.

## Approved scopes

1. **General typedefs** — aliases to supported types, packed/unpacked
   dimensions, alias chains, module/package/$unit scopes.
2. **`// pragma translate_off` / `// pragma translate_on`** — strip blocks
   between these pragmas before extraction. Replaces first-class assertion
   support.
3. **Parameterized interfaces** — header type parameters, body value
   parameters, modports, instantiation binding with defaults; type-parameter
   overrides later.
4. **Non-ANSI ports** — plain ordered named ports with body declarations.
5. **Packed unions** — equal-width, untagged, packed unions only.
6. **Elaboration-time system tasks** — `$fatal`, `$error`, `$warning`,
   `$info` with constant arguments in generate/`ifdef` contexts.
7. **Package imports** — explicit `pkg::name` and wildcard `pkg::*` imports
   inside packages and modules.

## Expected error impact (Cheshire, chs_top)

| Category | Errors before | Fix | Expected after |
|---|---|---|---|
| General typedefs | 619 | Scope 1 | 0 |
| Assertions / initials / finals | 282 | Scope 2 (pragmas) | 0 |
| Parameterized interfaces | 40 | Scope 3 | 0 |
| Non-ANSI ports | 23 | Scope 4 | 0 |
| Unions | 8 | Scope 5 | 0 |
| Class members (tracer) | 4 | Scope 2 (pragmas) | 0 |
| Elab system tasks | 2 | Scope 6 | 0 or drop module |
| Package imports | 2 | Scope 7 | 0 |
| **Total** | **980** | | **0 extraction errors** |

Additional elaboration errors may surface once extraction succeeds.

## Pi handoff

Pi's last log, `/tmp/cheshire_mate_run/compile.log`, contains 295 extraction
errors and no general typedef errors. The saved source list omitted `chs_top`,
so that result only measures extraction. The sources used `VERILATOR` without
`SYNTHESIS`. CVA6's Bender manifest includes the tracer when the `synthesis`
target is absent, but the `VERILATOR` guard excluded its body in this run.

The compilation-unit typedef patch extends the existing alias support and
has its own server job, `codex-unit-alias`. The next work is module and package
body `localparam type`, which accounts for 27 of the 29 type-parameter errors
in Pi's last log. Two come from interface headers.

The server probe now includes a `chs_top` wrapper based on the SoC's port
list, with `cheshire_pkg::DefaultCfg`. The same reduced source list produced
295 extraction errors with the Pi defines, and 130 after adding `SYNTHESIS`.
The remaining assertion and initialization diagnostics include 42 under
`HPDCACHE_ASSERT_OFF`, four under `COMMON_CELLS_ASSERTS_OFF`, and 28 within
the CVA6 spelling `//pragma translate_off`. CVA6's synthesis Makefile uses
`HPDCACHE_ASSERT_OFF`. The probe preserves its inputs and logs under
`build/codex-cheshire-probe/` in the `cheshire-frontend-gaps` server workspace.

## Work streams

### Stream A — translate_off/on pragmas

Goal: remove simulation-only code without adding assertion/initial support.

Implementation options:
- Pre-process source text to drop lines between matching pragmas before slang
  parses the file; or
- Post-process slang's syntax tree to skip members inside pragma regions.

Either way, the pragmas must survive the flattening step and be respected in
included headers. The `common_cells_assertions.svh` header is the dominant
user.

Acceptance: server regression green; new FAIL tests that exercise pragma
stripping; a manual Cheshire compile shows the assertion/initial/final/class
errors gone.

### Stream B — general typedefs

Goal: accept typedefs of any supported underlying type.

Architecture (from read-only analysis):
- Add `std::vector<UnresolvedTypedef> typedefs` to `UnresolvedModule`,
  `UnresolvedPackage`, and file-scope storage.
- In `extractor.cpp`, stop throwing on non-enum/struct typedefs and store
  them.
- In `elaboration.cpp`, resolve them in source order via
  `resolveType` / `composeType` and `declareTypedef`.
- Preserve alias chains by relying on the existing `resolveNamedType`
  lookup.

Acceptance: server regression green; new tests for `logic`, `bit`, integer,
packed/unpacked array, and alias-chain typedefs; Cheshire's 619 typedef errors
drop to 0.

### Stream C — package imports

Goal: accept `import pkg::*;` and `import pkg::name;`.

Implementation:
- Handle `PackageImportDeclaration` in the extractor instead of throwing.
- Add imported names to the current scope's lookup table, with a back-pointer
  to the source package.
- Preserve the existing `pkg::name` direct-resolution path.

Acceptance: server regression green; new tests for explicit and wildcard
imports; Cheshire's package-import errors drop to 0.

### Stream D — parameterized interfaces

Goal: accept interfaces with type and value parameters.

Architecture:
- Flip `allowTypeParameters` to `true` in `extractInterface`.
- Extend `resolveInterfaceParams` to handle
  `UnresolvedParam::Kind::Type`: declare the resolved type as a typedef in
  the interface's local scope.
- Keep modport direction resolution name-based; member types are resolved via
  the parameterized context.
- Type-parameter overrides in instantiations can be deferred to a follow-up.

Acceptance: server regression green; new tests for type-parameter and
value-parameter interfaces; Cheshire's 40 interface errors drop to 0.

### Stream E — non-ANSI ports

Goal: accept module headers that list only port names, with directions and
sizes declared in the body.

Implementation:
- In `syntax_helpers.cpp` / extractor, match body `input` / `output` /
  `inout` declarations to the ordered header names.
- Build the same `UnresolvedPort` descriptors ANSI headers use.
- Scope: plain named ports only; port expressions/aliases out of scope unless
trivial.

Acceptance: server regression green; new tests for non-ANSI modules; Cheshire's
23 non-ANSI errors drop to 0.

### Stream F — packed unions

Goal: accept equal-width, untagged, packed unions.

Implementation:
- Add union type kind or represent a packed union as a shared packed `Type`
  with member casts.
- Reading a member interprets the shared bits; writing a member updates the
  shared bits.
- Reject tagged, unpacked, and unequal-width unions with clear messages.

Acceptance: server regression green; new tests for packed unions; Cheshire's 8
union errors drop to 0.

### Stream G — elaboration-time system tasks

Goal: support `$fatal`, `$error`, `$warning`, `$info` in elaboration
(generate / `ifdef`) contexts.

Implementation:
- Evaluate the condition and arguments at elaboration time.
- `$fatal` / `$error` stop compilation; `$warning` / `$info` log and
  continue.
- Procedural `$display`-style tasks remain out of scope.

Acceptance: server regression green; new tests for elaboration-time
`$fatal` and `$warning`; note whether `axi_fifo_delay_dyn` is reachable
in Cheshire synthesis.

## Integration order

The streams overlap most heavily in `extractor.cpp`. To avoid merge pain
while still moving fast, run them in three batches:

1. **Batch 1 (parallel):** Stream A (pragmas) + Stream E (non-ANSI ports).
   These touch different extractor subsystems.
2. **Batch 2:** Stream B (typedefs), then Stream C (package imports) once
   typedef symbol-table changes are stable.
3. **Batch 3 (parallel):** Stream D (interfaces) + Stream F (unions) + Stream
   G (system tasks). Reconcile in this order if conflicts arise.

After each batch: server regression green, rerun Cheshire compile, report new
error count.

## Notes and risks

- `axi_fifo_delay_dyn` contains `$fatal("Delay unit is not made for
  synthesis")` inside `ifdef SYNTHESIS`. If the module is reachable in
  Cheshire synthesis, Stream G will still stop there. Verify reachability; if
  unused, drop it from the source list rather than supporting the fatal.
- The openE906 / openC910 `.v` cells with non-ANSI ports may also be unused
  for the default Cheshire config. Verify reachability before investing in
  port-expression support.
- `instr_tracer` and its class headers are entirely inside
  `ifndef VERILATOR //pragma translate_off`; no class support is required.
