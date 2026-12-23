# DFG Frontend Temporary Ops

This spec defines which SystemVerilog frontend helper operations must not be
part of the final mateIR DFG operation set.

The DFG should represent the compiler's dataflow IR, not temporary frontend
construction state. Source-language constructs that are only needed while
elaborating SystemVerilog must be lowered to real DFG operations or represented
as frontend-local metadata before they reach `DFGOp`.

Status (April 2026): cleanup is complete. The removed operation names below are
retained for historical context and regression guardrails.

## Requirement

The following operations should be removed from `DFGOp`:

- `CONCAT_ALIGN`
- `MODULE`
- `CAST`
- `LOGICAL_NOT`
- `LOGICAL_AND`
- `LOGICAL_OR`
- `UNARY_PLUS`

`UNARY_NEGATE` is not part of this removal. It represents real arithmetic
negation and remains a valid DFG operation.

## Operation Summary

### CONCAT_ALIGN

`CONCAT_ALIGN` is frontend assignment metadata, not a dataflow operation.

It is currently used to carry positional information for partial or range
assignments before `concat_cleanup` unwraps the pieces into a real `CONCAT`.
The final DFG should contain only the resulting dataflow expression. The
frontend should keep the alignment information in local assignment metadata and
emit the final `CONCAT` directly.

Removal reason: positional construction metadata should not be represented as a
DFG node.

### MODULE

`MODULE` is frontend hierarchy metadata, not dataflow logic.

It is currently used as a placeholder for a SystemVerilog submodule instance so
the inlining pass can map instance ports to the child DFG. After hierarchy
inlining, no `MODULE` node is intended to remain in the final DFG.

The frontend should store module type, instance name, input bindings, and
output port mapping in frontend-local instance structures. DFG inlining should
consume those structures rather than scanning for `DFGOp::MODULE` nodes.

Removal reason: hierarchy and instance binding are frontend elaboration state,
not IR dataflow operations.

### CAST

`CAST` is type validation and retagging metadata, not computation.

The current uses are enum casts and coercions where the value bits are
unchanged and the target type is assigned to the resulting expression. Width and
enum legality should be checked in the frontend/type path. Once the cast is
validated, consumers can use the source value directly, with any required type
metadata preserved on the consuming named signal/output or frontend expression
state.

Removal reason: same-width enum casts do not compute a new value and should not
survive as DFG operations.

### LOGICAL_NOT

`LOGICAL_NOT` is a source-language operator that can be lowered to real DFG
operations.

In the compiler's pure 2-state RTL model, logical negation can be represented
as:

```text
!x  ->  ~(|x)
```

Equivalently, it can be represented as `x == 0`. The reduction-OR form is the
preferred lowering when normalizing all logical operators through bitwise and
reduction operations.

Removal reason: it has a direct lowering to reduction and bitwise operations.

### LOGICAL_AND

`LOGICAL_AND` is a source-language operator that can be lowered to real DFG
operations.

In pure 2-state RTL:

```text
x && y  ->  (|x) & (|y)
```

Each operand is reduced to a 1-bit truth value with `REDUCTION_OR`. The final
operation is `BITWISE_AND` on those truth bits.

Removal reason: it has a direct lowering to reduction and bitwise operations.

### LOGICAL_OR

`LOGICAL_OR` is a source-language operator that can be lowered to real DFG
operations.

In pure 2-state RTL:

```text
x || y  ->  (|x) | (|y)
```

Each operand is reduced to a 1-bit truth value with `REDUCTION_OR`. The final
operation is `BITWISE_OR` on those truth bits.

Removal reason: it has a direct lowering to reduction and bitwise operations.

### UNARY_PLUS

`UNARY_PLUS` is an identity operation.

The frontend can lower:

```text
+x  ->  x
```

by returning the operand expression directly and not creating a DFG node.

Removal reason: it computes no new value.

## Logical Operator Lowering Assumptions

