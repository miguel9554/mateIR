# Module node unification phase 1: unified API scaffolding

This phase covers the first step of Phase 2 from `README.md`: introduce the
resolved-module named-value model and role-aware APIs while keeping the existing
`Module::inputs`, `Module::outputs`, and `Module::signals` maps available as
compatibility storage.

The goal is to make the new API real enough that later phases can migrate call
sites by intent, without combining API design, semantic migration, and storage
removal in one regression cycle.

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

Add one authoritative resolved-module namespace API for inputs, outputs, and
internal signals, but do not require every call site to migrate in this phase.
The old maps may still exist temporarily so this phase can stay focused on
building the abstraction and validating its invariants.

After this phase, code should be able to ask explicit module-level questions:

- find any named module value.
- find only ports.
- iterate input ports only.
- iterate output ports only.
- iterate internal signals only.
- iterate driven named values, meaning outputs plus internal signals.
- iterate all named module values.

## Intended model

Resolved module inputs, outputs, and signals are one namespace with a role on
each element:

```cpp
enum class ModuleNodeRole {
    Input,
    Output,
    Signal,
};

struct ModuleNode : SignalBase {
    ModuleNodeRole role = ModuleNodeRole::Internal;
    SyncType sync_type = AsyncSignal{};
    SignalBinding binding;
    void print(std::ostream& os) const;
};

struct Module {
    std::map<std::string, ModuleNode> nodes;
    ...
};
```

The exact names may change, but the semantic requirements should not:

- one map owns the resolved module named-value namespace.
- role is data on the element, not implied by the container.
- the DFG is not involved in deciding module named-value role.
- unresolved frontend declaration lists can remain split; they are syntax/input
  collection, not the resolved IR namespace.

## Compatibility policy

This phase may keep these existing fields temporarily:

```cpp
std::map<std::string, Signal> inputs;
std::map<std::string, Signal> outputs;
std::map<std::string, Signal> signals;
```

Compatibility is allowed only to keep the tree compiling during API
introduction. It should not be treated as the desired model.

Acceptable temporary approaches:

- keep `Signal` as an alias for `ModuleNode` while call sites migrate.
- populate `Module::nodes` from the old maps after resolution.
- use insertion helpers that populate both `nodes` and the old role map.
- keep old map users unchanged outside central helper implementation.

Avoid these in this phase:

- large mechanical migrations across the whole tree.
- deleting old maps.
- changing unresolved frontend structs.
- changing DFG graph-boundary semantics or APIs.

## Required helpers

Add role predicates:

```cpp
bool isInputNode(const ModuleNode& node);
bool isOutputNode(const ModuleNode& node);
bool isSignalNode(const ModuleNode& node);
bool isPortNode(const ModuleNode& node);
bool isDrivenNode(const ModuleNode& node);
```

Add lookup helpers:

```cpp
ModuleNode* findNode(Module& module, const std::string& name);
const ModuleNode* findNode(const Module& module, const std::string& name);

ModuleNode* findPort(Module& module, const std::string& name);
const ModuleNode* findPort(const Module& module, const std::string& name);

ModuleNode* findInputNode(Module& module, const std::string& name);
const ModuleNode* findInputNode(const Module& module, const std::string& name);

ModuleNode* findOutputNode(Module& module, const std::string& name);
const ModuleNode* findOutputNode(const Module& module, const std::string& name);

ModuleNode* findSignalNode(Module& module, const std::string& name);
const ModuleNode* findSignalNode(const Module& module, const std::string& name);
```

Add iteration helpers. They may be callback helpers rather than C++ view types:

```cpp
template <typename Fn>
void forEachInputNode(Module& module, Fn&& fn);

template <typename Fn>
void forEachOutputNode(Module& module, Fn&& fn);

template <typename Fn>
void forEachSignalNode(Module& module, Fn&& fn);

template <typename Fn>
void forEachDrivenNode(Module& module, Fn&& fn);

template <typename Fn>
void forEachNamedValueNode(Module& module, Fn&& fn);
```

Add const overloads for each iteration helper. Use a consistent callback shape:

```cpp
(const std::string& name, ModuleNode& node)
```

or for const overloads:

```cpp
(const std::string& name, const ModuleNode& node)
```

