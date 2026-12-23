# Type system

How mate represents SystemVerilog types.

**Status: approved design, not implemented yet.** "Differences from the current code" at the end lists what still has to change.
Update this file in the same commit that changes the behaviour. Clause numbers refer to IEEE 1800-2023.

## Model

**Types point at each other and compose.** An array holds one range and points to the type of its elements. A struct points to the
types of its fields. Each type knows only its own level: its kind, its sign, and what it is made of.

| Kind | Made of | Example |
|---|---|---|
| `Logic` | nothing: one bit, the base case | `logic a` |
| `PackedArray` | one range and an element type (packed) | `logic [7:0]`, `st [3:0]` |
| `UnpackedArray` | one range and an element type (any) | `logic [7:0] m [0:3]` |
| `Enum` | a base type and members | `enum logic [1:0] {A, B}` |
| `Struct` | fields, each with a name and a type; packed or not | `struct packed {...}` |
| `Union` | members, each with a name and a type; packed | `union packed {...}` |

An array has exactly one range. More dimensions are arrays of arrays.

```cpp
class Type {
public:
    Kind kind() const;
    int  width() const;                             // total bits, computed when the type is built
    bool isSigned() const;                          // the sign of this level
    Type peel() const;                              // the type after one index
    const Type& field(std::string_view name) const; // the type of a struct field or union member

private:
    Kind kind_;
    bool is_signed_;
    Dimension range_;                               // arrays only
    std::shared_ptr<const Type> element_;           // arrays only
    TypeMetadata metadata_;                         // fields, members, enum base, type name
};
```

This is a sketch: names may change, the structure may not.

## Rules

1. **A type is immutable** and is built only by functions that enforce these rules. Types can therefore be shared: every variable
   declared with a typedef can point to the same type.
2. **The width is computed, never set:**
   - `Logic`: 1;
   - arrays: range size × element width, packed and unpacked;
   - enum: its base type's width;
   - struct: the sum of its fields, packed and unpacked;
   - union: its members' width, which must be equal.

   This is the value of `$bits` (20.6.2).
3. **Width does not imply indexable.** An unpacked struct has a width but cannot be indexed.
4. **Packed types contain only packed types** (7.4.1, 7.2.1). An array of unpacked structs can only be an `UnpackedArray`.
5. **No code may invent, default or guess a range.** `int` is a signed `PackedArray [31:0]` of `Logic`.
6. **Ranges keep the declared numbering.** For `logic [11:4] a`, `a[4]` is the least significant bit.

## Building a type from a declaration

Start from the base type and wrap it once per range, from the innermost outwards: packed ranges first, then unpacked ones.
The `signed` keyword applies only to the outermost packed range.

```
typedef logic signed [7:0] s8;
s8 [3:0] b;

T0  { Logic,       signed: no }
T1  { PackedArray, signed: yes, range: [7:0], element: → T0 }     s8
T2  { PackedArray, signed: no,  range: [3:0], element: → T1 }     type of b

logic signed [3:0][7:0] a;

T3  { PackedArray, signed: no,  range: [7:0], element: → T0 }
T4  { PackedArray, signed: yes, range: [3:0], element: → T3 }     type of a
```

A named type is never merged into the array around it: it stays a type of its own, with its own sign and range.

## Indexing: peel

Each index returns the type one level down. It does not depend on the index value.

| Type | `peel()` returns |
|---|---|
| `PackedArray`, `UnpackedArray` | the element type |
| packed `Struct`, `Union`, `Enum` | `Logic`, unsigned: they can be selected as a vector `[n-1:0]` (7.2.1, 7.3.1) |
| `Logic`, unpacked `Struct` | error |

An enum is selected through its base type, so it keeps the base's range.

```
st [3:0] v     PackedArray [3:0] of st
v[i]           st
v[i][j]        Logic
v[i][j][k]     error
```

Unpacked ranges are the outermost levels, so they peel first: for `logic [7:0] m [0:3]`, `m[1]` is a `logic [7:0]`.

## Fields

`.x` is legal when the kind is `Struct` or `Union`, and returns that field's type. For `st [3:0] v`, `v.x` is an error because `v` is
a `PackedArray`; `v[2].x` is legal.

## Signs

Each type has one sign, for its own level. This gives the rules of 7.4.1 without special cases: an array declared signed is signed as
a whole, and its elements are unsigned unless they are of a named type declared signed.

