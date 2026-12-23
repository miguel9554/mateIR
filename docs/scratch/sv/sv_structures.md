# SystemVerilog Structures — Language Reference (§5.10, §7.2)

This document describes the structure features of IEEE Std 1800-2023, focusing on
what the language permits. Sections 5.10 (structure literals) and 7.2 (structures)
are covered. All section references are to IEEE Std 1800-2023.

---

## §7.2 Structures — Overview

A structure is a collection of named data types that can be referenced as a whole or
by individual member name using the `.` operator.

```systemverilog
IR.opcode = 1;   // member access
```

Structures come in two fundamental flavours: **unpacked** (the default) and
**packed**. The keyword `packed` makes the difference explicit.

### Declaration syntax

```
struct [ packed [ signed | unsigned ] ] {
    data_type member_name [= default_expr] ;
    ...
} [ variable_name ] ;
```

---

## §7.2 — Unpacked structures

Declared without the `packed` keyword. Unpacked is the default.

```systemverilog
struct {
    bit [7:0] opcode;
    bit [23:0] addr;
} IR;                   // anonymous — declares IR directly
```

Key rules:
- **Members may be any data type** — packed vectors, integers, reals, other
  structs, arrays, strings, classes, etc.
- Layout is **implementation-defined** (toolchain-specific, normally matching
  the C ABI). There may be padding between members.
- An unpacked struct **cannot be used as a vector**. Arithmetic, logical,
  and bitwise operators on the struct as a whole are illegal.
- A `signed` or `unsigned` qualifier on an unpacked struct is **illegal**.
- Members may carry a `rand` or `randc` qualifier (verification use; not
  synthesisable).

---

## §7.2.1 — Packed structures

Declared with the `packed` keyword. Fields are laid out contiguously in
memory — no gaps — forming a single bit vector.

```systemverilog
struct packed {
    bit [7:0]  opcode;
    bit [23:0] addr;
} IR;                   // IR is a 32-bit vector
```

### The key difference: packed structs are words

When a packed struct appears as a primary expression, **it is treated as a
single vector** of width equal to the sum of all member widths. This means:

- All arithmetic (`+`, `-`, `*`, `/`), logical (`&&`, `||`), bitwise
  (`&`, `|`, `^`, `~`), comparison, and shift operators work on the struct
  as a whole, exactly as they would on `logic [N-1:0]`.
- The struct can be assigned to and from plain bit vectors of the same width.
- A contiguous bit range can be selected as if the struct were a packed array
  `[n-1:0]`:

```systemverilog
struct packed { byte c; bit [7:0] d; } s; // 16-bit word
s[15:8]  // selects c (the upper byte)
s[7:0]   // selects d (the lower byte)
```

### Bit ordering

The **first declared member is the most significant**; subsequent members
follow in decreasing significance. For the example above the total word is
`{c, d}` with `c` occupying bits [15:8] and `d` occupying bits [7:0].

### Signedness

Default is `unsigned`. The optional qualifier `signed` or `unsigned` changes
how the entire vector is interpreted when used in arithmetic:

```systemverilog
struct packed signed   { int a; shortint b; byte c; bit [7:0] d; } pack1;
struct packed unsigned { time a; integer b; logic [31:0] c; }      pack2;
```

### 2-state vs 4-state

- If **all** members are 2-state (`bit`, `int`, `shortint`, `byte`, …), the
  packed struct is a 2-state vector.
- If **any** member is 4-state (`logic`, `reg`, `integer`, `time`, …), the
  entire struct is a 4-state vector. Reading a 2-state member out of a
  4-state struct involves an implicit 4→2-state conversion; writing a 2-state
  value into a 4-state struct involves an implicit 2→4-state conversion.

### Allowed member types in packed structs

Only **packed data types** and the **integer data types** listed in §6.11
(Table 6-8) are legal. Specifically allowed:
- Packed bit vectors: `bit [N:0]`, `logic [N:0]`, `reg [N:0]`
- Integer types: `byte`, `shortint`, `int`, `longint`, `integer`, `time`
- Other `struct packed` types (nesting)
- `union packed` types

Not allowed in packed structs: real-valued types, strings, unpacked arrays,
classes, chandles, or any unpacked struct/union.

### Example — ATM cell

```systemverilog
typedef struct packed {
    bit [3:0]      GFC;
    bit [7:0]      VPI;
    bit [11:0]     VCI;
    bit            CLP;
    bit [3:0]      PT;
    bit [7:0]      HEC;
    bit [47:0][7:0] Payload;
    bit [2:0]      filler;
} s_atmcell;
```

---

## Anonymous vs. typedef structs

Both packed and unpacked structs can be declared anonymously (directly naming
a variable) or via `typedef` (naming the type for reuse):

