# DFG map refactor migration plan

This plan covers only the DFG map cleanup from the named-node boundary refactor.
It does not include the later module input/output/signal map unification.

The goal is to make DFG boundary maps impossible to misuse as the module
namespace:

- module-visible values are reached through `Module`, `SignalBinding`, and
  `FlopBinding`.
- graph boundaries are reached through DFG APIs named in `GraphInput` and
  `GraphOutput` terms.
- `DFG::signals` and signal-map lookup APIs disappear.
- `DFG::inputs` and `DFG::outputs` remain only as private graph-boundary
  storage.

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

## Phase 1: Move module-level consumers off DFG maps

### Objective

Replace DFG map iteration and lookup where the caller means module-visible
values. This phase should not change DFG APIs yet; it is a behavioral cleanup
that reduces blast radius before the API hardening.

### Scope

- `src/sim/simulator.cpp`
- `src/frontends/systemverilog/systemverilog_pipeline.cpp`
- `src/frontends/systemverilog/passes/flop_resolve.cpp`
- `src/frontends/systemverilog/passes/global_domain_resolve.cpp`
- focused tests or fixtures for simulator output/debug behavior, if existing
  coverage is weak

### Implementation sketch

- Change `Simulator::recordOutputs()` to iterate `module_.outputs` and record
  leaves from `Signal::binding`.
- Resolve debug node specs through module outputs/signals and their bindings.
  If debug should support flop `.d` or `.q`, add an explicit flop path rather
  than finding them through generic DFG output/input maps.
- Split the flop-resolve clock/reset dependency check into explicit root sets:
  module outputs, module signals, and flop `.d` leaves where functional flop
  logic is intended.
- Move global-domain local-node lookup toward module binding lookup. Keep
  explicit DFG graph-boundary lookup only for known `.d` / `.q` cases or other
  genuinely graph-boundary references.

### Risks

- Debug paths may currently accept names that are really graph sinks, especially
  flop `.d` names. Decide whether those remain supported through explicit flop
  syntax.
- Unpacked arrays have multiple leaves. Code that previously expected one DFG
  node must either iterate leaves or reject multi-leaf debug/output requests
  deliberately.
- Simulator output filenames must remain module-output names, not leaf-internal
  graph names unless the existing output format already expands leaves.

### Acceptance criteria

- No simulator output recording path iterates `getOutputsMap()`.
- Debug lookup no longer uses `getSignalNode`, `hasSignal`, or DFG signal-map
  APIs.
- Flop-resolve diagnostics distinguish module-visible roots from flop `.d`
  roots.
- `tests/regression.py` passes.

## Phase 2: Introduce explicit graph-boundary APIs

### Objective

Add the new public DFG API shape without removing the old APIs yet. This makes
the intended graph-boundary meaning explicit and lets call sites migrate
incrementally.

### Scope

- `src/mateir/dfg.h`
- `src/mateir/dfg.cpp`, if helper definitions are moved out of the header
- `src/frontends/systemverilog/passes/dfg_inline.cpp`
- `src/frontends/systemverilog/passes/flop_resolve.cpp`
- `src/sim/simulator.cpp`, for top input graph updates
- any tests that compile against DFG helpers directly

### Implementation sketch

- Add graph-boundary accessors with names such as:

```cpp
DFGNode* getGraphInput(const std::string& instance_path,
                       const std::string& name) const;
DFGNode* getGraphOutput(const std::string& instance_path,
                        const std::string& name) const;
bool hasGraphInput(const std::string& instance_path,
                   const std::string& name) const;
bool hasGraphOutput(const std::string& instance_path,
                    const std::string& name) const;
```

- Add narrow iteration helpers instead of exposing maps:

```cpp
void forEachGraphInput(auto&& fn) const;
void forEachGraphOutput(auto&& fn) const;
```

- Add mutation helpers with graph-boundary names:

```cpp
DFGNode* createGraphInput(...);
DFGNode* createGraphOutput(...);
void connectGraphOutput(...);
void adoptGraphInput(DFGNode* node);
void adoptGraphOutput(DFGNode* node);
```

