# Inventory for the composed Type class (2026-12-23)

Read-only analysis of `a1e24ff6` for `docs/type_system.md`. Line numbers move. Claims marked inferred were not run.

[analyst: claude-opus-5-6]

## Answer

- **Size:** about 1,300 uses of `Type` members in about 25 source files. Four files hold about 80% of the `width` uses: `expr_build`, `elaboration`, `constant_eval`, `dpi_codegen`.
- **Main risk:** `width` changes meaning. Today it is the element width for unpacked arrays, and **0** for an unpacked struct or an array of them. About 35 sites can see such a type (listed in 1a).
- **Staging:** three commits work: (A) accessors, (B) swap, (C) behaviour. A can be proven byte-identical. B can be too, but only if its builders temporarily emulate three old rules.
- **JSON:** the format must change, and `kMateIRFormatVersion` must be bumped.
- **Three gaps the brief does not mention:** the empty `Type{}` placeholder, the enum sign rule, and a function formal that drops `[0:0]`. See "Decisions needed".

**Method.** Counts come from a syntax-only clang parse of a scratch copy with `[[deprecated]]` on `Type` members. 78 of 80 files parsed. The two `src/replay/fst_output*.cpp` files did not (missing headers), so they are not counted. No build, test or compiler run was done; behaviour claims come from reading code. "Verified" means I read the code.
Path prefix: ``. `E/` = `src/frontends/systemverilog/elaboration/`.

## 1. Inventory

Totals (verified, excluding the accessor bodies in `types.h`): `width` 433, `unpacked_dims` 200, `packed_dims` 86, `isSigned` 88, `integralSigned` 25, `kind` 62, `isStruct` 100, `isPackedStruct` 41, `isUnpackedStruct` 38, `isSingleStruct` 22, `makeInteger` 83.

| File | width | unpacked | packed | isStruct | signs | makeInteger | kind |
|---|---|---|---|---|---|---|---|
| E/expr_build.cpp | 128 | 47 | 26 | 34 | 33 | 26 | 8 |
| E/elaboration.cpp | 104 | 41 | 9 | 21 | 16 | 14 | 8 |
| src/dpi_codegen/dpi_codegen.cpp | 59 | 1 | 2 | 1 | 8 | 0 | 10 |
| E/constant_eval.cpp | 53 | 41 | 15 | 14 | 27 | 19 | 6 |
| E/hierarchy_elaboration.cpp | 16 | 9 | 0 | 10 | 2 | 2 | 0 |
| E/type_resolve.cpp | 12 | 15 | 6 | 8 | 6 | 4 | 5 |
| E/expr_types.cpp | 12 | 0 | 0 | 0 | 9 | 10 | 0 |
| src/mateir/constant_value.cpp | 9 | 4 | 3 | 2 | 4 | 2 | 3 |
| src/replay/name_table.cpp | 7 | 4 | 5 | 1 | 0 | 0 | 1 |
| E/select_path.cpp | 5 | 5 | 5 | 3 | 0 | 3 | 1 |
| src/sim/runtime_metadata.cpp | 5 | 4 | 0 | 0 | 0 | 0 | 0 |
| src/mateir/{ir_json, module, types}.cpp | 6 | 17 | 8 | 2 | 3 | 1 | 9 |

The rest have under 5 each: `symbol_table`, `generate_elaboration`, `constant_function`, `flop_resolve`, pipeline, `lang_metadata`, mateq.

**(a) `width` on a type that can be an unpacked array or struct.** The other reads are on scalars, leaves or guarded types.

*Would double count, or must peel instead of clearing dims:*
- E/constant_eval.cpp:650-669 `bitstreamWidth` and E/select_path.cpp:127-135 `storageWidth`. Both multiply by the unpacked dims themselves; both become `width()`.
- `unpacked_dims.clear()` followed by a width or type read: src/mateir/module.cpp:28, E/constant_eval.cpp:1393-1403, E/elaboration.cpp:2756 and 3082, E/symbol_table.cpp:473.
- E/type_resolve.cpp `composeType`: packed dims scale `width`, unpacked dims do not.

*`width <= 0` used to detect an unpacked struct. This stops working silently, and is the worst group:*
```
E/elaboration.cpp:3738
if (!declaredType.unpacked_dims.empty() || declaredType.width <= 0 ||
    (declaredType.isStruct() && !declaredType.isSingleStruct())) {
```
- After the swap this would accept an automatic unpacked-struct local with an initializer.
- E/expr_build.cpp:3423: `$high` of an unpacked struct would return a number.
- E/select_path.cpp:42: reached from E/constant_eval.cpp:542 and 580 with no other guard.
- E/expr_types.cpp:74 via E/expr_build.cpp:3452 (inferred).

*Struct tests that ignore unpacked dims, then use the element width.* These look like latent bugs today (inferred; no reproducer run):
- E/elaboration.cpp:3352, 3364, 3988, 4051, 4126
- E/hierarchy_elaboration.cpp:776
- src/mateir/constant_value.cpp:309
- E/expr_build.cpp:1079-1087 (from 2277)
- E/constant_eval.cpp:868, 902, 985

