[analyst: claude-opus-5-5]

# Cheshire: interfaces and packed unions (design)

Line numbers are from `HEAD` (350a2ced). Codex is editing `extractor.cpp`, `type_resolve.*`, `symbol_table.*`, `elaboration.cpp`, `hierarchy_elaboration.cpp`, `syntax_helpers.*` and `unresolved.h`, so start both scopes after that lands. `E/` = `src/frontends/systemverilog/elaboration/`.

**[V]** = read or run. **[I]** = inferred. Probes used the existing server `mate` binary. Reachability comes from a regex instance graph rooted at `cheshire_soc`. It ignores generate conditions, so it can only over-count, except for instance syntax the regex missed.

**Main findings**
- `AXI_BUS` is the only interface reached from `cheshire_soc`, through `axi_riscv_atomics_structs` and `axi_riscv_atomics_wrap`. The other 14 only have to extract.
- After parameters work, the next interface error is the implicit connection `.mst, .slv`. It is outside the approved list.
- Only the two `riscv_pkg` unions are reached. The six iDMA ones sit in unreached `*_synth` modules.
- A union should be one packed leaf with member views, modelled on how enums work today.
- After unions, `csr_regfile` fails on `case … inside` with ranges (probed).

---

## A. Interfaces

### 1. Today
- **Type parameters:** `extractInterface` rejects them (`passes/extractor.cpp:283`, `allowTypeParameters=false`).
- **Body members:** only data, nets, modports and empty members are accepted (`extractor.cpp:325-387`). Everything else is "unsupported interface member". [V]
- **Name resolution uses two scopes:**
  - `resolveInterfaceParams` (`E/hierarchy_elaboration.cpp:485`) uses a parentless table.
  - `interfaceMemberScope` (`E/elaboration.cpp:4867`) uses `$unit` plus the parameters.
- **Values reach the child** as `<port>.<param>` (`hierarchy_elaboration.cpp:1236-1251`). The child then recomputes member types (`elaboration.cpp:5056-5066`).

**Silent or wrong today (probed)**
- A header `localparam` can be overridden: `interface ci #(localparam int W=4)` with `ci #(.W(8))` compiles with W=8.
- A header parameter typed by a `$unit` typedef fails: "Unknown type: t3".

### What the Cheshire interfaces contain

