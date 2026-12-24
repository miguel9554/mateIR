#include "frontends/systemverilog/elaboration/symbol_table.h"
#include "mateir/type_rules.h"

#include <algorithm>
#include <sstream>
#include <tuple>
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

SymbolId SymbolTable::declare(ScopeId scopeId, std::string name, SymKind kind, std::optional<Type> type,
                              SymbolTarget target, std::optional<SourceLoc> loc) {
    Scope& sc = scopes_.at(scopeId);
    if (auto it = sc.names.find(name); it != sc.names.end()) {
        throw CompilerError("Duplicate symbol declaration '" + name + "' in scope '" +
                            sc.path + "'", loc);
    }
    if (auto it = sc.imported.find(name); it != sc.imported.end()) {
        const Scope& from = scopes_.at(syms_.at(it->second.sym).scope);
        throw CompilerError("explicit import of '" + from.package + "::" + name +
                            "' conflicts with a local declaration of '" + name + "'",
                            loc ? loc : it->second.loc);
    }
    if (auto it = sc.referenced.find(name); it != sc.referenced.end()) {
        const std::optional<SourceLoc>& ref = it->second.loc;
        const std::string at = ref ? " (referenced at " + ref->str() + ")" : "";
        if (it->second.wildcard) {
            // A reference textually after the declaration means the elaborator resolved it
            // before processing the declaration: an ordering bug, not the user's error.
            if (ref && loc && SourceLoc::before(*loc, *ref)) {
                throw CompilerError("'" + name + "' was resolved through a wildcard import before "
                                    "its local declaration in the same scope was elaborated" + at,
                                    loc);
            }
            throw CompilerError("'" + name + "' was referenced through a wildcard import before "
                                "its local declaration in the same scope" + at, loc);
        }
        // An enclosing-scope reference is only an error when it is provably before this
        // declaration; otherwise (unknown order) the elaboration order is trusted.
        if (ref && loc && SourceLoc::before(*ref, *loc)) {
            throw CompilerError("'" + name + "' is used before its declaration in the same scope "
                                "(the earlier use resolved to an enclosing declaration)" + at, loc);
        }
    }
    Symbol sym;
    sym.id = static_cast<SymbolId>(syms_.size());
    sym.qualified = sc.path.empty() ? name : sc.path + "." + name;
    sym.name = name;
    sym.kind = kind;
    sym.typed = type.has_value() && kind != SymKind::Task;
    sym.type = std::move(type);
    sym.scope = scopeId;
    sym.loc = std::move(loc);
    sym.target = std::move(target);
    sym.order = sc.next_order++;
    sc.names.emplace(std::move(name), sym.id);
    syms_.push_back(std::move(sym));
    return syms_.back().id;
}

SymbolId SymbolTable::declareFunction(ScopeId scopeId, std::string name,
                                      const slang::syntax::FunctionDeclarationSyntax* decl,
                                      std::optional<SourceLoc> loc) {
    const SymbolId id = declare(scopeId, std::move(name), SymKind::Function, std::nullopt,
                                FunctionRef{decl}, std::move(loc));
    syms_[id].typed = false;
    return id;
}

SymbolId SymbolTable::declareTypedef(ScopeId scopeId, std::string name, std::optional<Type> type,
                                     std::optional<SourceLoc> loc) {
    const SymbolId id = declare(scopeId, std::move(name), SymKind::Typedef, std::move(type),
                                SymbolTarget{}, std::move(loc));
    syms_[id].typed = false;
    return id;
}

ScopeId SymbolTable::findPackageScope(const std::string& name) const {
    auto it = packageScopes_.find(name);
    return it == packageScopes_.end() ? InvalidScope : it->second;
}

ScopeId SymbolTable::addPackageScope(const std::string& name) {
    if (packageScopes_.contains(name)) {
        throw CompilerError("SymbolTable::addPackageScope: duplicate package scope '" + name + "'");
    }
    const ScopeId id = addScope(InvalidScope, ScopeKind::Package, "");
    scopes_[id].package = name;
    packageScopes_.emplace(name, id);
    return id;
}

