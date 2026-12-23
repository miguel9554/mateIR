# Simulator Runtime Refactor Plan

> Obsolete note: `mate --simulate` and the legacy vector simulator
> (`tools/mate-vector-simulator`) were removed. References to them below are
> historical; the DPI flow is the validation path.

## Motivation

The long-term goal is for the simulator backend to emit a reusable RTL
simulation library for a compiled design. That generated library should expose a
runtime interface that can be consumed by multiple environments: a standalone
file-driven runner, SystemVerilog DPI, cocotb, Verilator integrations, or other
test frameworks.

The current simulator does not yet have that boundary. The command-line
`--simulate` flow receives SystemVerilog sources and stimulus files, lowers the
sources to `MateIR`, and then runs simulation inside one implementation that
mixes several concerns:

- file-based stimulus loading
- timeline construction
- async edge detection
- sync input advancement
- flop state updates
- reset handling
- DFG evaluation
- output recording
- VCD and debug trace emission

Before adding code generation, this refactor introduces the runtime boundary
that generated code will later implement. The existing flow must remain
available and behavior-compatible:

```text
mate --simulate <sources> --inputs-dir <dir> --output-dir <dir>
```

The difference is internal. The file-driven simulator should become a harness
that consumes a runtime-like DUT object. The first implementation of that DUT
object will still be MateIR-backed and interpreted. Later, the same conceptual
interface can be implemented by generated C++ code and compiled into a static or
shared library.

## End Goal Of This Refactor

At the end of this refactor, the simulator should be split into two clear
layers:

```text
File-driven simulator harness
  - loads stimulus files
  - resolves names to runtime handles
  - drives async/clock/reset events
  - records outputs
  - emits VCD/debug artifacts

MateIR-backed runtime
  - owns mutable DUT state
  - exposes a dynamic runtime interface derived from MateIR
  - handles input values, clocks, resets, flops, and output queries
  - exposes observability for outputs, internal signals, flop inputs, flop
    state, and other debug-visible values
  - internally evaluates the existing DFG representation
```

This stage does not generate C++ model code. It validates the library-style
runtime interface dynamically on real `MateIR` designs while keeping the current
CLI simulation workflow.

The concrete runtime API contract should live in a separate document:

```text
docs/scratch/sim/runtime-api-contract.md
```

This plan describes the implementation milestones. The API contract document
should describe the stable boundary that the file simulator consumes and that
future generated runtimes must match. As of Milestone 2, that document exists
as a draft that captures the dynamic metadata and handle categories introduced
by this phase.

Every milestone below must end with a clean regression. If testing reveals
unrelated failures, stop and report them before fixing anything outside the
milestone scope.

## Milestone 1: Separate Harness Concepts Internally

Goal: make the current simulator easier to split without changing behavior.

Implementations should reorganize the current simulator code so the file/test
harness concerns and runtime/model concerns are identifiable, even if they still
live in the same class or files.

Harness/testbench-policy responsibilities include:

- building the async timeline from stimulus files
- loading sync input files
- advancing through time batches
- recording outputs
- writing output files
- progress reporting
- VCD/debug trace policy

Runtime/model responsibilities include:

- initializing DUT state
- setting top input values
- detecting active clock and reset edges
- applying reset behavior
- applying clocked flop updates
- evaluating combinational logic
- reading output values

Expected changes:

- Move or group methods and data members so these responsibilities are explicit.
- Add small helper methods where they reduce coupling.
- Preserve current CLI options, output files, debug artifacts, and VCD behavior.
- Preserve current simulator semantics, including any existing quirks.

Do not change:

- public command-line behavior
- stimulus file format
- output file format
- VCD/debug artifact paths or contents, except for unavoidable ordering changes
  that are proven equivalent
- flop/reset/clock semantics

Regression requirement:

- Full project regression must pass or match the known baseline exactly.

## Milestone 2: Introduce Dynamic Runtime Metadata

Goal: derive a generic runtime interface description from `MateIR`.

Add an internal metadata structure, for example `MateIRRuntimeMetadata`,
`RuntimeInterface`, or a similarly clear name. This structure should describe
the runtime-facing interface of the compiled design:

- top inputs
- top outputs
- observable values, including outputs, internal signals, flop D inputs, flop Q
  state, and any other values required by existing debug/VCD tooling
- async inputs
- sync inputs and their clock domains
- clocks
- resets
- flops
- flop D/Q leaf bindings
- output leaf bindings
- any lookup tables needed to resolve names to runtime handles
- any lookup tables needed to resolve observable names/paths to runtime handles

This metadata must be built from `MateIR` and `Module` data structures. Follow
the project invariant: when discovering ports, signals, flops, and bindings,
iterate `Module` data structures and bindings, not DFG maps. The DFG may be
used for combinational evaluation order and node references, but it is not the
source of truth for interface discovery.

Expected changes:

- Add metadata construction from the top `Module`.
- Add validation that discovered runtime inputs/outputs/flops are consistent
  with existing simulator assumptions.
- Add metadata for observability handles. Existing output recording can use
  output handles, while VCD/debug tooling should be able to resolve internal
  observable values without reaching into harness-owned DFG state.
- Prefer explicit failures on inconsistent or unsupported states.
- Keep the existing simulator execution path using the old data flow if that is
  simpler for this milestone.
- Start or update `docs/scratch/sim/runtime-api-contract.md` to document the Milestone 2
  metadata boundary. At this point the document may be a draft, but it should
  identify the expected handle categories and metadata queries, including
  observable handles.

Do not change:

- simulator event execution behavior
- output recording behavior
- VCD/debug behavior
- command-line behavior

Regression requirement:

- Full project regression must pass or match the known baseline exactly.
- Any metadata validation failure on an existing passing test is a milestone
  blocker unless the test exposes a real pre-existing bad state.

