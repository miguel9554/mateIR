#include "frontends/systemverilog/elaboration/symbol_table.h"

#include <sstream>

namespace mate {

ScopeId SymbolTable::addScope(ScopeId parent, ScopeKind kind, std::string path) {
    if (parent != InvalidScope && parent >= scopes_.size()) {
        throw CompilerError("SymbolTable::addScope: invalid parent scope");
    }
    Scope scope;
    scope.parent = parent;
    scope.kind = kind;
    scope.path = std::move(path);
    scopes_.push_back(std::move(scope));
    return static_cast<ScopeId>(scopes_.size() - 1);
}

SymbolId SymbolTable::declare(ScopeId scopeId, std::string name, SymKind kind, Type type,
                              SymbolTarget target, std::optional<SourceLoc> loc) {
    Scope& sc = scopes_.at(scopeId);
    if (auto it = sc.names.find(name); it != sc.names.end()) {
        throw CompilerError("Duplicate symbol declaration '" + name + "' in scope '" +
                            sc.path + "'", loc);
    }
    Symbol sym;
    sym.id = static_cast<SymbolId>(syms_.size());
    sym.qualified = sc.path.empty() ? name : sc.path + "." + name;
    sym.name = name;
    sym.kind = kind;
    sym.type = std::move(type);
    sym.scope = scopeId;
    sym.loc = std::move(loc);
    sym.target = std::move(target);
    sc.names.emplace(std::move(name), sym.id);
    syms_.push_back(std::move(sym));
    return syms_.back().id;
}

void SymbolTable::promoteToFlop(ScopeId scopeId, const std::string& name, const Type& type,
                                size_t flopIndex) {
    const Scope& sc = scopes_.at(scopeId);
    auto it = sc.names.find(name);
    if (it == sc.names.end() || syms_[it->second].kind != SymKind::Port) {
        throw CompilerError("Flop '" + name + "' redeclares a name that is not a port");
    }
    Symbol& sym = syms_[it->second];
    if (!sameDeclaredType(sym.type, type)) {
        throw CompilerError("Flop '" + name + "' type " + describeType(type) +
                            " differs from its port type " + describeType(sym.type));
    }
    sym.kind = SymKind::Flop;
    sym.target = FlopIndex{flopIndex};
}

const Symbol* SymbolTable::findInScope(ScopeId scopeId, const std::string& name) const {
    const Scope& sc = scopes_.at(scopeId);
    auto it = sc.names.find(name);
    return it == sc.names.end() ? nullptr : &syms_[it->second];
}

const Symbol* SymbolTable::lookup(ScopeId from, const std::string& name) const {
    for (ScopeId s = from; s != InvalidScope; s = scopes_[s].parent) {
        if (const Symbol* sym = findInScope(s, name)) return sym;
    }
    return nullptr;
}

bool sameDeclaredType(const Type& a, const Type& b) {
    if (a.kind != b.kind || a.width != b.width || a.packed_dims != b.packed_dims ||
        a.unpacked_dims != b.unpacked_dims || a.isSigned() != b.isSigned()) {
        return false;
    }
    if (a.kind == TypeKind::Enum) return a.enumInfo().type_name == b.enumInfo().type_name;
    if (a.kind == TypeKind::Struct) {
        return a.structInfo().type_identity == b.structInfo().type_identity;
    }
    return true;
}

std::string describeType(const Type& t) {
    std::ostringstream os;
    t.print(os);
    os << " w=" << t.width;
    if (t.kind == TypeKind::Struct) os << " identity=" << t.structInfo().type_identity;
    for (const auto& d : t.unpacked_dims) os << " unpacked[" << d.left << ":" << d.right << "]";
    return os.str();
}

}  // namespace mate