ScopeId SymbolTable::packageFunctionScope(SymbolId fn) {
    if (auto it = packageFunctionScopes_.find(fn); it != packageFunctionScopes_.end()) {
        return it->second;
    }
    const Symbol& sym = syms_.at(fn);
    const Scope& canonical = scopes_.at(sym.scope);
    if (sym.kind != SymKind::Function || canonical.kind != ScopeKind::Package) {
        throw CompilerError("Expected a package function", sym.loc);
    }
    const ScopeId id = addScope(InvalidScope, ScopeKind::Package, "");
    scopes_[id].package = canonical.package;
    scopes_[id].view_of = sym.scope;
    scopes_[id].limit = sym.order;
    packageFunctionScopes_.emplace(fn, id);
    return id;
}

ScopeId SymbolTable::addPackageLexicalScope(ScopeId canonical) {
    const ScopeId id = addScope(InvalidScope, ScopeKind::Package, "");
    scopes_[id].package = scopes_.at(canonical).package;
    packageLexicalScopes_.emplace(canonical, id);
    return id;
}

void SymbolTable::registerForwardFunction(ScopeId into, SymbolId fn) {
    const auto& sym = syms_.at(fn);
    auto& sc = scopes_.at(into);
    if (!sc.forward_functions.emplace(sym.name, fn).second) {
        throw CompilerError("Duplicate symbol declaration '" + sym.name + "' in scope '" +
                            sc.path + "'", sym.loc);
    }
}

const Symbol* SymbolTable::findPackageDeclaration(const std::string& package,
                                                   const std::string& name) const {
    const ScopeId canonical = findPackageScope(package);
    if (canonical == InvalidScope) return nullptr;
    const auto lexical = packageLexicalScopes_.find(canonical);
    return findInScope(lexical == packageLexicalScopes_.end() ? canonical : lexical->second, name);
}

ScopeId SymbolTable::moduleFunctionScope(SymbolId fn) {
    if (auto it = packageFunctionScopes_.find(fn); it != packageFunctionScopes_.end()) {
        return it->second;
    }
    const auto& sym = syms_.at(fn);
    const ScopeId id = addScope(scopes_.at(sym.scope).parent, ScopeKind::Module, "");
    scopes_[id].view_of = sym.scope;
    scopes_[id].function_position = sym.loc;
    packageFunctionScopes_.emplace(fn, id);
    return id;
}

void SymbolTable::indexConstantFunctionName(ScopeId id, const std::string& name,
                                            SymKind kind, const SourceLoc& loc) {
    auto& sc = scopes_.at(id);
    const auto symbol = static_cast<SymbolId>(syms_.size());
    if (!sc.pending_constants.try_emplace(name, symbol).second) return;
    syms_.push_back(Symbol{.id = symbol, .name = name, .kind = kind, .type = {}, .typed = false,
                          .qualified = sc.definition + "::" + name, .scope = id, .loc = loc,
                          .target = {}});
}

const Symbol* SymbolTable::findFunctionInScope(ScopeId scopeId, const std::string& name) const {
    if (const auto* local = findInScope(scopeId, name)) return local;
    const auto& forward = scopes_.at(scopeId).forward_functions;
    if (auto it = forward.find(name); it != forward.end()) {
        return &syms_.at(it->second);
    }
    return nullptr;
}

void SymbolTable::importExplicit(ScopeId into, ScopeId package, const std::string& name,
                                 std::optional<SourceLoc> loc) {
    Scope& sc = scopes_.at(into);
    const Scope& pkg = scopes_.at(package);
    if (pkg.kind != ScopeKind::Package) {
        throw CompilerError("SymbolTable::importExplicit: not a package scope");
    }
    auto pit = pkg.names.find(name);
    if (pit == pkg.names.end()) {
        throw CompilerError("Package '" + pkg.package + "' has no member '" + name + "'", loc);
    }
    if (sc.names.contains(name)) {
        throw CompilerError("explicit import of '" + pkg.package + "::" + name +
                            "' conflicts with a local declaration of '" + name + "'", loc);
    }
    if (auto it = sc.imported.find(name); it != sc.imported.end()) {
        if (it->second.sym == pit->second) return;
        const Scope& other = scopes_.at(syms_.at(it->second.sym).scope);
        throw CompilerError("explicit import of '" + pkg.package + "::" + name +
                            "' conflicts with the explicit import of '" + other.package +
                            "::" + name + "'", loc);
    }
    if (auto it = sc.referenced.find(name);
        it != sc.referenced.end() && it->second.wildcard && it->second.sym != pit->second) {
        throw CompilerError("explicit import of '" + pkg.package + "::" + name +
                            "' conflicts with an earlier reference through a wildcard import",
                            loc);
    }
    sc.imported.emplace(name, ExplicitImport{pit->second, std::move(loc), sc.next_order++});
}