The logical lowerings rely on the compiler's pure 2-state RTL value model.
They intentionally ignore `x` and `z` behavior.

In 2-state RTL, a logical operand is true if and only if it has a nonzero
value. `REDUCTION_OR(x)` yields 1 if any bit of `x` is 1, so it is exactly the
1-bit truth predicate for `x`. Once both operands are collapsed to truth bits,
bitwise `&` and `|` produce the same values as logical `&&` and `||`.

This is value-only lowering. It does not preserve short-circuit side effects,
which are not relevant for side-effect-free RTL expressions.

## Final DFG Boundary

After SystemVerilog elaboration and frontend normalization, the final mateIR
DFG should contain only real dataflow operations. The temporary operations
listed above should be represented before DFG emission, lowered during
frontend-owned normalization, or removed as identity/type-only constructs.

Any pass that currently depends on one of these operations must either move to
frontend-local data structures or run before the final DFG is constructed.

## Implementation Sketches

These sketches are intended to confirm that each removal is feasible without
changing the mateIR DFG extension model.

### CONCAT_ALIGN

Historical behavior (pre-cleanup):

- Partial packed writes are accumulated in frontend state.
- That state is materialized as `CONCAT(CONCAT_ALIGN(...), ...)`.
- `concat_cleanup` later decodes `CONCAT_ALIGN`, sorts by bit range, and
  unwraps the expression nodes.

Final behavior:

- Keep `partial_drivers` as the canonical frontend state for packed partial
  writes.
- Store each partial slice as frontend data:

```cpp
struct PartialSliceDriver {
    int64_t low;
    int64_t high;
    DFGNode* expr;
    std::string origin;
    std::optional<SourceLoc> loc;
};
```

- On a new procedural write from the same origin, update this slice list using
  last-write-wins semantics. Fully overwritten slices are removed; partially
  overwritten slices are split.
- On a conflicting overlapping write from a different origin, report the same
  multiple-driver conflict as today.
- Materialization sorts the slice list by descending high bit and emits a plain
  `CONCAT` of final expression nodes.

Example:

```text
my_vec[7:0] = a;
my_vec[3:0] = b;
```

Frontend slice state after the second write:

```text
[7:4] slice(a, 7, 4)
[3:0] b
```

Materialized DFG:

```text
CONCAT(slice(a, 7, 4), b)
```

No `CONCAT_ALIGN` DFG node is required.

### MODULE

Historical behavior (pre-cleanup):

- Elaboration creates a `DFGOp::MODULE` node for each submodule instance.
- Input port bindings are stored on that node.
- Uses of submodule outputs refer to ports on the module node.
- `dfg_inline` scans for `MODULE` nodes and consumes them.

Final behavior:

- Store submodule instance metadata in frontend/module state instead of the DFG:

```cpp
struct SVModuleInstanceBinding {
    std::string instanceName;
    std::string moduleType;
    std::map<std::string, DFGOutput> inputBindings;
    std::map<std::string, DFGNode*> outputPlaceholders;
};
```

- For each connected output port, create or use a normal output/signal driver
  placeholder in the parent DFG.
- Record the mapping from child output port to parent placeholder in the
  instance binding.
- `dfg_inline` iterates the frontend/module instance bindings instead of
  scanning for `DFGOp::MODULE`.
- Inlining rewires child inputs to recorded parent drivers, rewires child
  outputs to recorded parent placeholders, moves child nodes into the parent
  DFG, and clears the consumed child DFG as today.

The hierarchy information remains available, but it is no longer represented as
a dataflow node.

### CAST

Historical behavior (pre-cleanup):

- Enum casts create a `DFGOp::CAST` node.
- The cast node carries the target type.
- Type propagation validates the source width and then treats the cast node as
  already typed.

Final behavior:

- Let expression building return a frontend value wrapper instead of only a raw
  `DFGNode*` where type-only source constructs are relevant:

```cpp
struct SVValue {
    DFGNode* node;
    Type type;
};
```

