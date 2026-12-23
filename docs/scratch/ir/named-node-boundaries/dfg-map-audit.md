# DFG map use audit (resolved state)

This document records the current status after DFG map refactor cleanup.

## Final semantics

- DFG inputs are graph sources: module input leaves plus flop `.q` leaves.
- DFG outputs are graph sinks: module output leaves plus flop `.d` leaves.
- Module signals are source-level named values and are reached via module
  bindings, not DFG boundary maps.

## Resolved call-site migrations

### Simulator output recording

File: `src/sim/simulator.cpp`

- `Simulator::recordOutputs()` now iterates `module_.outputs` and records leaf
  bindings.
- It no longer iterates DFG graph-output storage directly.

### Debug node lookup

File: `src/frontends/systemverilog/systemverilog_pipeline.cpp`

- Debug lookup resolves through module bindings (`findModuleDebugLeafNode`) for
  outputs, signals, and explicit flop `.d` / `.q` leaves instead of DFG
  signal/output namespace lookups.

### Rooted traversals and DCE

Files:

- `src/frontends/systemverilog/passes/dce.cpp`
- `src/frontends/systemverilog/passes/constant_fold.cpp`
- `src/frontends/systemverilog/passes/condition_normalization.cpp`
- `src/frontends/systemverilog/systemverilog_pipeline.cpp`

Status:

- Traversal and DCE start from graph outputs via `forEachGraphOutput(...)`.
- Module retention roots are supplied explicitly via `collectModuleRoots(...)`.

### Elaboration assignment target namespace

File: `src/frontends/systemverilog/passes/elaboration.cpp`

Status:

- Assignment target resolution now uses module/local binding lookups.
- DFG signal-map namespace APIs are no longer used.

## Current graph-boundary APIs

Public graph-boundary APIs are graph-named and map-private:

- `getGraphInput`, `getGraphOutput`
- `hasGraphInput`, `hasGraphOutput`
- `forEachGraphInput`, `forEachGraphOutput`
- `createGraphInput`, `createGraphOutput`
- `connectGraphOutput`
- `adoptGraphInput`, `adoptGraphOutput`

Compatibility wrappers (`input(...)`, `outputPlaceholder(...)`) were removed in
phase 5 cleanup.

## Remaining intentional boundary iteration

The following boundary iteration is intentional and semantically correct:

- DCE and traversal passes iterate graph outputs when they explicitly mean graph
  sinks.
- DFG inline adopts child `.d` graph outputs and `.q` graph inputs.
- Flop resolve uses graph output/input lookup for `.d`/`.q` nodes.

## Guardrails

Regression guardrails enforce API shape:

- `tests/check_dfg_api_surface.py` rejects banned legacy DFG APIs and wrapper
  calls in `src/`.
- `tests/regression.py` runs this guard before build/test execution.
