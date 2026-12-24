# Type system

How mate represents SystemVerilog types, and the type rules of the operators.

**Status: approved design, not implemented yet.** "Differences from the current code" at the end lists what still has to change.
Update this file in the same commit that changes the behaviour. Clause numbers refer to IEEE 1800-2023.

## Model

A type is either **packed** or **unpacked**. Both are recursive: a type contains other types.

- A **packed type** (PT) is a single bit, an enum, or an array, struct or union that contains only packed types.
- An **unpacked type** (UT) is an array, struct or union that contains any type.
- A **type** (T) is one or the other.

Arrays, structs and unions have the same shape on both sides. Only what they may contain differs, so each is defined once:

```cpp
struct PackedType;
struct UnpackedType;

using PT = std::shared_ptr<const PackedType>;
using UT = std::shared_ptr<const UnpackedType>;
using T  = std::variant<PT, UT>;

// E is what the shape may contain: PT (only packed types) or T (any type).
template <class E> struct Field  { std::string name; E type; };
template <class E> struct Array  { Dimension range; E element; };
template <class E> struct Struct { TypeName name; std::vector<Field<E>> fields; };
template <class E> struct Union  { TypeName name; std::vector<Field<E>> members; };

// Packed only.
struct Scalar {};                                                            // one bit
struct Enum   { TypeName name; PT base; std::vector<EnumMember> members; };  // members are constants of the base type

template <class E, class... Extra>
using Shape = std::variant<Array<E>, Struct<E>, Union<E>, Extra...>;

struct PackedType {
    Shape<PT, Scalar, Enum> shape;
    bool is_signed;
    int width;
};

struct UnpackedType {
    Shape<T> shape;
    int width;
};
```

This is a sketch: names may change, the structure may not. `PackedType` and `UnpackedType` stay two separate structs, because their
differences are rules: only a packed type has a sign, and only a packed type can be a `Scalar` or an `Enum`.

| Shape | Contains | Packed example | Unpacked example |
|---|---|---|---|
| `Scalar` | nothing | `logic a` | |
| `Enum` | its base type (packed) and named constants | `enum logic [1:0] {A, B}` | |
| `Array` | one range and one element type | `logic [7:0]`, `st [3:0]` | `logic [7:0] m [0:3]` |
| `Struct` | fields, each with a name and a type | `struct packed {...}` | `struct {...}` |
| `Union` | members, each with a name and a type | `union packed {...}` | `union {...}` (rejected, see Unions) |

`TypeName` holds the name shown in messages and the **identity**, which says which declaration the type comes from (see
"Same type").

## Rules

1. **A type is immutable** and is built only by functions that enforce these rules. Types can therefore be shared: every variable
   declared with a typedef can point to the same type.
2. **Packed types contain only packed types** (7.4.1, 7.2.1). The C++ types enforce this: `Array<PT>` cannot hold a `UT`.
3. **An array has exactly one range.** More dimensions are arrays of arrays.
4. **The width is computed, never set.** It is the value of `$bits` (20.6.2), kept in an `int`. A type that does not fit
   (2^31 bits or more, 256 MB) is an error, never a wrapped value:
   - `Scalar`: 1;
   - `Array`: range size × element width;
   - `Enum`: its base type's width;
   - `Struct`: the sum of its fields;
   - packed `Union`: its members' width, which must be equal.
5. **No code may invent, default or guess a declared range.** `int` is a signed packed `Array [31:0]` of `Scalar`.
6. **Ranges keep the declared numbering.** For `logic [11:4] a`, `a[4]` is the least significant bit.

## Building a type from a declaration

Start from the base type and wrap it once per range, from the innermost outwards: packed ranges first, then unpacked ones.
The `signed` keyword applies only to the outermost packed range, or to the `Scalar` when there is none.