*Error text:* E/elaboration.cpp:3245-3248, "Array element widths differ: 4-bit source, 8-bit target". It must read the element width.

*Comparisons that also compare shape, so should stay equivalent:* E/expr_build.cpp:791, E/constant_eval.cpp:1395 and 2279, E/type_resolve.cpp:439, src/mateir/constant_value.cpp:57, E/symbol_table.cpp:520, src/mateir/module.cpp:784.

*Reporting:* src/mateir/ir_json.cpp:65 and 761, src/mateir/types.cpp:78, E/symbol_table.cpp:535. In `src/tools/mateq/`: commands_objects.cpp:45, path_report.cpp:230, commands_domains.cpp:382, commands_resources.cpp:179 and 242, index.cpp:150, 177 and 200. commands_resources.cpp:179 adds only the element width for a memory, so its flop-bit totals look too low today.

**(b)** See the table.

**(c) Mutations (verified by grep):**
- E/select_path.cpp:17, 57-58, 117-118, 200, 241
- E/expr_build.cpp:699, 778, 2926-2927
- E/constant_eval.cpp:1393-1394, 2539-2540
- E/elaboration.cpp:59, 2756, 2824, 3082
- E/type_resolve.cpp:121-129, E/symbol_table.cpp:473
- src/mateir/module.cpp:28, 192; src/sim/runtime_metadata.cpp:240; src/mateir/types.h:153-163
- src/mateir/ir_json.cpp:756-801 (built field by field)

**(d) Constructions:**
- `makeInteger` 83, nearly all `(width, sign)` with no range.
- `makeEnum` 1, `makeStruct` 1, one union literal (E/type_resolve.cpp:834), `make_shared<Type>` 4, `composeType` about 20 calls.
- Empty `Type{}` 9: E/type_resolve.cpp:976, 981, 988, 992, 1008, 1134, 1173; E/symbol_table.cpp:75; E/elaboration.cpp:2911. There are also many default-constructed `Type` members and locals.

**(e) "One or several" tests.** The accessors in src/mateir/types.h:122-139 disagree:
- `isStruct()` ignores all dims, `isEnum()` ignores only unpacked dims, `isUnion()` requires none.
- `isStruct() || !unpacked_dims.empty()` ("aggregate") occurs about 25 times: `expr_build` 11, `hierarchy_elaboration` 8, `elaboration` 3.
- After the swap `kind() == Struct` is false for an array of structs, so callers need two explicit helpers: "is a struct" and "leaf element is a struct".
- Direct `kind` tests to review: src/dpi_codegen/dpi_codegen.cpp:587-625, src/frontends/systemverilog/systemverilog_pipeline.cpp:704, src/mateir/module.cpp:783-797, E/elaboration.cpp:3934-3943 and 4770, E/expr_build.cpp:824, 1163, 2069.

**(f) Matching: at least 8 separate rules.**
- E/symbol_table.cpp:519 `sameDeclaredType`; src/mateir/constant_value.cpp:56 `sameType`; src/mateir/module.cpp:783 `sameFlopLeafType`
- E/constant_eval.cpp:1388 and 1405; E/expr_build.cpp:756, 782 and 790
- Inline: E/type_resolve.cpp:425-449 and E/constant_eval.cpp:2267-2316

## 2. Code whose logic changes

- **select_path.** Select results drop the element's sign because there is one flag per type (`asUnsigned`, lines 13-19). Range selects keep declared numbering by rewriting the front dim (117-118). Runtime unpacked slices renumber to 0..n-1 (200), as do clipped slices (E/expr_build.cpp:699). Types with no stored range use an invented `[w-1:0]` view, which rule 5 forbids.
- **Assignment patterns.** E/elaboration.cpp:2769-2930, E/expr_build.cpp:2916-3108, E/constant_eval.cpp:2455-2560. Packed elements are made by erase and divide; peeling instead gives them named signs and enum/struct types, so extension and enum checks can change.
- **Parameter and port matching.** The rules in 1(f). `sameAggregateStructTypedefShape` also has a mode that treats a one-element range and a single struct as equal.
- **constant_eval / ConstantValue.** `$signed` and `signed'` rebuild with the same dims (E/expr_build.cpp:2316, 2334), so they need a "same array, new outer sign" builder. String literals check for multiple packed dims (E/constant_eval.cpp:164).
- **Flattening.** `collectAggregateLeafPlan` (src/mateir/module.cpp:74-119) splits packed arrays of structs, but keeps packed arrays of enums, unions and ints as one leaf. That distinction must survive. The helpers that take whole dims vectors must walk `peel()`.
- **Interface arrays.** E/elaboration.cpp:59 inserts dims in front, so wrapping must go in reverse order. src/mateir/lang_metadata.cpp:136 compares leading dims.
- **Enum base.** `EnumInfo` stores only a sign. E/type_resolve.cpp rejects bases that are not `[N-1:0]` because "The enum keeps only the base width".
- **Named signed type in an array.** `composeType` keeps the element's sign on the whole array. For `s8 [3:0] b`, `b` is signed and `b[1]` unsigned today; the spec reverses both.