void SymbolTable::importWildcard(ScopeId into, ScopeId package, std::optional<SourceLoc> loc) {
    Scope& sc = scopes_.at(into);
    if (scopes_.at(package).kind != ScopeKind::Package) {
        throw CompilerError("SymbolTable::importWildcard: not a package scope");
    }
    for (const auto& w : sc.wildcard) {
        if (w.package == package) return;
    }
    sc.wildcard.push_back(WildcardImport{package, std::move(loc), sc.next_order++});
}

const ExplicitImport* SymbolTable::explicitImport(ScopeId scope, const std::string& name) const {
    const Scope& sc = scopes_.at(scope);
    auto it = sc.imported.find(name);
    return it == sc.imported.end() ? nullptr : &it->second;
}

std::vector<std::string> SymbolTable::wildcardProviders(ScopeId scope,
                                                        const std::string& name) const {
    std::vector<std::string> providers;
    for (const auto& w : scopes_.at(scope).wildcard) {
        const Scope& pkg = scopes_.at(w.package);
        if (pkg.names.contains(name)) providers.push_back(pkg.package);
    }
    return providers;
}

void SymbolTable::promoteToFlop(ScopeId scopeId, const std::string& name, const Type& type,
                                size_t flopIndex) {
    const Scope& sc = scopes_.at(scopeId);
    auto it = sc.names.find(name);
    if (it == sc.names.end() || syms_[it->second].kind != SymKind::Port) {
        throw CompilerError("Flop '" + name + "' redeclares a name that is not a port");
    }
    Symbol& sym = syms_[it->second];
    if (!sameDeclaredType(sym.type.value(), type)) {
        throw CompilerError("Flop '" + name + "' type " + describeType(type) +
                            " differs from its port type " + describeType(sym.type.value()));
    }
    sym.kind = SymKind::Flop;
    sym.target = FlopIndex{flopIndex};
}

const Symbol* SymbolTable::findInScope(ScopeId scopeId, const std::string& name) const {
    const Scope& sc = scopes_.at(scopeId);
    auto it = sc.names.find(name);
    return it == sc.names.end() ? nullptr : &syms_[it->second];
}

void SymbolTable::noteReference(const Scope& sc, const std::string& name,
                                const std::optional<SourceLoc>& loc, bool wildcard,
                                SymbolId sym) const {
    // References to enclosing scopes are only recorded when located (see Scope::Reference).
    if (!wildcard && !loc) return;
    auto [ref, inserted] = sc.referenced.try_emplace(name, Scope::Reference{loc, wildcard, sym});
    // Keep the earliest located reference; an unlocated one never replaces it.
    if (!inserted && (wildcard != ref->second.wildcard ? wildcard :
        loc && (!ref->second.loc || SourceLoc::before(*loc, *ref->second.loc)))) {
        ref->second = Scope::Reference{loc, wildcard, sym};
    }
}