```
typedef logic signed [7:0] s8;
s8 [3:0] b;

T0  { Scalar,       signed: no }
T1  { packed Array, signed: yes, range: [7:0], element: → T0 }     s8
T2  { packed Array, signed: no,  range: [3:0], element: → T1 }     type of b

logic signed [3:0][7:0] a;

T3  { packed Array, signed: no,  range: [7:0], element: → T0 }
T4  { packed Array, signed: yes, range: [3:0], element: → T3 }     type of a

logic [7:0] m [0:3];

T5  { unpacked Array, range: [0:3], element: → T3 }                type of m
```

A named type is never merged into the array around it: it stays a type of its own, with its own sign and range.

## Signs

Each packed type has one sign, for its own level. This gives the rules of 7.4.1 without special cases: an array declared signed is
signed as a whole, and its elements are unsigned unless they are of a named type declared signed. An enum takes its sign from its
base. Unpacked types have no sign.

| Declaration | Expression | Sign |
|---|---|---|
| `logic signed [3:0][7:0] a` | `a` | signed |
| | `a[1]` | unsigned |
| `s8 [3:0] b` | `b` | unsigned |
| | `b[1]` | signed |
| | `b[1][0]` | unsigned |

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
L   { Scalar,         signed: no }
X   { packed Array,   signed: yes, range: [3:0], element: → L }
D0  { packed Array,   signed: no,  range: [7:0], element: → L }
D1  { packed Array,   signed: no,  range: [1:0], element: → D0 }
M   { unpacked Array, range: [0:3], element: → D0 }

P   { packed Struct p_t,   signed: no, width: 21,  fields: valid → L, x → X, d → D1 }
U   { unpacked Struct u_t,             width: 53,  fields: hdr → P, mem → M }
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

