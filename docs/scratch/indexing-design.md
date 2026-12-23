# Design: one composable access path (2026-12-18)

Status: steps 1-3 APPROVED by the user on 2026-12-22 (decisions in `docs/scratch/plan.md`); step 4 belongs to the silent-wrong-values plan. The user asked for indexing that works for every type instead of one implementation per type.

# Revision after the skeptic review (takes precedence over the study below)

Verdict of the review: go, with changes. Changes adopted:

1. **Reads are included.** Static reads go through `segments()`. A runtime index is "for each index value, static segments plus a condition", for reads
   and writes alike. `selectStaticElement`, `selectDynamicElement`, `selectDynamicPackedElement` and `lowerDynamicIndexedPart`
   (`expr_build.cpp`) are deleted by the end of step 3. Existing designs must keep an identical DFG.
2. **A write target is a list of `Place`s**, so `{a.x, b[1]} = y` works (`elaboration.cpp:2460` takes plain names only today).
3. **`DynTerm` gets direction and base** (`+:` versus `-:`, ascending dimensions), as `SelectStep` has. One mux per touched leaf.
4. **The always_comb prefix scan loses its own typing** and uses the shared parser (`elaboration.cpp:4715-4855`).
5. **Ownership:** a claim-only operation in write state. `v[i].a = x` with a runtime `i` claims all of `v` (IEEE longest static prefix).
6. **Extra gates:** `scripts/perf_ibex.sh`, a 1024-entry memory written under nested branches, the access-path matrix as a committed generator.
   At least eight FAIL tests become legal (`regression_tests.txt:199,378,502,503,513-516`): the user approves the exact list first.

Rejected alternative: storing a packed struct as one vector. The loop check works on whole nodes, so a struct whose fields feed each other (request and
response) would be reported as a combinational loop; resets of some fields and per-field names would also change. It does nothing for unpacked arrays.

Steps, each shippable alone:

| Step | Contents |
|---|---|
| 1 | One parser from syntax to path; constant ranges on packed struct arrays; a select that cannot be applied is an error |
| 2 | Static locations for reads, writes and ports: packed-struct bit selects, unpacked slices, concatenation targets |
| 3 | Runtime indices for every type; the per-type read functions are deleted |
| 4 | Element signs, struct-array function arguments and returns (`Type` and IR format change): in the silent-wrong-values plan, before merging to `main` |

Recommended answers to the study's decisions: keep accepting a select after a range; keep the error for a constant out-of-range index; no limit on mux
size, but measure it; one representation for `ExprValue` is decided after step 3.

Limits: this clears only about 5 of the 36 survey rows directly, so Cheshire still needs the separate fixes.

---

# Original study

[analyst: claude-opus-5-5]

# Verdict

The direction is right, with three corrections:

1. **A step does not map to "a leaf range plus a bit range".** Packed structs are stored one leaf per field (`src/mateir/module.cpp:76`, also used by replay and language metadata). `s[17:14]` can therefore cross fields. The resolver must return a list of leaf segments.
2. **`Type` cannot express the sign of an element.** No access path fixes that.
3. **The function-formal bugs are in binding, not selection.**

One representation for `ExprValue` is worth having but is not needed for any of this. Do it last, or not at all.

**How I checked:** 487 generated snippets, mate against Verilator 5.046. The mate binary matches the current working tree: `936812b5` plus the uncommitted step 2. I did not run plain HEAD. Each cell was checked with one data value and index 1, in combinational logic. Snippets: `/tmp/claude-1000/s/388661343173/scratchpad/probe/c/`.

# 1. Inventory

Line numbers are from HEAD.

| Place | Role | Limits |
|---|---|---|
| `select_path.cpp:110,164` | packed offsets and types | no struct arrays |
| `expr_build.cpp:516-700, 744, 859` | element, member and range reads | separate scalar and leaves code |
| `expr_build.cpp:2457-2670, 3319` | read walker | 7 interface/name forms; the package path has its own code |
| `elaboration.cpp:2512-2606, 2707-3330` | write walker and lowering | name suffix strings plus one bit range |
| `elaboration.cpp:3838` | target root name | no `ScopedName` case |
| `elaboration.cpp:4715-4855` | always_comb write-prefix scan | second typing of the same path |
| `constant_eval.cpp:517-645, 1533-1632` | constant writes and reads | two walkers, shared step functions |
| `hierarchy_elaboration.cpp:382-441, 1008-1090` | output ports | third element walk |
| `generate_elaboration.cpp:125-147` | flop pre-scan root | root only |
| `type_resolve.cpp:156-175` | type names | dimensions, not a select; leave it alone |

## Matrix (all verified by running)

Each cell is read / write / constant / input port / output port.

- `ok`: works. `E`: located error. `ill`: illegal in IEEE 1800-2023, and rejected.
- `-`: output ports need constant selects, so not applicable.

