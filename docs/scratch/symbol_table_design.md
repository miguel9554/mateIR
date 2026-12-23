[analyst: claude-opus-5-5]

# Design note: per-scope symbol table for elaboration

**Short answer:** Build one `Scope` per module, generate block, generate-loop iteration and function body. A `Symbol` records the declaration's kind, declared type, canonical key and a handle into `Module`, never a DFG node. Type and kind lookups and canonical keys come from the table. `Module` keeps storing nodes, flops and bindings. All three suspected bugs are VERIFIED-by-reading. I also found a fourth problem: the two generate-prefix rules disagree, and both look wrong for nested generate scopes. The line numbers in your survey still match.

## 0. Bugs confirmed by reading
- **d/q collision (VERIFIED-by-reading).** Struct leaves are named `base + "." + field` (mateir/module.cpp:72). `stripDQSuffix` cuts any trailing `.d`/`.q` (elaboration.cpp:757-762). So a combinational struct `s` with field `d` has target `"s.d"`, which becomes `"s"`, and `findNode` returns the whole struct type. That wrong type reaches the X default (`buildXValueForTarget` :740, used by case merge :1197/:1201), the mux type in `buildMergedDriver` (:951, :977) and the enum check in case merge (:1231). Field `e` gets the correct leaf type. Flop fields are fine because they get `"s.d.d"`. Whether this breaks the build or miscompiles is inferred.
- **Explicit imports of package functions (VERIFIED-by-reading).** `addWildcardFunctions` does `if (spec.item) continue;` (elaboration.cpp:3994), and `applyImports` (type_resolve.cpp:543-581) never imports functions. So `import p::f; ... f(x)` fails with `"Unknown function: f"` (elaboration.cpp:2586). `addWildcardFunctions` also silently `continue`s on an unknown package (:3996).
- **The two prefix rules disagree (VERIFIED-by-reading).** A generate-loop iteration inherits the parent's `local_nodes` but resets `generate_scope_names` (generate_elaboration.cpp:653-659). Rule A (`local_nodes.count`, hierarchy_elaboration.cpp:799 and :820) therefore prefixes a name inherited from an outer block with the *inner* path, which points at the wrong place. Rule B (`canonicalTargetKey`, elaboration.cpp:104) leaves it unqualified, so its `write_states` key differs from the one the outer scope used, and multi-driver checks may not see the clash (inferred). Also, a named block copies `ctx` directly and then writes the child's unqualified `local_nodes` back into the parent (generate_elaboration.cpp:568-577), so a child's local names leak into the parent and siblings.
- **DFG types read as declared types (VERIFIED, breaks the invariant).** `lookupDeclaredType` (expr_build.cpp:170-191) checks `local_declared_types`, then the `local_nodes` DFG type, then the `lookupNamedNodeInModule` DFG type, then `findNode`, then a linear scan of `flops`. It returns the DFG type before the `ModuleNode` type.

