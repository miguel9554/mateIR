# Struct Support Implementation Notes

This file is a compact handoff guide for agents planning or implementing a
phase from `PLAN.md`. It is not the source of truth for semantics; use
`SPEC.md` for that. The purpose here is to reduce rediscovery of the relevant
code paths and existing precedents.

## Core Invariants

- The DFG never contains struct-valued nodes.
- The DFG never gains struct-specific operations.
- Struct objects flatten into scalar or packed bit-vector DFG leaves.
- Struct aggregate shape and leaf mapping live in the module/type layer.
- DFG leaf display names may use dot/index syntax, but semantic lookup must use
  structured aggregate metadata.
- Whole-struct compatibility requires the same typedef name.
- SystemVerilog packed/unpacked struct distinction is frontend legality only for
  the initial implementation. Do not add a persistent packed-vs-unpacked struct
  split to the IR.
- Packed struct word-level behavior is rejected in the initial implementation.

## Primary Code Paths

- `src/mateir/types.h` and `src/mateir/types.cpp`
  - Defines `Type`, `TypeKind`, and metadata.
  - Enum support is the closest named user-defined type precedent.

- `src/mateir/module.h` and `src/mateir/module.cpp`
  - Defines `ModuleNode`, `FlopInfo`, `ModuleNodeBinding`, `FlopBinding`, and
    leaf helper APIs.
  - Unpacked arrays already use declaration-order leaf binding.

- `src/mateir/dfg.h` and `src/mateir/dfg.cpp`
  - Defines DFG node shape and DFG construction helpers.
  - Struct work should avoid new DFG ops unless a later design explicitly
    changes the spec.

- `src/frontends/systemverilog/unresolved.h`
  - Stores unresolved module/package declarations collected from syntax.
  - Enum typedef collection currently lives here and is the collection pattern
    to generalize.

- `src/frontends/systemverilog/passes/extractor.cpp`
  - Collects declarations from slang syntax.
  - Today typedef support is enum-only; struct typedef collection starts here.

- `src/frontends/systemverilog/passes/elaboration.cpp`
  - Main type resolution and lowering path.
  - Contains enum registries, named type resolution, array leaf expansion,
    expression lowering, assignment lowering, partial-write handling, procedural
    branch merging, and module instance connection logic.
  - Most struct phases will touch this file.

- `src/frontends/systemverilog/passes/type_propagation.cpp`
  - Infers scalar DFG node types.
  - Struct aggregate types should generally not reach this pass as DFG node
    types.

- `src/mateir/module.cpp`
  - JSON serialization of type and module/DFG data.
  - Keep JSON useful for field leaves and aggregate debugging.

## Existing Precedents

### Enum Precedent

Use enums as the precedent for named user-defined type discovery and named type
resolution:

- unresolved typedef collection in `unresolved.h` / `extractor.cpp`,
- frontend registry creation in `elaboration.cpp`,
- named type lookup through `resolveType`,
- source-located rejection for unsupported operations.

Do not copy enum's DFG representation directly for structs. Enums are scalar
values and can live on `DFGNode::type`; structs are aggregates and must flatten
to leaves.

### Unpacked Array Precedent

Use unpacked arrays as the precedent for aggregate leaf binding:

- `ModuleNodeBinding::leaves`,
- `FlopBinding::{d_leaves,q_leaves}`,
- `unpackedLeafCount`,
- `linearUnpackedIndex`,
- `unpackedIndexSuffixes`,
- `moduleNodeLeafRefs`,
- `flopDLeafRefs` and `flopQLeafRefs`,
- `ExprValue { type, scalar, leaves }`,
- whole unpacked array assignment in elaboration,
- dynamic unpacked array indexing lowered through `MUX` when supported.

Struct support should generalize this style from index-only aggregate paths to
field/index aggregate paths.

## Suggested New Concepts

Names are suggestions, not requirements. Prefer the repo's local style when
implementing.

```cpp
enum class AggregatePathElemKind { Field, Index };

struct AggregatePathElem {
    AggregatePathElemKind kind;
    std::string field_name;
    int64_t index = 0;
};

using AggregatePath = std::vector<AggregatePathElem>;
```

Struct metadata should be named and declaration-ordered:

```cpp
struct StructField {
    std::string name;
    Type type;
};

struct StructInfo {
    std::string type_name;
    std::vector<StructField> fields;
};
```

The authoritative binding should map aggregate paths to leaves without parsing
debug names. A vector of leaf records is often enough if all code uses common
lookup helpers:

```cpp
struct AggregateLeafRef {
    AggregatePath path;
    DFGNode* node = nullptr;
};
```

## Common Lookup Rules

- Looking up a base struct object should return an aggregate expression value,
  not a scalar DFG node.
- Looking up a field path should return either:
  - a scalar `DFGNode*` when the selected field is scalar/packed, or
  - another aggregate expression when the selected field is a nested struct or
    array of structs.
- Whole aggregate assignment should operate over leaf vectors in deterministic
  flattening order.
- Field assignment should drive only the selected field leaves.

## Testing Guidance

Create each new test scaffold with:

```bash
python3 tools/new_test.py <test_name>
```

When behavioral validation needs a Verilator testbench, follow
`tests/testbench.md`:

- each async signal is driven by its own `initial` block,
- each clock domain drives all of its signals from its own
  `always @(posedge clk)` block,
- no timing delays inside clocked drive blocks,
- clocked drive blocks use nonblocking assignments.

Prefer focused tests per phase. Negative tests should assert clear diagnostics
for rejected constructs. Positive tests should check the smallest behavior added
by the phase, then rely on later phases for broader integration.

## Prompt Usage

For phase planning, use:

```bash
python3 get_prompt.py --structs <phase>
```

The generated prompt asks for an implementation-ready plan only. It should not
ask the agent to edit code in that planning pass.
