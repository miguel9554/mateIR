# Module node unification phase 2: call-site migration

This phase migrates resolved-module call sites from role-specific storage maps to
the unified `Module::nodes` API introduced in phase 1.

The goal is to make call sites state their intent explicitly before the old
storage maps are deleted. This phase should be regression-clean and should not
combine broad migration with final cleanup unless the remaining cleanup is
trivial.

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

Replace direct resolved-module uses of:

```cpp
module.inputs
module.outputs
module.signals
```

with role-aware helpers:

- input-port users use input helpers.
- output-port users use output helpers.
- port users use port helpers.
- driven named-value users use driven helpers.
- all named-value users use named-value helpers.
- internal-signal-only users use signal helpers.

The old maps may remain in this phase as compatibility storage, but ordinary
pass and consumer code should no longer depend on them.

## Intent categories

Every migration should classify the old map access before changing code.

### Input ports only

Use `findInputNode`, `forEachInputNode`, or equivalent `inputNodes` helper.

Examples:

- top-level simulation input loading.
- IO-domain YAML validation.
- clock/reset input-port validation.
- child module input connections.
- DFG inlining of submodule input ports.

Do not replace these with all named nodes.

### Output ports only

Use `findOutputNode`, `forEachOutputNode`, or equivalent `outputNodes` helper.

Examples:

- simulator output recording.
- child module output connections.
- external hierarchy serialization of module output ports.
- VCD output grouping.

Remember: module outputs are ports; DFG graph outputs are graph sinks and may
also include flop `.d` leaves. Do not use DFG graph-output iteration for module
output ports.

### Ports only

Use `findPort` or a port iteration helper when the code accepts either input or
output but not internal signals.

Examples:

- frontend domain-fact validation for port facts.
- submodule named port lookup.
- external port classification or diagnostics.

### Driven named values

Use `forEachDrivenNode` or equivalent. Driven nodes are module outputs plus
internal signals.

Examples:

- assignment target lookup at module scope.
- sync/domain propagation for values driven by logic.
- clock/reset dependency checks over visible combinational logic.
- debug lookup for output/signal leaves when flop leaves are handled separately.

Inputs are not driven named values.

### Internal signals only

Use `forEachInternalNode`, `findInternalNode`, or equivalent.

Examples:

- VCD `signals` grouping.
- generate-scope signal presentation.
- code that specifically excludes ports.

### All named module values

Use `forEachNamedValueNode`, `findNode`, or equivalent.

Examples:

- source-level debug lookup that intentionally includes inputs, outputs, and
  signals.
- static-analysis counts or summaries.
- namespace validation.
- generic named-value JSON if the output format is role-tagged.

Be careful with existing external JSON. If the serialized shape has separate
`inputs`, `outputs`, and `signals` arrays, keep that shape and populate each
array from role-filtered helpers.

## Scope

Primary migration files expected from current call-site audit:

- `src/frontends/systemverilog/passes/elaboration.cpp`
- `src/frontends/systemverilog/passes/sync_domain_propagate.cpp`
- `src/frontends/systemverilog/passes/flop_resolve.cpp`
- `src/frontends/systemverilog/passes/dfg_inline.cpp`
- `src/frontends/systemverilog/passes/global_domain_resolve.cpp`
- `src/frontends/systemverilog/passes/io_domains_set.cpp`
- `src/frontends/systemverilog/domain_facts.cpp`
- `src/sim/simulator.cpp`
- `src/sim/vcd_writer.cpp`
- `src/consumers/static_analysis/static_analysis.cpp`
- `src/mateir/module.cpp`

Likely secondary files:

- `src/frontends/systemverilog/systemverilog_pipeline.cpp`
- tests that inspect JSON, VCD, simulation output, or diagnostics.

Out of scope:

- removing `Module::inputs`, `Module::outputs`, and `Module::signals` storage.
- changing unresolved frontend declaration vectors.
- changing DFG boundary storage or graph-boundary APIs.
- changing external JSON/VCD structure unless explicitly required by tests and
  documented.

## File-specific guidance

### `elaboration.cpp`

Resolved module construction should insert into the unified namespace by role.

Pre-population should become role-driven:

- input nodes call `prePopulateInput`.
- output nodes call `prePopulateOutput`.
- signal nodes call `prePopulateSignal`.
- flops remain separate and keep `FlopBinding`.

Submodule port connection logic must use input/output port helpers, not all
nodes.

Assignment target lookup should use:

- generate-scope locals from `ResolutionContext::local_signals`.
- module driven nodes for output/signal targets.
- explicit flop `.d` handling where sequential assignment requires it.

### `sync_domain_propagate.cpp`

Input seeding should iterate input nodes only.

Final assignment should split by role:

- inputs use declared/input handling.
- driven nodes use propagated driven-value handling.

Avoid open-coded role checks at each use site if a helper can express the same
intent.

### `flop_resolve.cpp`

Clock/reset validation should find input nodes only.

Connecting flop output ports to `.q` graph inputs should iterate output nodes
and filter by private flop trigger facts.

Clock/reset dependency checks over module-visible logic should use driven nodes,
then add flop `.d` leaves explicitly.

### `dfg_inline.cpp`

Submodule input rewiring should update input node bindings only.

Recursive descendant binding fixups should use input helpers when the intent is
input-port bindings, not all named values.

### `io_domains_set.cpp`

Top-level YAML classifies only top-level input ports. Build the input-port and
output-port name sets from role helpers.

Validation that clocks and resets are inputs should use `findInputNode` or an
input membership helper.

### `domain_facts.cpp`

The local `findPort` helper should be replaced by the module helper or removed.

Child connection validation should check child input ports through input helper
membership.

### `simulator.cpp`

Timeline construction and sync-input loading should iterate input nodes only.

Runtime lookup of input metadata should use `findInputNode`.

Output recording should iterate output nodes only and record each bound leaf.

### `vcd_writer.cpp`

Preserve the current grouped VCD shape:

- input nodes under `inputs`.
- internal signal nodes under `signals`.
- flops under `flops`.
- output nodes under `outputs`.

Generate-scope signal grouping should remain internal-signal-only.

### `static_analysis.cpp`

Counts should use role-filtered helpers or count by role from `nodes`.

Do not preserve old-map reads just for counting.

### `module.cpp`

Printing and JSON serialization should preserve the existing external shape if
possible, but populate role sections from the unified namespace.

Binding helpers should use the unified namespace for module-level lookup.

## Migration mechanics

Use the following source checks during the phase:

```bash
rg "\.inputs|\.outputs|\.signals" src tests
rg "findPort\(" src/frontends/systemverilog/domain_facts.cpp src
```

Expected end-of-phase result:

- direct resolved-module old-map uses are gone from ordinary passes and
  consumers.
- remaining old-map mentions are compatibility storage, mirroring code,
  validation code, or unresolved frontend declaration vectors.

If the search still reports old-map uses, each result should be classified as:

- unresolved frontend data, allowed.
- temporary compatibility implementation, allowed until phase 3.
- missed resolved-module migration, not allowed.

## Risks

- The highest-risk mistake is replacing a port-only loop with an all-node loop.
  This can incorrectly include internal signals in simulator input handling,
  YAML validation, or submodule connections.
- The second highest-risk mistake is replacing driven-node logic with output-only
  logic and losing internal signal roots/debug/domain metadata.
- VCD and JSON output can regress even if the IR is semantically correct. Keep
  external grouping stable unless there is an explicit migration note.
- Generate-scope locals are not necessarily ordinary module-level nodes during
  resolution. Preserve `ResolutionContext::local_signals` behavior unless the
  phase plan explicitly handles it.

## Acceptance criteria

- Port-specific call sites use port/input/output helpers.
- Driven-value call sites use driven-node helpers.
- Internal-signal-only call sites use signal-node helpers.
- All-named-value call sites use named-value helpers.
- `rg "\.inputs|\.outputs|\.signals" src tests` has no ordinary resolved-module
  pass or consumer uses left.
- Remaining old-map uses are documented as compatibility implementation or
  unresolved frontend syntax storage.
- Existing external simulator, VCD, and JSON behavior is preserved.
- `cmake --build --preset sanitized --parallel` passes.
- `tests/regression.py` passes.