const Symbol* SymbolTable::lookup(ScopeId from, const std::string& name,
                                  const std::optional<SourceLoc>& loc, bool subroutineCall) const {
    const Symbol* laterLocal = nullptr;
    const Symbol* laterProvider = nullptr;
    const auto wildcardConflict = [&]() {
        throw CompilerError("'" + name + "' was referenced through a wildcard import before "
                            "its local declaration or conflicting explicit import", loc);
    };
    const auto beforeImport = [&]() {
        throw CompilerError("'" + name + "' is used before the import that provides it", loc);
    };
    // `name` resolved in scope `at`: every scope from `from` up to (excluding) `at` lacks a
    // declaration of it, so declaring it there later would change the reference's meaning.
    const auto resolvedIn = [&](ScopeId at, const Symbol* sym, bool wildcard = false) {
        if (laterLocal) {
            if (wildcard) wildcardConflict();
            if (scopes_[sym->scope].kind == ScopeKind::Package) {
                throw CompilerError("'" + name + "' was referenced through an explicit import before "
                                    "its local declaration", loc);
            }
            return laterLocal;
        }
        if (laterProvider && laterProvider != sym) beforeImport();
        if (loc) {
            for (ScopeId s = from; s != at; s = scopes_[s].parent) {
                noteReference(scopes_[s], name, loc, false, sym->id);
            }
        }
        return sym;
    };
    for (ScopeId s = from; s != InvalidScope; s = scopes_[s].parent) {
        const Scope& lexical = scopes_[s];
        const bool isView = lexical.view_of != InvalidScope;
        const bool moduleView = lexical.function_position.has_value();
        const Scope& sc = isView ? scopes_[lexical.view_of] : lexical;
        const ScopeId declarations = isView ? lexical.view_of : s;
        const Symbol* local = subroutineCall ? findFunctionInScope(declarations, name)
                                             : findInScope(declarations, name);
        if (moduleView && !local) {
            if (auto pending = sc.pending_constants.find(name); pending != sc.pending_constants.end())
                local = &syms_[pending->second];
        }
        const auto visible = [&](const std::optional<SourceLoc>& declared, uint32_t order) {
            if (!moduleView) return !isView || order < lexical.limit;
            return !declared || declared->member_path.empty() ||
                SourceLoc::before(*declared, *lexical.function_position);
        };
        const bool callable = local && subroutineCall &&
            (local->kind == SymKind::Function || local->kind == SymKind::Task);
        if (local && (visible(local->loc, local->order) || callable)) {
            if (isView || !loc || !local->loc || callable ||
                local->loc->member_path.empty() || !SourceLoc::before(*loc, *local->loc)) {
                return resolvedIn(s, local);
            }
            if (!laterLocal) laterLocal = local;
        }
        const auto hiddenFromHeader = [&](const std::optional<SourceLoc>& importLoc) {
            return !isView && sc.kind == ScopeKind::Module && loc && loc->member_path.empty() &&
                importLoc && !importLoc->member_path.empty();
        };
        const auto importIsLater = [&](const std::optional<SourceLoc>& importLoc) {
            if (!loc || !importLoc) {
                throw CompilerError("Internal error: missing source location for imported name '" +
                                    name + "'", loc ? loc : importLoc);
            }
            return sc.kind == ScopeKind::Module && !importLoc->member_path.empty() &&
                SourceLoc::before(*loc, *importLoc);
        };
        const auto it = sc.imported.find(name);
        const Symbol* lateExplicit = nullptr;
        if (it != sc.imported.end() && !hiddenFromHeader(it->second.loc)) {
            const Symbol* imported = &syms_[it->second.sym];
            if (visible(it->second.loc, it->second.order) &&
                (moduleView || !importIsLater(it->second.loc))) {
                return resolvedIn(s, imported);
            }
            lateExplicit = imported;
        }
        const Symbol* found = nullptr;
        const Symbol* lateWildcard = nullptr;
        bool lateAmbiguous = false;
        for (const auto& w : sc.wildcard) {
            if (hiddenFromHeader(w.loc) || !visible(w.loc, w.order)) continue;
            const Scope& pkg = scopes_[w.package];
            auto member = pkg.names.find(name);
            if (member == pkg.names.end()) continue;
            if (!moduleView && importIsLater(w.loc)) {
                lateAmbiguous |= lateWildcard && lateWildcard != &syms_[member->second];
                lateWildcard = &syms_[member->second];
                continue;
            }
            if (found) {
                throw CompilerError("'" + name + "' is potentially visible from more than one "
                                    "wildcard import (" + scopes_[found->scope].package + "::" +
                                    name + " and " + pkg.package + "::" + name + ")", loc);
            }
            found = &syms_[member->second];
        }
        if (found) {
            if ((isView && local) || (lateExplicit && lateExplicit != found)) wildcardConflict();
            noteReference(lexical, name, loc, true, found->id);
            return resolvedIn(s, found, true);
        }
        if (isView && local) {
            throw CompilerError("'" + name + "' is used before its declaration in " +
                                (moduleView ? "'" + sc.definition : "package '" + sc.package) +
                                "'", loc);
        }
        if (!isView && !laterLocal && !laterProvider) {
            if (!lateExplicit && lateAmbiguous) beforeImport();
            laterProvider = lateExplicit ? lateExplicit : lateWildcard;
        }
    }
    if (laterLocal) return laterLocal;
    if (laterProvider) beforeImport();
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
        if (!type.isStructType()) return std::nullopt;
        const auto fields = type.structInfo().fields;
        if (const auto index = findField(fields, std::string_view(step).substr(1))) return fields[*index].type;
        return std::nullopt;
    }
    if (step.size() >= 3 && step.front() == '[' && step.back() == ']') {
        if (!type.usesElementLeaves()) return std::nullopt;
        int64_t index = 0;
        try {
            size_t used = 0;
            index = std::stoll(step.substr(1, step.size() - 2), &used);
            if (used != step.size() - 2) return std::nullopt;
        } catch (const std::exception&) {
            return std::nullopt;
        }
        const Dimension dim = indexRange(type);
        if (index < std::min(dim.left, dim.right) || index > std::max(dim.left, dim.right)) {
            return std::nullopt;
        }
        return indexedType(type);
    }
    return std::nullopt;
}

}  // namespace

