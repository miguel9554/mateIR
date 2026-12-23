# Shared Library Simulator Design Notes

## Goal

The simulator should become a reusable shared library instead of a file-driven
tool embedded inside the compiler executable. The library should expose a clear
event-driven interface that can be called from multiple testbench environments:

- Verilator / SystemVerilog DPI
- CocoTB / Python
- SystemC
- Plain C or C++
- Future custom test frameworks

The compiler should remain responsible for parsing, elaboration, type/domain
analysis, DFG construction, and producing whatever simulator artifact the runtime
needs. The shared simulator library should be a deterministic runtime model with
metadata and observability.

## Non-Goals

The shared simulator library should not own testbench policy.

The following belong in clients or adapters, not in the core runtime:

- CSV stimulus loading
- CSV output recording
- VCD dumping policy
- Random stimulus generation
- Testbench clocks
- Scoreboards
- Assertions outside the model
- CLI argument parsing

Those can still exist as separate tools, but they should call the same runtime
API as external harnesses.

## Layers

The simulator architecture should have three conceptual layers.

### Compiled Model Artifact

The compiler produces an artifact that contains or references everything needed
to instantiate a model:

- Elaborated and inlined IR / DFG
- Top-level ports
- Port widths, signedness, and aggregate shape
- Clock domains
- Reset domains
- Input synchronization classification
- Output metadata
- Internal observable metadata
- Optional debug names / hierarchical paths

Initially, this artifact could be an in-memory `MateIR` passed by the current
compiler flow. Long term, it should be serializable or generated so the runtime
can be used without linking the entire compiler frontend.

There are two plausible long-term artifact strategies:

- Interpreted artifact: serialize enough IR for the shared library to load and
  interpret it.
- Generated model: emit C++ for a specific design and compile it into a shared
  object with the common simulator ABI.

The interpreted path is easier to iterate on. The generated path is likely
better for performance and packaging.

### Runtime Model Instance

A model instance owns all mutable simulation state:

- Current top-level input values
- Previous async input values for edge detection
- Flop / state values
- Internal DFG node values
- Current output values
- Runtime lookup maps for ports, clocks, resets, and observables

Multiple model instances should be independent. A caller should be able to
instantiate the same model more than once in the same process.

### Foreign Interface

The public shared-library boundary should be a C ABI, even if the implementation
is C++.

C++ ABI stability is not portable enough for Verilator, Python extensions,
SystemC integrations, or other foreign runtimes. The C ABI should use opaque
handles and explicit value buffers.

## Core API Shape

The exact names can change, but the runtime should expose this shape:

```c
typedef struct mate_model mate_model_t;

mate_model_t* model_init(const char* artifact_path,
                         const mate_model_config_t* config);

void model_destroy(mate_model_t* model);

int async_new_value(mate_model_t* model,
                    const char* signal_name,
                    const mate_value_t* new_value,
                    const mate_sync_update_t* sync_updates,
                    size_t sync_update_count,
                    mate_change_set_t* changed_outputs);

int model_get_output(mate_model_t* model,
                     const char* signal_name,
                     mate_value_t* out);

int model_get_internal(mate_model_t* model,
                       const char* observable_path,
                       mate_value_t* out);
```

`model_init()` creates a model instance in a known initial state.

`async_new_value()` is the only primitive that advances the model in response to
an asynchronous signal transition. Clocks, resets, and explicit async inputs are
driven through this function.

Synchronous input updates are bundled into the clock transition that samples
them. This gives precise ordering and avoids ambiguous "set input, then clock"
semantics.

Output and internal state can be observed either through the return change set or
through explicit query functions.

## Signal Classes

The runtime should distinguish top-level inputs by synchronization class.

### Async Inputs

Async inputs may change at arbitrary times. This includes:

- Clock inputs
- Reset inputs
- Inputs explicitly marked async

Async inputs are driven through `async_new_value()`.

### Sync Inputs

Sync inputs belong to a specific clock domain. They may only be updated as part
of an active clock transition for that domain.

If a sync input is omitted from a clock transition's update list, its previous
runtime value remains unchanged.

The runtime should reject attempts to update a sync input through a non-clock
async transition.

### Static Inputs

If static inputs remain part of the IR, their runtime semantics need a separate
decision. Options:

- Configure once at `model_init()`
- Treat as constants baked into the artifact
- Reject at simulator runtime until the compiler has lowered them

This should be decided explicitly before exposing the ABI.

## Event Semantics

The central contract is:

```text
async_new_value(signal, value, sync_updates)
```

means:

1. Update the async signal value.
2. Detect edges by comparing against the previous async value.
3. Determine active clock domains and active reset domains.
4. If this is an active clock edge, apply sync input updates for that clock
   domain.
5. Apply asynchronous reset edge behavior.
6. Update flops triggered by active clock domains, respecting active reset
   levels.
7. Re-evaluate combinational logic.
8. Return changed outputs and make all outputs/internal state queryable.

The ordering of steps 4, 5, and 6 is the most important behavioral contract.
The proposed rule is that sync input updates bundled with a clock transition are
the values sampled on that transition.

## Clock Transitions

For a clock transition:

```c
mate_sync_update_t updates[] = {
    { "in_valid", value_1 },
    { "in_data",  value_2 },
};

async_new_value(model, "clk", &one, updates, 2, &changes);
```

The runtime should:

- Update `clk`.
- Detect whether the transition matches the clock domain's active edge.
- Validate that every sync update belongs to a domain triggered by this clock
  edge.