## 3. Serialization

- Written at src/mateir/ir_json.cpp:54-101, read at 752-805. Fields: `kind, width, packed_dims?, unpacked_dims?, metadata`. The reader rejects unknown keys.
- **It cannot represent the new type:** there is one sign, no enum base, and no boundary between a named type and the array around it.
- **Version check:** `mate --ir` rejects files from another build, but mateq does not: src/tools/mateq/loader.cpp:34 sets `check_mate_version = false`. The format version is mateq's only guard.
- mateq, mate-replay and `mate --ir` all load through the C++ reader.
- mateq's own output (`width`, `signed`, `packed_dims`, `unpacked_dims`) is user-visible, with goldens in `tests/mateq/golden/`.
- **Python that reads type fields directly:** tests/check_lang_metadata.py:196-259 reads them, and 274-283 edits `unpacked_dims` and `width` to test the validators; it must be updated. tools/dfg_diff.py and tools/dfg_inspect.py read node types, which are width-only.
- Not checked: tests/check_mate_dist.py, scripts/perf_ibex.sh.

## 4. Behaviour that changes by design

| Change | Today | Tests affected |
|---|---|---|
| `s8 [3:0]` signs | whole array signed, element unsigned | No existing test found; needs a new one. `packed_chain_select_signed_read` and `chain_select_signed_base` use the keyword form and should not change |
| `int [3:0] x` | dimensions silently ignored | No use in `tests/` or `external/taxi`; needs a new FAIL test. Cheshire RTL is not in this checkout, so not checked |
| `logic a` vs `logic [0:0] a` | both stored as `[0:0]` | `a[0]` on a scalar becomes an error; I did not search for tests that do this. Replay treats both as equal (src/replay/compare.cpp:346) |
| Enum base range | `[0:2]` and `[4:1]` rejected | `enum_base_ascending_range_fail`, `enum_base_offset_range_typedef_fail` must become PASS tests |
| Enum sign | `isSigned()` false for enums | `enum_value_types`, `enum_const_context`, `compare_case_context`, `chs_hw_queries` are candidates (inferred) |

- **Error text to preserve:** `port_unpacked_element_width_fail`, `lifetime_array_init_fail`, `unpacked_struct_*_fail`, `rba_*_select_fail`, `reversed_select_*_fail`, `packed_chain_select_*_oob_fail`.
- `enum_typedef_dimensions_fail` and `anonymous_enum_dimensions_fail` are deliberate limits; the refactor does not need to lift them.

## 5. Staging

**Option (i), three commits:**

| Commit | Touches | Proof |
|---|---|---|
| **A. Accessors on the current struct.** Fields private; mutations become peel/slice/withSign/wrap. `width()` is total bits, with a separate element width. Every `width <= 0` sentinel becomes an explicit kind check | All ~25 files | Byte-identical `mateir.json` (except `mate_version`), generated DPI and error text. mateq output identical if it keeps printing element width |
| **B. Swap the representation** | `types.*`, `ir_json`, `composeType`/`resolveType`, `select_path`, plus what A missed | Byte-identical generated DPI and errors, **only if** builders still emulate three old rules: element sign moved to the array, `[0:0]` for `logic a`, plain enum range. JSON is identical only with a temporary old-format writer |
| **C. Behaviour** | `type_resolve`, `select_path`, sign call sites, the two enum tests, new tests, docs | Not neutral: regression plus new tests |

- The latent array-of-struct sites are the likeliest to break A's identity. The brief for A should say whether to preserve or fix them.
- B and C can merge to save a step and avoid the emulation, but then a DPI difference could be a bug or an intended change.

**Option (ii), one swap:** the same files, with representation, width meaning and behaviour mixed. There is no neutral proof, so regression is the only check.

## 6. Performance (from reading; nothing measured)

- `Type` is copied by value in recursive walks: `elementType()`, `collectAggregateLeafPlan`, `segments`, `storageLeafCount`. It is also copied into every `ExprValue`, `Place`, leaf binding and `ConstantValue` element. Each copy includes the field or enum-member vectors.
- `shared_ptr` elements are not a concern: a peel becomes a refcount copy. DFG nodes hold no `Type`, so node loops are unaffected.
- The spec sketch keeps `metadata_` by value, so copying a struct or enum type would still copy its vectors.
- Existing gate: `scripts/perf_ibex.sh`, within 10%.

## Decisions needed before briefing

1. **Empty type.** The spec has no "none" kind, but `Type{}` is used as "not known yet" (1d), and `ir_json` accepts a null field type (src/mateir/ir_json.cpp:790).
2. **Enum sign.** The spec takes it from the base; today `isSigned()` is false and `integralSigned()` gives the base sign. That affects up to 113 call sites. `integralSigned()` also reports the base sign for a packed array of enums, which the spec makes unsigned.
3. **`[0:0]` formals.** E/constant_function.cpp:178-180 drops an unpacked `[0:0]` on non-constant function formals, so a one-element array becomes a scalar. That conflicts with the spec's model of one range per array.
4. **mateq output.** Whether `width` for memories stays the element width or becomes the total.
