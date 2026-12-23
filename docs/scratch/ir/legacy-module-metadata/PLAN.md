# Legacy module metadata removal plan

This plan removes two stale `Module` fields:

- `Module::combo_deps`
- `Module::pure_combinational`

Both appear to be legacy scaffolding from older IR/domain designs. They are
small enough to remove in one pass because neither is currently required for
lowering, simulation, CDC/domain propagation, or combinational-loop checking.

## Cleanup 1: remove `combo_deps`

### Current state

`combo_deps` is defined as:

```cpp
using ComboDeps = std::map<std::string, std::set<std::string>>;
Module::combo_deps;
```

It is populated once near the end of the SystemVerilog pipeline by
`computeComboDeps(module)`.

The only current reader is the static-analysis consumer, which sums dependency
edge counts for reporting.

### Why remove it

The field is derived data, not authoritative IR state.

It is also semantically stale. It is documented as:

```text
output_port -> {input_ports}
```

but `computeComboDeps()` iterates `module.dfg->getOutputsMap()`. DFG outputs are
graph sinks, which include module outputs plus flop `.d` nodes. That means the
field no longer matches its documentation under the intended DFG boundary model.

The single merged DFG already contains the dependency information. Consumers
that need a dependency metric can compute it locally from the DFG or from module
output bindings.

### Edits

- Delete `ComboDeps` from `src/mateir/module.h`.
- Delete `Module::combo_deps`.
- Delete `src/frontends/systemverilog/passes/combo_deps.h`.
- Delete `src/frontends/systemverilog/passes/combo_deps.cpp`.
- Remove the include from `src/frontends/systemverilog/systemverilog_pipeline.cpp`.
- Remove the `computeComboDeps(module)` call.
- Remove `comb_dependency_edges` from `StaticAnalysisSummary`.
- Remove the static-analysis summing loop over `module.combo_deps`.
- Update build files if `combo_deps.cpp` is listed explicitly.

### Optional replacement

If the static-analysis metric is still useful, reintroduce it as a local helper
inside `static_analysis.cpp`, not as persistent `Module` state.

That helper should iterate module output bindings, not `DFG::getOutputsMap()`.

## Cleanup 2: remove `pure_combinational`

### Current state

`Module::pure_combinational` exists and defaults to `false`.

It is:

- serialized to hierarchy JSON;
- displayed by `tools/hierarchy_inspect.py`;
- mirrored as `ModuleDomainFacts::pure_combinational`;
- checked for equality in frontend-domain-fact validation;
- read by `sync_domain_propagate.cpp`.

No current code sets `Module::pure_combinational = true`.

The top-level domains YAML rejects `pure_combinational: true`, and the schema
marks it deprecated.

### Why remove it

The field is dead state. It is always false in the current pipeline, so branches
depending on it are legacy behavior.

The old meaning also overlaps with domain propagation logic that now works from
DFG/node sync propagation and explicit domain facts. Keeping a permanently false
flag makes the code look like it supports a mode that is no longer reachable.

### Edits

- Delete `Module::pure_combinational` from `src/mateir/module.h`.
- Delete `ModuleDomainFacts::pure_combinational` from
  `src/frontends/systemverilog/domain_facts.h`.
- Remove the mismatch validation from
  `src/frontends/systemverilog/domain_facts.cpp`.
- Simplify the `sync_domain_propagate.cpp` branch:

```cpp
if (moduleFacts.ports.contains(signal.name)) {
    ...
}
```

because `!module.pure_combinational` is currently always true.

- Remove `pure_combinational` from hierarchy JSON serialization.
- Remove `pure_combinational` from `src/hierarchy.schema.json`.
- Remove `(comb)` display logic from `tools/hierarchy_inspect.py`.
- Remove `pure_combinational` from `src/domains.schema.json`, or keep it only
  if backward-compatible YAML diagnostics are still desired.
- If the schema entry is kept temporarily, keep the current rejection in
  `io_domains_set.cpp`; otherwise remove that rejection and let schema
  validation reject the field.

## Suggested order

1. Remove `combo_deps` and its pass.
2. Remove `pure_combinational` from `Module` and frontend facts.
3. Update JSON schemas/tools.
4. Build.
5. Run regression.

## Verification

Run:

```bash
cmake --build build
tests/regression.py
```

If the local build directory differs, use the repository's normal configured
build preset before running regression.

## Acceptance criteria

- No references remain to `combo_deps`, `ComboDeps`, or `computeComboDeps`.
- No references remain to `pure_combinational`, except possibly a deliberate
  transitional YAML rejection path if kept for compatibility.
- Static-analysis output no longer reports `comb_dependency_edges`, or computes
  it locally without storing it on `Module`.
- Hierarchy JSON schema and emitted hierarchy JSON agree.
- Regression passes.
