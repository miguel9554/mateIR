# DFG cleanup plan

This plan implements the temporary-op cleanup described in
`frontend_temporary_ops.md`.

The goal is to remove frontend-only operations from `DFGOp` while keeping each
phase small enough to end with a clean regression run.

This plan intentionally does not include shift-op correction (`LSR`). That is a
separate IR operator-set fix, not part of the frontend temporary-op removal.

Each phase must leave the tree coherent and pass:

```bash
tests/regression.py
```

## Phase 1: Stop emitting identity and logical temporary ops

### Objective

Remove frontend emission of temporary expression ops that already have direct
local lowerings:

- `UNARY_PLUS`
- `LOGICAL_NOT`
- `LOGICAL_AND`
- `LOGICAL_OR`

### Scope

- `src/frontends/systemverilog/passes/elaboration.cpp`
- `src/frontends/systemverilog/passes/condition_normalization.cpp`
- `src/frontends/systemverilog/passes/condition_normalization.h`
- `src/frontends/systemverilog/passes/constant_fold.cpp`
- `src/frontends/systemverilog/passes/type_propagation.cpp`
- tests that cover logical operators and unary plus

### Implementation sketch

- Change unary plus expression building to return the operand directly.
- Add a frontend/helper lowering for logical truth:

```text
truth(x) = |x
```

- Lower logical operators during expression construction or in a frontend-owned
  normalization helper:

```text
!x      -> ~(|x)
x && y  -> (|x) & (|y)
x || y  -> (|x) | (|y)
```

- Keep the existing `DFGOp` enum values during this phase only if needed for
  compatibility while deleting old pass cases incrementally.
- Remove or reduce now-dead handling from condition normalization, type
  propagation, and constant folding once no frontend path emits these ops.

### Risks

- Logical lowering requires operand type/width information. If expression
  construction does not always have type information, the lowering may need to
  run after type propagation but before final DFG consumers.
- The current `condition_normalization` pass also simplifies mux selectors and
  equality-with-constant patterns. Those useful rules should not be lost if the
  logical-not case is removed.
- Constant folding may need additional simplification rules for the new
  reduction/bitwise shapes.

### Acceptance criteria

- SystemVerilog frontend no longer emits live `UNARY_PLUS` or `LOGICAL_*`
  nodes for non-constant expressions.
- Logical operator tests still produce equivalent simulation/regression
  behavior.
- Existing condition normalization rules unrelated to logical temporaries still
  run or are intentionally moved.
- `tests/regression.py` passes.

## Phase 2: Remove expression temporary ops from mateIR

### Objective

Delete the now-unused expression temporary operations from `DFGOp`:

- `UNARY_PLUS`
- `LOGICAL_NOT`
- `LOGICAL_AND`
- `LOGICAL_OR`

### Scope

- `src/mateir/dfg.h`
- `src/mateir/dfg.cpp`
- frontend passes with stale switch cases
- any tests or debug expectations that mention these op names

### Implementation sketch

- Remove enum entries, `to_string` cases, `expectedInputs` cases, and
  unary/binary classification cases.
- Remove `DFG::unaryPlus`, `DFG::logicalNot`, `DFG::logicalAnd`, and
  `DFG::logicalOr` builder helpers.
- Remove dead type propagation and constant folding cases.
- Remove DOT/JSON rendering cases.

### Risks

- Stale switch statements may compile only after all cases are removed.
- Some debug tests may assert exact op labels or graph shape.

### Acceptance criteria

- The codebase no longer references `DFGOp::UNARY_PLUS` or `DFGOp::LOGICAL_*`.
- Logical behavior is represented only by reduction and bitwise DFG ops.
- `tests/regression.py` passes.

## Phase 3: Remove CAST as a DFG operation

### Objective

Move enum cast validation out of DFG nodes and remove `CAST` from the final
operation set.

### Scope

- `src/frontends/systemverilog/passes/elaboration.cpp`
- `src/frontends/systemverilog/passes/type_propagation.cpp`
- `src/mateir/dfg.h`
- `src/mateir/dfg.cpp`
- enum cast tests

### Implementation sketch

- Introduce or localize a frontend expression value wrapper where needed:

```cpp
struct SVValue {
    DFGNode* node;
    Type type;
};
```

