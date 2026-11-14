#pragma once

// Per-module symbol table for elaboration (design: docs/symbol_table_design.md).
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
#include <unordered_map>
#include <variant>

namespace mate {

using SymbolId = uint32_t;
using ScopeId = uint32_t;
inline constexpr ScopeId InvalidScope = UINT32_MAX;

enum class SymKind { Net, Var, Port, Flop, Param, Localparam, Genvar, SubroutineLocal };

enum class ScopeKind { Module, GenBlock, GenIter, Function, Package, Block };

// Handle: a node by name in Module::nodes (port or internal node).
struct ModuleNodeRef { std::string name; };
// Handle: index into Module::flops. That is a vector that grows, so never a pointer.
struct FlopIndex { size_t index; };
// Handle: a parameter by name in Module::parameters / Module::localparams.
struct ParamRef { std::string name; };

using SymbolTarget = std::variant<std::monostate, ModuleNodeRef, FlopIndex, ParamRef>;

struct Symbol {
    SymbolId id = 0;
    std::string name;
    SymKind kind = SymKind::Var;
    Type type;                       // declared type
    std::string qualified;           // canonical key: scope path + "." + name
    ScopeId scope = InvalidScope;
    std::optional<SourceLoc> loc;
    SymbolTarget target;
};

struct Scope {
    ScopeId parent = InvalidScope;
    ScopeKind kind = ScopeKind::Module;
    std::string path;                // generate path ("g[0].h"); empty at module level
    std::unordered_map<std::string, SymbolId> names;
};

class SymbolTable {
public:
    ScopeId addScope(ScopeId parent, ScopeKind kind, std::string path);

    // Throws on a duplicate name in the same scope.
    SymbolId declare(ScopeId scope, std::string name, SymKind kind, Type type,
                     SymbolTarget target, std::optional<SourceLoc> loc = std::nullopt);

    // A flop declared for a name that is already a port in the same scope (a registered
    // output): the symbol becomes a Flop with the flop index as target. Throws if the
    // name is not a Port in that scope or the declared types differ.
    void promoteToFlop(ScopeId scope, const std::string& name, const Type& type, size_t flopIndex);

    const Symbol* findInScope(ScopeId scope, const std::string& name) const;
    // Walks from `from` up the parent chain; nullptr when no scope declares the name.
    const Symbol* lookup(ScopeId from, const std::string& name) const;

    // Declared type of `name` as seen from `from`. `name` is either a declared symbol, or a
    // leaf of one written the way Module names leaves: "s.f", "a[2]", "a[1].f.g". A leaf is
    // resolved from the base symbol's DECLARED type (struct field / array element, every
    // aggregate level consumed) and must be a scalar leaf; an interior aggregate path, an
    // unknown field or an index outside the declared range is "not declared" (nullptr).
    // Returned pointers stay valid for the table's lifetime.
    const Type* lookupType(ScopeId from, const std::string& name);

    const Scope& scope(ScopeId id) const { return scopes_.at(id); }

private:
    std::deque<Scope> scopes_;
    std::deque<Symbol> syms_;
    // Leaf types derived from a symbol's declared type, keyed by "<symbol id><path suffix>".
    std::deque<Type> derived_;
    std::unordered_map<std::string, const Type*> leafCache_;
};

// Structural comparison of declared types (kind, width, signedness, dims, enum/struct identity).
bool sameDeclaredType(const Type& a, const Type& b);
std::string describeType(const Type& t);

}  // namespace mate