- Initially implement old APIs as wrappers around the new APIs where possible,
  so this phase stays mechanical.
- Convert clearly correct graph-boundary users to the new names:
  - flop `.d` and `.q` lookup in flop resolve
  - DFG inlining adoption of child `.d` / `.q` boundaries
  - simulator input updates sourced from `module_.inputs`

### Risks

- A templated `forEachGraph*` helper in `dfg.h` can increase compile errors if
  callback signatures are inconsistent. Keep callback shape simple:
  `(const std::string& key, DFGNode* node)`.
- Old and new names coexisting can hide missed migrations. Track them with
  `rg` at the end of the phase.

### Acceptance criteria

- Correct graph-boundary call sites use `GraphInput` / `GraphOutput` API names.
- Legacy map/signal namespace APIs are removed from public DFG usage.
- `tests/regression.py` passes.

## Phase 3: Remove DFG signal namespace

### Objective

Delete `DFG::signals` as a graph-owned namespace and replace every remaining
DFG signal-map use with module bindings, local elaboration bindings, or direct
DFG node pointers.

### Scope

- `src/mateir/dfg.h`
- `src/mateir/dfg.cpp`
- `src/frontends/systemverilog/passes/elaboration.cpp`
- `src/frontends/systemverilog/passes/dce.cpp`
- `src/frontends/systemverilog/passes/constant_fold.cpp`
- `src/frontends/systemverilog/passes/condition_normalization.cpp`
- `src/frontends/systemverilog/passes/type_propagation.cpp`
- `src/frontends/systemverilog/passes/global_domain_resolve.cpp`
- `src/frontends/systemverilog/systemverilog_pipeline.cpp`
- `src/mateir/module.h` and `src/mateir/module.cpp`, if shared binding/root
  helpers are added there
- any DFG JSON/debug code that serializes signal maps

### Implementation sketch

- Introduce a small root collection helper before changing traversal passes.
  It should collect:
  - graph outputs, when all graph sinks are roots.
  - module output leaves.
  - module signal leaves that must survive/debug/dump.
  - flop `.d` and `.q` leaves when required by the pass.
  - parameters/localparams and existing `extraRoots`.
- Change DCE, constant folding, and condition normalization to consume explicit
  root sets instead of `getSignalsMap()`.
- For type propagation, prefer direct all-node traversal if all nodes need type
  propagation anyway; otherwise use the same explicit root collector.
- In elaboration, replace assignment-target lookup through
  `hasSignal`/`getSignalNode`/`connectSignal` with a frontend target API that
  resolves:
  - generate-scope locals from `ResolutionContext::local_signals`.
  - module outputs/signals from `ctx.thisModule` bindings.
  - flop `.d` targets explicitly when assigning sequential logic.
- Delete public DFG signal APIs:
  - `getSignalNode`
  - `hasSignal`
  - `getSignalsMap`
  - `connectSignal`
- Remove the `signals` map field from `DFG`.
- Keep `DFGOp::SIGNAL` only if elaboration still needs a driven placeholder
  node kind. The node kind must no longer imply a graph-owned signal namespace.

### Risks

- Elaboration currently relies on DFG maps as an assignment-target namespace in
  many helper paths. This is the highest-risk phase and should be reviewed by
  searching every `hasSignal`, `getSignalNode`, and `connectSignal` use.
- DCE may delete internal named values if module signal leaves are not added as
  explicit roots.
- Constant-fold/normalization passes may revisit dead orphan behavior if root
  collection changes traversal order.

### Acceptance criteria

- `rg "getSignalsMap|getSignalNode|hasSignal|connectSignal" src` has no
  external call sites and no live DFG API definitions.
- `DFG` no longer stores a `signals` map.
- Module-visible signal retention is driven by module bindings or explicit
  roots.
- `tests/regression.py` passes.

## Phase 4: Make graph-boundary storage private

### Objective

