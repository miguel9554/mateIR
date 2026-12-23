# Frontend semantics survey (2026-11-12)

Opus analyst, read-only. Probes compiled with `build/dev/mate`; sources in
`/tmp/claude-1000/-home-miguel-dev-asic-compiler/b495e71a-b95a-415f-92c2-464ceccf9ef9/scratchpad/t2/`
(and `.../scratchpad/t/` for `a[9]`). Constraint: no slang semantic AST.

## Diagnosis

The semantic layer has no symbol table and no typed intermediate form. Names
are strings re-looked-up at each use, types are copied from whatever node is
at hand, and "is this constant?" means "did the int64 evaluator throw?".

## Top problems (ranked by risk)

1. **Exceptions as "not constant".** ~12 `catch (const std::runtime_error&)`
   sites turn any evaluator error into the dynamic path.
   - `expr_build.cpp:703-719`: try wraps `packedIndexOffsetFromLsb`.
     VERIFIED: `assign b = a[9]` (8-bit `a`) → `std::bad_alloc`.
   - `elaboration.cpp:1962`: `evaluateConstantExpr(selectorExpr, ctx.params)`
     without the package registry (4 such sites). VERIFIED: `r[P::I] = d` →
     "Dynamic index on LHS only supported for single-bit elements".
   - `elaboration.cpp:2882-2894`: try also covers `executeConditionalBranch`;
     an error in a constant-condition branch is swallowed and the `if` re-merged
     on half-mutated state (read, not triggered).
   - `hierarchy_elaboration.cpp:878` `catch (const CompilerError&) {}` and
     `:870` `if (!driver) return;`: `.*` silently leaves inputs unbound.
2. **Function formals/returns never coerced.** `FormalArg` is
   `{name, direction}` (`elaboration.cpp:2629`); binding is
   `sub.combDrivers[formal.name] = buildExprDFG(actual, ctx)`. VERIFIED: `[3:0]`
   formal / return with 8-bit actual is not truncated.
3. **Parameters not coerced to declared type.** `type_resolve.cpp:344` stores
   overrides as-is; `hierarchy_elaboration.cpp:211` uses int64 `integerConstant`.
   VERIFIED: `parameter logic [3:0] P` with `#(.P(8'd20))` → `o = 'h14`,
   `$bits(P) = 64`. 5 parameter-value paths: module, generate scope, package,
   interface (`:326`, int64, type ignored), generate pre-scan
   (`generate_elaboration.cpp:164`).
4. **Literal parsing in 4 places, inconsistent.** `constant_eval.cpp:730`,
   `expr_build.cpp:2216` use `std::stoll(rawText)` (stops at `_`); only vector
   literals strip underscores (`constant_eval.cpp:265`). VERIFIED:
   `output logic [1_5:0] o` → `Integer[1:0]`. Unsized decimals typed `[32u]`
   (IEEE: signed) → signed `x < 0` becomes unsigned compare
   (`dfg_eval.cpp:91` `bothSigned`; runtime effect inferred).
   `type_propagation.cpp:135` makes SUB always signed (not IEEE).
5. **String-keyed names and re-derived types.**
   - `lookupDeclaredType` (`expr_build.cpp:170`): 5 sources, first hit wins,
     including DFG node types (violates the CLAUDE.md invariant).
   - `stripDQSuffix` (`elaboration.cpp:757`): struct field `d`/`q` can collide
     with flop `.d`/`.q` (inferred).
   - Two generate-prefix rules: `canonicalTargetKey` / `generate_scope_names`
     (`elaboration.cpp:104`) vs `local_nodes.count`
     (`hierarchy_elaboration.cpp:797,818`).
   - Child `ResolutionContext` built by positional aggregate init in 3 places.
     VERIFIED: `generate_elaboration.cpp:654` omits `subroutineRegistry` →
     module function called in generate-for: "Unknown function: inv".
   - Explicitly imported package functions skipped (`elaboration.cpp:3998`).

## Remaining duplication

- 4 select walkers: RHS `applySelector` (`expr_build.cpp:678`), RHS identifier
  loop (`:2400-2700`), LHS in the 1060-line `resolveAssignImpl`
  (`elaboration.cpp:1448-2512`), output-port targets
  (`hierarchy_elaboration.cpp:740-850`). `packedStaticSelect` (36095b3) unified
  only range/indexed selects; static bit offsets still per site.
- Partial-write state in 4 string-keyed maps: `combDrivers`, `block_drivers`,
  `partial_drivers`, `write_states`.

## Proposed consolidation (each step testable, regression green)

1. `tryEvalConstant() -> {Value | NotConstant}`; only "refers to a non-constant
   symbol" is NotConstant, all else throws. Replace every catch-based probe;
   make ctx-bundled registries mandatory (drop `ctx.params`-only overloads).
   Tests: `a[9]`, `r[P::I]`.
2. One literal parser → typed `ConstantValue` (underscores, unsized = signed 32),
   used by constant_eval and expr_build.
3. One `coerceToType(value, declType)` at every binding point: parameter
   override/default, function formal/return, port connection.
4. One `ResolutionContext::child(...)` replacing positional inits.
5. Scoped symbol table (`Symbol{kind, declared Type, canonical key}`) built once
   per scope; `lookupDeclaredType` and both prefix rules go through it; removes
   `.d`/`.q` string suffixes and DFG-type lookups.
6. Select resolution as one `SelectPath` (typed static/dynamic steps), consumed
   by RHS, LHS and port-connection lowering.
7. Fold partial-write maps into one per-target `WriteState` keyed by `Symbol`.

Steps 1, 2, 5, 6 form a mate-owned typed layer (literals, symbols, select
paths); elaboration then touches slang syntax only through a thin adapter,
which eases replacing slang with a plain AST.
