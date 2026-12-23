# Simulator Runtime API Contract

This document describes the dynamic MateIR-backed runtime boundary finalized by
runtime refactor milestone 5. The runtime is interpreted and in-process; it is
not a generated model or shared-library ABI.

As of milestone 5 the file-driven simulator is a pure adapter over this
boundary. It loads stimulus files, resolves names to runtime handles, drives
runtime events, and records outputs and waveforms. It does not mutate flops,
apply resets, copy flop D to Q, or evaluate DFG nodes; and it reads all
signal/output/waveform values through runtime handles rather than reaching into
runtime or DFG state. A future generated runtime (or a DPI/cocotb adapter) can
implement or consume an equivalent boundary without depending on file-simulator
internals.

## Metadata Source Of Truth

Runtime metadata is derived from `MateIR` and authoritative `Module`
structures:

- top inputs and outputs come from `Module.nodes` and module-node leaf bindings
- flops come from `Module.flops` and flop D/Q leaf bindings
- clocks and resets come from the global `MateIR` registries
- DFG nodes are retained as evaluation references, but DFG maps are not used to
  discover ports, signals, flops, or bindings

Invalid or unsupported metadata states fail immediately with a compiler error.
Missing bindings, invalid clock/reset IDs, unsupported clock/reset sources, and
inconsistent flop D/Q bindings are runtime metadata errors.

## Handles And Metadata

The metadata model exposes opaque, metadata-local handles:

- input handles for top-level input leaves
- output handles for top-level output leaves
- clock handles for global clock domains
- reset handles for global reset domains
- flop handles for mutable sequential state
- observable handles for debug-visible values

Handles are stable for the lifetime of one metadata/runtime object. They are
vector indices today and are not a serialized ABI.

Input metadata records the source port, flattened leaf name, type, bound DFG
leaf, runtime class (`clock`, `reset`, explicit `async`, or `sync`), and any
associated clock/reset domain. Sync inputs carry one clock domain. Clock and
reset metadata records the global domain ID, polarity, display name, and source
top input leaf.

Observable handles include top input leaves, top output leaves, internal
module-node leaves, submodule input/output port leaves, flop D leaves, and flop
Q leaves. Submodule ports are exposed as internal observables (they are
debug-visible signals but not top-level I/O); a port leaf whose DFG node is
already observed through another handle is not duplicated. Each observable has a
category-qualified full path, leaf name, type, bound DFG node, and optional
back-reference to its input, output, or flop handle. Discovery walks `Module`
data structures and bindings; the DFG is used only to bind nodes for evaluation.

The observable set is a superset of every value the file simulator's VCD and
debug tooling traces, so each traced module-node leaf resolves to a handle.
`observables_by_node` maps a DFG node to its observable handles; any handle bound
to a node reads the same node value.

## Runtime Instance

`MateIRRuntime` represents one mutable DUT instance. It owns:

- current top-level input values
- async input values used for edge detection
- flop Q state
- live DFG node values used by the interpreted evaluator
- topology and flop lookup maps derived from runtime metadata

Multiple `MateIRRuntime` instances over the same `MateIR` and metadata are
intended to be independent. The former file simulator (`mate --simulate`, removed) created one instance per
invocation.

## Runtime Methods

The current C++ runtime surface is dynamic and handle-based:

- `initialize(flops_initial, rng)` initializes flop Q and X node values.
- `initializeInputsAndEvaluate(async_inputs, sync_inputs, time_ns)` sets
  required initial input values, applies any reset domains active at time zero,
  evaluates combinational logic in DFG topological order, and makes
  outputs/observables queryable.
- `processAsyncInputBatch(async_inputs, sync_update_provider, time_ns)` is the
  runtime event entry point for one adapter-provided timestamp. It updates async
  inputs, detects active clock/reset domains, applies reset and clocked flop
  updates, validates/applies sync input updates supplied for active clocks,
  evaluates combinational logic, and returns the active domains observed during
  the event.