| Construct | Where | Needed by `chs_top`? |
|---|---|---|
| Body `localparam`, then `typedef logic [P-1:0] x_t` | APB, AXI_* | **Yes** (`AXI_BUS`) |
| `pkg::type` signals, value parameters with defaults | all | Yes; already work |
| **Implicit `.mst, .slv` connection** | `axi_riscv_atomics_structs` | **Yes; next error, outside scope** |
| Body `typedef struct packed` (macros) | AXI_BUS_ASYNC_GRAY, AXI_LITE_ASYNC_GRAY | Extraction only |
| `parameter type T = logic` | OBI_BUS, OBI_BUS_DV | Extraction only |
| `localparam = cf_math_pkg::ceil_div(…)` | APB, APB_DV | No. Fails if instantiated (user functions are deferred) |
| Concurrent assertions, generate `if` | `*_DV` | No; hidden by `` `define VERILATOR `` |
| Tasks, functions, clocking, `initial` | none | – |
| `modport Monitor`, input `clk_i` | `*_DV`, AXI | Already accepted |

Probe result: `ERROR: a.sv:3:98: Interface port 's' requires a connection expression`. The throws are at `hierarchy_elaboration.cpp:627` and `:1227`. The same code with `.s(s)` compiles.

### 2. Design
1. **`unresolved.h`**: add `std::vector<const MemberSyntax*> body_decls` to `UnresolvedInterface`, in source order. Keep header `localparam`s marked as local.
2. **`extractInterface`**:
   - Pass `allowTypeParameters=true`.
   - Accept `ParameterDeclarationStatement` and `TypedefDeclaration` into `body_decls`.
   - Reject a signal declared before a typedef it uses. Signals are stored separately, so order is otherwise lost.
3. **One `elaborateInterfaceScope(idef, overrides, unitScope, …)`** replaces both scopes above.
   - It returns the `ConstScope` and the values.
   - Order: header imports (from the imports work), header parameters, then `body_decls`.
   - Reuse `resolveParameter(isLocal=true)`, `resolveEnumType`, `resolveStructTypedef` (identity `<iface>::<name>`) and `resolveType`.
   - Call it from the port path (`elaboration.cpp:5063`) and the instance path (`:5392`).
4. **Type parameters**: resolve the default and call `declareTypedef`. Skip them in every loop that does `ifaceCtx.values.at(p.name)` (`:4871, 5080, 5407`, and the metadata loops), or it throws `std::out_of_range`.
5. **`parseInterfaceParamOverrides`** (`hierarchy_elaboration.cpp:516`): reject overrides of type parameters, header `localparam`s and body parameters. Ordered overrides must skip `localparam`s.
6. **Body values**: record them as `<inst>.<name>` in `Module::localparams`, with a `param:` metadata binding. `moduleHasParam` already searches `localparams` [V]. This makes `bus.STRB_W` readable and adds it to the VCD.
7. **Implicit `.name`** (if approved): at both throw sites, when `named.openParen.kind == Unknown`, use `portName` as the parent base. `.name()` stays an error.

### 3. Tests
**PASS**
- `iface_body_params`: `localparam int S=W/8; typedef logic [S-1:0] strb_t; strb_t strb;`, with one default and one overridden instance, passed through two module levels.
- `iface_body_struct_typedef`: `typedef struct packed {…} c_t; c_t [1:0] d;`
- `iface_type_param_default`: `#(parameter type T = logic [2:0])`, where the width differs from 1.
- `iface_unit_typedef_param`: the failing probe above.
- `iface_implicit_conn`: `ch u(.clk, .s);`

Extend `check_iface_params` in `tests/check_lang_metadata.py` with a body `localparam`.

**FAIL**

| Snippet | Error |
|---|---|
| `ii #(.T(logic[7:0])) s();` | overriding type parameter 'T' of interface 'ii' is not supported |
| `ii #(.S(2)) s();` for a body or header `localparam` | 'S' is a localparam and cannot be overridden |
| `strb_t x; typedef … strb_t;` | used before its declaration |
| `.s()` | requires a connection expression |

### 4. Risks
- Rejecting header-`localparam` overrides is a new rejection. Run the full regression.
- Parent and child compute member types separately. Both must use the same function, or widths can diverge.
- Enum literals from a body typedef must stay inside the interface scope.
- Generate blocks, assertions, tasks and functions stay "unsupported interface member".

### 5. User decisions
1. **Implicit `.name` interface connections.** Recommend yes: small, and Cheshire needs it.
2. **Body `parameter`** (as opposed to `localparam`). IEEE makes it overridable only when there is no `#()` list. Modules already treat it as local (`extractor.cpp:724-730`). Recommend the same here, with the error above. Cheshire has none.
3. **Assertions inside interfaces.** Leave unsupported; the defines hide them.

---

## B. Packed unions

### 1. Today
- **Rejection points:** `extractor.cpp:804`, `type_resolve.cpp:238`, and as anonymous members at `type_resolve.cpp:672` and `generate_elaboration.cpp:513`. The last two wrongly say "anonymous struct".
- **Leaves:** structs recurse into one leaf per field; any other type is one leaf (`collectAggregateLeafPlan`, `src/mateir/module.cpp`).
- **Enum is the precedent:** a named type with empty `packed_dims`, one leaf, and packed arrays through `packed_dims`. `indexedDim` (`E/select_path.cpp`) already treats such a type as `[W-1:0]`. [V]

**Silent bug found (probed):** `typedef struct packed {…8 bits…} [1:0] p_t;` drops the trailing dimension, so `$bits(p_t)` is 8 instead of 16. Struct `signed` is not read either [I]. Unions must not inherit this.

