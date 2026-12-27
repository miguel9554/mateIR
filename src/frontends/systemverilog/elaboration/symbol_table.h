#pragma once

// Per-module symbol table for elaboration (design: docs/scratch/symbol_table_design.md).
// lookupDeclaredType reads declared types from it (step 3c); it is populated as
// declarations are collected.
//
// A Symbol records a declaration's kind, DECLARED type (never a DFG node's type),
// canonical key and a handle into Module storage. Module keeps owning nodes,
// flops and bindings.

#include "mateir/types.h"
#include "util/source_loc.h"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <variant>
#include <vector>

namespace slang::syntax {
struct FunctionDeclarationSyntax;
}

namespace mate {

struct ParameterContext;

using SymbolId = uint32_t;
using ScopeId = uint32_t;
inline constexpr ScopeId InvalidScope = UINT32_MAX;

// Param / Localparam / Genvar / EnumMember / LoopVar are constants (LoopVar: an unrolled
// procedural for-loop variable, constant in each iteration): their value is the entry of the same
// name in the scope's ParameterContext (ParamRef target). Net / Var / Port / Flop are Module
// storage. SubroutineLocal is a function/task formal, return variable or body local.
// Typedef and Function are names that are not data objects (target: none / FunctionRef); they are
// untyped (Symbol::typed is false) so they never report a declared data type.
enum class SymKind { Net, Var, Port, Flop, Param, Localparam, Genvar, EnumMember, LoopVar,
                     SubroutineLocal, Typedef, Function, Task };

// CompilationUnit: the parent of every module scope; holds the imports made outside any module.
// Package: the declarations of one package (never has a parent: names in a package resolve
// lexically inside it, IEEE 1800-2023 26.2).
enum class ScopeKind { CompilationUnit, Module, GenBlock, GenIter, Function, Package, Block };

// Handle: a node by name in Module::nodes (port or internal node).
struct ModuleNodeRef { std::string name; };
// Handle: index into Module::flops. That is a vector that grows, so never a pointer.
struct FlopIndex { size_t index; };
// Handle: a constant by name in Module::parameters / Module::localparams, or (imported package
// constants, enum members, genvars) in the scope's ParameterContext values.
struct ParamRef { std::string name; };

// Handle: the declaration of a function (opaque to the table).
struct FunctionRef { const slang::syntax::FunctionDeclarationSyntax* decl = nullptr; };

using SymbolTarget =
    std::variant<std::monostate, ModuleNodeRef, FlopIndex, ParamRef, FunctionRef>;

struct Symbol {
    SymbolId id = 0;
    std::string name;
    SymKind kind = SymKind::Var;
    std::optional<Type> type;        // absent while resolving forward declarations
    // false: the declaration has no declared data type to report: function/task formals and
    // the implicit return variable (an inlined call binds the formal to the actual argument's
    // node), and Typedef / Function names.
    bool typed = true;
    std::string qualified;           // canonical key: scope path + "." + name
    ScopeId scope = InvalidScope;
    std::optional<SourceLoc> loc;
    SymbolTarget target;
    // A parameter "<base>.<name>" of an interface: the dimensions of the array <base>, empty if it
    // is not an array. Unset until they are resolved.
    std::optional<std::vector<Dimension>> interfaceDims;
    uint32_t order = 0;
};

// `import pkg::name;` in a scope: the package's symbol is visible in the importing scope.
struct ExplicitImport {
    SymbolId sym = 0;
    std::optional<SourceLoc> loc;
    uint32_t order = 0;
};
// `import pkg::*;` in a scope: every package name is potentially visible there.
struct WildcardImport {
    ScopeId package = InvalidScope;
    std::optional<SourceLoc> loc;
    uint32_t order = 0;
};

struct Scope {
    ScopeId parent = InvalidScope;
    ScopeId view_of = InvalidScope;
    uint32_t limit = 0;
    uint32_t next_order = 0;
    ScopeKind kind = ScopeKind::Module;
    std::string path;                // generate path ("g[0].h"); empty at module level
    std::string package;             // Package scopes: the package name
    std::string definition;          // Module or interface name in diagnostics
    std::string occurrence;          // Full instance path for declared type identities
    const ParameterContext* instance_params = nullptr;
    std::optional<SourceLoc> function_position;
    // Names a constant-function body can bind before their types or values are elaborated.
    std::unordered_map<std::string, SymbolId> pending_constants;
    std::unordered_map<std::string, SymbolId> names;
    std::unordered_map<std::string, SymbolId> forward_functions;
    // Imports (IEEE 1800-2023 26.3). Lookup order inside one scope: local names, explicit
    // imports, then wildcard imports (lazily, only when the name is referenced).
    std::unordered_map<std::string, ExplicitImport> imported;
    std::vector<WildcardImport> wildcard;
    // Names a lookup from this scope resolved without a declaration in this scope: through its
    // wildcard imports (IEEE 1800-2023 26.3), or to a declaration in an enclosing scope
    // (6.20 / 23.9: a name is declared before it is used). Declaring one of them in this scope
    // afterwards would change what the reference means, which is an error.
    struct Reference {
        // The earliest reference location; nullopt when a wildcard reference had no location
        // (references to enclosing scopes are only recorded when located).
        std::optional<SourceLoc> loc;
        bool wildcard = false;       // false: resolved to an enclosing scope's declaration
        SymbolId sym = 0;
    };
    mutable std::unordered_map<std::string, Reference> referenced;
};

// Role of an elaborated write target. Value: the declared storage itself (comb signal, port,
// subroutine local). FlopD / FlopQ: the next-state / retained-value leaf of a Flop symbol.
enum class TargetRole { Value, FlopD, FlopQ };

// A write target: declared symbol + leaf path inside its declared type + role. The role is
// data, never read off the end of a name, so a struct field called "d" or "q" cannot be
// mistaken for a flop role.
struct TargetKey {
    SymbolId sym = 0;
    std::string leaf;                // path steps below the symbol: ".field" / "[index]", "" = the symbol
    TargetRole role = TargetRole::Value;

