# T3c.1 offender map (operand contracts, log-only)

Source: `tools/t3c1_collect.py` (run via `scripts/docker-run.sh`) runs
`mate --check-dfg-types=log` over all 199 PASS tests (0 mate failures) and aggregates
`debug_output/<top>/dfg_operand_check.log`. Counts are distinct (test, module, node, op, rule, loc)
keyed by the FIRST pass in which the node offends. Raw summary: `build/t3c1/summary.txt`
(server-generated; regenerate with the tool). Job `t3c1b`, binary tree 9cd06bb5.

Rules checked: operand_width_mismatch (binary operands differ), operand_vs_result,
mux_arm_vs_result, shift_lhs_vs_result, signal_vs_driver, untyped_at_type_propagation,
retyped_by_type_propagation (pass-3 before/after snapshot, so it covers the backward pass).

## Result: 4910 distinct offenders (10027 records summed over passes)

| count | first pass | op | rule |
|---:|---|---|---|
| 2569 | 03_type_propagation | SLICE | untyped_at_type_propagation |
| 1924 | 03_type_propagation | MUX | untyped_at_type_propagation |
| 320 | 00_elaboration | EQ | operand_width_mismatch (3/4/5/6-bit idx vs 32-bit const) |
| 64 | 01_dfg_inline | EQ | operand_width_mismatch (5 vs 32) |
| 32 | 00_elaboration | GE | operand_width_mismatch (32 vs 5) |
| 1 | 00_elaboration | ADD | operand_width_mismatch (5 vs 32, result untyped) |

Zero offenders in: operand_vs_result, mux_arm_vs_result, shift_lhs_vs_result, signal_vs_driver,
retyped_by_type_propagation. I.e. on the PASS corpus the backward pass (type_propagation.cpp 93-132)
never changes a type, and no SIGNAL/OUTPUT/MUX/shift width mismatch exists today. The only
width contract violations are compares with an unsized 32-bit index constant, plus untyped nodes.

Offenders by test: apb_gpio 3680 (generate loops over `if` merges and dynamic bit writes),
ibex_core 158, int_atom_select 132, case_wide_target_bytes 126, flop_slices_generate_blocks 120,
unpacked_flop_element_partial_write 107, same_origin_partial_overwrite 96, packed_nd_select_write 75,
lhs_dynamic_select_forms 65 (rest < 60 each, 23 tests total).

## Top source locations
- SLICE untyped: apb_gpio.sv:273:9 x384, :223:17 x372, :199:17 x186.
- MUX untyped: apb_gpio.sv:273:9 x384, :223:17 x378, :210:9 x192.
- EQ 3/4/5/6 vs 32: int_atom_select.v:44:9 x64, :34:9 x32; taxi_dynamic_lhs_partselect_fail.v:166:24 x32;
  ibex_cs_registers.sv:690:11 x32 and :703:11 x32 (`mhpmcounter_we[mhpmcounter_idx] = 1'b1`, first seen at dfg_inline).
- GE/ADD 32 vs 5: lhs_dynamic_select_forms.v:24:23 (`p[{k,2'b0}+:4] = ...`).

## Producers (inferred from the builders; not instrumented per site)
Every node created by `graph.mux(...)`/`graph.slice(...)` without a following type stamp reaches
pass 3 untyped; pass 3 types it forward from operands. Candidate sites:
- MUX untyped: elaboration.cpp:1069, 1109 (if/else branch merges, `mux->loc = loc` only; matches the
  apb_gpio `if` locations), 1361 (case), 2588 (dynamic element write), 2713 (dynamic bit write);
  expr_build.cpp:511 (dynamic read mux), 864/884/949/1396 (?:); vectorize.cpp:324, 373; constant_fold.cpp:232.
- SLICE untyped: elaboration.cpp:506, 645, 662, 2023, 2491, 2572, 2706, 2709; expr_build.cpp:591, 673,
  738, 998, 1004, 1020, 1056, 1858, 1908, 2030, 2540; vectorize.cpp:69, 120, 410.
- EQ/GE/ADD with 32-bit constant vs narrow index: elaboration.cpp:2584 (`eq(dynamicBitSelectorNode, constant(k))`),
  2691/2694 (`ge(idxConst, dynamicRangeBaseNode)`), 2673 (`add(...)` window end); the ibex 64 are
  the 2584 site after inlining. expr_build.cpp:1715/1719 compares were NOT flagged (equal widths there).
Sizing for T3c.2: no operand-width producer other than elaboration.cpp 2584/2673/2691/2694; the bulk
is typing (stamp type at build for ~4500 mux/slice nodes), not width fixes. Which of the candidate
sites above are hit is unconfirmed; T3c.2 should instrument or make propagateTypes throw to find out.

## Probes on HEAD (d6ef63d) via tools/probe.py, snippets build/snippets/t3c1_p{1,2,3}.sv
- `(a-b)>>>k` signed 8-bit: PASS (work and ref).
- `(a-b)<c` signed/unsigned mixes, 12-bit c: PASS (two forms: signed a with unsigned b, signed c;
  signed a2 with unsigned b, unsigned c2).
- `z9 = a8 - b8` (9-bit result): PASS.