### What Cheshire uses
- Whole casts: `riscv::instruction_t'(x)`.
- Read chains: `instr.rtype.opcode`, `instr.instr[31:25]`, `csr_addr.address[11:0]`.
- An enum member: `csr_reg_t address`.
- A union function argument, local and return value.
- One nested write to a local: `ret.csr_decode.priv_lvl = PRIV_LVL_HS`.
- `c ? f(…) : csr_addr` assigned to a union.
- No union constants or assignment patterns found in the reached uses.

### 2. Design: one leaf of W bits, members are views
A struct containing a union needs no new storage rule: its leaf is `s.u`.

1. **`src/mateir/types.h`**
   - Add `TypeKind::Union` and `UnionInfo{type_name, type_identity, members}`, plus `isUnion()` (no packed or unpacked dims).
   - `isStruct()` stays false and `isSigned()` false.
   - Use a new kind, not `Integer`: `asUnsigned` (`select_path.cpp:32`) would erase the metadata.
2. **`type_resolve.cpp`**: add `resolveUnionTypedef`, with file and line in every error. Call it wherever struct typedefs are dispatched: package, `$unit`, module, generate, interface body and type `localparam`. In the extractor, reject tagged, soft and unpacked unions, so they are reported even in unreached modules.
3. **Shared helper** `unionMember(type, name) → {memberType, width}`. The offset is always 0. Inside a view, struct fields get offsets MSB-first.
4. **Reads** (`selectStructField`, `expr_build.cpp:694`)
   - On a union, slice the scalar.
   - For a struct member, build one slice per leaf.
   - Narrow the `unassigned` marker per leaf, as `applySelector` does at `:847-862`. `buildAggregateLeavesFromScalar` drops markers, so do not use it alone.
5. **Writes** (`applyMember` and `flushPackedRun`, `elaboration.cpp:2410-2521`)
   - After a union, stop extending `indexSuffix` and accumulate `viewLow`. Later members and selects add to it.
   - If the view covers the whole leaf, do a whole write. Otherwise use `writePartialTargetSlice`.
   - Build a struct or pattern right-hand side against the member type first, then flatten it.
   - A dynamic index is allowed only as the last step.
6. **Block-write prefixes** (`addPrefix`, `:4522`): follow the same views and produce bit ranges. Otherwise the prefix widens to the whole union and can cause false read-before-write errors [I].
7. **Sites that test the kind**

| Site | Change |
|---|---|
| `elaboration.cpp:3418, 3425` | Treat union formals as integral, or width conversion is skipped |
| `constant_value.cpp` `sameType`, `module.cpp` `sameFlopLeafType`, `symbol_table.cpp:355` | Compare union identity |
| `ir_json.cpp:57, 747`; `types.cpp` print | Write, read and print `"union"` |
| `dpi_codegen.cpp:580, 587` | Accept union ports and leaves |
| `mateq/path_report.cpp:224` | Today it would print "struct" |

**What the other parts see**
- **Write state, flops, reset:** one W-bit vector per union, with bit-range tracking.
- **VCD:** one vector `[W-1:0]`. Verilator 5.054 does the same without `--trace-structs` (run). `name_table.cpp` already emits that shape for any packed type.
- **Recording query:** no per-member names such as `u.hl`; the name is `u`.
- **Domains:** members share bits, so two members driven from different clock domains meet in one leaf. This is correct, but coarser than a struct.
- **`$bits`:** `bitstreamWidth` already returns `type.width` for a non-struct.