| Type | `[c]` | `[i]` | `[a:b]` | `[c+:n]` | `[i+:n]` |
|---|---|---|---|---|---|
| packed vector | ok ok ok ok ok | ok ok ok ok - | ok ok ok ok ok | ok ok ok ok ok | ok ok¹ ok ok - |
| multi-dim packed | ok ok ok ok ok | ok ok ok ok - | ok ok ok ok ok | ok ok ok ok ok | ok **E** ok ok - |
| packed struct² | ok **E** ok ok **E** | ok **E** ok ok - | ok **E** ok ok **E** | ok **E** ok ok **E** | ok **E** ok ok - |
| packed array of structs | ok ok ok ok ok³ | ok **E** ok ok - | **E E E E E** | **E E E E E** | **E E E E** - |
| packed union | ok ok ok ok ok | ok ok ok ok - | ok ok ok ok ok | ok ok ok ok ok | ok ok ok ok - |
| packed array of unions or enums | ok ok ok ok ok | ok ok ok ok - | ok ok ok ok ok | ok ok ok ok ok⁶ | ok **E** ok ok - |
| enum | ok ok ok ok ok | ok ok ok ok - | ok ok ok ok ok | ok ok ok ok ok | ok ok ok ok - |
| unpacked array | ok ok ok ok ok | ok **E** ok ok - | **E E E E E** | **E E E E E** | **E E E E** -⁴ |
| unpacked struct | ill | ill | ill | ill | ill |
| unpacked array of structs | ok ok⁵ ok ok ok | ok **E** ok ok - | **E E E E E** | **E E E E E** | **E E E E** -⁴ |
| unpacked struct, array member | ok ok ok ok ok | ok **E** ok ok - | **E E E E E** | **E E E E E** | **E E E E** -⁴ |
| packed struct, vector-array member | ok ok ok ok ok | ok ok ok ok - | ok ok ok ok ok | ok ok ok ok ok | ok **E** ok ok - |
| packed struct, struct-array member | ok ok ok ok **E**³ | ok **E** ok ok - | **E E E E E** | **E E E E E** | **E E E E** - |

1. Error when the dimension is ascending.
2. Reads work only because of the uncommitted step 2. From the diff, HEAD gives an error (inferred).
3. A struct output port connected to a member path (`.p(v.f)`) fails with the internal message `DFG validateStrict: node SIGNAL has no inputs`.
4. Legal in IEEE (position may be variable); Verilator does not support it.
5. A typed value works; `v[1] = '{...}` is rejected.
6. Not run separately for enum output ports.

## Silent wrong values (verified)

- **Struct-array formal, any select:** `a[2]` returns one bit.
- **Struct-array return variable:** `f[1] = 8'h5A` is lost.
- **Signed element:** `s8 [3:0] v`, `v[1]` zero-extends, and `v[1] < 0` is false. Constants, runtime indices and struct members are affected too.
- **Packed array of a signed enum:** sign-extends as a whole.
- **New in the uncommitted step 2:** `w.a=..; r=w[3:2]; w.b=..` compiles silently. `r=w.b[3:2]` correctly reports read-before-assigned.

## Other findings

- **Illegal but accepted:** a select after a range (`v[2:1][1]`). The grammar allows a range only last. Existing PASS tests depend on it (`chain_select_*`, `lhs_chain_select_forms`).
- **Out of range:** a constant index is an error. A runtime index reads X or writes nothing, as IEEE says. Verilator wraps instead, so it cannot be the oracle there.
- **Also errors:**
  - `v[i].a = x` and `v[i][3:0] = x`
  - `{v[3:0],v[7:4]} = x`
  - task output actual `v[1]`
  - unpacked-array formals
  - `'1` into a packed struct wider than 32 bits
  - union constant member in a localparam (it works in hardware)
  - `gb[1].v`

# 2. Root causes

**Architectural**
- The path is walked separately for each consumer and each name form. This caused the dropped package selectors.
- Nothing maps a packed bit range onto field leaves. This causes the packed-struct write errors, the struct-array range errors and the step 2 marker loss.
- Write targets are one name string plus one bit range, so a runtime index above a leaf cannot be expressed.
- `Type` has one sign flag for element and array. `composeType` merges the dimensions, and `asUnsigned` in `select_path.cpp` then clears the sign.

**Single bugs**
- Struct formals and returns are flattened (`elaboration.cpp:3625`, and the return variable below it).
- Struct output port to a member path.
- Wide fill literal.
- Union member in a constant.

# 3. Target design

```cpp
struct AccessStep { enum Kind { Member, Index, Range, IndexedUp, IndexedDown } kind;
                    std::string member; const ExpressionSyntax *a, *b; SourceLoc loc; };
struct AccessPath { AccessRoot root; std::vector<AccessStep> steps; };
AccessPath parseAccessPath(const ExpressionSyntax&, const RootResolver&);  // only walker

struct DynTerm { const ExpressionSyntax* index; Dimension dim; int64_t stride, count; bool overLeaves; };
struct Place { Type type;                 // after all steps
               size_t firstLeaf, leafCount;       // unpacked part
               int64_t lowBit, width;             // inside one packed object
               std::vector<DynTerm> dyn; };
Place resolvePlace(const Type& root, const AccessPath&, const IndexEval&);

struct LeafSegment { size_t leaf; int64_t leafLow, width, valueLow; };
std::vector<LeafSegment> segments(const Type& root, const Place&);  // only code that knows field leaves
```