- For enum casts, validate that the source value width matches the target enum
  width and return the source node with target type metadata in frontend state.
- For assignment coercions, keep the existing value-node behavior but perform
  enum target checks without inserting a `CAST` node.
- Ensure named signal/output leaves retain their declared type.
- Once no frontend code emits `CAST`, delete the payload, accessors, builder,
  enum value, rendering, type propagation, and input-replacement cases.

### Risks

- Today the target type is attached to the `CAST` node. Removing the node means
  callers that depend on expression result type need another place to read it.
- Enum comparison legality must remain strict after casts stop producing a
  distinct node.
- Assignment coercion and explicit cast syntax may need slightly different
  diagnostics.

### Acceptance criteria

- No `DFGOp::CAST` exists.
- Enum casts still validate width and enum legality.
- Existing enum regression tests pass.
- `tests/regression.py` passes.

## Phase 4: Make partial-write state canonical

### Objective

Stop using `CONCAT_ALIGN` as serialized partial-write metadata inside the DFG.

### Scope

- `src/frontends/systemverilog/passes/elaboration.cpp`
- `src/frontends/systemverilog/passes/concat_cleanup.cpp`
- `src/frontends/systemverilog/passes/concat_cleanup.h`
- `src/frontends/systemverilog/systemverilog_pipeline.cpp`
- partial-write and subword assignment tests

### Implementation sketch

- Treat `partial_drivers` as the canonical state for packed partial writes.
- Store slices as frontend metadata:

```cpp
struct PartialSliceDriver {
    int64_t low;
    int64_t high;
    DFGNode* expr;
    std::string origin;
    std::optional<SourceLoc> loc;
};
```

- Implement overwrite updates on the slice list:
  - same origin: later writes override earlier overlapping slices
  - different origin: overlapping writes remain multiple-driver conflicts
  - partial overlap with same origin splits the older slice
- Materialize partial targets directly as a sorted plain `CONCAT` of expression
  nodes.
- Replace logic that reconstructs partial state from `CONCAT_ALIGN` with logic
  that either uses existing `partial_drivers` or treats a whole driver as one
  full-width slice.
- Remove the `concat_cleanup` pass when nothing emits `CONCAT_ALIGN`.

### Risks

- This is the highest-risk phase because `CONCAT_ALIGN` currently doubles as
  materialized partial-write state.
- Same-origin procedural overwrite behavior must remain exact.
- Branch merge logic for partial writes must keep existing semantics.
- Submodule output bit-select connections currently append `CONCAT_ALIGN`
  nodes and need to update the same partial-driver state instead.

### Acceptance criteria

- No frontend path emits `CONCAT_ALIGN`.
- Partial writes, repeated procedural writes, branch merges, and subword
  assignments behave as before.
- The `concat_cleanup` pass is removed from the pipeline or becomes unnecessary
  and dead.
- `tests/regression.py` passes.

## Phase 5: Remove CONCAT_ALIGN from mateIR

### Objective

Delete `CONCAT_ALIGN` from `DFGOp` and DFG payload handling.

### Scope

- `src/mateir/dfg.h`
- `src/mateir/dfg.cpp`
- stale frontend references
- stale docs/scratch/comments that describe final DFG containing `CONCAT_ALIGN`

### Implementation sketch

- Remove `DFGConcatAlignPayload`, `DFGConcatAlignInputs`, accessors, builder,
  enum value, `to_string`, `expectedInputs`, traversal, replacement, DOT/JSON,
  type propagation, and constant folding cases.
- Remove `concat_cleanup` files if they became unused in Phase 4.

### Risks

- `makeWholeDriverState`-style logic may still have hidden assumptions about
  decoding existing concat-align nodes.
- Debug graph shape changes may reveal tests that implicitly depended on the
  temporary nodes.

### Acceptance criteria

- The codebase no longer references `CONCAT_ALIGN`.
- Plain `CONCAT` remains the only concatenation DFG operation.
- `tests/regression.py` passes.

## Phase 6: Move MODULE out of the DFG

### Objective

Represent submodule instance metadata outside DFG nodes and make inlining
consume frontend/module instance records.

### Scope