- Enum cast building validates the cast immediately or records enough metadata
  for type propagation to validate it before final DFG emission:

```cpp
SVValue buildEnumCast(Type target, const ExpressionSyntax* expr) {
    SVValue inner = buildExpr(expr);
    if (inner.type.width != target.width)
        throw CompilerError("cast width mismatch");
    return {inner.node, target};
}
```

- Assignment/coercion code uses the `SVValue` type for frontend checks and the
  `SVValue::node` for the actual DFG driver.
- Named DFG leaves keep their declared type as today.

No DFG node is required because same-width enum casts do not transform value
bits.

### LOGICAL_NOT

Historical behavior (pre-cleanup):

- Elaboration creates `DFGOp::LOGICAL_NOT`.
- Type propagation gives it a 1-bit unsigned type.
- `condition_normalization` rewrites it later.

Final behavior:

- Build the lowered form directly during expression construction, or in a
  frontend-owned normalization helper before final DFG emission:

```cpp
DFGNode* truth = graph.reductionOr(x);
truth->type = Type::makeInteger(1, false);

DFGNode* result = graph.bitwiseNot(truth);
result->type = Type::makeInteger(1, false);
```

Lowering:

```text
!x -> ~(|x)
```

The existing `x == 0` lowering is also value-correct in the 2-state model, but
the reduction-plus-bitwise form keeps all logical operators normalized through
the same truth-value helper.

### LOGICAL_AND

Historical behavior (pre-cleanup):

- Elaboration creates `DFGOp::LOGICAL_AND`.
- Type propagation gives it a 1-bit unsigned type.
- Constant folding can fold constant operands, but there is no guaranteed
  lowering to final DFG ops.

Final behavior:

- Add a frontend helper that lowers any scalar/vector value to a 1-bit truth
  value:

```cpp
DFGNode* lowerTruth(DFG& graph, DFGNode* value) {
    auto* truth = graph.reductionOr(value);
    truth->type = Type::makeInteger(1, false);
    return truth;
}
```

- Build logical AND as:

```cpp
DFGNode* lhsTruth = lowerTruth(graph, lhs);
DFGNode* rhsTruth = lowerTruth(graph, rhs);
DFGNode* result = graph.bitwiseAnd(lhsTruth, rhsTruth);
result->type = Type::makeInteger(1, false);
```

Lowering:

```text
x && y -> (|x) & (|y)
```

No `LOGICAL_AND` DFG op is required.

### LOGICAL_OR

Historical behavior (pre-cleanup):

- Elaboration creates `DFGOp::LOGICAL_OR`.
- Type propagation gives it a 1-bit unsigned type.
- Constant folding can fold constant operands, but there is no guaranteed
  lowering to final DFG ops.

Final behavior:

- Reuse the same `lowerTruth` helper used for `LOGICAL_AND`.
- Build logical OR as:

```cpp
DFGNode* lhsTruth = lowerTruth(graph, lhs);
DFGNode* rhsTruth = lowerTruth(graph, rhs);
DFGNode* result = graph.bitwiseOr(lhsTruth, rhsTruth);
result->type = Type::makeInteger(1, false);
```

Lowering:

```text
x || y -> (|x) | (|y)
```

No `LOGICAL_OR` DFG op is required.

### UNARY_PLUS

Historical behavior (pre-cleanup):

- Elaboration creates `DFGOp::UNARY_PLUS`.
- Constant folding redirects consumers from the unary-plus node to its operand.

Final behavior:

- Do not emit a DFG node during expression construction:

```cpp
DFGNode* buildUnaryPlus(const PrefixUnaryExpressionSyntax& unary) {
    return buildExprDFG(unary.operand, ctx);
}
```

No side table or frontend temporary object is needed. Unary plus is a pure
identity operation.

### UNARY_NEGATE

`UNARY_NEGATE` should remain in `DFGOp`.

It represents arithmetic negation, computes a real value, and is used by
arithmetic simplification. It is not a frontend-only temporary op.