B   { packed Array, signed: no, range: [1:0], element: → L }
E   { Enum state_e, base: → B, signed: no, width: 2,  members: IDLE = 2'b00, RUN = 2'b01, DONE = 2'b10 }
```

`state_e [3:0] v` is a packed `Array [3:0]` of `state_e`, so `v[2]` is a `state_e`.

## Unions

Same form as a struct, but every member covers the same bits. Members of a packed union must have equal widths.

```
typedef union packed { logic [7:0] raw; st s; } u8_t;     // st is a packed struct of 8 bits

R   { packed Array, signed: no, range: [7:0], element: → L }
U   { packed Union u8_t, signed: no, width: 8,  members: raw → R, s → st }
```

The model can represent an unpacked union, but **elaboration rejects it** with a located error. Its members overlap and may have
different widths, so it cannot be split into one node per member as a struct is.

## Type rules

These functions take types and return types. They do not see values. A legality error is always thrown, never ignored.

### Index: `indexedType`

Indexing removes the outermost level. The result does not depend on the index value.

| Type | `indexedType` returns |
|---|---|
| packed `Array` | its element type, a PT |
| unpacked `Array` | its element type, a T |
| packed `Struct`, `Union` | an unsigned `Scalar`: they can be selected as a vector `[n-1:0]` (7.2.1, 7.3.1) |
| `Enum` | `indexedType` of its base |
| `Scalar`, unpacked `Struct`, `Union` | error |

```cpp
PT indexedType(const PT& t) {
    if (auto* a = std::get_if<Array<PT>>(&t->shape)) return a->element;
    if (auto* e = std::get_if<Enum>(&t->shape))      return indexedType(e->base);
    if (std::holds_alternative<Scalar>(t->shape))    throw CompilerError("cannot index a single bit");
    return makeScalar();                             // struct or union: one of its bits
}

T indexedType(const UT& t) {
    if (auto* a = std::get_if<Array<T>>(&t->shape)) return a->element;
    throw CompilerError("cannot index an unpacked struct or union");
}

T indexedType(const T& t) {
    if (auto* p = std::get_if<PT>(&t)) return indexedType(*p);
    return indexedType(std::get<UT>(t));
}
```

**Indexing a packed type always gives a packed type**, so code that reaches packed data does not have to check again.

```
st [3:0] v [0:1]      unpacked Array [0:1] → packed Array [3:0] → packed Struct st

v                     unpacked Array of packed Array of st
v[1]                  packed Array of st
v[1][2]               st
v[1][2][0]            Scalar
v[1][2][0][0]         error
```

### Slice: `slicedType`

A slice of an `Array` is an `Array` of the same element type with the selected range (7.4.5). A packed struct, union or enum is
sliced as the same vector it is indexed as. A slice of a packed type is always unsigned (7.4.1, 11.8.1). A `Scalar` and an unpacked
struct or union cannot be sliced.

There is one rule for the three ways to write a slice: `a[7:0]`, `a[0 +: 8]` and `a[7 -: 8]` are the same slice of
`logic [31:0] a` (11.5.1). In `a[l:r]` both bounds are constant, and `l` must be the more significant one (11.5.1), or for an unpacked
array follow the declared direction. The size is always constant; the start of `+:` and `-:` may be a runtime value.

A slice with constant bounds keeps their numbering. When the start is a runtime value, only the size is known, and the result is
numbered from 0 in the declared direction. **IEEE does not say how a slice is numbered; this is our choice.** It never changes the value
of an assignment, which does not depend on the numbering (7.6). It is visible only to array queries (`$high(a[7:4])` is 7) and
`type(...)`.

### Field: `fieldType`

`.x` is legal when the shape is `Struct` or `Union`, and returns that field's type: a PT from a packed one, a T from an unpacked
one. The search is written once for all four cases. For `st [3:0] v`, `v.x` is an error because `v` is an `Array`; `v[2].x` is
legal.

### Same type: `sameType`

Two types are the same when (6.22.1):

- both are packed or both unpacked, with the same shape;
- packed: they have the same sign;
- `Array`: they have the same range and the same element type;
- `Struct`, `Union`, `Enum`: they have the **same identity**. Names, fields and members are not compared: two declarations are two
  types even when their text is equal.

The identity names the declaration and the scope it is in, including the package or the module instance. `pkg_a::state_e` and
`pkg_b::state_e` are different types. A typedef of an existing type keeps that type's identity.

### Equivalent: `equivalent`

Looser than `sameType` (6.22.2). Two types are equivalent when they are the same type, or when:

- both are packed, neither is an `Enum`, and they have the same width and sign;
- both are unpacked `Array`s with the same number of elements and equivalent element types. The numbering may differ.

An unpacked struct is equivalent only to itself.

### Assignment: `checkAssign`

| Target and source | Rule |
|---|---|
| both packed | legal; the source is resized to the target's width, extended by its own sign (10.7) |
| both packed, target is an `Enum` | the source must be the same enum type; anything else needs a cast (6.19.3) |
| both unpacked | must be equivalent; never resized. Elements are assigned from left to right (7.6) |
| one packed, one unpacked | error |

Assignment patterns (`'{...}`) have no type of their own: they take the target's type, and each item is checked against the element
or field it is assigned to.

### Which operators accept what

| Operators | Operands |
|---|---|
| index, slice, field, assignment, `==`, `!=`, `?:` | any type; `==`, `!=` and `?:` on unpacked operands require equivalent types (11.2.2) |
| arithmetic, bitwise, logical, relational, shifts, reductions, concatenation | packed types only |

Functions for the second group take `PT`, so an unpacked operand cannot reach them.

Braces without an apostrophe are two different constructs. When the target is an unpacked array, `{a, b}` is an **unpacked array
concatenation** (10.10), not the operator above: it is legal only as the source of an assignment, it takes the target's type, and an item
that is itself an unpacked array is expanded into its elements. An assignment pattern does not expand: each item is one element.

```systemverilog
int A3 [3];  int A5 [5];
A5 = {A3, 4, 5};     // legal: A3 gives three elements
A5 = '{A3, 4, 5};    // error: A3 is not an int
```

### What each operator returns

The result depends only on the operands, never on the target (11.8.1). A "vector" is a packed `Array [w-1:0]` of `Scalar`; widths
follow 11.6.1.

| Operators | Result |
|---|---|
| arithmetic, bitwise | vector, signed only if every operand is signed |
| shifts, `**` | vector with the left operand's width and sign |
| comparisons, logical, reductions | unsigned `Scalar` |
| concatenation, replication | unsigned vector |
| `?:`, both sides the same enum | that enum. IEEE does not state this; without it `s = go ? RUN : IDLE` would need a cast |
| `?:`, both sides unpacked and equivalent | that type |
| `?:`, other packed operands | as arithmetic |
| `T'(x)` | `T` |
| `N'(x)` | vector of width `N` with the sign of `x` (6.24.1) |
| `$signed`, `$unsigned`, `signed'`, `unsigned'` | vector of the same width with that sign (6.24.1, 11.7) |

An enum operand counts as its base type (6.19.4), so arithmetic on enums is legal and returns a vector, not the enum.

## Coverage

| SystemVerilog | Representation |
|---|---|
| `bit`, `logic`, `reg` | `Scalar` |
| `byte`, `shortint`, `int`, `longint`, `integer`, `time` | packed `Array` of `Scalar` |
| `typedef`, `parameter type` | the type they name |
| interfaces, modports | not data types: each signal inside has its own type |
| unpacked unions | unpacked `Union`, rejected by elaboration |
| `real`, `string`, `event`, `chandle`, classes, queues, dynamic and associative arrays | none: not synthesizable |
| tagged and `soft` unions | none: not supported |

Integer types with a predefined width cannot have packed dimensions (7.4.1): `int [3:0] x` is an error.

## DFG nodes

DFG nodes have no SystemVerilog type. They carry raw bits and store only a width. Signs live in the operations (signed compare,
arithmetic shift, sign extension). The `Module` holds the types and points to the nodes that carry each variable's bits. A struct,
packed or not, is split into one node per field.

**Types say what a result is; storage says how to get it.** Code that fetches or writes bits must look at how the value is stored,
not at whether its type is packed: `st [3:0]` is packed, but its bits are spread over several nodes.

## What a type does not record

- Two-state or four-state: `bit`, `logic` and `reg` are all `Scalar`. Types that differ only in this count as the same type,
  although 6.22 tells them apart.
- The keyword: `int` and `logic signed [31:0]` are the same type.

## Differences from the current code

| Today | Design |
|---|---|
| one `Type` struct for everything, with a metadata variant | packed and unpacked types, each with its own shapes |
| one flat list of packed ranges and one of unpacked ranges per type | one range per array, pointing to its element type |
| a typedef's ranges are merged into the array around it, so `s8 [3:0]` loses the element sign | the named type stays intact |
| `logic a` and `logic [0:0] a` are stored the same | `Scalar`, and packed `Array [0:0]` of `Scalar` |
| a stored range on a struct means "several structs" | the shape tells them apart |
| `width` is a public field, set separately | computed |
| for an unpacked array, `width` is the width of one element | total bits. Every existing use has to be reviewed |
| an enum stores only its base type's width and sign | it points to its base type |
| enums have no identity and are compared by name, which has no package or module: `pkg_a::state_e` and `pkg_b::state_e` count as the same type | identity, as for structs and unions |
| the same-type check is written separately in several files | one `sameType` |
| `int [3:0] x` is accepted and the dimension is dropped | error |
| `+:`, `-:` and part-selects of a vector are renumbered `[w-1:0]` | one slice rule, numbering kept |
| arithmetic on an enum is an error | legal, returns a vector |
| an enum port accepts any integral value | a cast is required (6.19.3) |
| unpacked arrays connect when only their element signs differ | error (7.6, 6.22.2) |
| a type not resolved yet is an empty `Type{}` | `std::optional`: there is no "no type" value |