    friend bool operator<(const TargetKey& a, const TargetKey& b) {
        return std::tie(a.sym, a.role, a.leaf) < std::tie(b.sym, b.role, b.leaf);
    }
    friend bool operator==(const TargetKey& a, const TargetKey& b) {
        return a.sym == b.sym && a.role == b.role && a.leaf == b.leaf;
    }
};

class SymbolTable {
public:
    ScopeId addScope(ScopeId parent, ScopeKind kind, std::string path);

    // Throws on a duplicate name in the same scope, when the name is explicitly imported into
    // that scope, and when the name was already referenced through a wildcard import of that
    // scope (IEEE 1800-2023 26.3).
    SymbolId declare(ScopeId scope, std::string name, SymKind kind, std::optional<Type> type,
                     SymbolTarget target, std::optional<SourceLoc> loc = std::nullopt);

    // Declares a function / typedef name (untyped). A typedef keeps its type for reference.
    SymbolId declareFunction(ScopeId scope, std::string name,
                             const slang::syntax::FunctionDeclarationSyntax* decl,
                             std::optional<SourceLoc> loc = std::nullopt);
    SymbolId declareTypedef(ScopeId scope, std::string name, std::optional<Type> type,
                            std::optional<SourceLoc> loc = std::nullopt);

    // The Package scope named `name`, or InvalidScope when none was built yet.
    ScopeId findPackageScope(const std::string& name) const;
    // Creates the (parentless) Package scope for `name`; throws if it already exists.
    ScopeId addPackageScope(const std::string& name);
    ScopeId addPackageLexicalScope(ScopeId canonical);
    void registerForwardFunction(ScopeId into, SymbolId fn);
    const Symbol* findPackageDeclaration(const std::string& package, const std::string& name) const;
    ScopeId packageFunctionScope(SymbolId fn);
    ScopeId moduleFunctionScope(SymbolId fn);
    void indexConstantFunctionName(ScopeId scope, const std::string& name, SymKind kind,
                                   const SourceLoc& loc);
    void setModuleDefinition(ScopeId scope, const std::string& name,
                             const ParameterContext& params, std::string occurrence) {
        scopes_.at(scope).definition = name;
        scopes_.at(scope).instance_params = &params;
        scopes_.at(scope).occurrence = std::move(occurrence);
    }
    const Symbol* findFunctionInScope(ScopeId scope, const std::string& name) const;

    // `import pkg::name;` into `into`. Throws (located) when the package has no such name, when
    // `into` already declares the name, or when the name is explicitly imported from another
    // package; importing the same name from the same package twice is allowed.
    void importExplicit(ScopeId into, ScopeId package, const std::string& name,
                        std::optional<SourceLoc> loc);
    // `import pkg::*;` into `into` (recorded once per package).
    void importWildcard(ScopeId into, ScopeId package, std::optional<SourceLoc> loc);
    // The explicit import of `name` in `scope` itself (not its parents), or nullptr.
    const ExplicitImport* explicitImport(ScopeId scope, const std::string& name) const;
    // Names of the packages of `scope`'s wildcard imports that declare `name`.
    std::vector<std::string> wildcardProviders(ScopeId scope, const std::string& name) const;

