# Named node and DFG boundary refactor

## Problem

The current IR has two independent repetitions of the same vocabulary:

- `Module` stores named values in `inputs`, `outputs`, and `signals`.
- `DFG` also stores named nodes in `inputs`, `outputs`, and `signals`.

Those names look equivalent, but they do not mean the same thing.

At the module level, input/output/signal are declaration roles for named module
values. They describe the source-language namespace, visibility, VCD/debug
shape, domain metadata, and port behavior.

At the DFG level, input/output should describe the graph boundary:

- DFG inputs are module input leaves plus flop `.q` leaves.
- DFG outputs are module output leaves plus flop `.d` leaves.

Internal module signals are not a separate DFG boundary. They are named module
values whose bindings point at DFG nodes. Whether they should be kept alive,
dumped, debugged, or assigned domains is a module concern, not a graph
namespace concern.

## Phase 1: clean up DFG boundary maps

### Rationale

DFG input/output maps should describe the graph boundary, not module port
declarations. This matters because DFG inputs and outputs intentionally include
sequential state boundaries:

- DFG inputs are module input leaves plus flop `.q` leaves.
- DFG outputs are module output leaves plus flop `.d` leaves.

`DFG::signals` does not fit this model. It gives internal named values a
graph-owned namespace and makes passes ask the DFG questions that are really
module questions:

- Which named values should survive DCE?
- Which nodes should be visible in debug output?
- Which values should be written to VCD?
- Which named values need sync-domain propagation?

The graph should not own that policy. The graph should expose nodes and explicit
graph-boundary operations. The module should own source-level named values and
the bindings from those names to DFG leaves.

### Intended model

`DFG` should keep:

- `inputs`: graph sources, including module inputs and flop `.q` nodes.
- `outputs`: graph sinks, including module outputs and flop `.d` nodes.
- constants if useful as a construction/cache detail.

`DFG` should not keep:

- `signals`: internal module named values.

Module `SignalBinding` and `FlopBinding` remain the authoritative way to find
the DFG leaves for module-visible values.

This phase removes the `DFG::signals` map and the associated named lookup APIs
such as `getSignalNode`, `hasSignal`, `getSignalsMap`, and `connectSignal`.
It does not have to remove `DFGOp::SIGNAL` in the same step. A driven
placeholder node kind may still be useful during elaboration; the problem being
fixed here is the DFG-owned signal namespace.

The remaining DFG boundary maps should become private implementation details.
External code should not receive references to the maps or iterate them directly.
This is important even for `inputs` and `outputs`: public map access makes it too
easy to accidentally treat graph boundaries as module declarations again.

### What this gains

- Avoids conflating module outputs with graph outputs.
- Makes flop `.d` and `.q` boundary semantics explicit.
- Removes duplicated name ownership between `Module` and `DFG`.
- Forces passes to state whether they mean graph boundary nodes or module named
  values.
- Makes DCE and debug roots explicit instead of implicitly tied to a DFG signal
  map.

### Expected API direction

Passes that need graph boundaries should use DFG APIs:

- graph inputs, preferably named `GraphInput` in APIs and comments
- graph outputs, preferably named `GraphOutput` in APIs and comments

Passes that need source/module named values should use Module APIs:

- module inputs
- module outputs
- module signals
- module flops
- binding helpers such as `signalLeaves`, `flopDLeaves`, and `flopQLeaves`

As a rule, never iterate the DFG when the same question can be answered from the
module hierarchy. For example, code that needs signal nodes should iterate module
signals and read each `Signal::binding`; it should not ask the DFG for a signal
namespace.

After this change, a call site that iterates graph outputs must be understood as
"all graph sinks", not "all module output ports". Exposed API names should say
`GraphInput` or `GraphOutput` rather than bare `Input` or `Output` whenever
there is any chance of confusing graph boundaries with module ports.

Preferred DFG API shape:

- keep boundary storage private inside `DFG`.
- expose intent-specific graph-boundary helpers such as `getGraphInput`,
  `getGraphOutput`, `forEachGraphInput`, and `forEachGraphOutput`.
- expose graph-boundary mutation helpers such as `createGraphInput`,
  `createGraphOutput`, `connectGraphOutput`, `adoptGraphInput`, and
  `adoptGraphOutput`.
- do not keep compatibility aliases like `input(...)` or
  `outputPlaceholder(...)`; use graph-named API entry points only.
- do not expose `getInputsMap`, `getOutputsMap`, or any signal-map equivalent.
- do not expose DFG APIs for module-owned concepts such as "all module signals",
  "debug-visible names", "VCD-visible values", or "assignment targets".

### Phase 1 work

- Replace DFG signal-map roots with explicit roots collected from Module
  bindings.