## Milestone 3: Add A MateIR-Backed Runtime Object

Goal: create the mutable DUT-like object that the file simulator will
eventually consume.

Introduce a runtime object, for example `MateIRRuntime`, that owns mutable
simulation state for one DUT instance and exposes a dynamic runtime-style
interface. This object is the interpreted equivalent of the future generated
runtime library.

The first interface can use dynamic handles and `SimValue` values rather than
generated strongly typed structs. For example:

```cpp
class MateIRRuntime {
public:
    void init(...);
    void setAsyncInput(InputId input, const SimValue& value);
    void clockEdge(ClockId clock, std::span<const InputUpdate> syncInputs);
    void resetEdge(ResetId reset, Edge edge);
    void updateOutputs();
    SimValue getOutput(OutputId output) const;
    SimValue getObservable(ObservableId observable) const;
};
```

The exact API can differ, but it should clearly represent:

- initialization
- async input changes
- clock edge events with sampled sync input updates
- reset edge events
- output update/query
- observable value query

Expected changes:

- Move mutable DUT state ownership into the runtime object where practical.
- Reuse current DFG evaluation, flop maps, reset assignment, and D-to-Q copy
  logic rather than rewriting semantics.
- Keep implementation MateIR-backed and interpreted.
- Allow the existing simulator to instantiate and call the runtime object, even
  if some behavior is still delegated through compatibility methods.
- Update `docs/scratch/sim/runtime-api-contract.md` so it documents the runtime methods
  introduced in this milestone, including initialization, event entry points,
  output queries, observable queries, and error behavior.

Do not change:

- current CLI simulation workflow
- stimulus and output file formats
- externally visible simulation semantics
- VCD/debug behavior unless specifically routed through stable runtime accessors

Regression requirement:

- Full project regression must pass or match the known baseline exactly.
- Add targeted tests only if they directly exercise the new runtime boundary and
  do not change existing behavior.

## Milestone 4: Move Edge Semantics Into The Runtime

Goal: make the runtime responsible for RTL event semantics.

After this milestone, the harness should no longer directly implement core RTL
state transitions. The runtime should own the behavior for:

- updating async input values
- detecting active clock edges
- detecting active reset edges
- validating sync input updates against active clock domains
- applying reset updates
- applying clocked flop updates
- evaluating combinational logic at the appropriate points
- making outputs queryable after events
- making observable values queryable after events, including internal signals
  and flop D/Q values

The harness may still batch file events by time and decide which stimulus values
to provide, but it should not copy flop D values to Q values, apply reset values
to flops, or evaluate DFG nodes directly.

Expected changes:

- Move active clock/reset detection into `MateIRRuntime` or a runtime-owned
  helper.
- Move reset application and clocked flop commit into runtime methods.
- Define and document event ordering in code comments near the runtime event
  entry point.
- Reflect the same event ordering in `docs/scratch/sim/runtime-api-contract.md`.
- Document when observable values are valid. At minimum, observables must be
  queryable after initialization and after every runtime event that updates
  state or inputs.
- Preserve current behavior unless an existing ordering bug is intentionally
  fixed in a separate, targeted change.

Do not change:

- file stimulus semantics unless required to preserve existing behavior through
  the new runtime API
- output/VCD/debug formats
- command-line behavior

Regression requirement:

- Full project regression must pass or match the known baseline exactly.
- Add direct runtime tests for event ordering if practical, especially around
  clock edges with sampled sync inputs and async reset edges.

## Milestone 5: Make The File Simulator A Pure Adapter

Goal: complete the architectural split.

At this point the file-driven simulator should be a client of `MateIRRuntime`.
It should not need to know how flops, resets, or DFG evaluation are implemented.
Its job is to adapt the existing CLI/file workflow to the runtime interface.

The file simulator should:

- load stimulus files
- resolve input/output/clock/reset names to runtime handles
- build or stream event batches
- call runtime event methods
- query runtime outputs
- query runtime observables for VCD/debug/internal tracing
- record outputs
- drive VCD/debug emission through runtime-provided observability where needed

The runtime should:

- own DUT state
- own MateIR-backed execution semantics
- expose output/internal observability required by existing debug tools,
  including internal signals, flop inputs, and flop state
- fail loudly on invalid runtime calls or unsupported states

Expected changes:

- Remove direct DFG/flop mutation from the file simulator.
- Route output reads through runtime APIs.
- Route VCD/debug trace data through runtime APIs or clearly isolated
  observability hooks.
- Remove direct harness reads of internal DFG values where a runtime observable
  query can be used instead.
- (Obsolete: `--simulate` was removed; the DPI flow is the end-to-end validation path.)
- Finalize `docs/scratch/sim/runtime-api-contract.md` for the interpreted runtime. It
  should be specific enough that a future generated runtime can implement an
  equivalent boundary, including observability, without depending on
  file-simulator internals.

Do not change:

- command-line flags
- input/output directory conventions
- text output format
- VCD/debug artifact behavior
- regression expectations

Regression requirement:

- Full project regression must pass or match the known baseline exactly.
- The file simulator should now be replaceable, in principle, by another client
  such as DPI or cocotb without changing runtime execution semantics.

## Notes For Future Codegen Work

This refactor intentionally stops before code generation. Once the runtime
boundary is stable, a future backend can generate design-specific C++ with a
structure similar to `simulator-library-example`:

```text
generated stateless logic functions
  - compute flop inputs
  - apply clock/reset transitions
  - compute outputs

generated mutable runtime wrapper
  - owns state
  - exposes clock/reset/output methods
  - exposes observable value queries

adapter layer
  - DPI, cocotb, Verilator, standalone runner
```

The interpreted `MateIRRuntime` from this plan is the semantic reference for
that generated implementation.