**Step rules**

| Step | Unpacked dimension left | Otherwise packed |
|---|---|---|
| Index | pick a leaf group | offset by stride, drop the outer dimension |
| Range | contiguous leaf groups | keep the dimension's numbering |
| `+:` / `-:` | as Range | flat unsigned vector (existing owner decision) |
| Member | leaf subrange | bit offset; 0 for a union |

Element type never matters, only whether the outer dimension is packed.

**How the rest fits**
- **Index evaluation** is a callback. The three consumers differ (hardware, constant-function frame, type-only).
- **Runtime reads** keep today's per-step muxes, so the DFG stays identical.
- **Runtime writes** build one mux per index and touched segment.
- **Unassigned bits** are checked per segment after the whole path is resolved. This replaces the rejected flatten in step 2.
- **Partial writes** call `writePartialTargetSlice` once per segment. `WriteState` stays as is.
- **Ownership:** `v[i].a` must claim all of `v` (longest static prefix), although it writes only the `.a` leaves.
- **Unions** are one leaf, so members are only offsets.
- **Interface members, packages and generate scopes** are handled only in `RootResolver`. For `bus[1].d[2]` the root is `bus.d` and the instance index becomes the first step.
- **`ExprValue`:** the target is always leaves, with a scalar as one leaf. Paths would come from `Type`. Leaf types need care because `?:` changes them.

# 4. Migration

Sizes are estimates.

**Step 1. One walker, plus constant ranges on packed struct arrays** (+400/-350)
- **Files:** new `access_path.{h,cpp}`; the read, write, constant, port and pre-scan walkers are deleted.
- **Range:** leaves are stored left to right, so a read is a leaf subrange. For a write, the narrowed type keeps its numbering, so `collectAggregateLeafPlan(after, base)` already yields the names `v[1]`, `v[0]`. The existing aggregate assignment can then do the rest.
- **Needed as well:**
  - compare the outer dimension by size, or `v[2:1] = w[1:0]` fails
  - teach the write-prefix scan about ranges
- **Stops silent drops:** unknown syntax is an error, and a select on a flattened formal or return variable becomes a located error.
- **Flatten:** remove the step 2 flatten in `applySelector`. Selects on whole packed structs become errors until step 2.
- **Risk:** medium, mainly interface name forms.

**Step 2. `Place` and segments for reads, writes and ports** (+700/-800)
- **Files:** `select_path.*`, `expr_build.cpp`, `elaboration.cpp:2707-3330`, `hierarchy_elaboration.cpp`.
- **Gains:**
  - packed-struct bit writes
  - runtime-index writes
  - runtime `+:` on any element width
  - unpacked slices
  - the struct-member output port
- **Covers Cheshire survey rows** 7, 8, 10 and 31.
- **Risk:** highest, because it touches write state and flop holds. Keep the per-bit form for one-bit elements so the DFG does not change.

**Step 3. Types** (+300/-150)
- **Sign:** add the number of inner dimensions that belong to a signed named type. An element is signed only when exactly those remain.
- **Formals, returns and output actuals** keep their declared type and go through `Place`. Take the binding part of the WIP patch, not its `?:` rewrite.
- **Risk:** this changes `Type`, the IR JSON and type comparison, and it changes results on purpose.

**Step 4 (optional). One `ExprValue` representation** (about 400 lines touched)
- 157 lines use `.scalar` and 116 use `.leaves`.
- No behaviour change.

**Checks for every step**
- Full regression.
- `dfg_diff` identical on `ibex_core` and `func_test`. For step 3, explain any difference.
- The matrix above as a committed generator with literals: hand-derived for out-of-range, variable unpacked slices and signs; Verilator elsewhere. Add flops, ascending dimensions, non-zero bases and partial-write cases, which I did not cover.

# 5. Incremental alternative and decisions

**Patching only the three range-select throws** (about 60 lines) unblocks `dbg_info`. It leaves the duplicate walkers, all runtime-index writes, packed-struct bit writes, the marker problem and the signs. Survey row 7 alone needed about 50 rewrites in 10 files, so step 2's work comes back soon.

**Decisions for the owner**
1. Approve steps 1 and 2 now, and decide step 4 only after step 3? I recommend this.
2. Step 2 of the current plan: drop the flatten and commit the rest? I recommend this; it matches the option already in `docs/scratch/plan.md`.
3. Keep accepting a select after a range, which IEEE forbids? Keeping it avoids changing tests.
4. Constant out-of-range index: keep the error, or follow IEEE (X, or no write)?
5. Does `v[i].a` claim all of `v` for driver conflicts? IEEE says yes; this may reject code that a leaf-level check would accept.
6. Change `Type` and the IR format for element signs before or after Cheshire compiles?
7. Limit the mux size for runtime writes to large arrays, or leave it unbounded like reads?