Prevent future regressions by removing public map access and forcing callers to
choose either module bindings or explicit graph-boundary APIs.

### Scope

- `src/mateir/dfg.h`
- `src/mateir/dfg.cpp`
- remaining users of:
  - `getInputsMap`
  - `getOutputsMap`
  - `getInputNode`
  - `getOutputNode`
  - `hasOutput`
  - `connectOutput`
  - `adoptInput`
  - `adoptOutput`

### Implementation sketch

- Move `DFG::inputs` and `DFG::outputs` to the private section of `DFG`.
- Delete public map-returning APIs:
  - `getInputsMap`
  - `getOutputsMap`
- Delete or deprecate old bare-name helpers:
  - `getInputNode`
  - `getOutputNode`
  - `hasOutput`
  - `connectOutput`
  - `adoptInput`
  - `adoptOutput`
- Keep only graph-named helpers:
  - `getGraphInput`
  - `getGraphOutput`
  - `hasGraphInput`
  - `hasGraphOutput`
  - `forEachGraphInput`
  - `forEachGraphOutput`
  - `connectGraphOutput`
  - `adoptGraphInput`
  - `adoptGraphOutput`
- Audit any remaining graph-boundary iteration. If the caller is not explicitly
  about graph sources or graph sinks, move it back to `Module`.

### Risks

- Some code in `DFG` itself may rely on direct map access; keep internal helper
  methods small and use private access internally.
- Existing comments and debug output may still say "input/output" without
  clarifying graph vs module. Fix comments in touched code so new users do not
  copy old terminology.

### Acceptance criteria

- `rg "getInputsMap|getOutputsMap" src` returns no results.
- `rg "getInputNode|getOutputNode|hasOutput|connectOutput|adoptInput|adoptOutput" src`
  returns no results outside compatibility comments, or only intentional
  internal aliases if the aliases are private.
- `DFG::inputs` and `DFG::outputs` are private.
- `tests/regression.py` passes.

## Phase 5: Cleanup, guardrails, and documentation

### Objective

Remove migration leftovers and add guardrails so the old DFG-map ambiguity does
not reappear.

### Scope

- `src/mateir/dfg.h`
- `src/mateir/dfg.cpp`
- `docs/scratch/ir/named-node-boundaries/README.md`
- `docs/scratch/ir/named-node-boundaries/dfg-map-audit.md`
- this plan
- optional lightweight scripts/tests that enforce API naming expectations

### Implementation sketch

- Remove temporary compatibility wrappers left from Phase 2.
- Update DFG comments to use graph-boundary terminology.
- Keep JSON/DOT op labels stable unless a separate migration is requested.
- Update `dfg-map-audit.md` to mark resolved call sites and document any
  intentional remaining graph-boundary iteration.
- Add a source-level regression guard that rejects:
  - public `getInputsMap` / `getOutputsMap`
  - any `getSignalsMap`, `getSignalNode`, `hasSignal`, or `connectSignal`
  - compatibility wrapper calls such as `graph.input(...)` and
    `graph.outputPlaceholder(...)`
- Keep this guard focused on API shape, not formatting.

### Risks

- Overly broad source checks can block legitimate internal DFG implementation
  code. If added, make the allowlist explicit and small.
- Renaming JSON labels can perturb snapshots or downstream tools. Keep external
  serialized shapes stable unless there is a deliberate migration note.

### Acceptance criteria

- No public API exposes DFG boundary map references.
- No DFG signal namespace remains.
- Documentation reflects the final API and marks the audit as resolved or
  intentionally deferred by call site.
- `tests/regression.py` passes.

## Final expected state

- Code that needs module values iterates `Module` and reads bindings.
- Code that needs graph boundaries uses `GraphInput` / `GraphOutput` APIs.
- DFG boundary storage is private.
- DFG has no signal map and no signal namespace APIs.
- DFG output iteration means all graph sinks, including flop `.d` leaves.
- DFG input iteration means all graph sources, including flop `.q` leaves.
- The later module-map unification can proceed without also changing DFG
  boundary semantics.
