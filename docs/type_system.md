# Type system

How mate represents SystemVerilog types.

**Status: approved design, not implemented yet.** "Differences from the current code" at the end lists what still has to change.
Update this file in the same commit that changes the behaviour. Clause numbers refer to IEEE 1800-2023.

## Model

A type is a base (its kind) plus an ordered list of dimensions. Indexing removes ("peels") one dimension at a time.

| Part | Meaning |
|---|---|
| kind | `Integer`, `Enum`, `Struct` or `Union` |
| metadata | what the kind needs: enum members, struct fields, union members, type name |
| packed dimensions | ranges before the name, outermost first |
| unpacked dimensions | ranges after the name, outermost first |
| width | total number of bits, always computed, never set |

Both kinds of dimension are part of the type, because a typedef can carry both:

```systemverilog
typedef logic [7:0] mem_t [0:3];
```

There is no array kind. An array is any type with dimensions left to peel.

## Rules

1. **Dimensions are always stored.** `int` is a 32-bit vector, so it stores `[31:0]`. A packed struct of 8 bits stores `[7:0]`
   (7.2.1, 7.4.1). No code may invent, default or guess a range.
2. **A scalar has no dimensions.** `logic a` has none and is 1 bit wide. `logic [0:0] a` has one. Only the second can be indexed.
3. **The width is computed**, so it cannot disagree with the dimensions:
   - packed types: the product of the packed ranges (1 when there are none);
   - unpacked struct: the sum of its fields;
   - unpacked array: the element width times the size of every unpacked dimension.
   This is the value of `$bits` (20.6.2).
4. **Width does not imply indexable.** Only dimensions make a type indexable. An unpacked struct has a width and no dimensions.
5. **The last packed range of a struct, enum or union is its own bits.** It is `[n-1:0]`, computed from the fields, base type or
   members. Ranges before it come from the declaration.
6. **A type is immutable and is built only by functions that enforce these rules.**

## Examples

With `typedef struct packed { logic [3:0] x, z; } st;` and `typedef struct { logic [3:0] x, z; } u_t;`

| Declaration | kind | packed | unpacked | width |
|---|---|---|---|---|
| `logic a` | Integer | none | none | 1 |
| `logic [0:0] a` | Integer | `[0:0]` | none | 1 |
| `logic [3:0][7:0] a` | Integer | `[3:0][7:0]` | none | 32 |
| `int n` | Integer | `[31:0]` | none | 32 |
| `byte b` | Integer | `[7:0]` | none | 8 |
| `st s` | Struct | `[7:0]` | none | 8 |
| `st [0:0] v` | Struct | `[0:0][7:0]` | none | 8 |
| `st [3:0] v` | Struct | `[3:0][7:0]` | none | 32 |
| `logic [7:0] m [0:3]` | Integer | `[7:0]` | `[0:3]` | 32 |
| `u_t u` | Struct | none | none | 8 |

## Indexing: peel

Each index removes the outermost dimension: unpacked dimensions first, then packed ones. The type after an index does not depend
on the index value. Peeling a type with no dimensions left is an error.

```
st [3:0] v    [3:0][7:0]   four st
v[i]               [7:0]   one st
v[i][j]             none   one bit (kind Integer)
v[i][j][k]                 error
```

Peeling the last range of a struct, enum or union gives one plain bit: its kind becomes `Integer`.

Ranges keep the declared numbering. For `logic [11:4] a`, `a[4]` is the least significant bit.

## Fields

After the indexes are peeled, a field name is legal when what is left is **one** struct or union: no unpacked dimensions, and no
packed range except the type's own (rule 5).

| Expression | Left after peeling | `.x` |
|---|---|---|
| `s` | `[7:0]` | legal |
| `v` | `[3:0][7:0]` | error |
| `v[2]` | `[7:0]` | legal |
| `v[2][5]` | none | error |

One packed struct can therefore be accessed in two ways, by field and by bit. An unpacked struct can only be accessed by field.

## Signs

A sign belongs to a level of the type, not to the whole type. From 7.4.1: a packed array declared signed is signed *as a whole*; its
elements are unsigned *unless they are of a named type declared as signed*; a part-select is always unsigned.

```systemverilog
logic signed [3:0][7:0] a;    // a is signed,   a[1] is unsigned
typedef logic signed [7:0] s8;
s8 [3:0] b;                   // b is unsigned, b[1] is signed, b[1][0] is unsigned
```

One sign flag per type cannot express this. The representation is **open**; the proposal is one sign per packed range, meaning "the
value whose outermost range is this one", plus one for a scalar.

## DFG nodes

DFG nodes have no SystemVerilog type. They carry raw bits and store only a width. Signs live in the operations (signed compare,
arithmetic shift, sign extension). The `Module` holds the types and points to the nodes that carry each variable's bits.

## What the type does not record

- Two-state or four-state: `bit` and `logic` are the same type in mate.
- The keyword: `int` and `logic signed [31:0]` are the same type.

## Differences from the current code

| Today | Design |
|---|---|
| `int`, `byte`, etc. store the placeholder `[0:0]` | `[31:0]`, `[7:0]`, etc. |
| `logic a` stores `[0:0]` | no dimensions |
| single structs, enums and unions store no range | their own `[n-1:0]` |
| `width` is a public field, set separately | computed |
| for an unpacked array, `width` is the width of one element | total bits, under a new name (`bitWidth()`) so that every use is reviewed |
| "has a packed range" is used to mean "several structs" | decided by the ranges left after peeling |
| one sign flag per type; `s8 [3:0]` loses the element sign | a sign per level (representation open) |
| each DFG node holds a full `Type` used only for its width | the node holds a width |

Order of work: `int` and the other predefined types; DFG nodes store a width; the closed `Type` class.
