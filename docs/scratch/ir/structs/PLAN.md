# Struct Support Implementation Plan

This plan implements the struct support described in `docs/scratch/ir/structs/SPEC.md`.
Each phase is intended to be executable by a fresh agent that first reads the
spec and this plan. Keep phases regression-clean: every phase should compile and
pass the relevant regression suite before moving on.

Before planning or implementing a phase, also read
`docs/scratch/ir/structs/IMPLEMENTATION_NOTES.md` for code pointers and existing
precedents. That file is a handoff guide, not a behavioral spec.

For phase planning prompts, use:

```bash
python3 get_prompt.py --structs <phase>
```

The generated prompt asks the agent to produce a concrete implementation plan
for the phase. It is intentionally a planning prompt, not an execution prompt.
To reduce repeated context, phase agents should read this introduction and their
assigned phase section first. They should read other phase sections only when
their phase explicitly needs compatibility context.

Tests that add new fixtures must be created with:

```bash
python3 tools/new_test.py <test_name>
```

If a phase adds or changes a Verilator-driven testbench, the testbench must
follow `tests/testbench.md`.

## Phase 1: Type Model and Rejections

Goal: introduce named struct typedef recognition and reject unsupported struct
uses cleanly before any DFG lowering changes.

Tasks:

- Add frontend collection of `typedef struct` and `typedef struct packed`
  declarations in modules and packages.
- Add a named user-defined struct type representation in the module/type layer.
  It should record typedef name and fields in declaration order.
- Do not encode packed vs unpacked struct as a distinct IR concept. Packedness
  may exist transiently in frontend resolution only for legality checks.
- Reject anonymous struct declarations.
- Reject struct fields that are unpacked arrays.
- Reject member initializers/default values.
- Reject unions if encountered through the same syntax path.
- Reject use of struct types in expressions/assignments until later phases
  implement them.

Tests:

- Add a rejection test for anonymous structs.
- Add a rejection test for a struct with an unpacked array field.
- Add a small acceptance/diagnostic test proving named typedef struct
  declarations are recognized without crashing, even if full usage is not yet
  supported.

Clean regression:

- Existing tests pass.
- New rejection tests fail for the expected reason.

## Phase 2: Aggregate Metadata and Leaf Binding

Goal: represent struct-typed module objects and local variables as aggregate
bindings over ordinary DFG leaves.

Tasks:

- Extend module-level binding metadata to map structured aggregate paths to DFG
  leaves.
- Add path elements for at least `Field(name)` and `Index(value)`.
- Flatten struct objects into one DFG leaf per scalar or packed field.
- Flatten arrays of structs using outer array declaration order first, then
  struct field declaration order recursively.
- Support nested named structs.
- Use dot/index display names for leaves, for example:

  ```text
  pkt.header.opcode
  fifo[1].data
  ```

  but make the structured binding metadata authoritative.
- Ensure leaf DFG nodes carry the field leaf type, not the aggregate struct type.

Tests:

- Add a named struct signal test and inspect generated DFG JSON for field leaves.
- Add an array-of-structs test and verify deterministic leaf names/order.
- Add a nested-struct test and verify recursive flattening.

Clean regression:

- Existing tests pass.
- New tests pass through frontend/DFG generation.

## Phase 3: Field Access and Field Assignment

Goal: support reading and writing individual struct fields.

Tasks:

- Resolve member access expressions such as `pkt.opcode` through aggregate
  binding metadata.
- Resolve member access after an array index, such as `fifo[i].opcode` where
  `i` is static.
- Support assignments to scalar/packed fields.
- Support reading fields anywhere the selected field type is already supported.
- Reject field access to unknown fields with a source-located diagnostic.
- Reject dynamic indexing into arrays of structs unless existing array support
  can lower it cleanly for the selected field.

Tests:

- Add a test assigning struct fields from inputs and driving outputs from fields.
- Add a test for static array-of-struct element field access.
- Add a rejection test for an unknown field.

Clean regression:

- Existing tests pass.
- New tests pass, including generated DFG/simulation validation where applicable.

