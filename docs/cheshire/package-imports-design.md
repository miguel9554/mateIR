# Package imports: design (read-only analysis, 2026-12-17)

Replaces the approach of `package-imports.rejected.patch`.

[analyst: claude-opus-5-5]

**Answer:** add position-limited package lookup, not a copied name table. Number each package declaration and import. Each package function body then gets a "view" scope = (package scope, limit = the function's number).

**The handoff's `Mask` case must be an error, not a bind to the import.** Under 26.3, referencing a wildcard name makes it locally visible, so a later local declaration is illegal. Mate already does this in modules (`wildcard_referenced_then_declared_fail`).

Verified = read or run. Probes used the existing server binary (`cheshire-frontend-gaps`), not a build of this tree. IEEE rules are from memory.

## 1. Today

Paths are under `src/frontends/systemverilog/`.

**Lookup**
- `SymbolTable::lookup` (`elaboration/symbol_table.cpp`) searches each scope in this order: names, explicit imports, wildcards, then parent. It has no position check.
- Constants, types, identifiers and calls all use it: `constant_eval.cpp:194`, `type_resolve.cpp:193`, `expr_build.cpp:384`, `elaboration.cpp:3125`.
- `pkg::x` reads the `PackageEntry` maps, which hold only the package's own declarations.

**Packages**
- `resolvePackages` (`type_resolve.cpp:764`) elaborates members in order.
- Each module then rebuilds package scopes from sorted maps, so order is lost (`ensurePackageScope`, `:898-905`).
- Function bodies resolve only when called, against the complete package (`declScopeOf`, `elaboration.cpp:3108`).

| Rule | Today |
|---|---|
| Explicit import vs local declaration | Handled |
| Wildcard reference, then local declaration | Handled in modules |
| Ambiguous only if referenced | Handled. "Same declaration" cannot arise without `export` |
| Not transitive; `p::imported` is an error | Handled by construction |
| Enum literals are separate names | Handled |
| Function resolves in its own package | Handled, but ignores position |
| `export` | Already rejected: "Unsupported package member" |
| Package used before it is defined | "Unknown package" error |

**Silent bugs today (probed)**
- **Module body imports ignore position** (`elaboration.cpp:5057-5059`). With `$unit` `import a_pkg::*` (W=4), `localparam X = W; import b_pkg::*;` (W=2) gives X=2; IEEE gives 4. `import b_pkg::W` does the same.
- **Interface header imports are dropped** (`extractInterface`, `passes/extractor.cpp:94`). The name then binds to `$unit`: width 2 instead of 4.
- **Duplicate package functions:** the last one wins (`type_resolve.cpp:880`). Verilator errors.
- **Duplicate packages:** the last one wins (`:773`). Verilator only warns (MODDUP).

**Further patch defects (by reading)**
- Package functions are never declared in the `resolvePackages` table, so `import q::f;` plus a local `f` goes unreported unless `f` is called, and not always then.
- A wildcard reference followed by `import q::W;` is not detected.
- It creates a new scope and name copy on every call.
- The module and interface bugs above remain.

## 2. Design

**Keep from the patch:** `appendPackageImports`, the extractor changes, the import branch and self-import check in `resolvePackages`, and `applyImports` taking a span.
**Discard:** `addPackageImportView`, `PackageEntry::Function{importCount}`, and the `declScopeOf`/`lookupSubroutine` edits.

1. **`symbol_table.h`**
   - Add `uint32_t order` to `Symbol`, `ExplicitImport` and `WildcardImport`, stamped from a per-scope counter in `declare`/`importExplicit`/`importWildcard`.
   - Add `ScopeId view_of = InvalidScope; uint32_t limit` to `Scope`, and the bound `SymbolId` to `Scope::Reference`.

2. **`packageFunctionScope(SymbolId fn)`**
   - Returns a parentless scope with kind Package, the same package name, `view_of` = the canonical scope and `limit` = `fn.order`. Cache it by `SymbolId`.
   - Symbols keep the canonical `sym->scope`, so the value reads keyed on `declaring.package` need no change.

3. **`lookup`, when `view_of` is set**, reads the canonical scope in this order:
   1. A name with `order < limit`, or any `Function` symbol. Calls search to the end of the scope, so a later local function beats a wildcard.
   2. An explicit import with `order < limit`.
   3. Wildcards with `order < limit`; two providers is the existing ambiguity error. If one matches and the package later declares the name, or explicitly imports a different symbol, throw "referenced through a wildcard import before its local declaration".
   4. A name that exists only at or after `limit`: throw "used before its declaration in package".

4. **`importExplicit`**: throw if `sc.referenced[name]` is a wildcard reference bound to a different symbol.

5. **`PackageEntry`**: add an ordered log of declarations (name, kind, loc) and `ImportSpec`s.
   - `resolvePackages` appends to it, and calls `table.declareFunction` at each function's position. This also catches duplicate functions.
   - `ensurePackageScope` replays the log instead of the maps, recursing for imported packages. Imports only point backwards, so there are no cycles.

6. **`declScopeOf`**: take the `Symbol`; for packages return `packageFunctionScope(sym.id)`. `params` stays `&entry.paramCtx`.

7. **Module bodies**: in `lookup`, if a name resolves through an import and `SourceLoc::before(*loc, *import.loc)`, throw "'W' is used before the import that provides it". Exact outer-scope binding would need ordered body elaboration.

8. **Interfaces (cheap)**: store `headerImports` in `UnresolvedInterface`. Apply them in `interfaceMemberScope` (`elaboration.cpp:4785`) and `resolveInterfaceParams` (`hierarchy_elaboration.cpp:497`) before parameters are declared. Body imports keep today's "unsupported interface member" error.

9. **Package order**: if the package exists later in the list, say "package 'x' is used before it is defined; reorder the sources". Throw on duplicate packages.

`$unit` imports already work for modules. They must not leak into packages, and package scopes have no parent, so they don't.

## 3. Tests

`a`: W=4, Mask=A5. `b`: W=2, Mask=11.

**PASS**
1. The patch's `package_import_function_ok`: the caller has its own `Mask`, and a competing wildcard import follows the function.
2. Later local function wins: `import c::*; function f; return g(v); endfunction function g…` uses the local `g`.
3. Local declared before use: `import a::*; localparam Mask=…; function f` uses the local `Mask`.
4. `import a::state_t; typedef state_t s_t;`, with literals used as `a::Enabled`.
5. Two wildcards sharing an unreferenced name, inside a package.
6. Nested calls: `p::f` calls imported `c::g`, and each uses its own package's constant.
7. `interface ii import a::*; (…); logic [W-1:0] d;` with `$unit` `import b::*`: width 4.

**FAIL**

| Snippet | Expected error |
|---|---|
| `import a::*; function f…Mask…; localparam Mask=FF;` with `f` called | referenced through a wildcard import before |
| `import a::*; localparam X=W; localparam W=3;` in a package | same |
| `import a::*; localparam X=W; import b::W;` | new `importExplicit` conflict |
| `import a::W; localparam W=3;` | conflicts with a local declaration |
| `import q::f; function f…` (never called) | conflicts with a local declaration |
| `import a::*, b::*; localparam X=W;` | more than one wildcard import |
| `p` imports `a::*`; `import p::W;` | has no member 'W' |
| `p` imports `a::*`; module uses `p::W` | Unknown package member |
| `import a::state_t; localparam X=Enabled;` | not found in context |
| `export a::*;` | Unsupported package member |
| Self-import | cannot import itself |
| Import of a later package | used before it is defined |
| Function uses a later localparam, no import | used before its declaration |
| `$unit` `a::*`; module `localparam X=W; import b::*;` | used before the import |
| Two functions `f` in one package | Duplicate symbol |

- Update `package_import_fail`: its snippet becomes legal.
- Keep the position cases as FAIL tests. Verilator's lint accepts the `Mask` case, and its warnings imply X=2 in the module case, so it is not a usable oracle there.

## 4. Risks

- **New rejections:** step 3.4 rejects illegal code accepted today (probed). Steps 7 and 9 may also reject existing sources. Run the regression and Cheshire.
- **Known false error:** after `import a::*; X=W; import b::*;`, a later `W` should still mean `a::W`; mate reports ambiguity (probed in a module). It is explicit, so acceptable.
- **Uncalled functions stay unchecked**, as today, so the `Mask` test must call `f`.
- **`SourceLoc::before` returns false across files in packages** (`member_path` covers only modules). Use `order` there, not locations.
- **Imports inside function bodies or generate blocks:** generate blocks reject them. Function bodies cast every non-data item to a statement (`elaboration.cpp:3478`); add an explicit error.
- **Cheshire needs little of this:** its only non-UVM package import is `cheshire_pkg.sv:13`, `import cheshire_addrmap_pkg::*`, already in the right file order. It has no `export` and no interface imports.
- **Next blocker:** user functions in constant expressions are unsupported (probed: "Only $clog2 is supported…"). `cheshire_soc.sv:240-241,343,629` uses `localparam … = gen_axi_in(Cfg)` and similar.
- **Merge overlap:** the `$bits` agent has uncommitted edits in `elaboration_internal.h`, `expr_build.cpp` and `regression_tests.txt`. Step 5 touches the first, and the tests touch the last.

## User decisions (2026-12-17)

- `package_import_fail`: keep the test name, change its source to `export imported_pkg::*;` (stays unsupported), and move the
  now-legal `import` snippet into a PASS test.
- Constant evaluation of user functions (`localparam X = f(Cfg)`, needed by `cheshire_soc.sv:240,241,343,629`): deferred.
  Do not implement it as part of the imports work.