- `src/frontends/systemverilog/passes/elaboration.cpp`
- `src/frontends/systemverilog/passes/dfg_inline.cpp`
- `src/frontends/systemverilog/passes/dfg_inline.h`
- `src/frontends/systemverilog/passes/dce.cpp`
- `src/frontends/systemverilog/passes/flop_resolve.cpp`
- `src/mateir/module.h`
- hierarchy/submodule regression tests

### Implementation sketch

- Add frontend/module-owned instance binding records:

```cpp
struct DFGInstanceBinding {
    std::string instanceName;
    std::string moduleType;
    std::map<std::string, DFGOutput> inputBindings;
    std::map<std::string, DFGNode*> outputPlaceholders;
};
```

- During elaboration, record input bindings and output mappings there instead
  of creating a `MODULE` DFG node.
- For parent-side uses of child outputs, route through normal placeholders or
  recorded output mappings.
- Update `dfg_inline` to iterate instance binding records, rewire child inputs
  to parent drivers, rewire child outputs to parent placeholders, move child
  nodes into the parent DFG, and clear consumed child DFGs.
- Remove DCE/module-root special cases and flop-resolution guards that only
  exist because module instances are DFG nodes.

### Risks

- Multi-output module node ports currently encode output selection. The new
  output mapping must preserve that behavior.
- Repeated instances and generated instances need stable instance binding
  ownership.
- Existing debug lookup by hierarchy path must still work after inlining.
- Submodule output bit-select partial connections interact with Phase 4's
  partial-write state.

### Acceptance criteria

- `dfg_inline` no longer scans for `DFGOp::MODULE`.
- Submodule input and output connections behave as before.
- Inlined node `instance_path` behavior remains compatible with debug and
  domain passes.
- `tests/regression.py` passes.

## Phase 7: Remove MODULE from mateIR

### Objective

Delete `MODULE` from `DFGOp` and DFG payload handling.

### Scope

- `src/mateir/dfg.h`
- `src/mateir/dfg.cpp`
- stale frontend and pass references
- docs/scratch/comments that describe module instances as DFG nodes

### Implementation sketch

- Remove `DFGModulePayload`, `DFGModuleInput`, accessors, builder, enum value,
  `to_string`, `expectedInputs`, traversal, replacement, DOT/JSON, validation,
  and DCE special cases.
- Remove or rewrite comments that say `MODULE` nodes are DCE roots or inlining
  inputs.

### Risks

- Hidden consumers may use `num_outputs()` or named output lookup assumptions
  that were only valid for `MODULE`.
- Serialization/debug code may need replacement fields for instance metadata if
  it currently expects to see modules in DFG JSON.

### Acceptance criteria

- The codebase no longer references `DFGOp::MODULE`.
- DFG nodes no longer have multi-output module semantics.
- Hierarchy metadata remains available through `Module` / frontend instance
  structures, not DFG nodes.
- `tests/regression.py` passes.

## Phase 8: Final DFG temporary-op sweep

### Objective

Remove any remaining scaffolding, comments, and pass ordering left over from
the temporary-op migration.

Status (April 2026): complete.

### Scope

- `src/mateir/dfg.h`
- `src/mateir/dfg.cpp`
- `src/frontends/systemverilog/systemverilog_pipeline.cpp`
- all frontend passes touched by earlier phases
- docs under `docs/scratch/ir/dfg-cleanup`

### Implementation sketch

- Search for all removed op names:

```bash
rg "CONCAT_ALIGN|DFGOp::MODULE|DFGOp::CAST|UNARY_PLUS|LOGICAL_"
```

- Remove dead pass invocations and now-obsolete comments.
- Final steady-state frontend pass ordering is:
  - `constant_fold`
  - `type_propagation`
  - `condition_normalization`
  - `constant_fold`
  - `flop_resolve`
- Tighten docs to describe final behavior instead of transition behavior.
- Consider adding a final invariant check that final DFG op kinds are all
  mateIR ops. This check must not mention removed enum values; it should be a
  positive allowlist or structural validation if added.

### Risks

- Over-cleaning comments or docs that still describe useful historical context.
- Accidentally bundling unrelated operator-set changes such as `LSR`.

### Acceptance criteria

- Removed temporary op names appear only in cleanup docs or historical notes.
- Final DFG operation set contains no frontend-only temporary operations.
- `tests/regression.py` passes.