## Phase 4: Whole-Struct Assignment and Type Compatibility

Goal: lower whole-struct assignments into per-leaf assignments.

Tasks:

- Support `a = b` when `a` and `b` have the same struct typedef name.
- Lower whole-struct assignment to leafwise assignment in deterministic leaf
  order.
- Support whole assignment for arrays of structs when shapes and typedef names
  match.
- Reject assignment between different struct typedef names, even if structurally
  identical.
- Reject struct/vector assignment in both directions.
- Preserve existing partial write and branch merge behavior for field leaves.

Tests:

- Add same-typedef whole assignment test.
- Add array-of-struct whole assignment test if feasible within existing array
  assignment machinery.
- Add rejection test for different typedef names with identical shape.
- Add rejection test for struct/vector assignment.

Clean regression:

- Existing tests pass.
- New whole-assignment and rejection tests pass.

## Phase 5: Struct Conditionals and Branch Merges

Goal: support fieldwise muxing for struct-valued conditional expressions and
procedural branch merges.

Tasks:

- Support conditional expression `sel ? a : b` when both arms have the same
  struct typedef name.
- Lower the conditional expression into one `MUX` per leaf.
- Ensure procedural `if` / `case` branch merges over struct variables operate
  leafwise.
- Reject conditionals whose arms have incompatible struct typedef names.
- Reject attempts to use a whole struct as a boolean condition.

Tests:

- Add a continuous or combinational assignment test for `out = sel ? a : b`.
- Add a procedural `if` branch merge test assigning whole structs.
- Add rejection tests for incompatible conditional arms and struct-as-condition.

Clean regression:

- Existing tests pass.
- New fieldwise mux tests pass.

## Phase 6: Struct Literals

Goal: support the agreed initial assignment-pattern subset for struct values.

Tasks:

- Support positional struct literals:

  ```systemverilog
  '{a, b}
  ```

- Support named-member struct literals:

  ```systemverilog
  '{field_a: a, field_b: b}
  ```

- Support default struct literals:

  ```systemverilog
  '{default: 0}
  ```

- Resolve literal type from assignment context or an explicit typedef prefix if
  the syntax path already exposes it cleanly.
- Coerce each literal member to the corresponding field leaf type.
- Reject missing, duplicate, or unknown named fields.
- Reject type-keyed and replicated struct literals.

Tests:

- Add positional literal assignment test.
- Add named-member literal assignment test.
- Add default literal assignment test.
- Add rejection tests for duplicate/unknown fields and unsupported literal
  forms.

Clean regression:

- Existing tests pass.
- New literal tests pass.

## Phase 7: Ports, Flops, Locals, and Integration Hardening

Goal: close integration gaps across module boundaries, flops, generated locals,
JSON, simulation, and docs.

Tasks:

- Verify struct-typed input and output ports expose and connect their field
  leaves correctly.
- Verify struct-typed flops create `.d` and `.q` field leaves and resolve
  sequential assignments correctly.
- Verify struct-typed procedural locals use the same aggregate binding model as
  module nodes where applicable.
- Ensure module instance port connections handle struct ports leafwise and
  enforce typedef compatibility.
- Ensure DFG JSON and inspection tools expose useful leaf names and types.
- Update any stale docs that still claim the old packed-struct-as-one-vector
  plan.

Tests:

- Add a struct-port module hierarchy test.
- Add a struct-flop test with reset/clock-domain behavior if supported by the
  existing flop flow.
- Add a procedural local struct test.
- Add Verilator-backed tests where behavioral validation is needed; follow
  `tests/testbench.md`.

Clean regression:

- Full regression passes.
- Verilator/custom-sim/validate flows pass for new tests that require them.

## Notes for Future Extensions

The initial support deliberately rejects packed struct word semantics. A future
extension may add pack/unpack lowering for:

- whole packed struct bit/range selects,
- packed struct arithmetic/bitwise operations,
- assignment between packed structs and same-width vectors.

That future work should still keep struct-specific semantics out of the DFG by
lowering to existing bit-vector operations.
