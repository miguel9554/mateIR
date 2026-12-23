# RCA: SLICE Index Mismatch for Non-Zero Lower-Bound Signals

**Date:** 2026-06-08  
**Discovered via:** ibex_core validate divergence on `instr_addr_next`; reproduced in `array_indexing` test.

---

## Summary

Two interrelated bugs cause wrong simulation results when a `logic [N:K]` signal (K > 0) is indexed. They have opposite failure modes and can cancel each other out for top-level flops, masking the defect in some configurations.

---

## Background: Internal Representation

A signal declared as `logic [7:1]` is stored internally as a 7-bit flat integer. Bit 0 internally corresponds to `sig[1]` in source space, bit 6 internally corresponds to `sig[7]`. The conversion formula is:

```
internal_bit = |source_index - dim.right|
```

For `[7:1]`: `internal_bit_of_sig[k] = k - 1`.

DFG `INPUT` nodes for flops with non-zero lower bounds **retain `packed_dims`** in the runtime DFG (e.g., `packed_dims = [{left=7, right=1}]`). This is NOT serialized by `DFG::renderJson` — the JSON output only shows `width` and `signed`.

---

## Bug A — BitSelect Double-Adjustment (top-level flops)

### Location
`src/frontends/systemverilog/passes/elaboration.cpp` ~line 3001 (BitSelect case)

### What happens
For `nzb_load[1]` where `nzb_load` is `logic [7:1]`:

1. **Elaboration** correctly adjusts to internal-space:  
   `offset = |1 - dim.right| = |1 - 1| = 0`  
   Stores: `SLICE(nzb_load.q, CONST(0), CONST(0))`

2. **Simulator** (`src/sim/simulator.cpp` ~line 462) sees `packed_dims=[{7,1}]` on the INPUT node and adjusts again:  
   `bit_pos = low - dim.right = 0 - 1 = -1`

3. `SimValue::getBit(-1)` returns `false` → result is always **0**, regardless of the actual bit value.

### Impact
Any BitSelect on a non-zero-bound top-level flop produces the wrong value. The error magnitude is `dim.right` (the lower bound). For `logic [7:1]`: all bit selects are shifted by 1 — `sig[1]` always reads 0, `sig[2]` returns `sig[1]`'s value, etc.

### Failing signals in test
`nzb_mux_q`, `nzb_bitsel_mid_q`, `nzb_bitsel_msb_q`, `nzb_wide_bitsel_q` (and their `_c` combinational counterparts).

---

## Bug B — SimpleRangeSelect Flat-Source Bug (submodule flops after dfg_inline)

### Location
`src/frontends/systemverilog/passes/elaboration.cpp` ~line 3024 (SimpleRangeSelect case)

### What happens
For `instr_addr_q[31:1]` where `instr_addr_q` is `logic [31:1]` inside `ibex_fetch_fifo`:

1. **Elaboration** does NOT adjust indices (Bug B itself):  
   Stores raw source-space indices: `SLICE(instr_addr_q.q, CONST(31), CONST(1))`

2. **After `dfg_inline`**: The submodule flop's INPUT node loses `packed_dims` (becomes flat).

3. **Simulator** sees flat source, uses `bit_pos = low = 1`.  
   For a 31-bit source: `source.slice(31, 1)` copies bits [1..31] — bit 31 is out of range → MSB forced to 0. Result = `src >> 1` with MSB=0.

### Impact
Full-range selects on submodule non-zero-bound flops return the value shifted right by `dim.right` bits, with that many high bits forced to 0. For `instr_addr_q[31:1]` with lower=1: the 31-bit value is shifted right by 1, LSB dropped, MSB=0.

In ibex, this corrupts `instr_addr_next`, the prefetch FIFO address. The counter increments incorrectly whenever `instr_addr_q`'s LSB is 1, causing the instruction address to diverge from Verilator.

---

## Why the Bugs Cancel for Top-Level SimpleRangeSelect

For a top-level flop `nzb_load` (`logic [7:1]`):

- Elaboration stores raw (7,1) for `nzb_load[7:1]` — not adjusted.
- Simulator sees `packed_dims=[{7,1}]`, computes `bit_pos = 1 - 1 = 0`.
- Result: `source.slice(6, 0)` = all 7 bits correctly. ✓

The elaborator's missing adjustment and the simulator's adjustment coincidentally cancel. This is why `nzb_full_q`, `nzb_lower_q`, etc. **pass** in `array_indexing` even though SimpleRangeSelect doesn't adjust.

---

## Why the Bugs Don't Cancel for Submodule SimpleRangeSelect

After `dfg_inline`, the submodule flop's INPUT node is flat (no `packed_dims`). The simulator's packed_dims path is never taken, so no cancellation occurs. Raw index 1 is used as `bit_pos`, giving the wrong result.

---

## Interaction Matrix

| Flop location | Operation | Elaboration adjusts? | packed_dims at sim? | Simulator adjusts? | Result |
|---|---|---|---|---|---|
| Top-level | BitSelect `sig[k]` | ✓ (stores k-1) | ✓ | ✓ (subtracts dim.right) | WRONG (double-adjusted) |
| Top-level | SimpleRangeSelect `sig[h:l]` | ✗ (stores h,l raw) | ✓ | ✓ (subtracts dim.right) | Correct (accidental cancellation) |
| Submodule (after inline) | BitSelect `sig[k]` | ✓ (stores k-1) | ✗ | ✗ | Correct |
| Submodule (after inline) | SimpleRangeSelect `sig[h:l]` | ✗ (stores h,l raw) | ✗ | ✗ | WRONG (no adjustment) |

