# Module node unification phase 3: storage cleanup and enforcement

This phase completes Phase 2 from `README.md` by deleting the old resolved-module
role maps and making `Module::nodes` the only storage for inputs, outputs, and
internal signals.

The goal is to remove compatibility scaffolding after call sites have migrated,
then add guardrails so the resolved IR cannot drift back into split namespaces.

Each phase must leave the tree coherent and pass:

```bash
tests/regression.py
```

When a phase changes build-facing APIs, also run the normal sanitized build
first:

```bash
cmake --build --preset sanitized --parallel
tests/regression.py
```

## Objective

Remove these resolved-module fields:

```cpp
std::map<std::string, Signal> inputs;
std::map<std::string, Signal> outputs;
std::map<std::string, Signal> signals;
```

Keep only:

```cpp
std::map<std::string, ModuleNode> nodes;
```

All construction, lookup, iteration, binding, serialization, debug, simulation,
and domain propagation should go through the role-aware module-node helpers.

## Required final model

`Module` owns exactly one namespace for named module values:

- every input port is a `ModuleNode` with role `Input`.
- every output port is a `ModuleNode` with role `Output`.
- every internal signal is a `ModuleNode` with role `Internal`.
- names are unique across all three roles.
- bindings live on the node and remain the authoritative route to DFG leaves.

`FlopInfo` remains separate. Flop `.d` and `.q` leaves are graph boundary and
state-boundary concepts represented through `FlopBinding`, not module-node
roles.

`Param` and `localparam` storage remain separate unless a different refactor is
explicitly requested.

`UnresolvedModule::inputs`, `UnresolvedModule::outputs`, and
`UnresolvedModule::signals` may remain split because they represent frontend
syntax collection before resolved IR construction.

## Scope

Primary files:

- `src/mateir/module.h`
- `src/mateir/module.cpp`
- any files still reported by resolved-module old-map searches after phase 2.

Likely secondary files:

- `src/frontends/systemverilog/passes/elaboration.cpp`
- `src/frontends/systemverilog/domain_facts.cpp`
- `src/frontends/systemverilog/passes/io_domains_set.cpp`
- `src/frontends/systemverilog/passes/sync_domain_propagate.cpp`
- `src/frontends/systemverilog/passes/flop_resolve.cpp`
- `src/sim/simulator.cpp`
- `src/sim/vcd_writer.cpp`
- `src/consumers/static_analysis/static_analysis.cpp`
- regression guard scripts, if this repository has or wants source-shape checks.

Out of scope:

- changing unresolved frontend declaration storage.
- changing DFG boundary semantics.
- unifying flops with module nodes.
- changing parameter/localparam storage.
- changing external JSON/VCD shape unless a test update explicitly requires it.

## Implementation sketch

1. Remove `Module::inputs`, `Module::outputs`, and `Module::signals` from
   `Module`.
2. Remove any mirroring code added in phase 1.
3. Make insertion helpers the only construction path for resolved module nodes.
4. Update any remaining compile errors to use role-aware helpers.
5. Remove temporary compatibility helpers that expose old-map semantics.
6. Decide whether to keep `using Signal = ModuleNode` temporarily or complete
   the rename.
7. Update comments and documentation to say module node or named module value
   where the old wording implied separate namespaces.
8. Add regression guardrails for old resolved-module map access.

## Type and naming cleanup

The preferred final names are:

- `ModuleNodeRole`
- `ModuleNode`
- `Module::nodes`
- `findNode`
- `findPort`
- `forEachInputNode`
- `forEachOutputNode`
- `forEachInternalNode`
- `forEachDrivenNode`
- `forEachNamedValueNode`

The old `Signal` name can be handled in one of two ways:

### Preferred cleanup

Rename resolved-module `Signal` to `ModuleNode` everywhere. Keep function names
that are source-language terms only if they remain clear.

Examples:

- `signalLeaves(const ModuleNode&)` may remain acceptable because the HDL value
  is still signal-like.
- `moduleNodeLeaves(const ModuleNode&)` is more explicit but creates more churn.

### Temporary alias

Keep:

```cpp
using Signal = ModuleNode;
```

This is acceptable only if the phase plan documents why removing it would make
the phase too large. If kept, add a follow-up note or TODO because the alias can
hide the final role-based model from new contributors.

Do not keep old map aliases or accessors such as `module.inputs()` unless they
return role-filtered views with explicit names. Bare `inputs`, `outputs`, and
`signals` storage should disappear from resolved `Module`.

## Guardrails

Add a source-level guard if the repository has an appropriate place for it. The
guard should reject old resolved-module storage use in `src/` while allowing
unresolved frontend declaration vectors.

Candidate check:

```bash
rg "\.inputs|\.outputs|\.signals" src tests
```

The guard must distinguish allowed unresolved frontend paths from banned
resolved-module paths. A small allowlist is better than a broad pattern that
blocks legitimate unresolved syntax code.

Allowed examples:

- `src/frontends/systemverilog/unresolved.h`
- `src/frontends/systemverilog/unresolved.cpp`
- syntax extraction code that fills `UnresolvedModule` declaration vectors.

Banned examples:

- `Module` resolved IR storage fields named `inputs`, `outputs`, or `signals`.
- pass code reading `resolved.inputs`, `module.outputs`, or `mod.signals`.
- consumers reading resolved-module role maps directly.

If a guard script is added, run it from `tests/regression.py` or the equivalent
regression entry point so future agents cannot reintroduce the old storage.

## Validation and diagnostics

Keep or strengthen duplicate-name validation:

- input vs output duplicate should fail.
- input vs signal duplicate should fail.
- output vs signal duplicate should fail.
- duplicate declaration within the same role should fail.

Prefer diagnostics that include:

- module name.
- duplicated named value.
- conflicting roles if known.

Add focused tests if coverage is missing. Useful fixtures:

- a module with an input and signal sharing a name.
- a module with an output and signal sharing a name.
- a module with duplicate port declarations, if the frontend does not already
  reject this earlier.

## External behavior requirements

Keep these stable unless an explicit migration note says otherwise:

- simulator input file names come from input ports only.
- simulator output file names come from output ports only.
- VCD grouped mode still has `inputs`, `signals`, `flops`, and `outputs`
  sections.
- hierarchy JSON still emits `inputs`, `outputs`, and `signals` arrays if that
  is the current external format.
- domain YAML still classifies top-level input ports only.
- submodule connections still validate against child ports only.

The storage model changes; external source-level roles do not disappear.

## Risks

- Removing old maps can reveal missed phase-2 migrations as compile errors.
  This is expected; fix them by choosing the correct helper based on intent, not
  by adding compatibility maps back.
- A broad source guard can accidentally reject unresolved frontend storage. Use
  explicit allowlists.
- Renaming `Signal` everywhere may increase diff size and obscure the storage
  cleanup. If the phase is already large, keep the alias temporarily and document
  it.
- JSON or VCD ordering can change when all roles come from one `std::map`. If
  external ordering matters, emit role sections separately and preserve each
  section's existing sorted-by-name behavior.

## Acceptance criteria

- Resolved `Module` has one named-value storage map: `nodes`.
- Resolved `Module` no longer has `inputs`, `outputs`, or `signals` fields.
- No ordinary resolved-module code reads `.inputs`, `.outputs`, or `.signals`.
- Any remaining `.inputs`, `.outputs`, or `.signals` uses are unresolved
  frontend declaration storage or explicitly allowlisted syntax code.
- Duplicate names across module-node roles are rejected.
- External simulator, VCD, JSON, and domain behavior remains stable.
- Documentation reflects the final role-based resolved-module model.
- `cmake --build --preset sanitized --parallel` passes.
- `tests/regression.py` passes.
