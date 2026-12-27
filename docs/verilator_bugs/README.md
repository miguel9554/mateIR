# Verilator bugs

Possible Verilator errors we ran into, to be analysed and reported upstream later. This is a current list, not a complete one.
Most entries have a self-checking repro `<slug>.sv` in this directory. Its first line is the command; run it from this
directory. A repro prints `FAIL` or does not build while the bug is there.

## How to add an entry

- Log every possible bug as soon as it shows up; a suspicion is enough. Status "possible": the code or snippet, got versus
  expected, the Verilator version and where it was found. No repro or analysis is needed yet.
- Status "confirmed", later: reproduced with Verilator alone, without mate, and the expected value derived from
  IEEE 1800-2023. Quote the clause and add the repro.
- If the standard is ambiguous, or Verilator may do it on purpose, the status is "unclear".
- Unsupported features that Verilator clearly reports as unsupported go in the short list at the end, not in the table.
- Before reporting, recheck on current Verilator master and search its issues.

## Summary

All entries: found on Verilator 5.046 2026-02-28 rev v5.046.

| Slug | Kind | Version | Status | Reported |
|---|---|---|---|---|
| [nested-pattern-unmasked](#nested-pattern-unmasked) | wrong value | 5.046 | confirmed | no |
| [array-pattern-swap](#array-pattern-swap) | wrong value | 5.046 | confirmed | no |
| [reversed-bounds-mapping](#reversed-bounds-mapping) | wrong value | 5.046 | confirmed | no |
| [signed-pattern-prefix](#signed-pattern-prefix) | wrong value | 5.046 | confirmed | no |
| [signed-output-zero-extended](#signed-output-zero-extended) | wrong value | 5.046 | confirmed | no |
| [struct-default-nested-ones](#struct-default-nested-ones) | wrong value | 5.046 | confirmed | no |
| [struct-default-array-member](#struct-default-array-member) | wrong value | 5.046 | confirmed | no |
| [constant-function-casez](#constant-function-casez) | wrong value | 5.046 | confirmed | no |
| [bits-unpacked-struct-array](#bits-unpacked-struct-array) | wrong value | 5.046 | confirmed | no |
| [out-of-range-select](#out-of-range-select) | wrong value | 5.046 | unclear | no |
| [comb-split-struct-sensitivity](#comb-split-struct-sensitivity) | wrong value | 5.046 | confirmed | no |
| [unsized-decimal-truncated](#unsized-decimal-truncated) | wrong value | 5.046 | confirmed | no |
| [assert-null-action-else](#assert-null-action-else) | wrong value | 5.046 | confirmed | no |
| [conditional-pattern-cpp](#conditional-pattern-cpp) | compile failure | 5.046 | confirmed | no |
| [struct-default-nested-cpp](#struct-default-nested-cpp) | compile failure | 5.046 | confirmed | no |
| [struct-default-element-cpp](#struct-default-element-cpp) | compile failure | 5.046 | confirmed | no |
| [struct-constant-assign-cpp](#struct-constant-assign-cpp) | compile failure | 5.046 | confirmed | no |
| [constant-struct-equality](#constant-struct-equality) | compile failure | 5.046 | confirmed | no |
| [constant-struct-member-select](#constant-struct-member-select) | compile failure | 5.046 | confirmed | no |
| [recursive-package-function](#recursive-package-function) | compile failure | 5.046 | confirmed | no |
| [struct-default-array-member-rejected](#struct-default-array-member-rejected) | rejects legal code | 5.046 | confirmed | no |
| [enum-packed-pattern-item](#enum-packed-pattern-item) | rejects legal code | 5.046 | confirmed | no |
| [enum-output-argument-rejected](#enum-output-argument-rejected) | rejects legal code | 5.046 | confirmed | no |
| [constant-function-inside-range](#constant-function-inside-range) | rejects legal code | 5.046 | confirmed | no |
| [constant-function-struct-write](#constant-function-struct-write) | rejects legal code | 5.046 | confirmed | no |
| [constant-multidim-select](#constant-multidim-select) | rejects legal code | 5.046 | confirmed | no |
| [unpacked-struct-parameter-override](#unpacked-struct-parameter-override) | rejects legal code | 5.046 | confirmed | no |
| [int-typedef-packed-dimension](#int-typedef-packed-dimension) | accepts illegal code | 5.046 | confirmed | no |
| [wildcard-import-redeclared](#wildcard-import-redeclared) | accepts illegal code | 5.046 | confirmed | no |
| [select-after-range](#select-after-range) | accepts illegal code | 5.046 | confirmed | no |
| [inside-mixed-signs](#inside-mixed-signs) | wrong value | 5.046 | unclear | no |

## Entries

### nested-pattern-unmasked

Version: Verilator 5.046 2026-02-28 rev v5.046. Status: confirmed.

```sh
verilator --binary --timing -Wno-fatal --top-module repro nested-pattern-unmasked.sv && ./obj_dir/Vrepro
```

```systemverilog
r4_t x;  // struct {logic [3:0] arr [0:1]; logic flag;}
x = '{'{a[3:0], b[3:0]}, 1'b1};  // a = 8'h91, b = 8'ha7
```

- Got: `{x.arr[0], x.arr[1]}` is `9b7` (expected `17`): the whole bytes are stored. Variants in the repro: `logic [1:0]` elements and enum elements with member names give `2e7` (expected `7`). The same pattern assigned directly to an array is correct.
- IEEE 10.9.1: "Each expression item shall be evaluated in the context of an assignment to the type of the corresponding element in the array."
- Workaround: Assign the elements one by one under `ifdef VERILATOR`.
- Hit by: Array-pattern review snippets (`build/snippets/array_patterns/review3`, `review4`).

### array-pattern-swap

Version: Verilator 5.046 2026-02-28 rev v5.046. Status: confirmed.

```sh
verilator --binary --timing -Wno-fatal --top-module repro array-pattern-swap.sv && ./obj_dir/Vrepro
```

```systemverilog
logic [7:0] q [0:1];
q = '{8'h91, 8'ha7};
q = '{q[1], q[0]};
```

- Got: `a7a7`, expected `a791`. The same swap on a struct with two members is correct. With `<=`, `int` elements or a three-element rotation it also fails.
- IEEE 10.4.1: "The expression is the right-hand side value that shall be assigned to the left-hand side." 10.9: a pattern expression "shall yield the value that a variable of the data type would hold if it were initialized using the assignment pattern." The right-hand value is the old `q[1]` and `q[0]`.
- Workaround: None in the tests.
- Hit by: `build/snippets/array_patterns/review/ok/w_block_swap.sv`.

### reversed-bounds-mapping

Version: Verilator 5.046 2026-02-28 rev v5.046. Status: confirmed.

```sh
verilator --binary --timing -Wno-fatal --top-module repro reversed-bounds-mapping.sv && ./obj_dir/Vrepro
```

```systemverilog
typedef logic [7:0] down_t [1:0];
logic [7:0] copied [0:1];
copied = down_t'{8'h91, 8'ha7};
localparam down_t SOURCE = '{8'h91, 8'ha7};
sub #(.P(SOURCE)) u(...);  // parameter logic [7:0] P [0:1]
```

- Got: `{copied[0], copied[1]}` and `{P[0], P[1]}` are both `a791`, expected `91a7`: elements are matched by index. Typed patterns, parameter overrides, `localparam up_t L = S`, and in optimised builds also continuous `assign` copies of a variable array (`assign q = p;`, `plain_copy` in the repro, whether `p` is driven by a pattern or element by element; right with `-O0`). Procedural copies in the probes were correct.
- IEEE 7.6: "Correspondence between elements is determined by the left-to-right order of elements in each array."
- Workaround: Hand-written values for the Verilator side.
- Hit by: `tests/param_unpacked_override_order`, `tests/array_patterns`, `tests/type_d_array_equivalence`.

### signed-output-zero-extended

Version: Verilator 5.046 2026-02-28 rev v5.046. Status: confirmed.

```sh
verilator --binary --timing -Wno-fatal --top-module repro signed-output-zero-extended.sv && ./obj_dir/Vrepro
```

```systemverilog
task automatic t(output logic signed [3:0] o);  // also a function output
  o = -4'sd3;
endtask
logic [7:0] wide;
t(wide);
```

- Got: `wide` is `0d`, expected `fd`: the signed output is zero-extended.
- IEEE 13.5: an output formal is assigned to the actual on return; 10.7: the value is extended by the sign of the right-hand side.
- Workaround: Copy to a variable of the output's width, then assign that to the wider one.
- Hit by: `build/snippets/type_d/review`.

### signed-pattern-prefix

Version: Verilator 5.046 2026-02-28 rev v5.046. Status: confirmed.

```sh
verilator --binary --timing -Wno-fatal --top-module repro signed-pattern-prefix.sv && ./obj_dir/Vrepro
```

```systemverilog
typedef logic signed [1:0][7:0] pair_t;
localparam logic [23:0] CONSTANT = pair_t'{8'h92, 8'h34};
live = pair_t'{a, b};  // a = 8'h92, b = 8'h34
```

- Got: `009234` for both, expected `ff9234`. Through a variable of type `pair_t` the value is sign extended.
- IEEE 7.4.1: "If a packed array is declared as signed, then the array viewed as a single vector shall be signed." 10.9: "an assignment pattern expression has a self-determined data type".
- Workaround: None in the tests.
- Hit by: Array-pattern review snippets (`review2`, cases k2, k2k, k9).

### struct-default-nested-ones

Version: Verilator 5.046 2026-02-28 rev v5.046. Status: confirmed.

```sh
verilator --binary --timing -Wno-fatal --top-module repro struct-default-nested-ones.sv && ./obj_dir/Vrepro
```

```systemverilog
typedef struct {logic [7:0] hi; logic [3:0] lo;} inner_t;
typedef struct {inner_t member; logic flag;} outer_t;
localparam outer_t VALUE = '{default: '1};
```

- Got: `{hi, lo, flag}` is `0021`, expected `1fff`.
- IEEE 10.9.2: "Use of the default keyword applies to members in nested structures or elements in unpacked arrays in structures."
- Workaround: Write every member.
- Hit by: `tests/unpacked_struct_ops2`.

### struct-default-array-member

Version: Verilator 5.046 2026-02-28 rev v5.046. Status: confirmed.

```sh
verilator --binary --timing -Wno-fatal --top-module repro struct-default-array-member.sv && ./obj_dir/Vrepro
```

```systemverilog
typedef struct {logic [3:0] b; logic [3:0] m [0:1];} s_t;
localparam s_t C = '{b: 4'h7, default: 4'h3};
v = '{b: 4'h7, default: d};  // d = 4'h3
```

- Got: `{b, m[0], m[1]}` is `730` for both, expected `733`: only `m[0]` is filled.
- IEEE 10.9.2: "Use of the default keyword applies to members in nested structures or elements in unpacked arrays in structures."
- Workaround: Hand-written literals for every element.
- Hit by: `tests/struct_array_defaults`.

### constant-function-casez

Version: Verilator 5.046 2026-02-28 rev v5.046. Status: confirmed.

```sh
verilator --binary --timing -Wno-fatal --top-module repro constant-function-casez.sv && ./obj_dir/Vrepro
```

```systemverilog
casez (x) 4'b10??: return 1; default: return 0; endcase
localparam int Z = f_casez(4'b1010);
```

- Got: 0, expected 1. Same for `casex` and for `case ... inside` with a wildcard item. The same `casez` function called at run time is correct.
- IEEE 12.5.1: "Do-not-care values (z values for casez, z and x values for casex) in any bit of either the case_expression or the case_items shall be treated as do-not-care conditions". 11.4.13 for `inside`.
- Workaround: Rewrite with comparisons.
- Hit by: `tests/const_function_case_forms`.

### bits-unpacked-struct-array

Version: Verilator 5.046 2026-02-28 rev v5.046. Status: confirmed.

```sh
verilator --binary --timing -Wno-fatal --top-module repro bits-unpacked-struct-array.sv && ./obj_dir/Vrepro
```

```systemverilog
typedef struct {logic [2:0] a; logic [4:0] b;} word_t;
typedef word_t pair_t [0:1];
pair_t v;
$bits(v)
```

- Got: 2 (the element count), expected 16. Also seen with `$bits(f(x))` of a function returning `pair_t`. The cause is not the array: `$bits` of any unpacked struct gives 1 (expected 8 for a single `pair_t`-like struct, 17 for one with an array member), so an array gives its element count. Arrays of vectors are correct.
- IEEE 20.6.2: "The $bits system function returns the number of bits required to hold an expression as a bit stream."
- Workaround: Literal width under `ifdef VERILATOR`.
- Hit by: `build/snippets/type_c/bits_ret_uarr_ieee.sv`.

### out-of-range-select

Version: Verilator 5.046 2026-02-28 rev v5.046. Status: unclear.

```sh
verilator --binary --timing -Wno-fatal --top-module repro out-of-range-select.sv && ./obj_dir/Vrepro
```

```systemverilog
bit [7:0] r, w;  int i = 8;
r = 8'hff;  got_bit = r[i];  got_part = r[i +: 2];
w = 8'h00;  w[i +: 2] = 2'b11;
```

- Got: `{got_bit, got_part, w}` is `703`, expected `000`: the index wraps for reads and writes. Writes to an out-of-range element of an unpacked array are correct.
- IEEE 11.5.1: an invalid bit-select returns "x for 4-state and 0 for 2-state values"; a part-select completely out of bounds "shall have no effect on the data stored when written." The write rule has no 2-state exception. Verilator cuts the index to the bits it needs, and may do it on purpose: with a 4-bit index `-Wall` prints `WIDTHTRUNC: Bit extraction of var[7:0] requires 3 bit index, not 4 bits` (nothing with an `int` index).
- Workaround: Spell out the written bits under `ifdef VERILATOR`.
- Hit by: `tests/runtime_index_oob`.

### comb-split-struct-sensitivity

Version: Verilator 5.046 2026-02-28 rev v5.046. Status: confirmed.

```sh
verilator --binary --timing -Wno-fatal --top-module repro comb-split-struct-sensitivity.sv && ./obj_dir/Vrepro
```

```systemverilog
digit_t [1:0] pair;  // packed struct {bit [1:0] hi, lo;}
always_comb pair[0].hi = hi;
always_comb begin
  pair[0].lo = lo;
  pair[1] = pair[0] ^ 4'h9;
end
```

- Got: `pair[1]` is 8 after `hi` changes, expected 0: the second block does not rerun. No warning with `-Wall`. Not specific to structs: a plain vector fails the same way (got 8, expected 0) with `always_comb vec[3:2] = hi; always_comb begin vec[1:0] = lo; vec[7:4] = vec[3:0] ^ 4'h9; end`. Separate variables, or three separate blocks, work.
- IEEE 9.2.2.2.1: the sensitivity list includes "the expansions of the longest static prefix of each net or variable identifier or select expression that is read", except "Any expression that is also written within the block". `pair[0].hi` is read and not written there.
- Workaround: None in the tests.
- Hit by: Draft snippet. `tests/comb_packed_struct_array_genfor_ok` has a similar shape.

### unsized-decimal-truncated

Version: Verilator 5.046 2026-02-28 rev v5.046. Status: confirmed.

```sh
verilator --binary --timing -Wno-fatal --top-module repro unsized-decimal-truncated.sv && ./obj_dir/Vrepro
```

```systemverilog
localparam longint P = 4294967296;
```

- Got: -4294967296, expected 4294967296 (the constant is built as 33 bits, signed). Also `2147483648` gives -2147483648 and `4294967295` gives -1 (built as 32 bits, signed).
- IEEE 5.7.1: "4294967296 (2^32), a positive signed integer, shall be represented by at least 34 bits."
- Workaround: Use sized literals.
- Hit by: Noted in `docs/scratch/plan_frontend_semantics.md`.

### assert-null-action-else

Version: Verilator 5.046 2026-02-28 rev v5.046. Status: confirmed.

```sh
verilator --binary --timing -Wno-fatal --top-module repro assert-null-action-else.sv && ./obj_dir/Vrepro
```

```systemverilog
c = 0;  q = 0;
if (c) assert (1'b1); else q = 1;
```

- Got: `q` stays 0, expected 1: the `else` is bound to the assertion. The illegal `assert (1'b0); else q = 1;` with no `if` is accepted too.
- IEEE 16.3: `action_block ::= statement_or_null | [ statement ] else statement_or_null`; a lone `;` is not a `statement`, so it ends the action block. 12.4: an `else` is associated "with the closest previous if that lacks an else."
- Workaround: Give the assertion its own `else` clause.
- Hit by: `tests/assert_skip`.

### conditional-pattern-cpp

Version: Verilator 5.046 2026-02-28 rev v5.046. Status: confirmed.

```sh
verilator --binary --timing -Wno-fatal --top-module repro conditional-pattern-cpp.sv && ./obj_dir/Vrepro
```

```systemverilog
typedef struct {pair_t arr; logic flag;} rec_t;  // pair_t: logic [7:0] [0:1]
assign p = '{arr: sel ? pair_t'{a, b} : pair_t'{b, a}, flag: 1'b0};
```

- Got: C++ error `expected primary-expression before '{' token`. The same `?:` assigned to a plain array compiles.
- IEEE 11.4.11: "The conditional operator can be used with nonintegral types (see 6.11.1) and aggregate expressions (see 11.2.2)".
- Workaround: Assign the elements one by one.
- Hit by: Array-pattern review snippets (`cua_conddef`, `pun_conddef`).

### struct-default-nested-cpp

Version: Verilator 5.046 2026-02-28 rev v5.046. Status: confirmed.

```sh
verilator --binary --timing -Wno-fatal --top-module repro struct-default-nested-cpp.sv && ./obj_dir/Vrepro
```

```systemverilog
outer_t v;  // as in struct-default-nested-ones
initial v = '{default: '1};
```

- Got: C++ errors such as `request for member '__PVT__hi' in '1'`. With `begin`/`end` around a delay and the assignment it compiles and gives the wrong value `0021`.
- Possibly the same bug as struct-default-nested-ones: same construct.
- IEEE 10.9.2, as above.
- Workaround: Write every member.
- Hit by: Probe for struct-default-nested-ones.

### struct-default-element-cpp

Version: Verilator 5.046 2026-02-28 rev v5.046. Status: confirmed.

```sh
verilator --binary --timing -Wno-fatal --top-module repro struct-default-element-cpp.sv && ./obj_dir/Vrepro
```

```systemverilog
typedef struct {logic [7:0] f [0:1]; logic g;} s_t;
assign q = s_t'{g: c, default: b};
```

- Got: C++ error `invalid types 'CData'[unsigned int] for array subscript`. Likely the same cause as struct-default-array-member.
- IEEE 10.9.2, as above.
- Workaround: Hand-written elements.
- Hit by: `build/snippets/array_patterns/review/ok/k_uf_fdef.sv`.

### struct-constant-assign-cpp

Version: Verilator 5.046 2026-02-28 rev v5.046. Status: confirmed.

```sh
verilator --binary --timing -Wno-fatal --top-module repro struct-constant-assign-cpp.sv && ./obj_dir/Vrepro
```

```systemverilog
typedef struct {logic [3:0] b; logic [3:0] m [2];} s_t;
assign v = '{b: 4'h3, m: '{4'h3, 4'h3}};
```

- Got: C++ error `'...__struct__0' does not name a type`, with and without `--trace`.
- IEEE 10.9.2: a structure "can be constructed and deconstructed with a structure assignment pattern built from member expressions".
- Workaround: Assign leaf by leaf.
- Hit by: `tests/struct_array_defaults` (its comment blames tracing).

### constant-struct-equality

Version: Verilator 5.046 2026-02-28 rev v5.046. Status: confirmed.

```sh
verilator --binary --timing -Wno-fatal --top-module repro constant-struct-equality.sv && ./obj_dir/Vrepro
```

```systemverilog
localparam rec_t FIRST = '{8'h12, 4'h3};  // unpacked struct
localparam bit GOT = FIRST == SECOND;
```

- Got: Internal error `Unknown node type reached EmitCConstInit: EQ` (`!=`: `NEQ`). Unpacked arrays compare correctly.
- IEEE 11.2.2: "Aggregate expressions can also be compared with equality or inequality operators." 11.2.1: "Constant expressions can use any of the operators defined in Table 11-1."
- Workaround: Compare member by member.
- Hit by: `tests/unpacked_struct_ops2`, `tests/const_aggregate_expressions`.

### constant-struct-member-select

Version: Verilator 5.046 2026-02-28 rev v5.046. Status: confirmed.

```sh
verilator --binary --timing -Wno-fatal --top-module repro constant-struct-member-select.sv && ./obj_dir/Vrepro
```

```systemverilog
localparam s_t C = '{4'h1, '{4'h2, 4'h3}};  // struct {b; m [0:1];}
localparam logic [3:0] GOT = C.m[1];
```

- Got: Internal error `Unknown node type reached EmitCConstInit: ARRAYSEL` (`CONCAT` with deeper nesting).
- Possibly the same bug as constant-struct-equality: same internal error site (`V3EmitCConstInit.h:110`).
- IEEE A.8.4: `constant_primary ::= ... ps_parameter_identifier constant_select`, where `constant_select` includes member names and bit-selects.
- Workaround: Literals under `ifdef VERILATOR`.
- Hit by: `tests/struct_array_defaults`.

### recursive-package-function

Version: Verilator 5.046 2026-02-28 rev v5.046. Status: confirmed.

```sh
verilator --binary --timing -Wno-fatal --top-module repro recursive-package-function.sv && ./obj_dir/Vrepro
```

```systemverilog
package pkg;
  function automatic int sum(input int n);
    if (n == 0) return 0;
    return n + sum(n - 1);
  endfunction
endpackage
```

- Got: Internal error `No clone for package function` (`V3Scope.cpp`), for a run-time call and for a `localparam` call. A recursive function in a module works.
- IEEE 13.4.2: "An automatic function is reentrant, with all the function declarations allocated dynamically for each concurrent function call."
- Workaround: Closed form under `ifdef VERILATOR`.
- Hit by: `tests/const_function_recursion`.

### struct-default-array-member-rejected

Version: Verilator 5.046 2026-02-28 rev v5.046. Status: confirmed.

```sh
verilator --binary --timing -Wno-fatal --top-module repro struct-default-array-member-rejected.sv && ./obj_dir/Vrepro
```

```systemverilog
assign v = '{b: d, default: 4'h3};  // struct {logic [3:0] b, m [0:1];}
... {v.b, v.m[0], v.m[1]}
```

- Got: `Illegal assignment of constant to unpacked array`, reported on the reads of `v.m[0]` and `v.m[1]`.
- Possibly the same bug as struct-default-array-member.
- IEEE 10.9.2, as above.
- Workaround: Hand-written elements.
- Hit by: Probe for struct-default-array-member.

### enum-packed-pattern-item

Version: Verilator 5.046 2026-02-28 rev v5.046. Status: confirmed.

```sh
verilator --binary --timing -Wno-fatal --top-module repro enum-packed-pattern-item.sv && ./obj_dir/Vrepro
```

```systemverilog
typedef digit_t [1:0] item_t;  // digit_t: enum logic [1:0]
assign x = a;                   // item_t x; accepted
row = '{a, b};                  // item_t row [0:1]; rejected
```

- Got: `Item is incompatible with the array type.` Items of the same typed pattern form `row_t'{a, b}` are rejected too. With `logic [1:0][1:0]` as `item_t` it works.
- IEEE 10.9.1, items are evaluated as assignments to the element type. 7.6: "Any vector expression can be assigned to any packed array."
- Workaround: Cast each item to the element type.
- Hit by: `tests/array_patterns`.

### constant-function-inside-range

Version: Verilator 5.046 2026-02-28 rev v5.046. Status: confirmed.

```sh
verilator --binary --timing -Wno-fatal --top-module repro constant-function-inside-range.sv && ./obj_dir/Vrepro
```

```systemverilog
case (value) inside
  [6:10]: return 1;
  default: return 0;
endcase
localparam int GOT = classify(8);
```

- Got: `can't determine constant for FUNCREF 'classify'`, with the detail `INSIDERANGE: Unknown node type, perhaps missing visitor in SimulateVisitor`. Upstream may call it unsupported. `x inside {[6:10]}` as an operator works.
- IEEE 12.5.4 (`case ... inside` uses the set membership operator) and 13.4.3: constant functions are "a subset of normal functions".
- Workaround: Rewrite with comparisons.
- Hit by: `tests/const_function_case_forms`.

### constant-function-struct-write

Version: Verilator 5.046 2026-02-28 rev v5.046. Status: confirmed.

```sh
verilator --binary --timing -Wno-fatal --top-module repro constant-function-struct-write.sv && ./obj_dir/Vrepro
```

```systemverilog
rec_t p;  // struct {int member;}
p.member = value;
return p.member;
localparam int GOT = compute(11);
```

- Got: `can't determine constant for FUNCREF 'compute'`, with the detail `Assign LHS isn't simple variable`. A packed struct works. Upstream may call it unsupported.
- IEEE 13.4.3: constant functions are "a subset of normal functions"; none of the listed constraints forbids writing a member of a local struct.
- Workaround: Literal under `ifdef VERILATOR`.
- Hit by: `tests/const_function_config_writes`, `tests/const_select_paths`.

### constant-multidim-select

Version: Verilator 5.046 2026-02-28 rev v5.046. Status: confirmed.

```sh
verilator --binary --timing -Wno-fatal --top-module repro constant-multidim-select.sv && ./obj_dir/Vrepro
```

```systemverilog
localparam int M [0:1][0:1] = '{'{11, 12}, '{21, 22}};
localparam int GOT = M[1][0];
```

- Got: `Expecting expression to be constant, but variable isn't const: 'M'`.
- IEEE 6.20.2: "an individual member of an aggregate parameter may be used in an expression"; also `constant_select` in A.8.4.
- Workaround: Literals under `ifdef VERILATOR`.
- Hit by: `tests/const_aggregate_expressions`.

### unpacked-struct-parameter-override

Version: Verilator 5.046 2026-02-28 rev v5.046. Status: confirmed.

```sh
verilator --binary --timing -Wno-fatal --top-module repro unpacked-struct-parameter-override.sv && ./obj_dir/Vrepro
```

```systemverilog
module sub #(parameter pkg::pt_t P = '{8'h00, 4'h0}) (...);
sub #(.P(V)) u(o);  // localparam pkg::pt_t V = '{8'hab, 4'hc};
```

- Got: `Can't convert defparam value to constant: Param 'P' of 'u'`. A pattern literal as override fails the same way.
- IEEE 6.20.2: "In an assignment to, or override of, a parameter with an explicit type declaration, the type of the right-hand expression shall be assignment compatible with the declared type".
- Workaround: Use only the default.
- Hit by: `tests/unpacked_struct_ops2`.

### int-typedef-packed-dimension

Version: Verilator 5.046 2026-02-28 rev v5.046. Status: confirmed.

```sh
verilator --binary --timing -Wno-fatal --top-module repro int-typedef-packed-dimension.sv && ./obj_dir/Vrepro
```

```systemverilog
typedef int word_t;
word_t [1:0] v;
```

- Got: Accepted, `$bits(v)` is 64. Also accepted through `parameter type T = int` and for `byte`. The direct form `int [1:0]` is rejected.
- IEEE 7.4.1: "Packed arrays can be made of only the single bit data types (bit, logic, reg), enumerated types, and recursively other packed arrays and packed structures." "Integer types with predefined widths shall not have packed array dimensions declared."
- Workaround: None needed; mate rejects it.
- Hit by: `docs/scratch/plan.md`.

### wildcard-import-redeclared

Version: Verilator 5.046 2026-02-28 rev v5.046. Status: confirmed.

```sh
verilator --binary --timing -Wno-fatal --top-module repro wildcard-import-redeclared.sv && ./obj_dir/Vrepro
```

```systemverilog
import pkg::*;          // pkg has W = 2
localparam int X = W;   // imports pkg::W
localparam int W = 3;
```

- Got: Accepted, and `X` is 3: the reference is bound to the later declaration.
- A legal variant gives a wrong value (`X` is 3, expected 2), not in the repro: `import pkg::*; if (1) begin : b localparam int X = W; localparam int W = 3; end`
- IEEE 26.3: "If a wildcard imported symbol is made locally visible in a scope, any later locally visible declaration of the same name in that scope shall be illegal."
- Workaround: mate FAIL tests are not compared with Verilator.
- Hit by: `docs/scratch/cheshire/package-imports-design.md`.

### select-after-range

Version: Verilator 5.046 2026-02-28 rev v5.046. Status: confirmed.

```sh
verilator --binary --timing -Wno-fatal --top-module repro select-after-range.sv && ./obj_dir/Vrepro
```

```systemverilog
logic [3:0][3:0] v;
g = v[2:1][1];
```

- Got: Accepted; `g` is 3 for `v = 16'h1234`. Also on a flat vector, `f[7:4][5]`.
- IEEE A.8.4: `select ::= [ { . member_identifier bit_select } . member_identifier ] bit_select [ [ part_select_range ] ]`; a range can only be last.
- Workaround: None. mate accepts it too, and `chain_select_*` tests depend on it.
- Hit by: `docs/scratch/indexing-design.md`.

### inside-mixed-signs

Version: Verilator 5.046 2026-02-28 rev v5.046. Status: unclear.

```sh
verilator --binary --timing -Wno-fatal --top-module repro inside-mixed-signs.sv && ./obj_dir/Vrepro
```

```systemverilog
logic signed [7:0] value = -1;
as_operator = value inside {-1, 4'd3};
case (value) inside -1, 4'd3: as_case = 1; default: as_case = 0; endcase
```

- Got: Operator 1, case 0.
- IEEE 12.5.4: "the case_expression shall be compared with each case_item_expression (range_list) using the set membership inside operator", so the two must agree. Which value is right depends on whether signedness is decided per item or over the whole list, which 11.4.13 does not say directly. It does say that the result is "effectively the OR reduction of all the comparisons in the set", which favours per item: operator right, `case` wrong.
- Workaround: Avoid mixed signs.
- Hit by: `docs/scratch/plan.md`, "Undecided: inside".

### enum-output-argument-rejected

Version: Verilator 5.046 2026-02-28 rev v5.046. Status: confirmed.

```sh
verilator --binary --timing -Wno-fatal --top-module repro enum-output-argument-rejected.sv && ./obj_dir/Vrepro
```

```systemverilog
task automatic t(output e_t o);  // e_t is an enum
logic [6:0] wide;
t(wide);
```

- Got: `%Error-ENUMVALUE: Implicit conversion to enum`. Nothing is converted to the enum: the value is copied out of it.
- IEEE 13.5: an output formal is assigned to the actual on return; 6.19.3 restricts only assignments to an enum.
- Workaround: Pass a variable of the enum type and copy it.
- Hit by: `build/snippets/type_d/review`.

## Unsupported features

Reported by Verilator as unsupported or unimplemented. Seen on 5.046 in probes; no repro kept.

- Static cast to an unpacked array (6.24.3): `Unsupported: static cast to ...`.
  Reproduced during the type-query redesign with `$bits(row_t'(16'h12ab))`,
  where `row_t` is `logic [7:0] [2]` with an unpacked outer dimension. Expected
  width is 16. See `unpacked-array-static-cast.sv` and `type_query_unevaluated_pass`.
- Static cast to an unpacked struct (6.24.3): `Internal Error: ... Unimplemented: Casting non-simple data type`.
- Bit-stream cast from an unpacked struct to a packed struct or union (6.24.3),
  even under `$bits` with matching widths: `Unsupported: Size-changing cast on
  non-basic data type`. Seen in `review_a3/a3_const.json`, cases `k133` and `k138`.
- `==` between a `?:` of unpacked arrays or structs and an unpacked value (11.2.2), `(c ? v1 : v2) == v1`: `Comparison requires matching data types`.
- Bit-stream cast of such a `?:` to a vector (6.24.3), `l_t'(c ? v1 : v2)`: `Unsupported: Size-changing cast on non-basic data type`.
- Multidimensional instance or interface arrays: `Unsupported: Multidimensional instances/interfaces.`
- Unpacked array slice with a variable position, `mem[i +: 2]` (7.4.5): `Unsupported: Slice of non-constant bounds`,
  followed by an internal error.

## Unbased fill used as a bit-select index

- Status: possible, seen in Verilator 5.046.
- Repro: `verilator --binary -Wno-fatal --top-module repro fill-bit-select.sv`.
- Got: `fill=0 index1=1 index7=0` with `a = 8'h02`.
- Expected: the self-determined literal `'1` is one unsigned bit, and `a['1]`
  reads bit 1 (IEEE 1800-2023 5.7.1, 11.5.1 and 11.6).
- Found in `type_query_fill`, whose reference side uses the explicit index 1.

## Internal fault after rejecting a task as an operand

- Status: possible, seen in Verilator 5.046.
- Repro: lint `tests/const_function_nonconstant_name_fail/rtl/const_function_nonconstant_name_fail.sv`.
- Got: the expected error for `return n + t` where `t` names a task, followed by
  an internal fault and exit 139.
- Expected: a regular diagnostic and nonzero exit (IEEE 1800-2023 13.4 and 13.4.3).

## Internal error for an unpacked array in an integral concatenation

- Status: possible, seen in Verilator 5.046.
- Repro: lint `tests/packed_array_of_structs_unpacked_concat_fail/rtl/packed_array_of_structs_unpacked_concat_fail.sv`.
- Got: a width warning for `{UA}`, then `InitArray on non-array` at the preceding
  unpacked array initializer.
- Expected: rejection of the unpacked operand in an integral concatenation
  (IEEE 1800-2023 11.2.2 and 11.4.12).

## Immediate assertion in a constant function

- Status: possible, seen in Verilator 5.046.
- Source: an immediate `assert (a == a);` before the return in `f`, called by
  `localparam logic [15:0] K = f(4'd1, .c(4'd7), .b(4'd5));`.
- Got: `Location of non-constant ASSERT: Unknown node type, perhaps missing visitor in SimulateVisitor`.
- Expected: acceptance and the same value as the function without the always-true assertion.
- Found while running `const_function_named` in job `step1-evaluator-support-recheck`.

## Nested unpacked struct typedef in a package

- Status: possible, seen in Verilator 5.046.
- Repro: in a package, `typedef struct {logic [3:0] h;} us_t; typedef struct {us_t u; logic [7:0] m [2];} ns_t;`,
  import both into a module and declare variables of them.
- Got: the generated C++ does not compile (`'Vtb_ns_t__struct__0' does not name a type`).
- Expected: the design builds; the declarations are legal (IEEE 1800-2023 7.2).
