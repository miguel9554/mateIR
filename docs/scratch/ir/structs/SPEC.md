# Struct Support IR Specification

This document defines the initial SystemVerilog struct support model for the
compiler IR. The goal is to support useful synthesizable RTL structs while
keeping aggregate semantics out of the DFG.

Implementation-oriented code pointers live in
`docs/scratch/ir/structs/IMPLEMENTATION_NOTES.md`. This spec remains the source of truth
for behavior.

## Design Goals

- Support named SystemVerilog `typedef struct` and `typedef struct packed`.
- Represent structs as generic aggregate metadata in the module/type layer.
- Keep the DFG scalar: every DFG edge carries a scalar or packed bit-vector
  value, never a struct value.
- Lower aggregate operations into per-leaf DFG operations during elaboration.
- Avoid encoding SystemVerilog-specific packed/unpacked struct concepts in the
  IR after frontend legality checks.
- Preserve source-friendly names and diagnostics without relying on parsing DFG
  node names for semantic lookup.

## Non-Goals

- Anonymous struct support.
- Word-level operations on packed structs.
- Whole packed struct bit/range selects.
- Assignment between packed structs and plain vectors.
- Struct fields that are unpacked arrays.
- Struct member initializers/default values.
- Type-keyed or replicated struct literals.
- Union support.

## Supported Source Subset

The frontend accepts named typedef structs:

```systemverilog
typedef struct {
    logic [1:0] my_field;
    logic [2:0] my_long_field;
} my_struct_t;

my_struct_t my_node;
```

and:

```systemverilog
typedef struct packed {
    logic [1:0] my_field;
    logic [2:0] my_long_field;
} my_struct_t;
```

Both packed and unpacked typedef structs are accepted, but packedness is a
SystemVerilog frontend legality property only. It is not preserved as a distinct
IR struct kind in the module/DFG model for this initial support.

Supported declarations include:

- struct-typed ports,
- struct-typed internal signals,
- struct-typed flops,
- struct-typed local procedural variables,
- nested named structs,
- arrays of structs.

Rejected declarations include:

- anonymous structs,
- structs with unpacked array fields,
- structs with member initializers/defaults,
- unsupported field types,
- unions.

## IR Representation

Struct definitions are stored as named user-defined aggregate type metadata.
The metadata records:

- typedef name,
- field declaration order,
- field names,
- field types,
- recursive aggregate shape needed to flatten values into DFG leaves.

The IR does not distinguish packed and unpacked struct definitions after
frontend legality has been checked.

For each declared struct object, the module layer stores an aggregate binding
from structured aggregate paths to DFG leaves.

Example:

```systemverilog
my_struct_t my_node;
```

DFG leaves:

```text
my_node.my_field
my_node.my_long_field
```

Module aggregate binding:

```text
base object: my_node
path: [Field("my_field")]
leaf: DFGNode("my_node.my_field")

base object: my_node
path: [Field("my_long_field")]
leaf: DFGNode("my_node.my_long_field")
```

DFG leaf names are debug/display names. The authoritative mapping must be stored
as structured metadata, not inferred by parsing strings.

## Aggregate Paths

An aggregate path is a structured address from a declared aggregate object to a
leaf DFG node. It can contain field and index elements:

```text
Field("header")
Index(2)
```

For:

```systemverilog
packet_t fifo [2];
```

with fields `opcode` then `data`, the leaf display names and semantic paths are:

```text
fifo[0].opcode  -> [Index(0), Field("opcode")]
fifo[0].data    -> [Index(0), Field("data")]
fifo[1].opcode  -> [Index(1), Field("opcode")]
fifo[1].data    -> [Index(1), Field("data")]
```

This avoids semantic ambiguity with escaped identifiers, generated names, and
hierarchical dots.

## Leaf Order

Flattening is deterministic and recursive:

```text
flatten(type):
  if type is scalar or packed bit-vector:
    emit one leaf
  if type is an unpacked array:
    for each element in declaration order:
      flatten(element type)
  if type is a struct:
    for each field in declaration order:
      flatten(field type)
```

Arrays of structs therefore flatten outer array order first, then field
declaration order:

```systemverilog
my_struct_t fifo [2];
```

```text
fifo[0].my_field
fifo[0].my_long_field
fifo[1].my_field
fifo[1].my_long_field
```

Struct fields that are unpacked arrays are rejected in the initial
implementation, so this recursive rule is needed first for arrays of structs and
nested structs.

## DFG Semantics

The DFG has no struct-valued nodes and no struct-specific operations.

Do not add DFG operations such as:

```text
GET_FIELD
SET_FIELD
STRUCT_ASSIGN
STRUCT_MUX
```

Instead, elaboration lowers struct operations into operations over their leaves.

Whole-struct assignment:

```systemverilog
a = b;
```

lowers to:

```text
a.my_field      = b.my_field
a.my_long_field = b.my_long_field
```

Field assignment:

```systemverilog
a.my_field = x;
```

drives only:

```text
a.my_field = x
```

Conditional selection:

```systemverilog
a = sel ? b : c;
```

lowers fieldwise:

```text
a.my_field      = MUX(sel, b.my_field, c.my_field)
a.my_long_field = MUX(sel, b.my_long_field, c.my_long_field)
```

Packed struct word operations are rejected in the initial implementation even
though SystemVerilog permits them:

```systemverilog
logic [4:0] x;
my_struct_t s;

x = s;       // reject
s = x;       // reject
s[4:0];      // reject
s + 1;       // reject
s & mask;    // reject
```

## Type Compatibility

Whole-struct assignment requires the same typedef name. Structs with identical
field shape but different typedef names are incompatible.

```systemverilog
typedef struct { logic [1:0] x; } a_t;
typedef struct { logic [1:0] x; } b_t;

a_t a;
b_t b;

a = b; // reject
```

Field assignment uses the normal compatibility rules for the selected field
type.

## Struct Literals

The initial supported literal subset is:

```systemverilog
'{a, b}                         // positional
'{field_a: a, field_b: b}       // named-member
'{default: 0}                   // default
```

Positional literals follow struct field declaration order. Named-member
literals map by field name. Default literals drive all leaves with the default
expression coerced to the corresponding field leaf type.

The following literal forms are rejected initially:

```systemverilog
'{int: 1}       // type-keyed
'{3{1}}         // replicated
```

## Error Policy

The frontend should reject unsupported struct constructs with explicit errors
near the source construct. Important rejected cases include:

- anonymous struct declarations,
- struct fields with unpacked array types,
- whole-struct assignment between different typedef names,
- packed struct word-level operations,
- packed struct bit/range selects,
- struct/vector assignment,
- member defaults,
- unsupported literal forms.

## Testing Requirements

Each implementation phase that adds behavior must add dedicated regression tests.
Create test scaffolding with:

```bash
python3 tools/new_test.py <test_name>
```

If the test requires a Verilator testbench run, the testbench must follow
`tests/testbench.md`:

- each async signal is driven from its own `initial` block,
- each clock domain drives all of its signals from its own
  `always @(posedge clk)` block,
- no timing delays are allowed inside clocked drive blocks,
- clocked drive blocks must use nonblocking assignments.