const Type* SymbolTable::lookupType(ScopeId from, const std::string& name,
                                   const std::optional<SourceLoc>& loc) {
    return resolveLeaf(from, name, loc).type;
}

SymbolTable::LeafResolution SymbolTable::resolveLeaf(ScopeId from, const std::string& name,
                                                      const std::optional<SourceLoc>& loc) {
    if (name.empty()) return {};
    if (const Symbol* sym = lookup(from, name, loc)) {
        return {sym, "", sym->typed ? &sym->type.value() : nullptr};
    }

    const std::vector<PathToken> tokens = splitName(name);
    // Longest declared prefix wins ("bus.data" is a symbol; "bus.data[1]" is its leaf).
    for (size_t k = tokens.size() - 1; k >= 1; --k) {
        const size_t prefixEnd = tokens[k].begin;
        const Symbol* base = lookup(from, name.substr(0, prefixEnd), loc);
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
        if (type && !type->usesElementLeaves() && !type->hasStructBase()) {
            derived_.push_back(std::move(*type));
            result = &derived_.back();
        }
        leafCache_.emplace(cacheKey, result);
        return {base, suffix, result};
    }
    return {};
}

std::optional<TargetKey> SymbolTable::resolveTarget(ScopeId from, const std::string& name,
                                                    const std::optional<SourceLoc>& loc) {
    if (name.size() > 2 && name.ends_with(".d")) {
        const LeafResolution stem = resolveLeaf(from, name.substr(0, name.size() - 2), loc);
        if (stem.base && stem.base->kind == SymKind::Flop && stem.type &&
            !stem.type->hasStructBase() && !stem.type->usesElementLeaves()) {
            return TargetKey{stem.base->id, stem.suffix, TargetRole::FlopD};
        }
    }
    const LeafResolution whole = resolveLeaf(from, name, loc);
    if (!whole.base) return std::nullopt;
    return TargetKey{whole.base->id, whole.suffix, TargetRole::Value};
}

const Type* SymbolTable::targetType(const TargetKey& key) {
    const Symbol& sym = syms_.at(key.sym);
    // The key already identifies the declaration and there is no source use here.
    return resolveLeaf(sym.scope, sym.name + key.leaf, std::nullopt).type;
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
    if (a.baseKind() != b.baseKind() || a.packedElementWidth() != b.packedElementWidth() || a.packedRanges() != b.packedRanges() ||
        a.unpackedRanges() != b.unpackedRanges() || isSigned(a) != isSigned(b)) {
        return false;
    }
    if (a.baseKind() == TypeKind::Enum) return a.enumInfo().type_name == b.enumInfo().type_name;
    if (a.baseKind() == TypeKind::Union) return a.unionInfo().type_identity == b.unionInfo().type_identity;
    if (a.baseKind() == TypeKind::Struct) {
        return a.structInfo().type_identity == b.structInfo().type_identity;
    }
    return true;
}

std::string describeType(const Type& t) {
    std::ostringstream os;
    t.print(os);
    os << " w=" << t.packedElementWidth();
    if (t.baseKind() == TypeKind::Struct) os << " identity=" << t.structInfo().type_identity;
    for (const auto& d : t.unpackedRanges()) os << " unpacked[" << d.left << ":" << d.right << "]";
    return os.str();
}

}  // namespace mate