    // Bind a declared port or variable in this scope to its flop index.
    // The type must match the earlier declaration.
    void promoteToFlop(ScopeId scope, const std::string& name, const Type& type, size_t flopIndex);
    void bindVariable(ScopeId scope, const std::string& name, ModuleNodeRef target);

    // The symbol declared in `scope` itself (imports are not consulted).
    const Symbol* findInScope(ScopeId scope, const std::string& name) const;
    // Walks from `from` up the parent chain. In each scope: its own declarations, then its
    // explicit imports, then its wildcard imports; nullptr when nothing declares the name.
    // A name provided by two wildcard imports of one scope throws (located at `loc`), but only
    // here, i.e. only when it is referenced.
    // Internal queries for already-bound locals may pass nullopt. Imports require a use location.
    const Symbol* lookup(ScopeId from, const std::string& name,
                         const std::optional<SourceLoc>& loc,
                         bool subroutineCall = false) const;

    // Declared type of `name` as seen from `from`. `name` is either a declared symbol, or a
    // leaf of one written the way Module names leaves: "s.f", "a[2]", "a[1].f.g". A leaf is
    // resolved from the base symbol's DECLARED type (struct field / array element, every
    // aggregate level consumed) and must be a scalar leaf; an interior aggregate path, an
    // unknown field or an index outside the declared range is "not declared" (nullptr).
    // Returned pointers stay valid for the table's lifetime.
    const Type* lookupType(ScopeId from, const std::string& name,
                           const std::optional<SourceLoc>& loc);

    // Resolves an elaborated write-target name: a leaf name as for lookupType(), optionally
    // followed by ".d" when it names the next-state leaf of a flop. ".d" is a role only when
    // the rest resolves to a scalar leaf of a Flop symbol; otherwise the whole name is a
    // Value leaf (a struct field "d" of a non-flop). nullopt when the name is not declared.
    std::optional<TargetKey> resolveTarget(ScopeId from, const std::string& elaboratedName,
                                           const std::optional<SourceLoc>& loc);
    // DECLARED type of the target's leaf (role does not change the type); same rules as
    // lookupType. nullptr when the path is not a declared leaf.
    const Type* targetType(const TargetKey& key);
    // The leaf name Module/DFG use for the key: "<symbol><leaf>" plus ".d"/".q" for flop roles.
    std::string leafName(const TargetKey& key) const;
    // Same as leafName, but starting from the symbol's canonical `qualified` key (declaring
    // scope path + name): the key of write state and drivers. An inherited name keeps the key
    // of the scope that declared it.
    std::string qualifiedLeafName(const TargetKey& key) const;
    TargetKey withRole(TargetKey key, TargetRole role) const { key.role = role; return key; }

    const Scope& scope(ScopeId id) const { return scopes_.at(id); }
    const Symbol& symbol(SymbolId id) const { return syms_.at(id); }
    void setInterfaceDims(SymbolId id, std::vector<Dimension> dims) {
        syms_.at(id).interfaceDims = std::move(dims);
    }
    // Symbols declared so far; ids at or above a recorded count were declared after it.
    size_t symbolCount() const { return syms_.size(); }

private:
    void noteReference(const Scope& sc, const std::string& name,
                       const std::optional<SourceLoc>& loc, bool wildcard, SymbolId sym) const;
    struct LeafResolution {
        const Symbol* base = nullptr;    // nullptr: no declared prefix
        std::string suffix;              // path below base ("" = the symbol itself)
        const Type* type = nullptr;      // nullptr: not a declared leaf
    };
    LeafResolution resolveLeaf(ScopeId from, const std::string& name,
                               const std::optional<SourceLoc>& loc);

    std::deque<Scope> scopes_;
    std::unordered_map<ScopeId, ScopeId> packageLexicalScopes_;
    std::unordered_map<std::string, ScopeId> packageScopes_;
    std::unordered_map<SymbolId, ScopeId> packageFunctionScopes_;
    std::deque<Symbol> syms_;
    // Leaf types derived from a symbol's declared type, keyed by "<symbol id><path suffix>".
    std::deque<Type> derived_;
    std::unordered_map<std::string, const Type*> leafCache_;
};

// Structural comparison of declared types (kind, width, signedness, dims, enum/struct identity).
std::string describeType(const Type& t);

}  // namespace mate