## 1. Where names are looked up today
| Site | What it consults, in order | How it differs |
|---|---|---|
| `lookupDeclaredType` expr_build.cpp:170 | local types, local DFG, module leaf DFG, ModuleNode, flops | Uses DFG types. No params or enum members. |
| `lookupDeclaredTypeWithSuffix` :194 | `local_nodes[full]`, module leaf DFG | DFG only, never `Module` |
| `lookupTargetTypeOrThrow` elaboration.cpp:764 | `stripDQSuffix`, then `lookupDeclaredType` | d/q bug |
| `exprValueFromIdentifier` expr_build.cpp:419 | params, aggregate type, combDrivers, local_nodes, module (`.q` if flop), enum | Params come first |
| `buildExprDFG` IdentifierName :2263 | combDrivers, local_nodes, then enum and params only if no module node | Signals come first, enum before params. Opposite of the row above. |
| `resolveIdentifier` :155 | `flopNames` (module level only), then `.q` | Ignores `local_flop_names` |
| `lookupLeafNode` :293, `lookupTargetNode` elaboration.cpp:342 | combDrivers, local_nodes, module leaves / driven leaves | Read side and write side differ |
| `lookupNamedNodeInModule` :314 | named leaf, debug leaf (`x.q`), params, localparams | Linear scan of every node (module.cpp:468) |
| `canonicalTargetKey` :104 | `generate_scope_names` | Rule B |
| hierarchy output-port connect :799, :820 | `local_nodes.count` | Rule A |
| `isFlopName` / `isFlopBaseName` :1453, expr_build :289 | `flopNames` or `local_flop_names` | |
| `qNameForTarget` :689, `isSequentialFlopWrite` :371, :211, :420 | `ends_with(".d")` | Role is encoded in the string |
| Typedefs type_resolve.cpp:182, :176 | `namedTypeRegistry`, or `pkgRegistry` for `p::T` | No scope chain |
| `applyImports` type_resolve.cpp:543 | eager copy into types, enums, params | Last import wins, no functions |
| Functions :2584 | `subroutineRegistry` | Module first, then wildcard only |
| Constants constant_eval.cpp:520 | `namedTypeRegistry`, then params | Type names before values |
| Interfaces elaboration_internal.h:247-292 | `interface_ports`, `interface_instances` | Separate namespace |

## 2. Proposed structures
```cpp
enum class SymKind { Net, Var, Port, Flop, Param, Localparam, Genvar, EnumMember,
                     Typedef, Function, IfacePort, IfaceInstance, SubroutineLocal };
struct Symbol {
  SymbolId id; std::string name; SymKind kind;
  Type type;                       // declared type, never taken from the DFG
  std::string qualified;           // canonical key, computed once ("g.x")
  ScopeId scope; std::optional<SourceLoc> loc;
  std::variant<std::monostate, ModuleNodeRef /*name in Module::nodes*/,
               FlopIndex /*Module::flops is a vector, so no pointers*/,
               ParamRef, ConstantValue /*enum*/, DeclRef /*opaque fn decl*/> target;
};
struct Scope { ScopeId parent; ScopeKind kind /*Module, GenBlock, GenIter, Function, Package*/;
  std::string path; std::unordered_map<std::string, SymbolId> names;
  std::vector<ImportSpec> wildcard;       // resolved lazily, after local names and before the parent
};
struct SymbolTable { std::deque<Scope> scopes; std::deque<Symbol> syms; /* owned by resolveModule */ };
```
- **Ownership:** `resolveModule` owns one table per module. `ResolutionState` gets only a `ScopeId current_scope` plus a `SymbolTable*`. A pointer is cheap to copy in `child()`; maps are not.
- **When it is built:** the module scope is built inside elaboration (pass 0), before the DFG is pre-populated (elaboration.cpp:4005). Port, var and flop symbols go in as declarations are collected (around :3746-3986). Generate and function scopes are created where `childCtx`, `iterResCtx` and `sub` are created today.
- **Lookup:** walk from the current scope up the parent chain, checking local names then that scope's wildcard imports; package symbols come last. An explicit import adds the symbol directly to the scope.
- **Less slang coupling:** functions are stored behind an opaque `DeclRef`, so a future plain AST only changes that type.

## 3. What the table is the authority for (your decision)
- **Option A (recommended).** The table owns name resolution: kind, declared type, scope and canonical key. `Module` still owns storage. It **replaces** `local_declared_types`, `local_flop_names`, `generate_scope_names`, the use of `flopNames` for lookup, and `subroutineRegistry`. Per-scope typedefs and enums move in, absorbing `NamedTypeRegistry` and `EnumMemberMap` per module. It **wraps** `PackageRegistry`, which stays the store for packages. It **defers to** `Module`, `ParameterContext` values and `local_aggregate_bindings` (until step 3h). `combDrivers`, `block_drivers` and `write_states` stay as write state, but are re-keyed (see section 4). Tradeoff: there are then two structures to keep consistent, the table for declarations and `Module` for storage. Mitigation: `Symbol.target` is the only link between them, and a symbol with no `Module` entry throws.
- **Option B.** A derived index rebuilt from `Module` and the registries. Least churn, but the generate and import scope rules still have no owner, and the bugs stay possible.
- **Option C.** The table also stores bindings and DFG leaves, replacing `Module` node lookups. This conflicts with the `module.h` invariant, so I advise against it.