- `getOutput(output)` returns the current value of an output leaf.
- `getObservable(observable)` returns the current value of an observable leaf.

`getOutput` and `getObservable` are the only value-read surface for adapters.
The file simulator records text outputs through `getOutput` and drives both VCD
files (grouped and raw) and async-domain-input waveforms through
`getObservable`. It does not read runtime/DFG state by any other means.

Lower-level helpers for async input mutation, sync input mutation, reset
application, clocked flop commits, and DFG evaluation are runtime internals.
The file simulator must not call them directly.

### DFG-node trace/debug hooks

The optional `--trace-dfg-nodes` / `--trace-dfg-cones` / `--trace-dfg-ops` JSONL
emitter is a node-level introspection facility, not part of the observable API
and not part of any future foreign ABI. It reports raw evaluation nodes
(`CONST`, `X`, internal arithmetic) that have no observable handle and so cannot
be expressed through `getObservable`. For this facility only, the runtime
exposes a deliberately narrow debug surface:

- `trace_sink` — a callback the interpreted evaluator invokes per evaluated node
  with the node, its input values, the result, and op-specific decision JSON.
- `findNodeValue(node)` — the current value of a DFG node, or null if uncomputed
  (used to emit passive state for `INPUT`/`CONST`/`X`/flop-Q nodes).
- `isFlopQNode(node)` — whether a node is a flop Q leaf.
- `nodeIndex(node)` — the node's index in the live DFG, for stable trace IDs.

These hooks are scoped to DFG trace emission. They are not used for output
recording, VCD emission, or any other adapter observability.

## Event Ordering

For `processAsyncInputBatch(async_inputs, sync_update_provider, time_ns)`, the
runtime performs this sequence:

1. Apply every async input update in the batch.
2. Detect active clock and reset domains by comparing old and new async values.
3. Apply active async reset edges immediately.
4. Commit clocked flops for active clock domains, skipping normal D-to-Q copies
   for flops whose reset domain is currently active.
5. Request sync input updates for each active clock from the adapter-provided
   callback, validate that every update belongs to that active clock domain,
   then apply the sync values.
6. Evaluate combinational logic.
7. Make outputs and observables queryable.

The compatibility file simulator intentionally advances sync input files after
active clock edges. The advanced sync values affect the following
combinational evaluation and later clock edges, but are not sampled by flops on
the same edge that advanced the file cursor. This preserved the behavior of the former `mate --simulate` flow (removed). A future generated-library API may choose a
same-edge sampled sync update call, but that would be a separate semantic
change with targeted tests.

Observables are valid after `initializeInputsAndEvaluate()` and after every
`processAsyncInputBatch()` call completes. Querying before initialization or
while required state is missing fails immediately.

## Query And Error Behavior

Output and observable queries fail immediately if the handle is out of range,
the metadata lacks a bound DFG node, or the node has no computed runtime value.
Driving a sync input through an async event, supplying a sync update for a
non-sync input, or supplying a sync update for a clock domain that is not the
active domain being processed is a runtime error.

The runtime does not silently ignore unsupported states. VCD value reads resolve
each traced signal to an observable handle at setup and fail immediately if a
traced module-node leaf has no observable. DFG trace emission uses the narrow
DFG-node debug hooks above, which are scoped to that facility and are not the
final foreign ABI.

## Out Of Scope For Milestone 5

Milestone 5 does not generate C++ model code, add a C ABI, change stimulus or
output file formats, change VCD/debug artifact policy or contents, switch file
sync inputs to same-edge sampling, or change externally visible
behavior of the former `mate --simulate` flow (removed). VCD and output value reads now flow exclusively through `getObservable`
/ `getOutput` handles; the only remaining node-level accessors are the documented
DFG-trace debug hooks, which are inherent to node-level trace introspection. A
serializable artifact and generated/foreign-ABI runtime remain future work.