- Replace debug lookup through `DFG::signals` with lookup through module
  output/signal bindings.
- Replace elaboration assignment-target lookup through DFG signal/output maps
  with a frontend/module target lookup API.
- Keep DFG output-map iteration only where the code really means all graph
  sinks.
- Replace incorrect DFG output-map iteration with module output bindings where
  the code means module output ports.
- Make DFG boundary maps private and replace public map access with
  intent-specific `GraphInput`/`GraphOutput` helpers.

The detailed migration path for this phase is tracked in
`DFG_MAP_REFACTOR_PLAN.md`.

## Phase 2: unify module input/output/signal maps

### Rationale

At the module level, inputs, outputs, and signals are all named module values.
They share most of their representation:

- name
- type
- sync/domain metadata
- source-level identity
- DFG leaf bindings

The current three-map model makes them look like separate namespaces. That is
not the desired semantic model. The name should be unique in the module, and
input/output/signal should be a role attached to that named value.

The split also creates repetitive code. Many call sites need "all named module
values" and currently spell that as three loops over inputs, outputs, and
signals.

### Intended model

Use one authoritative module namespace:

```cpp
enum class ModuleNodeRole {
    Input,
    Output,
    Signal,
};

struct ModuleNode : SignalBase {
    ModuleNodeRole role;
    SyncType sync_type = AsyncSignal{};
    SignalBinding binding;
};

struct Module {
    std::map<std::string, ModuleNode> nodes;
    ...
};
```

The exact names can change, but the important point is that the role lives on
the element, not in three separate containers.

### Required helpers

The unified map should not make call sites less explicit. Add helpers/views for
the common intents:

- `findNode(module, name)`: any named module value.
- `findPort(module, name)`: input or output only.
- `inputNodes(module)`: input ports only.
- `outputNodes(module)`: output ports only.
- `internalNodes(module)`: internal nodes only.
- `drivenNodes(module)`: outputs plus internal signals.
- `namedValueNodes(module)`: inputs plus outputs plus signals.

These helpers are part of the design, not optional polish. Without them, the
single-map model would push ad hoc role checks into every call site.

### What this gains

- One authoritative module namespace.
- One place for shared fields and shared binding behavior.
- Fewer repeated "inputs, outputs, and signals" loops.
- Easier validation of duplicate names and role transitions.
- Clearer distinction between "all named module values" and "ports only".

### What this does not change

Inputs, outputs, and signals remain semantically different roles. Port-specific
code should still use port helpers. Simulation input loading, top IO domain
loading, submodule port connection, and external hierarchy serialization should
not blindly iterate every named node.

## Phase 2 execution plan

Phase 2 should be executed as three regression-clean implementation phases:

1. `MODULE_NODE_PHASE_1_UNIFIED_API.md`: add `ModuleNode`, `Module::nodes`,
   role-aware helpers, insertion helpers, and duplicate-name validation while
   keeping old maps as temporary compatibility storage.
2. `MODULE_NODE_PHASE_2_CALLSITE_MIGRATION.md`: migrate resolved-module call
   sites to the role-aware helpers by intent: ports, driven nodes, internal
   signals, or all named values.
3. `MODULE_NODE_PHASE_3_STORAGE_CLEANUP.md`: remove `Module::inputs`,
   `Module::outputs`, and `Module::signals`, enforce the single namespace, and
   add guardrails against reintroducing split resolved-module storage.

Each document is intended to be detailed enough for a planning agent to produce
a concrete implementation plan for that phase. Each phase should leave the tree
regression-clean before starting the next phase.

## Recommended order

This refactor has two phases:

1. Clean up DFG boundary maps.
2. Unify module named-value maps.

Phase 1 should happen first because it fixes the more dangerous ambiguity:
`DFG::outputs` means graph sinks, not module output ports. Once DFG maps have a
single clear meaning, Phase 2 can change the Module API without also changing
graph semantics.

Detailed order:

1. Replace suspicious DFG map iterations with Module binding iterations where
   they mean module values.
2. Rename surviving DFG boundary APIs to `GraphInput`/`GraphOutput` terminology
   and make the underlying maps private.
3. Remove the `DFG::signals` map and signal-map lookup APIs.
4. Keep `DFG::inputs` and `DFG::outputs` only as private graph boundary storage.
5. Introduce a single module named-node map with role helpers.
6. Convert call sites from `module.inputs` / `module.outputs` /
   `module.signals` to intent-specific helpers.

This order avoids combining two meanings of "input/output/signal" while both
models are still in flux.

## Out of scope

Small legacy metadata cleanups, such as `combo_deps` and `pure_combinational`,
are tracked separately in `docs/scratch/ir/legacy-module-metadata/PLAN.md`. They should
not be bundled into this refactor.