---

## Root Cause of Inconsistency

The **contract for SLICE indices is undefined**:

- BitSelect elaboration assumes: indices are **internal-space** (0-based, already adjusted). It stores the adjusted offset.
- SimpleRangeSelect elaboration assumes: indices are **source-space** (raw). It stores the raw indices.
- The simulator assumes: indices are **source-space** when `packed_dims` are present, **internal-space** when flat.

No single assumption is consistently applied. The fix must choose one contract and apply it everywhere.

---

## Fix Options

### Option 1 — Normalize at elaboration (recommended)
Make SimpleRangeSelect adjust indices like BitSelect already does. Both store **internal-space** (0-based) indices.

Then:
- Remove the `packed_dims` adjustment from the simulator (always use `bit_pos = low`).
- The flat-source path becomes the only path, always correct.
- Also fix `dfg_inline` to strip `packed_dims` from submodule flop INPUT nodes (or ensure consistency — since internal-space indices don't need adjustment, it doesn't matter).

**Change locations:**
- `elaboration.cpp` SimpleRangeSelect case (~line 3029): adjust `left` and `right` using `packedIndexOffsetFromLsb` before storing constants.
- `simulator.cpp` SLICE case (~line 462): remove the `packed_dims` branch; always use `bit_pos = low`.

### Option 2 — Normalize at simulator
Keep both elaboration paths as-is. The simulator must know which convention each SLICE uses. This requires tagging SLICE nodes (a new DFG node attribute) to indicate whether indices are source-space or internal-space — more invasive.

---

## Discovery Process

1. ibex validate: `instr_addr_next` diverges from Verilator at 305000ps.
2. VCD tracing: `addr_incr_two` diverges → traced upstream to `instr_addr_next` feeding back.
3. DFG inspection: found `SLICE(instr_addr_q.q, 31, 1)` with high=31 on a 31-bit source — bit 31 out of range.
4. Believed this was a simple SimpleRangeSelect bug. Added test constructs to `array_indexing`.
5. Surprisingly, `nzb_full_q` (SimpleRangeSelect on top-level flop) **passed** in validate.
6. Added debug printf to `simulator.cpp` SLICE case → revealed `bit_pos=0` even though `low=1`.
7. Realized: the JSON doesn't serialize `packed_dims`. Top-level INPUT nodes retain them at runtime.
8. Worked out the full interaction matrix above.
9. True failing path: BitSelect double-adjustment (nzb_load[1] as MUX selector → always 0).

---

## Test Coverage

`tests/array_indexing` was extended to cover a full matrix of source types × index types.

### Index types tested

| Notation | Meaning |
|---|---|
| `sb` | static bit select `sig[k]` |
| `db` | dynamic bit select `sig[dyn]` |
| `sp` | static part select `sig[h:l]` |
| `dp` | dynamic part select `sig[base +: w]` |

Dynamic inputs `nzb_dyn_idx` (3-bit, clamped to [1:7]) and `nzb_dyn_base` (3-bit, clamped to [1:5]) drive `db` and `dp` tests. Clamping is done in RTL; TB drives arbitrary values.

### Failure matrix (observed 2026-06-08)

| Source | sb | db | sp | dp |
|---|---|---|---|---|
| Internal flop `nzb_load [7:1]` | FAIL (pre-existing) | **FAIL** | PASS (cancellation) | **FAIL** |
| Output-port flop `nzb_oflop_q [7:1]` | **FAIL** | **FAIL** | PASS (cancellation) | **FAIL** |
| Generate-local flop `g_nzb.nzb_gflop [7:1]` | **FAIL** | **FAIL** | PASS (cancellation) | **FAIL** |
| Module-level comb signal `nzb_wire [7:1]` (`nzb_load ^ nzb_cnt`) | **FAIL** | **FAIL** | PASS | **FAIL** |
| Generate-local comb signal `g_nzb.nzb_gsig [7:1]` | (not compared — see below) | (not compared) | (not compared) | (not compared) |

**Key findings:**
- Static part select passes everywhere. The accidental cancellation (Bug B missing + simulator adjusting via `packed_dims`) holds for all source types that carry `packed_dims`, and for flat nodes the missing adjustment happens to produce 0-based results that are still correct.
- All other index types fail across every source type, not just flops. The module-level comb signal `nzb_wire` (an XOR result) also fails, meaning `packed_dims` is preserved on computed nodes that inherit the type from a NZB-declared signal.
- Generate-local comb signal outputs (`nzb_gsig_*`) are registered module-level ports and ARE compared; they fail the same way as `nzb_msig_*`.

**Note on generate-local comb signal internal signal (`nzb_gsig`):** the internal signal itself is not directly compared because the compiler emits it flat (no scope) while Verilator scopes it under `g_nzb`. See `rca_generate_scope_bug.md`.

### Pre-existing coverage
- **`tests/ibex_core`**: exercises SimpleRangeSelect flat-source (Bug B). Fails on `instr_addr_next` and downstream signals.
- **`tests/general_features_test`**: nzb constructs added using only SimpleRangeSelect on a top-level flop — all pass (accidental cancellation).