| Declaration | Expression | Sign |
|---|---|---|
| `logic signed [3:0][7:0] a` | `a` | signed |
| | `a[1]` | unsigned |
| `s8 [3:0] b` | `b` | unsigned |
| | `b[1]` | signed |
| | `b[1][0]` | unsigned |

A part-select is always unsigned. Unpacked arrays and unpacked structs have no sign.

## Structs

```systemverilog
typedef struct packed {
    logic              valid;
    logic signed [3:0] x;
    logic [1:0][7:0]   d;
} p_t;

typedef struct {
    p_t         hdr;
    logic [7:0] mem [0:3];
} u_t;
```

```
L   { Logic,         signed: no }
X   { PackedArray,   signed: yes, range: [3:0], element: → L }
D0  { PackedArray,   signed: no,  range: [7:0], element: → L }
D1  { PackedArray,   signed: no,  range: [1:0], element: → D0 }
M   { UnpackedArray, range: [0:3], element: → D0 }

P   { Struct p_t, packed, signed: no, width: 21,  fields: valid → L, x → X, d → D1 }
U   { Struct u_t, unpacked,           width: 53,  fields: hdr → P, mem → M }
```

The first field of a packed struct takes the most significant bits. Positions follow from the widths and are not stored: in `p_t`,
`valid` is bit 20, `x` is 19..16 and `d` is 15..0.

| | Packed | Unpacked |
|---|---|---|
| Fields can be | packed types | any type |
| Access by field | yes | yes |
| Access by bit | yes, as `[n-1:0]` | no |
| Usable as one number | yes | no |
| Can be signed | yes | no |

## Enums

An enum adds names to a base type. Its width, sign and range come from the base. With no base written, the base is `int`.

```
typedef enum logic [1:0] {IDLE, RUN, DONE} state_e;

B   { PackedArray, signed: no, range: [1:0], element: → L }
E   { Enum state_e, base: → B, width: 2,  members: IDLE = 2'b00, RUN = 2'b01, DONE = 2'b10 }
```

`state_e [3:0] v` is a `PackedArray [3:0]` of `state_e`, so `v[2]` is a `state_e`.

## Unions

Same form as a struct, but every member covers the same bits. Members must have equal widths.

```
typedef union packed { logic [7:0] raw; st s; } u8_t;     // st is a packed struct of 8 bits

R   { PackedArray, signed: no, range: [7:0], element: → L }
U   { Union u8_t, signed: no, width: 8,  members: raw → R, s → st }
```

## Coverage

| SystemVerilog | Representation |
|---|---|
| `bit`, `logic`, `reg` | `Logic` |
| `byte`, `shortint`, `int`, `longint`, `integer`, `time` | `PackedArray` of `Logic` |
| `typedef`, `parameter type` | the type they name |
| interfaces, modports | not data types: each signal inside has its own type |
| `real`, `string`, `event`, `chandle`, classes, queues, dynamic and associative arrays | none: not synthesizable |
| unpacked, tagged and `soft` unions | none: not supported |

Integer types with a predefined width cannot have packed dimensions (7.4.1): `int [3:0] x` is an error.

## DFG nodes

DFG nodes have no SystemVerilog type. They carry raw bits and store only a width. Signs live in the operations (signed compare,
arithmetic shift, sign extension). The `Module` holds the types and points to the nodes that carry each variable's bits. A struct,
packed or not, is split into one node per field.

## What a type does not record

- Two-state or four-state: `bit`, `logic` and `reg` are all `Logic`.
- The keyword: `int` and `logic signed [31:0]` are the same type.

## Differences from the current code

| Today | Design |
|---|---|
| one flat list of packed ranges and one of unpacked ranges per type | one range per array, pointing to its element type |
| a typedef's ranges are merged into the array around it, so `s8 [3:0]` loses the element sign | the named type stays intact |
| `logic a` and `logic [0:0] a` are stored the same | `Logic`, and `PackedArray [0:0]` of `Logic` |
| a stored range on a struct means "several structs" | the kind tells them apart |
| `width` is a public field, set separately | computed |
| for an unpacked array, `width` is the width of one element | total bits. Every existing use has to be reviewed |
| an enum stores only its base type's width and sign | it points to its base type |
| `int [3:0] x` is accepted and the dimension is dropped | error |
| each DFG node holds a full `Type` used only for its width | the node holds a width |

Order of work: DFG nodes store a width; this `Type` class.