- Apply those sync input values as the sampled values for this edge.
- Leave omitted sync inputs unchanged.
- Update flops in active clock domains.
- Recompute combinational logic.

If a clock input feeds multiple clock domains, all domains with matching active
edge semantics are active for that transition.

## Reset Semantics

Reset handling should be explicit in the artifact metadata:

- Reset source input
- Active level or active edge
- Associated flops
- Reset value
- Whether reset is asynchronous, synchronous, or both if such a distinction
  becomes necessary

The current simulator effectively treats reset domains as top-level async inputs
and checks reset activity when clocked flops update.

The shared-library design should preserve this minimum behavior:

- Reset input transitions are driven through `async_new_value()`.
- Async reset edges immediately update affected flop state.
- Clocked flop updates skip normal `d -> q` behavior when an associated reset
  domain is active.
- Initialization applies active reset levels at time zero.

Before implementation, confirm whether reset metadata needs to represent
sync-reset versus async-reset behavior separately.

## Initialization

`model_init()` should:

- Load or bind the compiled model artifact.
- Build runtime lookup maps.
- Initialize constants.
- Initialize flop values according to config.
- Initialize required async input values.
- Initialize sync input values.
- Apply active reset levels if configured initial async values assert reset.
- Evaluate combinational logic once.

Open question: should initial async and sync input values be mandatory config,
or should unspecified values default to zero? For deterministic foreign
testbenches, requiring explicit initialization may be better. For convenience,
zero defaults may be useful.

Flop initialization should be configurable:

- Random
- All zeros
- All ones
- Reset value where available
- Caller-provided state image, eventually

If random initialization is supported, the seed must be inspectable.

## Values

The ABI should not expose C++ `SimValue` directly.

Use an ABI-stable value representation, for example:

```c
typedef struct {
    uint32_t width;
    uint32_t flags;
    const uint64_t* words;
    size_t word_count;
} mate_value_t;
```

The ownership rules must be clear:

- For inputs, caller-owned buffers are read during the call.
- For outputs, the caller provides a buffer or receives a library-owned view
  valid until the next model call.

For early implementation, a simpler string-based API can coexist:

```c
int model_set_value_hex(...);
int model_get_value_bin(...);
```

That is slower but very convenient for Python, debugging, and tests.

## Observability

The runtime should support both push and pull observability.

### Push

`async_new_value()` may return a change set of outputs that changed as a result
of the event.

This is useful for event-driven harnesses.

### Pull

The caller should be able to query:

- Top-level outputs
- Top-level inputs
- Flop state
- Named internal DFG nodes
- Possibly all debug-marked observables

Example:

```c
model_get_output(model, "out_data", &value);
model_get_internal(model, "u_core.pc.q", &value);
```

Internal names should be stable enough to use in tests. If arbitrary DFG node
names are not stable, the compiler should emit a specific observable table with
explicit paths.

## Metadata API

Foreign testbenches need discovery. The shared library should expose model
metadata:

```c
size_t model_num_ports(mate_model_t* model);
int model_port_info(mate_model_t* model,
                    size_t index,
                    mate_port_info_t* out);

size_t model_num_observables(mate_model_t* model);
int model_observable_info(mate_model_t* model,
                          size_t index,
                          mate_observable_info_t* out);
```

Port metadata should include:

- Name
- Direction
- Width
- Signedness
- Sync class
- Clock domain if sync
- Edge if clock
- Reset polarity / edge if reset

Observable metadata should include:

- Stable path
- Width
- Signedness
- Kind: output, input, flop, internal node, debug node

## Error Handling

The C ABI should return status codes rather than throwing exceptions across the
boundary.

Suggested pattern:

```c
int rc = async_new_value(...);
const char* msg = model_last_error(model);
```

The C++ implementation can still throw internally, but the C wrapper should
catch exceptions and convert them to error codes.

Likely error cases:

- Unknown signal
- Width mismatch
- Invalid value encoding
- Sync input update outside a clock edge
- Sync input update on the wrong clock domain
- Missing required initial value
- Unsupported aggregate value through this ABI call
- Internal simulator error

## Time

The core runtime does not need to own time. External testbenches already have
their own simulation time.

`async_new_value()` should be ordered by the caller. The library only processes
events in call order.

Optional future extension:

```c
int async_new_value_at(..., uint64_t time_ps, ...);
```

This would be useful for VCD dumping inside an adapter, but it should not be
required for the core semantics.

## Relationship To Existing File-Based Simulator

The current simulator can become a client of the shared runtime:

- Read async input files.
- Read sync input files.
- Convert file events into `async_new_value()` calls.
- Bundle sync input samples with clock transitions.
- Query outputs and write text files.
- Optionally trace values to VCD.

This keeps existing CLI behavior while proving the library API against a known
client.

## Open Questions

- Should the first implementation load an interpreted artifact or generate a
  per-design shared object?
- Should initial input values default to zero or be explicitly required?
- How should aggregate values cross the C ABI?
- Should reset metadata distinguish synchronous and asynchronous reset behavior
  immediately?
- What is the stable naming scheme for internal observability?
- Should output change sets include only top-level outputs, or also selected
  internal observables?
- Do we need a batched async event API for multiple async transitions at the
  same foreign simulator timestamp?

## Implementation Direction

The first implementation should factor the current simulator into:

- A pure event-driven runtime model.
- A C++ API around that runtime.
- A C ABI wrapper around the C++ API.
- The existing file-based simulator rewritten as a client of the C++ API.

That gives a low-risk migration path: keep existing behavior working while the
new interface becomes the single semantic entry point.
