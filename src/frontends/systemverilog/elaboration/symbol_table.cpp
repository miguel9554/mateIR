#include "frontends/systemverilog/elaboration/symbol_table.h"

#include <algorithm>
#include <sstream>
#include <vector>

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

SymbolId SymbolTable::declareUntyped(ScopeId scopeId, std::string name, SymKind kind,
                                     std::optional<SourceLoc> loc) {
    const SymbolId id = declare(scopeId, std::move(name), kind, Type{}, SymbolTarget{},
                                std::move(loc));
    syms_[id].typed = false;
    return id;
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

namespace {

// One step of a leaf path: ".field" or "[index]".
struct PathToken {
    size_t begin;  // offset in the name
    size_t end;
};

std::vector<PathToken> splitName(const std::string& name) {
    std::vector<PathToken> tokens;
    size_t begin = 0;
    for (size_t i = 1; i < name.size(); ++i) {
        if (name[i] == '.' || name[i] == '[') {
            tokens.push_back({begin, i});
            begin = i;
        }
    }
    tokens.push_back({begin, name.size()});
    return tokens;
}

// Applies one path step to a declared type; nullopt when the step does not name a leaf
// level of that type.
std::optional<Type> stepType(const Type& type, const std::string& step) {
    if (step.size() >= 2 && step.front() == '.') {
        if (!type.isSingleStruct()) return std::nullopt;
        const std::string field = step.substr(1);
        for (const auto& f : type.structInfo().fields) {
            if (f.name == field) return *f.type;
        }
        return std::nullopt;
    }
    if (step.size() >= 3 && step.front() == '[' && step.back() == ']') {
        if (!type.hasElementLeaves()) return std::nullopt;
        int64_t index = 0;
        try {
            size_t used = 0;
            index = std::stoll(step.substr(1, step.size() - 2), &used);
            if (used != step.size() - 2) return std::nullopt;
        } catch (const std::exception&) {
            return std::nullopt;
        }
        const Dimension dim = type.outerDim();
        if (index < std::min(dim.left, dim.right) || index > std::max(dim.left, dim.right)) {
            return std::nullopt;
        }
        return type.elementType();
    }
    return std::nullopt;
}

}  // namespace

const Type* SymbolTable::lookupType(ScopeId from, const std::string& name) {
    return resolveLeaf(from, name).type;
}

SymbolTable::LeafResolution SymbolTable::resolveLeaf(ScopeId from, const std::string& name) {
    if (name.empty()) return {};
    if (const Symbol* sym = lookup(from, name)) {
        return {sym, "", sym->typed ? &sym->type : nullptr};
    }

    const std::vector<PathToken> tokens = splitName(name);
    // Longest declared prefix wins ("bus.data" is a symbol; "bus.data[1]" is its leaf).
    for (size_t k = tokens.size() - 1; k >= 1; --k) {
        const size_t prefixEnd = tokens[k].begin;
        const Symbol* base = lookup(from, name.substr(0, prefixEnd));
        if (!base) continue;

        if (!base->typed) return {base, name.substr(prefixEnd), nullptr};
        const std::string suffix = name.substr(prefixEnd);
        const std::string cacheKey = std::to_string(base->id) + suffix;
        if (auto it = leafCache_.find(cacheKey); it != leafCache_.end()) {
            return {base, suffix, it->second};
        }

        std::optional<Type> type = base->type;
        for (size_t i = k; i < tokens.size() && type; ++i) {
            type = stepType(*type, name.substr(tokens[i].begin, tokens[i].end - tokens[i].begin));
        }
        const Type* result = nullptr;
        if (type && !type->hasElementLeaves() && !type->isStruct()) {
            // Module stores a leaf as a scalar: no unpacked dims.
            type->unpacked_dims.clear();
            derived_.push_back(std::move(*type));
            result = &derived_.back();
        }
        leafCache_.emplace(cacheKey, result);
        return {base, suffix, result};
    }
    return {};
}

std::optional<TargetKey> SymbolTable::resolveTarget(ScopeId from, const std::string& name) {
    if (name.size() > 2 && name.ends_with(".d")) {
        const LeafResolution stem = resolveLeaf(from, name.substr(0, name.size() - 2));
        if (stem.base && stem.base->kind == SymKind::Flop && stem.type &&
            !stem.type->isStruct() && !stem.type->hasElementLeaves()) {
            return TargetKey{stem.base->id, stem.suffix, TargetRole::FlopD};
        }
    }
    const LeafResolution whole = resolveLeaf(from, name);
    if (!whole.base) return std::nullopt;
    return TargetKey{whole.base->id, whole.suffix, TargetRole::Value};
}

const Type* SymbolTable::targetType(const TargetKey& key) {
    const Symbol& sym = syms_.at(key.sym);
    return resolveLeaf(sym.scope, sym.name + key.leaf).type;
}

static std::string withRoleSuffix(std::string name, TargetRole role) {
    if (role == TargetRole::FlopD) name += ".d";
    if (role == TargetRole::FlopQ) name += ".q";
    return name;
}

std::string SymbolTable::leafName(const TargetKey& key) const {
    const Symbol& sym = syms_.at(key.sym);
    return withRoleSuffix(sym.name + key.leaf, key.role);
}

std::string SymbolTable::qualifiedLeafName(const TargetKey& key) const {
    const Symbol& sym = syms_.at(key.sym);
    return withRoleSuffix(sym.qualified + key.leaf, key.role);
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