The helper names should stay role-explicit. Avoid generic helpers that force
callers to inline role checks at every use site.

## Construction and validation helpers

Add insertion helpers that enforce one namespace even while old maps still
exist:

```cpp
ModuleNode& addModuleNode(Module& module, ModuleNode node);
ModuleNode& addInputNode(Module& module, ModuleNode node);
ModuleNode& addOutputNode(Module& module, ModuleNode node);
ModuleNode& addSignalNode(Module& module, ModuleNode node);
```

Expected behavior:

- set the requested role before insertion.
- reject duplicate names across all roles.
- keep compatibility maps synchronized if old maps remain.
- preserve existing source names and types.
- preserve existing binding behavior.

Add a validation helper if it keeps construction simpler:

```cpp
void validateModuleNodeNamespace(const Module& module);
```

It should diagnose:

- duplicate names across old maps, if old maps still exist.
- mismatched role between `nodes` and a compatibility role map.
- missing mirrored entries, if mirroring is used.

## Binding helper updates

Update central binding helpers to accept the new type. Existing function names
may stay if that reduces churn in this phase:

- `signalLeaves`
- `scalarSignalNode`
- `signalLeafRefs`
- `findSignalLeafRef`
- `findModuleOutputOrSignalLeaf`
- `findModuleNamedLeaf`
- `findModuleDebugLeafNode`
- `collectModuleRoots`
- `syncKind(const Signal&)`

If `Signal` remains as an alias for `ModuleNode`, the implementation can change
without touching every caller. If not, update signatures to `ModuleNode` and
keep wrappers only where they materially reduce phase size.

The helper internals should start using the new namespace where practical:

- `findModuleOutputOrSignalLeaf` should mean driven nodes.
- `findModuleNamedLeaf` should mean all named value nodes.
- `collectModuleRoots` should use role checks for input/output/signal
  selections.

## Scope

Primary files:

- `src/mateir/module.h`
- `src/mateir/module.cpp`

Likely secondary files:

- `src/frontends/systemverilog/passes/elaboration.cpp`, only enough to populate
  `nodes` or call insertion helpers during resolved module construction.
- tests or fixtures that compile against `Signal` or module helper signatures.

Out of scope:

- replacing all `.inputs`, `.outputs`, and `.signals` reads.
- deleting old maps.
- changing `UnresolvedModule` declaration storage.
- changing DFG boundary APIs.
- changing simulator, VCD, JSON, or domain behavior except through central
  helpers if unavoidable.

## Implementation sketch

1. Add `ModuleNodeRole` and `ModuleNode` next to the current signal structures.
2. Decide whether `Signal` is temporarily aliased to `ModuleNode` or replaced
   immediately.
3. Add `Module::nodes` while keeping old maps temporarily.
4. Add role predicates, lookup helpers, iteration helpers, and insertion
   helpers.
5. Update binding helper implementations to work with `ModuleNode`.
6. Update resolved module construction so `nodes` is populated with correct
   roles.
7. Add duplicate-name validation and call it at the end of resolved module
   construction or before major passes begin.
8. Keep serialized/debug output unchanged unless the existing implementation
   naturally routes through updated helpers.

## Risks

- If `nodes` and old maps are mirrored, stale entries can diverge. Add explicit
  validation instead of trusting conventions.
- A temporary `using Signal = ModuleNode` reduces churn but can hide conceptual
  cleanup. This is acceptable in phase 1 but should be removed or revisited in
  phase 3.
- Insertion order may change if JSON/printing starts using `nodes`. Preserve
  existing external shape and ordering where tests or downstream tools depend on
  it.
- Duplicate names may already exist in edge cases. If validation exposes this,
  decide whether to error immediately or document a compatibility exception for
  the next phase. Prefer erroring if the source language namespace should reject
  it.

## Acceptance criteria

- `Module::nodes` exists and is populated for resolved inputs, outputs, and
  signals.
- Every `ModuleNode` has the correct `ModuleNodeRole`.
- Required lookup and iteration helpers exist with const and mutable forms.
- Duplicate names across module inputs, outputs, and signals are detected.
- Existing old-map call sites still compile.
- Existing external JSON/VCD/simulator behavior is unchanged.
- `cmake --build --preset sanitized --parallel` passes.
- `tests/regression.py` passes.