## 4. Replacing the `.d`/`.q` suffixes and the prefix rules
- Use `TargetKey { SymbolId sym; AggregatePath leaf; Role role /*Value|FlopD|FlopQ*/; }` instead of strings. Types come from `sym.type.at(leaf)`, so `stripDQSuffix`, `qNameForTarget` and `ends_with(".d")` go away, and a field named `d` cannot collide with a role.
- The `"x.d"` string is rendered only where DFG and `Module` leaves get their names.
- Each declaration has its `qualified` key from its own scope, so prefix Rules A and B both disappear. An inherited name keeps its outer key automatically, and nothing leaks between sibling blocks.

## 5. Migration (each step is one bounded implementer task)
- **3b. Shadow table, no behaviour change.** Build the table, and in sanitized/debug builds compare the type it returns against `lookupDeclaredType`, throwing on mismatch. Test: full regression passes.
- **3c. `lookupDeclaredType` and `...WithSuffix` read the table.** Drop the DFG sources. Behaviour changes only where a DFG type differed from the declared one, which should be nowhere. Test: regression plus a test reading a generate-local struct array.
- **3d. Target types via `TargetKey` (CHANGES behaviour; fixes a bug).** Delete `stripDQSuffix` and `qNameForTarget`. Test: combinational unpacked struct with fields `d` and `q`, assigned in `unique case` and in if/else, plus a flop struct with fields `d`/`q`.
- **3e. Generate keys from symbols (CHANGES behaviour).** Remove `generate_scope_names` and the prefix code at hierarchy :799/:820. Test: a named block containing a for-generate that drives an outer-declared `x[0]` through a submodule output; an inherited module-level name; same-named wires in two sibling blocks.
- **3f. One identifier resolver (MAY change precedence).** Merge expr_build :419 and :2263. Test: a local signal or genvar shadowing a param or enum member of the same name.
- **3g. Functions and imports (CHANGES behaviour: newly accepts code).** Function symbols, explicit imports, lazy wildcards; throw on an unknown package. Tests: `import p::f;` then `f()`; a local function shadowing a wildcard-imported one.
- **3h. Remove leftovers.** `local_flop_names`, `flopNames` lookups, `local_declared_types`. Test: regression, plus `ast-api` surface checks.

## 6. Risks
- **Performance.** `findModuleNamedLeaf` scans every node and builds a vector per node on every lookup (module.cpp:468-481), and `lookupDeclaredType` calls it. Hash lookup in the table should be no slower and is likely faster (inferred). Measure ibex_core at 3b (shadow cost) and at 3c. Keep the table as a pointer, not a copied map, because `child()` copies all of `ResolutionState`.
- **Step 4 (select path).** It consumes `lookupDeclaredTypeWithSuffix` and `AggregatePath`. Land 3c first so the select path gets types from `Symbol.type.at(path)`.
- **Step 5 (write state).** `write_states`, `partial_drivers` and `block_drivers` are string-keyed with `.d` and `canonicalTargetKey`. 3d and 3e define `TargetKey`, so step 5 should re-key to it in the same series, or land after 3e. Doing step 5 first means re-keying twice.
- **Import semantics.** Moving from eager last-wins imports to lazy, local-first lookup may surface name conflicts that are silently accepted today.
- **Pointer stability.** `Module::flops` grows with `push_back` (generate_elaboration.cpp:290), so symbols must store a flop index, not a pointer.

Relevant files: /home/miguel/dev/asic/compiler/src/frontends/systemverilog/elaboration/{elaboration_internal.h, expr_build.cpp, elaboration.cpp, generate_elaboration.cpp, hierarchy_elaboration.cpp, type_resolve.cpp}, /home/miguel/dev/asic/compiler/src/mateir/module.cpp