### 3. Tests
**PASS**
- `union_packed_basic`: `u.raw = a; y = u.hl.lo;` and the reverse, `u.hl.lo = …; u.hl.hi = …; y = u.raw;`
- `union_in_struct`: `s = '{v:1'b1, u:a}; y = s.u.hl.hi;`, plus a union inside a struct inside a union.
- `union_flop`: `uq.hl.lo <= a;` with reset `'0`.
- `union_array`: `u_t [1:0] ua; ua[1].hl.hi = …; y = ua[i].raw;`, and an unpacked `u_t un[2]`.
- `union_enum_member`: `case (u.address)` on an enum member, and `u.address = CSR_X;`
- `union_ports_func`: child ports, `.o(u.hl.lo)`, a type-parameter override, and a function that writes one nested field.
- `union_cast_bits`: `u_t'(x)`, `$bits(u_t)`, `$bits(u.hl)`.
- `union_partial_read_ok`: in `always_comb`, write only `u.hl.lo`, then read only `u.hl.lo`.

Add a union case to `check_lang_metadata.py`: kind, member names, identity. The regression's IR round trip covers the reader.

**FAIL**

| Snippet | Error |
|---|---|
| `union packed {logic[7:0] a; logic[3:0] b;}` | member 'b' is 4 bits, expected 8 (IEEE 1800-2023 7.3.1) |
| `union tagged packed`, `union soft packed`, plain `union` | tagged / soft / unpacked unions are not supported |
| `union packed signed`, trailing `[3:0]` | not supported |
| Anonymous union member in a struct | anonymous union declarations are not supported |
| Unpacked struct as a member | has an unpacked type |
| `u = '{raw: 0}` | assignment patterns for unions are not supported; assign a member |
| `u.nope` | Unknown member |
| `ua[i].raw = x` | dynamic select must be the last selector |
| `localparam u_t U=…; U.hl` | member select of a union constant is not supported |

`union_typedef_fail` becomes legal code. Change its source to unequal widths and keep the name.

### 4. Risks
- **Highest:** step 5. `rangeLow` is assigned, not accumulated, today (`:2443`). A missed offset writes the wrong bits silently. Test non-zero offsets at two nesting levels.
- Passing a vector to a *struct* input port is already an error ("struct/vector assignment is not supported", probed). A union actual on a struct port hits the same explicit error.
- `riscv_pkg` is resolved for every compile, so its width checks always run. By my count both unions have equal widths (32 and 12 bits).
- **Next blocker:** `riscv_pkg.sv:976`, called from `csr_regfile.sv:338`, uses `unique case (…) inside [A:B], …`. Probe: "Variable-expression case requires constant case items". The same function with plain constant items and `return` in the arms compiles.

### 5. User decisions
1. **`case … inside` with ranges.** Outside scope, but `csr_regfile` needs it. Recommend approving it as a separate item.
2. **Union assignment patterns and member selects on union constants.** Recommend explicit errors for now.
3. **Trailing struct dimensions (silent bug).** Recommend a small separate fix that raises an error, before unions.
4. **`signed` unions.** Recommend rejecting them.
5. **Order.** Interfaces first: it is smaller, and both scopes edit `extractor.cpp`, `type_resolve.cpp` and `elaboration.cpp`.

## User decisions (2026-12-17): all four recommendations approved

1. Implicit named connection `.name` for INTERFACE ports. It already works for ordinary input and output ports
   (`hierarchy_elaboration.cpp:879,957`); only interface ports lack it. Cover `.*` with interface ports in the same change
   (`resolveWildcardPortConnection` handles inputs and outputs only): support it, or raise a clear error.
2. `inside`: the operator already exists (`expr_build.cpp:3410`, test `inside_operator`). Missing is the `case (x) inside`
   statement, whose `matchesOrInside` token mate never reads, so today it is silently treated as a plain `case`. Reuse the
   operator's matching for case items (values and ranges) instead of writing a second one. `case ... matches` must be an error.
   Wildcard items (`4'b1??0`, matched with `==?`) must work in both forms or be an error in both. Own commit.
3. Trailing dimension after a packed struct typedef (`struct packed {...} [1:0] p_t`) becomes an error. Own small commit,
   before unions.
4. `union_typedef_fail` keeps its name and gets members of unequal width.