```systemverilog
// Anonymous — struct type has no name; only IR exists
struct { bit [7:0] opcode; bit [23:0] addr; } IR;

// Typedef — the type 'instruction' is reusable
typedef struct {
    bit [7:0]  opcode;
    bit [23:0] addr;
} instruction;

instruction IR;
instruction fetch_reg;
```

Typedef packed structs are identical:

```systemverilog
typedef struct packed { bit [3:0] tag; bit [11:0] data; } tagged_word;
tagged_word w;
```

---

## §7.2.2 — Assigning to structures

### Whole-struct assignment and subroutine passing

A struct variable can be assigned as a whole and passed to/from subroutines
as a whole, provided the types match.

### Per-member default values

Members of a `typedef struct` can carry inline default constant expressions:

```systemverilog
typedef struct {
    int  addr = 1 + CONSTANT;   // constant expression
    int  crc;                   // no default → uses type's default (0 for int)
    byte data[4] = '{4{1}};
} packet_t;

packet_t p;  // p.addr = 1+CONSTANT, p.crc = 0, p.data = '{1,1,1,1}
```

Rules:
- The expression must be a **constant expression**.
- If the variable declaration provides an explicit initial value, the
  typedef's defaults are **entirely suppressed**:

```systemverilog
packet_t p = '{1, 2, '{2,3,4,5}};  // typedef defaults ignored
```

- Per-member defaults are **not allowed** in packed structs or in unpacked
  structs that contain a union member.
- Per-member defaults are **ignored** when the struct type is used to declare
  a net (unless the net has a user-defined nettype).

---

## §5.10 — Structure literals

Structure literals use the assignment-pattern syntax `'{...}`. They appear
wherever an expression of a struct type is expected and may optionally carry
an explicit type prefix.

### Type resolution

The type of a literal is determined either by:
- **Explicit prefix**: `instruction'{opcode:8'hFF, addr:24'h0}`
- **Implicit context**: the left-hand side or enclosing expression supplies
  the type

```systemverilog
ab c;
c = '{0, 0.0};               // type inferred from c
c = ab'{0, 0.0};             // explicit prefix
```

### Positional form

Members are listed in **declaration order**, one value per member. Nested
structs require **nested braces** — the flat C-style alternative is illegal.

```systemverilog
typedef struct { int a; shortreal b; } ab;
ab c = '{0, 0.0};            // positional: a=0, b=0.0
```

Flat syntax for nested structs is **not allowed**:

```systemverilog
ab abarr[1:0] = '{'{1, 1.0}, '{2, 2.0}};   // correct: nested braces
// ab abarr[1:0] = '{1, 1.0, 2, 2.0};      // ILLEGAL
```

### Named-member form

```systemverilog
c = '{a:0, b:0.0};           // member name → value
```

### Default form

```systemverilog
c = '{default:0};            // all members set to 0
```

### Type-keyed form

```systemverilog
d = ab'{int:1, shortreal:1.0};  // all int members = 1, all shortreal = 1.0
```

### Replication in literals

The replication operator `{N{...}}` can be used inside a literal to fill
the exact number of members. The inner braces of the replication are removed
when expanding:

```systemverilog
struct {int X, Y, Z;} XYZ = '{3{1}};   // X=1, Y=1, Z=1
```

Complex nested replication follows the same removal rule — each replication
expands one level of braces:

```systemverilog
typedef struct {int a, b[4];} ab_t;
ab_t v1[1:0][2:0];
v1 = '{2{'{3{'{a, '{2{b,c}}}}}}};
// outer {2{...}} fills 2 rows; middle {3{...}} fills 3 columns;
// inner {2{b,c}} fills 2 elements of b
```

---

## Summary of allowed forms

| Feature | Unpacked struct | Packed struct |
|---|---|---|
| Member types | Any data type | Packed types + integer types (§6.11) only |
| As a vector (arithmetic/bitwise) | **No** | **Yes** — treated as `logic [N-1:0]` |
| Bit-range selection on whole struct | **No** | **Yes** — `[n-1:0]` |
| Signedness qualifier | **Illegal** | `signed` / `unsigned` (default unsigned) |
| Anonymous declaration | **Yes** | **Yes** |
| `typedef` | **Yes** | **Yes** |
| Per-member default values | **Yes** (constant expr) | **No** |
| Union member with per-member defaults | **No** | N/A |
| Whole-struct assignment | **Yes** | **Yes** |
| Subroutine pass by value | **Yes** | **Yes** |
| `rand`/`randc` member qualifier | **Yes** | **No** |
| Literal `'{...}` | **Yes** | **Yes** |
| Literal positional form | **Yes** (nested braces) | **Yes** (nested braces) |
| Literal named-member form `'{a:v}` | **Yes** | **Yes** |
| Literal default form `'{default:v}` | **Yes** | **Yes** |
| Literal type-keyed form | **Yes** | **Yes** |
| Literal replication | **Yes** | **Yes** |
