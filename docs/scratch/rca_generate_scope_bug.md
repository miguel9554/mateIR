# RCA: Named Generate Block — Missing Scope Prefix in Elaboration

**Date:** 2026-06-08  
**Discovered via:** VCD scope mismatch in `array_indexing` validate run after adding generate-local NZB flop.

---

## Summary

Signals (flops, internal signals) declared inside a named `begin : foo ... end` generate block
are not given the block-name prefix in the compiler's internal representation. Verilator scopes
them under the block name; the compiler emits them flat. The result is a VCD scope mismatch that
prevents `vcd-compare` from finding the signal in the Verilator VCD.

---

## Manifestation

In `tests/array_indexing`:

```
[FAIL]  (extra in custom)   nzb_gflop        ← compiler emits at module scope
[FAIL]  (extra in verilator) g_nzb.nzb_gflop  ← Verilator emits under g_nzb scope
[FAIL]  (validation bug)    missing nzb_gflop
```

The `hierarchy.json` lists `nzb_gflop` as a flat flop of the module. `vcd-compare` looks for it
at the module scope level in both VCDs. The custom-sim finds it; Verilator does not (it is under
`g_nzb`).

---

## Root Cause

In `elaboration.cpp`, `resolveGenerateMemberInPlace` handles three generate constructs:

| Construct | Named block handling |
|---|---|
| `IfGenerate` (`if (...) begin : name ...`) | Extracts `beginName`, creates `childCtx` with `instance_path = name` ✓ |
| `LoopGenerate` (`for (...) begin : name ...`) | Extracts `beginName` from block, creates per-iteration `childCtx` with `instance_path = name[i]` ✓ |
| `GenerateBlock` (`begin : name ...` standalone) | Ignores `beginName`, processes members with **parent ctx unchanged** ✗ |

The fix location is the `case SyntaxKind::GenerateBlock` handler at `elaboration.cpp` ~line 8140.

The naive fix (create a `childCtx` with `instance_path = blockName`, modelled on `IfGenerate`)
**was attempted on 2026-06-08 and caused regressions** in three tests:

- `generate_struct_vcd_compare`
- `generate_localparam_vcd_compare`
- `same_origin_partial_overwrite`

---

## Why the Naive Fix Regresses

The `childCtx = ctx` copy inherits `local_nodes`, which contains **all** signals visible at the
point of the generate block — including module-level signals declared **outside** the block (e.g.,
`y_plain_g1`, `a`, `b`). After updating `instance_path` to `"g_shallow"`, the function
`canonicalTargetKey` (`elaboration.cpp:166`) qualifies every `local_nodes` lookup with the prefix:

```cpp
// line 167
if (ctx.local_nodes.contains(targetName) && !ctx.instance_path.empty()) {
    return ctx.instance_path + "." + targetName;
}
```

So `y_plain_g1` inside `begin : g_shallow` becomes `g_shallow.y_plain_g1`, but the DFG node was
created as `y_plain_g1` at module scope → node not found → typeless SIGNAL node → DFG validation
error "SLICE source has no type".

---

## Correct Fix Strategy

The scope prefix must only be applied to signals **declared inside** the generate block, not to
module-level signals that happen to be visible there. Possible approaches:

1. **Narrow the prefix scope in `canonicalTargetKey`:** Track a separate `generate_local_names`
   set in `ResolutionContext` (names declared in the current generate block). Use the prefix only
   when `targetName` is in that set, not for all `local_nodes`.

2. **Register generate-local declarations under the prefixed name from the start:** When a signal
   is declared (variable declaration inside a generate block), immediately store it as
   `blockName.signalName` in `local_nodes` so lookups use the correct key without needing
   instance_path qualification.

Either approach requires understanding how variable declarations inside generate blocks populate
`local_nodes` (search for where `local_nodes` is populated in `elaboration.cpp`).

---

## Affected Files

- `src/frontends/systemverilog/passes/elaboration.cpp` — `resolveGenerateMemberInPlace`,
  `case SyntaxKind::GenerateBlock` (~line 8140); `canonicalTargetKey` (~line 166)
- `tests/array_indexing/rtl/array_indexing.v` — has `begin : g_nzb` generate block that
  exercises this path; currently has the VCD scope mismatch as a known infrastructure limitation
