#include "frontends/systemverilog/elaboration/elaboration.h"
#include "mateir/type_rules.h"

#include "frontends/systemverilog/elaboration/access_path.h"
#include "frontends/systemverilog/elaboration/constant_eval.h"
#include "frontends/systemverilog/elaboration/constant_function.h"
#include "frontends/systemverilog/elaboration/elaboration_internal.h"
#include "frontends/systemverilog/elaboration/expr_build.h"
#include "frontends/systemverilog/elaboration/expr_types.h"
#include "frontends/systemverilog/elaboration/generate_elaboration.h"
#include "frontends/systemverilog/elaboration/hierarchy_elaboration.h"
#include "frontends/systemverilog/elaboration/select_path.h"
#include "frontends/systemverilog/elaboration/type_resolve.h"

#include "mateir/lang_metadata.h"
#include "mateir/constant_value.h"
#include "frontends/systemverilog/syntax_helpers.h"
#include "mateir/dfg.h"
#include "mateir/dfg_eval.h"
#include "mateir/module.h"
#include "frontends/systemverilog/passes/type_propagation.h"
#include "frontends/systemverilog/unresolved.h"
#include "util/source_loc_resolve.h"
#include "slang/syntax/AllSyntax.h"
#include "slang/syntax/SyntaxKind.h"
#include "slang/syntax/SyntaxNode.h"
#include "slang/syntax/SyntaxVisitor.h"

#include <algorithm>
#include <bit>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <functional>
#include <tuple>
#include <iostream>
#include <limits>
#include <source_location>
#include <map>
#include <memory>
#include <optional>
#include <ostream>
#include <set>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

using namespace slang::syntax;

namespace mate {

static ModuleNode resolveInterfaceMemberNode(
        const std::string& qualifiedName,
        ModuleNode node,
        const std::vector<Dimension>& interfaceDims,
        const std::optional<SourceLoc>& loc) {
    node.name = qualifiedName;
    if (!interfaceDims.empty()) {
        node.type = node.type.withUnpackedDimensions(interfaceDims, loc);
    }
    return node;
}

// ============================================================================
// Resolution functions
// ============================================================================

// "[l:r][l:r]..." in declared order (outermost first); "" for a non-array instance.
static std::string formatInterfaceArrayDims(const std::vector<Dimension>& dims) {
    std::string out;
    for (const auto& d : dims) out += std::format("[{}:{}]", d.left, d.right);
    return out;
}

// Unpacked dimensions carried by a typedef (`typedef T name [N];`).
static std::vector<Dimension> typedefUnpackedDims(
        const UnresolvedTypedef& td, const ParameterContext& ctx,
        const PackageRegistry& pkgRegistry, const slang::SourceManager& sm,
        const ConstScope& scope) {
    if (!td.dimensions || td.dimensions->empty()) return {};
    return ResolveDimensions(*td.dimensions, ctx, &pkgRegistry, &sm, scope);
}

struct ElaboratedInterfaceScope {
    std::vector<Param> parameters;
    std::vector<Param> localparams;
    std::map<std::string, ModuleNode> members;
};

static void appendInterfaceParamIdentity(std::string& identity, const ConstantValue& value) {
    if (value.isBits()) {
        const auto bits = value.toBitVectorValue();
        identity += std::format("b{}{}:{}", value.type().packedElementWidth(),
                                value.type().integralSigned() ? 's' : 'u', bits.toDecimalString());
    } else if (value.isReal()) {
        identity += std::format("r{:x}", std::bit_cast<uint64_t>(value.asReal().value));
    } else {
        identity += '[';
        for (const auto& element : value.asAggregate().elements) {
            appendInterfaceParamIdentity(identity, element);
            identity += ',';
        }
        identity += ']';
    }
}

static ElaboratedInterfaceScope elaborateInterfaceScope(
        const UnresolvedInterface& iface,
        const std::string& useSiteName,
        const std::map<std::string, ConstantValue>& overrides,
        const PackageRegistry& packages,
        const slang::SourceManager& sm) {
    ElaboratedInterfaceScope result;
    SymbolTable table;
    ParameterContext values, overrideCtx;
    const ScopeId unit = table.addScope(InvalidScope, ScopeKind::CompilationUnit, "");
    declareFileScopeTypedefs(iface.fileScopeTypedefs, iface.unitImports, table, unit,
                             values, packages, sm);
    const ScopeId id = table.addScope(unit, ScopeKind::Module, "");
    table.setModuleDefinition(id, iface.name, values, useSiteName);
    for (const auto* fn : iface.functions) {
        table.declareFunction(id, getFuncName(*fn), fn, resolveSourceLoc(*fn, sm));
    }
    for (const auto& signal : iface.signal_decls) {
        table.indexConstantFunctionName(id, signal.name, SymKind::Var,
                                        resolveSourceLoc(*signal.declarator, sm));
    }
    auto indexParam = [&](const UnresolvedParam& param) {
        if (param.valueParamLoc) {
            table.indexConstantFunctionName(id, param.name, SymKind::Localparam, *param.valueParamLoc);
        }
    };
    for (const auto& param : iface.parameters) indexParam(param);
    for (const auto* member : iface.body_decls) {
        if (member->kind != SyntaxKind::ParameterDeclarationStatement) continue;
        const auto& stmt = member->as<ParameterDeclarationStatementSyntax>();
        const bool allowType =
            stmt.parameter->keyword.kind == slang::parsing::TokenKind::LocalParamKeyword;
        for (const auto& param : extractParameter(stmt.parameter, {}, sm, allowType)) indexParam(param);
    }
    const ConstScope scope{&table, id};
    applyImports(iface.headerImports, packages, table, id);
    for (const auto& [name, value] : overrides) overrideCtx.values[name] = value;
    std::string specialization = iface.name + "#(";
    auto typeIdentity = [&](const std::string& name) {
        return specialization + ")::" + name;
    };

    auto declareParameter = [&](const UnresolvedParam& param, bool local) {
        if (param.kind == UnresolvedParam::Kind::Type) {
            if (!param.defaultType) {
                throw CompilerError("Interface type parameter '" + param.name +
                                    "' requires a default", param.typeParamLoc);
            }
            Type type = local
                ? resolveLocalparamType(param, values, scope, typeIdentity(param.name),
                                        packages, sm)
                : resolveType(*param.defaultType, values, scope, &packages, &sm);
            table.declareTypedef(id, param.name, std::move(type), param.typeParamLoc);
            return;
        }
        if ((local || !overrides.contains(param.name)) && !param.defaultValue) {
            throw CompilerError("Interface '" + iface.name + "': parameter '" + param.name +
                                "' has no value at '" + useSiteName + "' and no default",
                                param.valueParamLoc);
        }
        Param resolved = resolveParameter(param, overrideCtx, values, local, scope, &packages, &sm);
        table.declare(id, param.name, local ? SymKind::Localparam : SymKind::Param,
                      resolved.type, ParamRef{param.name}, param.valueParamLoc);
        if (!local) {
            specialization += param.name + '=';
            appendInterfaceParamIdentity(specialization, resolved.value);
            specialization += ',';
        }
        (local ? result.localparams : result.parameters).push_back(std::move(resolved));
    };
    for (const auto& param : iface.parameters) declareParameter(param, param.isLocalparam);

    auto resolveMember = [&](const UnresolvedSignal& signal) {
        ModuleNode node = resolveModuleNode(signal, values, scope, &packages, &sm);
        if (signal.declarator) {
            table.declare(id, node.name, SymKind::Var, node.type, ModuleNodeRef{node.name},
                          resolveSourceLoc(*signal.declarator, sm));
        }
        result.members.emplace(signal.name, std::move(node));
    };
    for (const auto& port : iface.input_ports) resolveMember(port);

    size_t nextSignal = 0;
    for (const auto* member : iface.body_decls) {
        if (member->kind == SyntaxKind::ParameterDeclarationStatement) {
            const auto& stmt = member->as<ParameterDeclarationStatementSyntax>();
            const bool allowType =
                stmt.parameter->keyword.kind == slang::parsing::TokenKind::LocalParamKeyword;
            for (const auto& param : extractParameter(stmt.parameter, {}, sm, allowType)) {
                declareParameter(param, true);
            }
        } else if (member->kind == SyntaxKind::TypedefDeclaration) {
            const auto& decl = member->as<TypedefDeclarationSyntax>();
            const UnresolvedTypedef td{.name = std::string(decl.name.valueText()),
                                       .syntax = decl.type, .dimensions = &decl.dimensions};
            const auto loc = resolveSourceLoc(decl, sm);
            const Type base = [&]() -> Type {
                if (td.syntax->kind == SyntaxKind::EnumType) {
                    return resolveEnumType(td.syntax->as<EnumTypeSyntax>(), typeIdentity(td.name),
                                           typeIdentity(td.name), values, scope, &packages, &sm);
                }
                if (td.syntax->kind == SyntaxKind::StructType) {
                    return resolveStructTypedef(td, values, scope, typeIdentity(td.name),
                                                &packages, &sm);
                }
                if (td.syntax->kind == SyntaxKind::UnionType) {
                    return resolveUnionTypedef(td, values, scope, typeIdentity(td.name), &packages, sm);
                }
                return resolveType(*td.syntax, values, scope, &packages, &sm);
            }();
            table.declareTypedef(id, td.name,
                                 composeType(base, {}, typedefUnpackedDims(td, values, packages, sm, scope), loc),
                                 loc);
            if (td.syntax->kind == SyntaxKind::EnumType) {
                for (const auto& enumerator : base.enumInfo().members) {
                    values.values[enumerator.name] = enumMemberConstant(base, enumerator);
                    table.declare(id, enumerator.name, SymKind::EnumMember, base,
                                  ParamRef{enumerator.name}, loc);
                }
            }
        } else {
            const size_t count = member->kind == SyntaxKind::DataDeclaration
                ? member->as<DataDeclarationSyntax>().declarators.size()
                : member->as<NetDeclarationSyntax>().declarators.size();
            for (size_t i = 0; i < count; ++i) resolveMember(iface.signal_decls.at(nextSignal++));
        }
    }
    return result;
}

// Forward declaration (defined after the anonymous namespace)
Module resolveModule(const UnresolvedModule& unresolved,
                                    const ParameterContext& topCtx,
                                    const ModuleLookup& moduleLookup,
                                    const InterfaceLookup& interfaceLookup,
                                    const slang::SourceManager& sourceManager,
                                    const PackageRegistry& pkgRegistry,
                                    const InstancePath& occurrencePath,
                                    std::string_view topModuleName,
                                    FrontendDomainFacts* domainFacts,
                                    LangMetadata* langMeta,
                                    bool allowFlopInitialValues,
                                    const ParamOverrideSites* overrideSites,
                                    const TypeParamOverrides& typeOverrides,
                                    InterfacePortDimensions* interfacePortDimensions);

// (anonymous namespace removed: split across elaboration TUs)

std::string formatLocOrUnknown(const std::optional<SourceLoc>& loc) {
    return loc ? loc->str() : std::string("<unknown>");
}

InstancePath appendInstancePath(InstancePath path, const std::string& instanceName) {
    path.elems.push_back(instanceName);
    return path;
}

// Resolves an elaborated write-target name to its TargetKey through the symbol table, the
// identity of the target's write state. nullopt: the name is not a declared symbol or leaf.
static std::optional<TargetKey> resolveTargetKey(const ResolutionContext& ctx,
                                                 const std::string& targetName,
                                                 const std::optional<SourceLoc>& loc) {
    if (!ctx.symbols) throw CompilerError("resolveTargetKey: no symbol table in this context");
    return ctx.symbols->resolveTarget(ctx.current_scope, targetName, loc);
}

// Like resolveTargetKey; a target that is not a declared symbol is an error.
static TargetKey writeKey(const ResolutionContext& ctx,
                          const std::string& targetName,
                          const std::optional<SourceLoc>& loc) {
    const auto key = resolveTargetKey(ctx, targetName, loc);
    if (!key) throw CompilerError("Cannot assign to undeclared: " + targetName, loc);
    // A flop's next state is written through its ".d" leaf, inside its sequential block.
    if (key->role == TargetRole::Value && ctx.symbols->symbol(key->sym).kind == SymKind::Flop) {
        throw CompilerError("flop '" + targetName + "' is written outside its sequential block", loc);
    }
    return *key;
}

// The target's name as the Module / DFG name its leaf: "<symbol><leaf>", ".d" for a flop next state.
static std::string targetLabel(const ResolutionContext& ctx, const TargetKey& key) {
    return ctx.symbols->leafName(key);
}

// True when the target is the next-state (".d") leaf of a flop, as a role, not a name suffix.
static bool isFlopDKey(const TargetKey& key) { return key.role == TargetRole::FlopD; }

// A function / task formal, return variable or body local: it has no Module node.
static bool isLocalKey(const ResolutionContext& ctx, const TargetKey& key) {
    return ctx.symbols->symbol(key.sym).kind == SymKind::SubroutineLocal;
}

// DECLARED type of a write target's leaf; nullptr when the path is not a declared leaf.
static const Type* lookupKeyType(const ResolutionContext& ctx, const TargetKey& key) {
    if (ctx.returned_key == key) return &ctx.symbols->symbol(key.sym).type.value();
    return ctx.symbols->targetType(key);
}

static WriteState* findWriteState(ResolutionContext& ctx, const TargetKey& key) {
    auto it = ctx.write_env->targets.find(key);
    return it == ctx.write_env->targets.end() ? nullptr : &it->second;
}

// True when the target has live run state.
static bool hasRuns(ResolutionContext& ctx, const TargetKey& key) {
    const WriteState* state = findWriteState(ctx, key);
    return state && !state->runs.slices.empty();
}

// The node a target's driver connects to, resolved through the declaring symbol's Module handle
// (never by name from the current scope: a name can mean another symbol there). nullptr when the
// target has no node (subroutine locals, constants).
static DFGNode* targetNode(const ResolutionContext& ctx, const TargetKey& key) {
    const Symbol& sym = ctx.symbols->symbol(key.sym);
    if (const auto* ref = std::get_if<ModuleNodeRef>(&sym.target)) {
        if (key.role != TargetRole::Value) return nullptr;
        if (auto leaf = findModuleDrivenLeaf(*ctx.thisModule, ref->name + key.leaf)) return leaf->node;
        return nullptr;
    }
    if (const auto* fi = std::get_if<FlopIndex>(&sym.target)) {
        if (key.role == TargetRole::Value) return nullptr;  // a flop is written through its .d leaf
        const FlopInfo& flop = ctx.thisModule->flops.at(fi->index);
        const bool wantD = key.role == TargetRole::FlopD;
        const std::string leafName = flop.name + key.leaf + (wantD ? ".d" : ".q");
        for (const auto& leaf : wantD ? flopDLeafRefs(flop) : flopQLeafRefs(flop)) {
            if (leaf.leaf_name == leafName) return leaf.node;
        }
        return nullptr;
    }
    if (std::holds_alternative<std::monostate>(sym.target) && sym.kind != SymKind::SubroutineLocal &&
            key.role == TargetRole::Value) {
        // A variable of an unnamed generate scope at module level: no Module node, only the
        // scope's local node.
        if (auto it = ctx.local_nodes.find(targetLabel(ctx, key)); it != ctx.local_nodes.end()) {
            return it->second;
        }
    }
    return nullptr;
}

static void recordFlopTriggerFact(ResolutionContext& ctx,
                                  const std::string& flopKey,
                                  std::optional<SourceLoc> assignmentLoc) {
    if (!ctx.domain_facts) return;
    auto& facts = ctx.domain_facts->getOrCreate(ctx.occurrence);
    auto prev = facts.flop_triggers.find(flopKey);
    if (prev != facts.flop_triggers.end()) {
        using Trig = std::pair<std::string, int>;
        auto asSet = [](const std::vector<EventTriggerFact>& v) {
            std::set<Trig> out;
            for (const auto& t : v) out.emplace(t.local_signal_name, static_cast<int>(t.edge));
            return out;
        };
        auto describe = [](const std::set<Trig>& s) {
            if (s.empty()) return std::string("none");
            std::string out;
            for (const auto& [name, e] : s) {
                if (!out.empty()) out += ", ";
                out += std::format("{} '{}'", e == POSEDGE ? "posedge" : "negedge", name);
            }
            return out;
        };
        const auto prevSet = asSet(prev->second.triggers);
        const auto curSet = asSet(ctx.triggers);
        if (prevSet != curSet) {
            // Order-independent: triggers shared by both blocks are the clock; what
            // each block has beyond them is its reset set.
            std::set<Trig> prevOnly, curOnly;
            bool shared = false;
            for (const auto& t : prevSet) {
                if (curSet.contains(t)) shared = true; else prevOnly.insert(t);
            }
            for (const auto& t : curSet) {
                if (!prevSet.contains(t)) curOnly.insert(t);
            }
            if (!shared) {
                throw CompilerError(
                    std::format("Flop '{}' is written from blocks with different clocks "
                                "(block at {} uses {}, block at {} uses {})",
                                flopKey, formatLocOrUnknown(prev->second.assignment_loc),
                                describe(prevSet), formatLocOrUnknown(assignmentLoc),
                                describe(curSet)),
                    assignmentLoc);
            }
            throw CompilerError(
                std::format("Flop '{}' is written from blocks with different reset behavior "
                            "(block at {} has reset {}, block at {} has reset {}); "
                            "partial resets are not supported",
                            flopKey, formatLocOrUnknown(prev->second.assignment_loc),
                            describe(prevOnly), formatLocOrUnknown(assignmentLoc),
                            describe(curOnly)),
                assignmentLoc);
        }
    }
    facts.flop_triggers[flopKey] = FlopTriggerFact{
        .flop_name = flopKey,
        .triggers = ctx.triggers,
        .assignment_loc = assignmentLoc,
    };
}

[[noreturn]] void throwWriteConflict(
        const std::string& targetName,
        const std::string& reason,
        const std::optional<SourceLoc>& currentLoc,
        const std::optional<SourceLoc>& previousLoc) {
    std::string msg = std::format(
        "{} for target '{}' (previous write at {}, current write at {})",
        reason, targetName, formatLocOrUnknown(previousLoc), formatLocOrUnknown(currentLoc));
    throw CompilerError(msg, currentLoc);
}

static void recordFullWriteKey(ResolutionContext& ctx,
                               const TargetKey& key,
                               const std::optional<SourceLoc>& writeLoc,
                               const std::string& origin) {
    auto& state = ctx.write_env->targets[key];
    const std::string targetName = targetLabel(ctx, key);

    if (state.full_origin && *state.full_origin != origin) {
        throwWriteConflict(targetName, "Multiple drivers", writeLoc, state.full_loc);
    }
    for (const auto& claim : state.claimed_slices) {
        if (claim.origin != origin) throwWriteConflict(targetName, "Multiple drivers", writeLoc, claim.loc);
    }
    for (const auto& slice : state.committed_slices) {
        if (slice.origin && *slice.origin != origin) {
            throwWriteConflict(targetName, "Multiple drivers", writeLoc, slice.loc);
        }
    }
    for (const auto& slice : state.runs.slices) {
        if (slice.origin && *slice.origin != origin) {
            throwWriteConflict(targetName, "Multiple drivers", writeLoc, slice.loc);
        }
    }

    if (!state.full_origin) {
        state.full_origin = origin;
        state.full_loc = writeLoc;
    }
    // A whole write inside a sequential block writes every bit of the flop;
    // clamped to the flop width when the block's slices are combined.
    if (ctx.is_sequential && ctx.in_procedural_block && isFlopDKey(key)) {
        state.block_written.push_back({0, std::numeric_limits<int64_t>::max(), writeLoc});
    }
}

void recordFullWrite(ResolutionContext& ctx,
                     const std::string& targetName,
                     const std::optional<SourceLoc>& writeLoc,
                     const std::string& origin) {
    recordFullWriteKey(ctx, writeKey(ctx, targetName, writeLoc), writeLoc, origin);
}




// Forward declarations
static void declareLocalAggregateValue(ResolutionContext& ctx,
                                       const std::string& name,
                                       const Type& type);


static const Type& lookupTargetTypeOrThrow(const TargetKey& key,
                                           ResolutionContext& ctx,
                                           const std::optional<SourceLoc>& loc);
static void writeWholeTarget(ResolutionContext& ctx,
                             const TargetKey& key,
                             DFGNode* expr,
                             const std::optional<SourceLoc>& loc);

// A casez item literal with `?`/`z`/`x` digits as a wildcard pattern; nullopt for any other
// item (a constant case item).
static std::optional<CasezItemPattern> evaluateCasezPattern(
    const ExpressionSyntax* expr,
    const std::optional<SourceLoc>& loc)
{
    if (expr->kind != SyntaxKind::IntegerVectorExpression) return std::nullopt;
    const auto& vecExpr = expr->as<IntegerVectorExpressionSyntax>();
    std::string sizeText(vecExpr.size.rawText());
    std::string baseText(vecExpr.base.rawText());
    std::string valueText(vecExpr.value.rawText());
    valueText.erase(std::remove(valueText.begin(), valueText.end(), '_'), valueText.end());

    const int base = literalBaseRadix(baseText, loc);

    bool hasNonNumeric = false;
    for (char c : valueText) {
        if (c == '?' || c == 'z' || c == 'Z' || c == 'x' || c == 'X') {
            hasNonNumeric = true;
            break;
        }
    }
    if (!hasNonNumeric) return std::nullopt;

    std::optional<int> explicitWidth;
    if (!sizeText.empty()) explicitWidth = parseLiteralSize(sizeText, loc);
    return parseCasezItemPattern(valueText, base, explicitWidth, loc);
}

// A branch arm's effect on targets, relative to the shared baseline: the run state of every
// target the arm changed.
struct BranchDelta {
    PartialDriverMap partials;
    WrittenRanges written;  // the bit ranges the arm assigned (nested arms included)
};

struct ConditionalBranch {
    DFGNode* condition;
    BranchDelta delta;
};

// One constant case-item value: its root in the case's shared context and the value the constant
// evaluator gave it, at the item's own self-determined type (converted to the context later).
// A casez pattern with wildcard bits is an unsigned literal of its own width: `wildcard` holds
// its `?`/`z` bits (value is 0 there); nullopt for every other item.
struct CaseItemValue {
    size_t root;
    BitVectorValue value;
    std::optional<BitVectorValue> wildcard;
    int fillFrom = 0;  // > 0: bits [fillFrom, context width) are wildcards too (unsized `'b?...`)
};

struct CaseBranch {
    std::vector<DFGMuxKey> keys;  // disjoint across and within branches (first match resolved)
    BranchDelta delta;
    std::vector<CaseItemValue> items;  // variable selector: converted to keys later
};

// The value of a case target when no key matches the selector.
enum class CaseNoMatch {
    None,         // the keys cover every selector value (no MUX default)
    DefaultItem,  // the `default` item's state
    X,            // unique case without a `default` item
    Retained,     // plain / priority case without a `default` item
};

// The arms of a case MUX besides the branches': X (unique overlap / multi-hot) and the
// `default` item or the retained value (unique/unique0 case (1'b1) with no bit set).
struct CaseMuxPlan {
    std::vector<DFGMuxKey> xKeys;
    std::vector<DFGMuxKey> defaultItemKeys;
    std::vector<DFGMuxKey> retainedKeys;  // unique0 case (1'b1) with no bit set and no `default`
    CaseNoMatch noMatch = CaseNoMatch::Retained;
};

enum class CaseExpressionKind {
    Constant,
    Variable,
};

// Branch baseline: value state only (the runs, with their current values). The shared DFG is not
// touched while a block elaborates, so snapshot/restore are plain map copies. Ownership and
// conflict tracking (full_origin, committed slices, block_written) is not part of it: it is
// the union over all arms.
struct DriverSnapshot {
    PartialDriverMap partialDrivers;
    WrittenRanges written;  // the arm written ranges when the snapshot was taken
};

DFGNode* lookupNamedNodeInModule(const ResolutionContext& ctx,
                                        const std::string& name) {
    if (auto leaf = findModuleNamedLeaf(*ctx.thisModule, name)) return leaf->node;
    if (auto* debugLeaf = findModuleDebugLeafNode(*ctx.thisModule, name)) return debugLeaf;
    for (const auto& parameter : ctx.thisModule->parameters) {
        if (parameter.name == name) return parameter.dfg_node;
    }
    for (const auto& parameter : ctx.thisModule->localparams) {
        if (parameter.name == name) return parameter.dfg_node;
    }
    return nullptr;
}

static DFGNode* lookupDrivenNodeInModule(const ResolutionContext& ctx,
                                         const std::string& name) {
    if (auto leaf = findModuleDrivenLeaf(*ctx.thisModule, name)) return leaf->node;
    for (const auto& flop : ctx.thisModule->flops) {
        for (const auto& leaf : flopDLeafRefs(flop)) {
            if (leaf.leaf_name == name) return leaf.node;
        }
    }
    return nullptr;
}

static PartialDriverMap snapshotRuns(const ResolutionContext& ctx) {
    PartialDriverMap runs;
    for (const auto& [key, state] : ctx.write_env->targets) {
        if (!state.runs.slices.empty()) runs.emplace(key, state.runs);
    }
    return runs;
}

static DriverSnapshot snapshotDrivers(const ResolutionContext& ctx) {
    return {snapshotRuns(ctx), ctx.write_env->arm_written};
}

// By name from the current scope: hierarchy connections name their targets as written.
DFGNode* lookupTargetNode(ResolutionContext& ctx, const std::string& name) {
    if (auto localIt = ctx.local_nodes.find(name); localIt != ctx.local_nodes.end()) {
        return localIt->second;
    }
    return lookupDrivenNodeInModule(ctx, name);
}

// Drives a write target's node. A subroutine local has none: it is never committed.
static void connectTarget(ResolutionContext& ctx, const TargetKey& key, DFGNode* driver) {
    if (isLocalKey(ctx, key)) {
        throw CompilerError("[BUG] subroutine local '" + targetLabel(ctx, key) +
                            "' has no node to drive");
    }
    DFGNode* node = targetNode(ctx, key);
    if (!node) {
        throw CompilerError("Cannot assign to undeclared: " + targetLabel(ctx, key));
    }
    ctx.graph.connectDriver(node, driver);
}

// A flop next-state target ("x.d") written inside a sequential procedural block.
// Each such block computes next-state only from its own writes over the q
// baseline; other blocks' committed drivers on the shared .d node are not
// part of its view (see combineSequentialFlopWrites).
static bool isSequentialFlopWrite(const ResolutionContext& ctx, const TargetKey& key) {
    return ctx.is_sequential && ctx.in_procedural_block && isFlopDKey(key);
}

static DFGNode* materializeTarget(ResolutionContext& ctx,
                                  const TargetKey& key,
                                  PartialTargetState& state,
                                  const std::optional<SourceLoc>& loc);

// Current value of a target as seen at this point: the runs written so far (uncovered bits
// held). nullptr when the target has none.
static DFGNode* envDriver(ResolutionContext& ctx, const TargetKey& key) {
    if (auto* state = findWriteState(ctx, key); state && !state->runs.slices.empty()) {
        return materializeTarget(ctx, key, state->runs, std::nullopt);
    }
    return nullptr;
}

static void sortSlices(PartialTargetState& state);
static DFGNode* buildRelativeSliceExpr(ResolutionContext& ctx,
                                       const PartialSliceDriver& slice,
                                       int64_t subLow,
                                       int64_t subHigh,
                                       const std::optional<SourceLoc>& loc);
static DFGNode* lookupSequentialQNode(ResolutionContext& ctx, const TargetKey& key);
static bool blockWriteBits(const ResolutionContext& ctx, const TargetKey& key, std::vector<bool>& out);
static std::string qLeafNameForError(const ResolutionContext& ctx, const TargetKey& key);

// Targets in label order (deterministic node creation), each with its label.
static std::vector<std::pair<std::string, TargetKey>> sortedTargets(
        const ResolutionContext& ctx, std::vector<TargetKey> keys) {
    std::vector<std::pair<std::string, TargetKey>> out;
    out.reserve(keys.size());
    for (auto& key : keys) out.emplace_back(targetLabel(ctx, key), std::move(key));
    std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) {
        return a.first != b.first ? a.first < b.first : a.second < b.second;
    });
    return out;
}

// Commit the block's targets to the shared DFG once, at block end: every target with a run
// stamped by this block gets one driver (the materialized runs). A target that this block wrote
// as a whole needs no state afterwards (full_origin carries the conflict check), which keeps the
// per-module run state small.
static void commitBlockDrivers(ResolutionContext& ctx) {
    ctx.in_procedural_block = false;
    std::vector<TargetKey> keys;
    for (const auto& [key, state] : ctx.write_env->targets) {
        if (isLocalKey(ctx, key)) continue;  // a block-local dies with the block: no node
        for (const auto& run : state.runs.slices) {
            if (run.origin && *run.origin == ctx.current_write_origin) {
                keys.push_back(key);
                break;
            }
        }
    }
    for (const auto& [name, key] : sortedTargets(ctx, std::move(keys))) {
        if (isFlopDKey(key)) {
            throw CompilerError("[BUG] flop next-state target '" + name +
                                "' reached the block commit without being combined");
        }
        auto& ws = ctx.write_env->targets.at(key);
        auto& state = ws.runs;
        DFGNode* driver = materializeTarget(ctx, key, state, state.slices.front().loc);
        if (driver) connectTarget(ctx, key, driver);
        const bool singleFullRun = state.slices.size() == 1 && state.slices.front().low == 0 &&
                                   state.slices.front().high == state.type.value().packedElementWidth() - 1;
        if (singleFullRun && ws.full_origin == ctx.current_write_origin) {
            state.slices.clear();
        }
    }
}

// At the end of a sequential block, fold the bits this block actually wrote into the flop's
// per-origin written-slice list, then drive the flop's next state: every block's written slices,
// q.q (a hold, made when materializing) for the rest. The block's run state is dropped, so the
// next block starts again from the q baseline.
static void combineSequentialFlopWrites(ResolutionContext& ctx) {
    std::vector<TargetKey> keys;
    for (const auto& [key, ws] : ctx.write_env->targets) {
        if (!isFlopDKey(key) || ws.runs.slices.empty() || ws.block_written.empty()) continue;
        keys.push_back(key);
    }
    for (const auto& [name, key] : sortedTargets(ctx, std::move(keys))) {
        auto& ws = ctx.write_env->targets.at(key);
        PartialTargetState state = ws.runs;

        auto written = ws.block_written;
        ws.block_written.clear();
        if (ctx.triggers.size() == 2 && ctx.domain_facts) {
            auto& facts = ctx.domain_facts->getOrCreate(ctx.occurrence);
            const auto leaf = ctx.symbols->qualifiedLeafName(ctx.symbols->withRole(key, TargetRole::Value));
            auto& assignments = facts.async_flop_assignments[leaf];
            for (const auto& range : written) {
                assignments.push_back({range.low, range.high, range.loc});
            }
        }
        std::sort(written.begin(), written.end(),
                  [](const auto& a, const auto& b) { return a.low < b.low; });
        std::vector<WrittenRange> merged;
        for (const auto& range : written) {
            if (!merged.empty() && range.low - 1 <= merged.back().high) {
                merged.back().high = std::max(merged.back().high, range.high);
            } else {
                merged.push_back(range);
            }
        }

        for (const auto& slice : state.slices) {
            for (const auto& range : merged) {
                int64_t lo = std::max(slice.low, range.low);
                int64_t hi = std::min(slice.high, range.high);
                if (lo > hi) continue;
                ws.committed_slices.push_back({lo, hi, buildRelativeSliceExpr(ctx, slice, lo, hi, range.loc),
                                               ctx.current_write_origin, range.loc});
            }
        }

        PartialTargetState out;
        out.type = state.type;
        out.slices = ws.committed_slices;
        DFGNode* driver = materializeTarget(ctx, key, out, merged.front().loc);
        if (!driver) throw CompilerError("[BUG] sequential target '" + name + "' has no written bits", merged.front().loc);
        connectTarget(ctx, key, driver);
        ws.runs.slices.clear();
    }
    // Whole-only writes record {0, INT64_MAX}; drop them so no block state outlives the block.
    for (auto& [key, ws] : ctx.write_env->targets) ws.block_written.clear();
}

static void sortSlices(PartialTargetState& state) {
    std::sort(state.slices.begin(), state.slices.end(),
              [](const PartialSliceDriver& a, const PartialSliceDriver& b) {
                  if (a.high != b.high) return a.high > b.high;
                  return a.low > b.low;
              });
}

static std::string formatMissingPackedRanges(const std::vector<std::pair<int64_t, int64_t>>& ranges) {
    std::vector<std::string> parts;
    parts.reserve(ranges.size());
    for (const auto& [low, high] : ranges) {
        if (low == high) {
            parts.push_back(std::format("[{}]", low));
        } else {
            parts.push_back(std::format("[{}:{}]", high, low));
        }
    }

    std::string result;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i != 0) result += ", ";
        result += parts[i];
    }
    return result;
}

static void validatePartialTargetFullyDriven(const std::string& targetName,
                                             const PartialTargetState& state) {
    if (!state.type || state.type->packedElementWidth() <= 0) return;
    const int width = state.type->packedElementWidth();

    std::vector<bool> driven(static_cast<size_t>(width), false);
    std::optional<SourceLoc> firstLoc;
    for (const auto& slice : state.slices) {
        if (!firstLoc && slice.loc) firstLoc = slice.loc;
        if (slice.low < 0 || slice.high < slice.low || slice.high >= width) {
            throw CompilerError(
                std::format("Partial write for packed target '{}' has invalid range [{}:{}] for width {}",
                            targetName, slice.high, slice.low, width),
                slice.loc);
        }
        for (int64_t bit = slice.low; bit <= slice.high; ++bit) {
            driven[static_cast<size_t>(bit)] = true;
        }
    }

    std::vector<std::pair<int64_t, int64_t>> missing;
    int64_t bit = width - 1;
    while (bit >= 0) {
        if (driven[static_cast<size_t>(bit)]) {
            --bit;
            continue;
        }
        int64_t high = bit;
        while (bit >= 0 && !driven[static_cast<size_t>(bit)]) --bit;
        missing.push_back({bit + 1, high});
    }

    if (!missing.empty()) {
        throw CompilerError(
            std::format("Undriven bits for packed target '{}': {}",
                        targetName, formatMissingPackedRanges(missing)),
            firstLoc);
    }
}

// Every target's live run state must cover all its bits (a partially written target that no
// block completes is a hole). Subroutine locals die with their call and are not checked here.
static void validatePartialTargetsFullyDriven(const ResolutionContext& ctx) {
    std::vector<TargetKey> keys;
    for (const auto& [key, state] : ctx.write_env->targets) {
        if (!state.runs.slices.empty() && !isLocalKey(ctx, key)) keys.push_back(key);
    }
    for (const auto& [name, key] : sortedTargets(ctx, std::move(keys))) {
        validatePartialTargetFullyDriven(name, ctx.write_env->targets.at(key).runs);
    }
}

static bool partialStatesEqual(const PartialTargetState& lhs, const PartialTargetState& rhs) {
    auto sameLoc = [](const std::optional<SourceLoc>& a, const std::optional<SourceLoc>& b) {
        if (a.has_value() != b.has_value()) return false;
        if (!a) return true;
        return a->str() == b->str();
    };
    const auto widthOf = [](const std::optional<Type>& type) { return type ? type->packedElementWidth() : 0; };
    if (widthOf(lhs.type) != widthOf(rhs.type) ||
        (lhs.type && isSigned(*lhs.type)) != (rhs.type && isSigned(*rhs.type))) return false;
    if (lhs.slices.size() != rhs.slices.size()) return false;
    for (size_t i = 0; i < lhs.slices.size(); ++i) {
        if (lhs.slices[i].low != rhs.slices[i].low || lhs.slices[i].high != rhs.slices[i].high ||
                lhs.slices[i].expr != rhs.slices[i].expr ||
                lhs.slices[i].active_gap != rhs.slices[i].active_gap ||
                lhs.slices[i].returned_gap != rhs.slices[i].returned_gap ||
                lhs.slices[i].origin != rhs.slices[i].origin ||
                !sameLoc(lhs.slices[i].loc, rhs.slices[i].loc)) {
            return false;
        }
    }
    return true;
}

static DFGNode* buildRelativeSliceExpr(ResolutionContext& ctx,
                                       const PartialSliceDriver& slice,
                                       int64_t subLow,
                                       int64_t subHigh,
                                       const std::optional<SourceLoc>& loc) {
    if (subLow == slice.low && subHigh == slice.high) return slice.expr;

    auto* relHigh = ctx.graph.constant(subHigh - slice.low);
    auto* relLow = ctx.graph.constant(subLow - slice.low);
    if (loc) {
        relHigh->loc = *loc;
        relLow->loc = *loc;
    }
    auto* idx = ctx.graph.slice(slice.expr, relHigh, relLow);
    idx->value_width = static_cast<int>(subHigh - subLow + 1);
    if (loc) idx->loc = *loc;
    return idx;
}

// The driver of a target's runs: the bare expression of a single full-width run, else one CONCAT,
// MSB first. Bits no run covers are held: q for a sequential flop write; for a module target the
// target's own node (the real driver of bits another block writes; an incomplete target at
// block/module end is an error); for a subroutine local an X placeholder that no read may observe
// (unassignedBits makes a read of such bits an error). nullptr when there are no runs.
static DFGNode* materializeTarget(ResolutionContext& ctx,
                                  const TargetKey& key,
                                  PartialTargetState& state,
                                  const std::optional<SourceLoc>& loc) {
    sortSlices(state);
    if (state.slices.empty()) return nullptr;
    const int width = state.type.value().packedElementWidth();
    if (state.slices.size() == 1 && state.slices.front().low == 0 &&
            state.slices.front().high == width - 1) {
        return state.slices.front().expr;
    }

    DFGNode* holdNode = nullptr;
    if (isSequentialFlopWrite(ctx, key)) {
        holdNode = lookupSequentialQNode(ctx, key);
        if (!holdNode) {
            throw CompilerError("Could not find .q signal: " + qLeafNameForError(ctx, key), loc);
        }
    } else {
        holdNode = targetNode(ctx, key);
    }

    // Bits of a combinational target this block assigns itself (written later, or by a path not
    // yet merged) are not held by the node: a read of them is an error, and holding them on the
    // node would loop the driver back onto itself.
    std::vector<bool> mine(static_cast<size_t>(std::max(width, 0)), false);
    const bool anyMine = holdNode && !isSequentialFlopWrite(ctx, key) && blockWriteBits(ctx, key, mine);

    auto makeHoldPiece = [&](int64_t low, int64_t high, bool placeholder) -> DFGNode* {
        DFGNode* held = nullptr;
        if (holdNode && !placeholder) {
            held = ctx.graph.slice(holdNode, ctx.graph.constant(high), ctx.graph.constant(low));
        } else {
            held = ctx.graph.x(static_cast<int>(high - low + 1));
        }
        held->value_width = static_cast<int>(high - low + 1);
        if (loc) held->loc = *loc;
        return held;
    };
    auto makeHold = [&](int64_t low, int64_t high) -> DFGNode* {
        if (!anyMine) return makeHoldPiece(low, high, false);
        std::vector<DFGNode*> pieces;  // MSB first
        int64_t top = high;
        while (top >= low) {
            const bool isMine = mine[static_cast<size_t>(top)];
            int64_t bottom = top;
            while (bottom - 1 >= low && mine[static_cast<size_t>(bottom - 1)] == isMine) --bottom;
            pieces.push_back(makeHoldPiece(bottom, top, isMine));
            top = bottom - 1;
        }
        if (pieces.size() == 1) return pieces.front();
        auto* concat = ctx.graph.concat(pieces);
        concat->value_width = static_cast<int>(high - low + 1);
        if (loc) concat->loc = *loc;
        return concat;
    };

    std::vector<DFGNode*> parts;
    parts.reserve(state.slices.size() * 2 + 1);
    int64_t nextHigh = width - 1;
    for (const auto& slice : state.slices) {
        if (slice.high < 0 || slice.low > nextHigh) continue;
        if (slice.high < nextHigh) {
            parts.push_back(makeHold(slice.high + 1, nextHigh));
        }
        parts.push_back(slice.expr);
        nextHigh = slice.low - 1;
    }
    if (nextHigh >= 0) {
        parts.push_back(makeHold(0, nextHigh));
    }
    auto* driver = ctx.graph.concat(parts);
    driver->value_width = width;
    if (loc) driver->loc = *loc;
    return driver;
}

static void restoreDrivers(ResolutionContext& ctx, const DriverSnapshot& snapshot) {
    // The runs return to the baseline's; every target the arm created runs for loses them.
    for (auto& [key, state] : ctx.write_env->targets) {
        auto it = snapshot.partialDrivers.find(key);
        if (it == snapshot.partialDrivers.end()) {
            state.runs.slices.clear();
            state.runs.current = nullptr;
        } else {
            state.runs = it->second;
        }
    }
    // A restored state starts a fresh arm: arm_written holds only what that arm assigns.
    ctx.write_env->arm_written.clear();
}

// After a branch merge: the enclosing arm has assigned what it had before the branch plus
// everything any arm of the branch assigned.
static void addWritten(WrittenRanges& into, const WrittenRanges& from) {
    for (const auto& [name, ranges] : from) {
        auto& dst = into[name];
        for (const auto& range : ranges) {
            if (dst.empty() || dst.back() != range) dst.push_back(range);
        }
    }
}

// True when `scope` is the current scope or one of its enclosing scopes.
static bool scopeIsVisible(const ResolutionContext& ctx, ScopeId scope) {
    for (ScopeId s = ctx.current_scope; s != InvalidScope; s = ctx.symbols->scope(s).parent) {
        if (s == scope) return true;
    }
    return false;
}

static PartialDriverMap modifiedPartialDriversSince(const ResolutionContext& ctx,
                                                    const DriverSnapshot& baseline) {
    PartialDriverMap modified;
    for (const auto& [key, ws] : ctx.write_env->targets) {
        if (ws.runs.slices.empty()) continue;
        // A local whose scope has already closed (declared in a nested block) can no longer be
        // named, so it is not merged.
        if (isLocalKey(ctx, key) && !scopeIsVisible(ctx, ctx.symbols->symbol(key.sym).scope)) continue;
        auto it = baseline.partialDrivers.find(key);
        if (it == baseline.partialDrivers.end() || !partialStatesEqual(it->second, ws.runs)) {
            modified[key] = ws.runs;
        }
    }
    return modified;
}

// The .q leaf name of the flop a ".d" write target belongs to. A target that is not a flop
// next-state leaf has no .q leaf: throws.
static std::string qLeafName(const ResolutionContext& ctx, const TargetKey& key) {
    if (!isFlopDKey(key)) {
        throw CompilerError("Sequential retention requested for '" + targetLabel(ctx, key) +
                            "', which is not a flop next-state target");
    }
    return ctx.symbols->leafName(ctx.symbols->withRole(key, TargetRole::FlopQ));
}

// qLeafName for error messages: never throws.
static std::string qLeafNameForError(const ResolutionContext& ctx, const TargetKey& key) {
    if (!isFlopDKey(key)) return "<" + targetLabel(ctx, key) + ": not a flop target>";
    return ctx.symbols->leafName(ctx.symbols->withRole(key, TargetRole::FlopQ));
}

// Resolve the .q node that serves as the retained value of a sequential target.
static DFGNode* lookupSequentialQNode(ResolutionContext& ctx, const TargetKey& key) {
    qLeafName(ctx, key);  // throws unless a flop next-state target
    return targetNode(ctx, ctx.symbols->withRole(key, TargetRole::FlopQ));
}

// The value of the bits no run covers when a branch merges: the baseline's runs hold the bits
// they cover (the caller reads them from the baseline state); bits neither covers are the flop's
// q for a sequential target, else undriven (nullptr).
static DFGNode* getRetainedDriver(ResolutionContext& ctx,
                                  const TargetKey& key,
                                  const DriverSnapshot& baseline,
                                  const std::optional<SourceLoc>& loc) {
    // A local's baseline value is in the baseline's runs; only a sequential flop has a base value.
    if (!ctx.is_sequential || isLocalKey(ctx, key)) return nullptr;

    DFGNode* qNode = lookupSequentialQNode(ctx, key);
    if (!qNode) {
        throw CompilerError("Could not find .q signal: " + qLeafNameForError(ctx, key), loc);
    }
    return qNode;
}

static const Type& lookupTargetTypeOrThrow(const TargetKey& key,
                                           ResolutionContext& ctx,
                                           const std::optional<SourceLoc>& loc) {
    if (const auto* type = lookupKeyType(ctx, key)) return *type;
    throw CompilerError("Could not find declared type for target '" + targetLabel(ctx, key) + "'", loc);
}

// Type of a partial-merge target, taken from partial state that a write
// already created (baseline, an arm, or the fallback). A merged target with run state always
// has such state.
static const Type& partialMergeTargetType(
        const ResolutionContext& ctx,
        const TargetKey& targetName,
        const std::vector<const BranchDelta*>& deltas,
        const std::optional<PartialDriverMap>& fallbackPartialBranch,
        const DriverSnapshot& baseline,
        const std::optional<SourceLoc>& loc) {
    if (auto it = baseline.partialDrivers.find(targetName); it != baseline.partialDrivers.end()) {
        return it->second.type.value();
    }
    for (const auto* delta : deltas) {
        if (auto it = delta->partials.find(targetName); it != delta->partials.end()) {
            return it->second.type.value();
        }
    }
    if (fallbackPartialBranch) {
        if (auto it = fallbackPartialBranch->find(targetName); it != fallbackPartialBranch->end()) {
            return it->second.type.value();
        }
    }
    throw CompilerError("No partial state carrying a type for target '" + targetLabel(ctx, targetName) + "'", loc);
}

// An overlay state of a branch arm: the runs the arm's own state differs by. nullopt = the arm
// leaves the target as the baseline (the baseline runs, else the base value).
static std::optional<PartialTargetState> branchPartialStateValue(
        const TargetKey& targetName,
        const BranchDelta& delta) {
    if (auto it = delta.partials.find(targetName); it != delta.partials.end()) {
        return it->second;
    }
    return std::nullopt;
}

static std::optional<PartialTargetState> fallbackPartialStateValue(
        const TargetKey& targetName,
        const std::optional<PartialDriverMap>& fallbackPartialBranch) {
    if (fallbackPartialBranch) {
        if (auto it = fallbackPartialBranch->find(targetName); it != fallbackPartialBranch->end()) {
            return it->second;
        }
    }
    return std::nullopt;
}

// Bits [low, high] of a whole-target value `base`: the value itself over the full width.
static DFGNode* baseValueSlice(ResolutionContext& ctx, DFGNode* base, int64_t width,
                               int64_t low, int64_t high, const std::optional<SourceLoc>& loc) {
    if (low == 0 && high == width - 1) return base;
    auto* held = ctx.graph.slice(base, ctx.graph.constant(high), ctx.graph.constant(low));
    held->value_width = static_cast<int>(high - low + 1);
    if (loc) held->loc = *loc;
    return held;
}

// Appends, MSB first, the pieces that give target bits [low, high] from sources[si..] in
// priority order, then from `base`. False (with the first uncovered range in `undriven`)
// when some bit has no source.
static bool collectRangeParts(ResolutionContext& ctx,
                              const std::vector<const PartialTargetState*>& sources,
                              size_t si,
                              DFGNode* base,
                              int64_t width,
                              int64_t low,
                              int64_t high,
                              const std::optional<SourceLoc>& loc,
                              std::vector<DFGNode*>& parts,
                              std::pair<int64_t, int64_t>& undriven,
                              bool allowUnknown) {
    if (si == sources.size()) {
        if (!base) {
            if (allowUnknown) {
                parts.push_back(ctx.graph.x(static_cast<int>(high - low + 1)));
                return true;
            }
            undriven = {high, low};
            return false;
        }
        parts.push_back(baseValueSlice(ctx, base, width, low, high, loc));
        return true;
    }
    const PartialTargetState* source = sources[si];
    if (!source) return collectRangeParts(ctx, sources, si + 1, base, width, low, high, loc,
                                         parts, undriven, allowUnknown);
    int64_t pos = high;
    while (pos >= low) {
        const PartialSliceDriver* run = nullptr;
        int64_t gapLow = low;
        for (const auto& candidate : source->slices) {
            if (candidate.low <= pos && pos <= candidate.high) {
                run = &candidate;
                break;
            }
            if (candidate.high < pos) gapLow = std::max(gapLow, candidate.high + 1);
        }
        if (run) {
            const int64_t pieceLow = std::max(run->low, low);
            parts.push_back(buildRelativeSliceExpr(ctx, *run, pieceLow, pos, loc));
            pos = pieceLow - 1;
        } else {
            if (!collectRangeParts(ctx, sources, si + 1, base, width, gapLow, pos, loc,
                                   parts, undriven, allowUnknown)) {
                return false;
            }
            pos = gapLow - 1;
        }
    }
    return true;
}

// The value of target bits [low, high]: `state`'s runs first, `retained`'s runs where it has
// none, `base` (the whole-target value) elsewhere. nullptr when some bit has no source;
// `undriven` then holds the first such range.
static DFGNode* fillRange(ResolutionContext& ctx,
                          const PartialTargetState* state,
                          const PartialTargetState* retained,
                          DFGNode* base,
                          int64_t width,
                          int64_t low,
                          int64_t high,
                          const std::optional<SourceLoc>& loc,
                          std::pair<int64_t, int64_t>& undriven,
                          bool allowUnknown = false) {
    std::vector<DFGNode*> parts;
    if (!collectRangeParts(ctx, {state, retained}, 0, base, width, low, high, loc,
                           parts, undriven, allowUnknown)) {
        return nullptr;
    }
    if (parts.size() == 1) return parts.front();
    auto* concat = ctx.graph.concat(parts);
    concat->value_width = static_cast<int>(high - low + 1);
    if (loc) concat->loc = *loc;
    return concat;
}

// Adds the parts of `retained`'s runs that `merged` does not cover, so a merged overlay replaces
// the whole state without dropping the baseline.
static void addRetainedOutside(ResolutionContext& ctx,
                               PartialTargetState& merged,
                               const PartialTargetState* retained,
                               const std::optional<SourceLoc>& loc) {
    if (!retained) return;
    std::vector<PartialSliceDriver> overlay = merged.slices;
    std::sort(overlay.begin(), overlay.end(),
              [](const auto& a, const auto& b) { return a.low < b.low; });
    for (const auto& kept : retained->slices) {
        int64_t next = kept.low;
        for (const auto& over : overlay) {
            if (over.high < next || over.low > kept.high) continue;
            if (over.low > next) {
                merged.slices.push_back({next, over.low - 1, buildRelativeSliceExpr(ctx, kept, next, over.low - 1, loc),
                                         kept.origin, kept.loc, kept.active_gap, kept.returned_gap});
            }
            next = over.high + 1;
        }
        if (next <= kept.high) {
            merged.slices.push_back({next, kept.high, buildRelativeSliceExpr(ctx, kept, next, kept.high, loc),
                                     kept.origin, kept.loc, kept.active_gap, kept.returned_gap});
        }
    }
    sortSlices(merged);
}

// The X state of a partial case target (unique no-match, or an overlapping casez/unique key):
// X over the bits some arm of this case assigns (`written`: the ranges the arms wrote, not their
// run state, which also holds baseline bits). Bits no arm writes are not part of it (they keep the
// value earlier statements gave them).
static std::optional<PartialTargetState> buildXPartialState(
        ResolutionContext& ctx,
        const Type& targetType,
        std::vector<std::pair<int64_t, int64_t>> written,
        const std::optional<SourceLoc>& loc) {
    if (written.empty()) return std::nullopt;
    std::sort(written.begin(), written.end());
    std::vector<std::pair<int64_t, int64_t>> merged;
    for (const auto& [lo, hi] : written) {
        if (!merged.empty() && lo <= merged.back().second + 1) {
            merged.back().second = std::max(merged.back().second, hi);
        } else {
            merged.emplace_back(lo, hi);
        }
    }
    PartialTargetState state{targetType, {}};
    for (const auto& [lo, hi] : merged) {
        const bool whole = lo == 0 && hi == targetType.packedElementWidth() - 1;
        auto* x = ctx.graph.x(whole ? targetType.packedElementWidth() : static_cast<int>(hi - lo + 1));
        if (loc) x->loc = *loc;
        state.slices.push_back({lo, hi, x, std::nullopt, std::nullopt});
    }
    sortSlices(state);
    return state;
}

// The elementary intervals of a target's bits, between every run boundary of `states` and
// `retained`, that some run covers; highest first.
static std::vector<std::pair<int64_t, int64_t>> computeRunIntervals(
        const std::vector<const PartialTargetState*>& states, bool includeHoles = false) {
    std::set<int64_t> cuts;
    for (const auto* state : states) {
        if (!state) continue;
        for (const auto& slice : state->slices) {
            cuts.insert(slice.low);
            cuts.insert(slice.high + 1);
        }
    }
    std::vector<std::pair<int64_t, int64_t>> intervals;
    if (cuts.empty()) return intervals;
    std::vector<int64_t> sorted(cuts.begin(), cuts.end());
    for (size_t i = 0; i + 1 < sorted.size(); ++i) {
        const int64_t low = sorted[i];
        const int64_t high = sorted[i + 1] - 1;
        bool covered = false;
        for (const auto* state : states) {
            if (!state) continue;
            for (const auto& slice : state->slices) {
                if (slice.low <= low && high <= slice.high) covered = true;
            }
        }
        if (covered || includeHoles) intervals.push_back({low, high});
    }
    std::sort(intervals.begin(), intervals.end(),
              [](const auto& a, const auto& b) { return a.second > b.second; });
    return intervals;
}

// Branch deltas store the full run state of changed targets. An absent target keeps its baseline.
static DFGNode* branchReturnFlag(const ResolutionContext& ctx, const DriverSnapshot& baseline,
                                const PartialDriverMap* branch) {
    if (!ctx.returned_key) return nullptr;
    if (branch) {
        auto flag = branch->find(*ctx.returned_key);
        if (flag != branch->end()) return flag->second.slices.front().expr;
    }
    return baseline.partialDrivers.at(*ctx.returned_key).slices.front().expr;
}

struct AssignmentArm {
    const PartialTargetState* state;
    DFGNode* return_flag;
};

// Check coverage independently of data: an X filler still has an unwritten bit. Both
// channels carry the same coverage when all paths are in the same class, so an
// unconditional return can move the active paths to the returned class.
template <typename MissingError>
static void mergeAssignmentGaps(ResolutionContext& ctx, PartialSliceDriver& slice,
                                const std::vector<AssignmentArm>& arms,
                                const PartialTargetState* retained, MissingError&& missingError) {
    auto covers = [&](const PartialSliceDriver& run) {
        return run.low <= slice.low && slice.high <= run.high;
    };
    auto findRun = [&](const PartialTargetState* state) -> const PartialSliceDriver* {
        if (!state) return nullptr;
        auto it = std::ranges::find_if(state->slices, covers);
        return it == state->slices.end() ? nullptr : &*it;
    };
    bool hasActive = false;
    bool hasReturned = false;
    std::shared_ptr<const CompilerError> missing;
    for (const auto& arm : arms) {
        const auto* run = findRun(arm.state);
        if (!run) run = findRun(retained);
        if (!run && !missing) missing = std::make_shared<CompilerError>(missingError());
        if (arm.return_flag != ctx.returned) {
            hasActive = true;
            if (!slice.active_gap) slice.active_gap = run ? run->active_gap : missing;
        }
        if (arm.return_flag != ctx.not_returned) {
            hasReturned = true;
            if (!slice.returned_gap) slice.returned_gap = run ? run->returned_gap : missing;
        }
    }
    if (!hasActive) slice.active_gap = slice.returned_gap;
    if (!hasReturned) slice.returned_gap = slice.active_gap;
}

static std::optional<PartialTargetState> buildMergedPartialDriver(
        ResolutionContext& ctx,
        const TargetKey& targetName,
        const std::vector<ConditionalBranch>& branches,
        const std::optional<PartialDriverMap>& fallbackPartialBranch,
        const DriverSnapshot& baseline,
        const std::optional<SourceLoc>& loc,
        bool mergingReturn, bool continuation) {
    std::vector<const BranchDelta*> deltas;
    deltas.reserve(branches.size());
    for (const auto& branch : branches) deltas.push_back(&branch.delta);
    const Type& targetType =
        partialMergeTargetType(ctx, targetName, deltas, fallbackPartialBranch, baseline, loc);
    const PartialTargetState* retained = nullptr;
    if (auto it = baseline.partialDrivers.find(targetName); it != baseline.partialDrivers.end()) {
        retained = &it->second;
    }
    DFGNode* base = getRetainedDriver(ctx, targetName, baseline, loc);
    const auto defaultState =
        fallbackPartialStateValue(targetName, fallbackPartialBranch);
    std::vector<std::optional<PartialTargetState>> armStates;
    armStates.reserve(branches.size());
    for (const auto& branch : branches) {
        armStates.push_back(branchPartialStateValue(targetName, branch.delta));
    }
    std::vector<AssignmentArm> assignmentArms;
    if (ctx.returned_key && isLocalKey(ctx, targetName) && targetName != *ctx.returned_key) {
        assignmentArms.push_back({defaultState ? &*defaultState : nullptr,
            branchReturnFlag(ctx, baseline, fallbackPartialBranch ? &*fallbackPartialBranch : nullptr)});
        for (size_t i = 0; i < branches.size(); ++i) {
            assignmentArms.push_back({armStates[i] ? &*armStates[i] : nullptr,
                continuation ? ctx.returned : branchReturnFlag(ctx, baseline, &branches[i].delta.partials)});
        }
    }

    // Per elementary interval some run covers: each arm's value (its run, else the baseline run,
    // else the base value) under that arm's condition; bits no state writes stay unwritten.
    std::vector<const PartialTargetState*> participants{retained};
    if (defaultState) participants.push_back(&*defaultState);
    for (const auto& arm : armStates) {
        if (arm) participants.push_back(&*arm);
    }
    PartialTargetState merged;
    merged.type = targetType;
    std::pair<int64_t, int64_t> undriven;
    auto valueOf = [&](const std::optional<PartialTargetState>& state, int64_t low, int64_t high) {
        return fillRange(ctx, state ? &*state : nullptr, retained, base, targetType.packedElementWidth(), low, high,
                         loc, undriven, mergingReturn && isLocalKey(ctx, targetName));
    };
    auto undrivenError = [&] {
        return CompilerError(
            "Target '" + targetLabel(ctx, targetName) + "' not assigned in all branches and has no default/fallback",
            loc);
    };
    for (const auto& [low, high] : computeRunIntervals(participants)) {
        DFGNode* result = valueOf(defaultState, low, high);
        for (size_t i = branches.size(); i-- > 0;) {
            DFGNode* selected = valueOf(armStates[i], low, high);
            if (!selected && !result) continue;
            if (!selected || !result) {
                throw undrivenError();
            }
            if (selected == result) continue;
            auto* mux = ctx.graph.mux(branches[i].condition, selected, result);
            mux->value_width = static_cast<int>(high - low + 1);
            mux->loc = loc;
            result = mux;
        }
        if (result) {
            merged.slices.push_back({low, high, result, std::nullopt, std::nullopt});
            if (!assignmentArms.empty()) {
                mergeAssignmentGaps(ctx, merged.slices.back(), assignmentArms, retained, undrivenError);
            }
        }
    }
    if (merged.slices.empty()) return std::nullopt;
    sortSlices(merged);
    return merged;
}

static std::vector<TargetKey> collectAssignedSignals(
        const std::vector<const BranchDelta*>& deltas,
        const std::optional<PartialDriverMap>& fallbackPartialBranch) {
    std::set<TargetKey> assignedSignals;
    for (const auto* delta : deltas) {
        for (const auto& [name, _] : delta->partials) assignedSignals.insert(name);
    }
    if (fallbackPartialBranch) {
        for (const auto& [name, _] : *fallbackPartialBranch) assignedSignals.insert(name);
    }
    return {assignedSignals.begin(), assignedSignals.end()};
}

static void requireRunWidth(const std::string& targetName, const PartialSliceDriver& run,
                            const std::optional<SourceLoc>& loc);

// Shared write-back for a merged run state: stamp the merged runs with this block's origin,
// record the state, and refresh its current value (and, outside a procedural block, the node).
static void publishTarget(ResolutionContext& ctx, const TargetKey& key,
                          PartialTargetState& state, const std::optional<SourceLoc>& loc);
static void applyMergedPartialTarget(ResolutionContext& ctx,
                                     const TargetKey& key,
                                     PartialTargetState merged,
                                     const std::optional<SourceLoc>& loc) {
    const std::string signalName = targetLabel(ctx, key);
    if (merged.slices.empty()) {
        throw CompilerError("[BUG] merged write state of '" + signalName + "' has no runs", loc);
    }
    const bool local = isLocalKey(ctx, key);
    for (auto& slice : merged.slices) {
        slice.origin = ctx.current_write_origin;
        slice.loc = loc;
        if (!local) requireRunWidth(signalName, slice, loc);
    }
    auto& state = (ctx.write_env->targets[key].runs = std::move(merged));
    publishTarget(ctx, key, state, loc);
}

// Shared branch-merge walk: for every target assigned in any arm or the
// fallback, combine the arm values with the shape-specific combiner
// (if-chain of muxes vs. case selector table) and write the result back.
// Every target, subroutine locals included, merges through its runs.
template <typename MergePartialFn>
static void forEachMergedTarget(ResolutionContext& ctx,
                                const std::vector<const BranchDelta*>& deltas,
                                const std::optional<PartialDriverMap>& fallbackPartialBranch,
                                const std::optional<SourceLoc>& loc,
                                MergePartialFn&& mergePartial) {
    // Targets merge in label order (deterministic node creation).
    for (const auto& [label, signalName] : sortedTargets(
             ctx, collectAssignedSignals(deltas, fallbackPartialBranch))) {
        if (auto merged = mergePartial(signalName)) {
            applyMergedPartialTarget(ctx, signalName, std::move(*merged), loc);
        }
    }
}

static void mergeIfBranches(ResolutionContext& ctx,
                            const std::vector<ConditionalBranch>& branches,
                            const std::optional<PartialDriverMap>& fallbackPartialBranch,
                            const DriverSnapshot& baseline,
                            const std::optional<SourceLoc>& loc,
                            bool continuation = false) {
    std::vector<const BranchDelta*> deltas;
    deltas.reserve(branches.size());
    for (const auto& branch : branches) deltas.push_back(&branch.delta);
    const bool mergingReturn = ctx.returned_key &&
        (continuation || (fallbackPartialBranch && fallbackPartialBranch->contains(*ctx.returned_key)) ||
         std::ranges::any_of(deltas, [&](const auto* delta) {
             return delta->partials.contains(*ctx.returned_key);
         }));

    forEachMergedTarget(
        ctx, deltas, fallbackPartialBranch, loc,
        [&](const TargetKey& signalName) {
            return buildMergedPartialDriver(
                ctx, signalName, branches, fallbackPartialBranch, baseline, loc, mergingReturn, continuation);
        });
}

// Elaborate a continuation with the call active, then retain the previous state on
// paths that have already returned. The return flag itself merges like a local.
template <typename Resolve>
static void resolveActiveContinuation(ResolutionContext& ctx, DFGNode* flag,
                                      const SourceLoc& loc, Resolve&& resolve) {
    const auto baseline = snapshotDrivers(ctx);
    restoreDrivers(ctx, baseline);
    for (auto& [key, state] : ctx.write_env->targets) {
        if (!isLocalKey(ctx, key) || !scopeIsVisible(ctx, ctx.symbols->symbol(key.sym).scope)) continue;
        for (auto& slice : state.runs.slices) slice.returned_gap = slice.active_gap;
    }
    writeWholeTarget(ctx, *ctx.returned_key, ctx.not_returned, loc);
    resolve();
    const bool alwaysReturns = readCurrent(ctx, *ctx.returned_key) == ctx.returned;
    auto modified = modifiedPartialDriversSince(ctx, baseline);
    auto written = ctx.write_env->arm_written;
    restoreDrivers(ctx, baseline);
    mergeIfBranches(ctx, {{flag, {}}}, std::move(modified),
                    baseline, loc, true);
    ctx.write_env->arm_written = baseline.written;
    addWritten(ctx.write_env->arm_written, written);
    if (alwaysReturns) writeWholeTarget(ctx, *ctx.returned_key, ctx.returned, loc);
}

template <typename ItemIterator, typename Resolve>
static void resolveStatementSequence(ItemIterator item, ItemIterator end,
                                     ResolutionContext& ctx, const Resolve& resolve) {
    for (; item != end; ++item) {
        if (ctx.returned_key) {
            auto* flag = readCurrent(ctx, *ctx.returned_key);
            if (flag == ctx.returned) return;
            if (flag != ctx.not_returned) {
                resolveActiveContinuation(ctx, flag, resolveSourceLoc(**item, ctx.sm), [&] {
                    resolveStatementSequence(item, end, ctx, resolve);
                });
                return;
            }
        }
        resolve(*item);
    }
}

// The declared index of internal position `idx` (0 = lowest) of a packed dimension.
static int64_t declaredIndex(const Dimension& dim, int64_t idx) {
    return dim.left >= dim.right ? dim.right + idx : dim.right - idx;
}

// Pieces naming bits [lo, hi] (relative to one element of dimension `level` of `dims`) as
// declared per-dimension selections: `[1][3:0]`, or `[0:1]` for whole elements.
static void formatPackedPieces(const std::vector<Dimension>& dims, size_t level, int64_t lo,
                               int64_t hi, const std::string& prefix,
                               std::vector<std::string>& out) {
    int64_t elem = 1;  // bits in one element of this dimension
    for (size_t k = level + 1; k < dims.size(); ++k) elem *= dims[k].size();
    const Dimension& dim = dims[level];
    const auto sel = [&](int64_t first, int64_t last) {  // internal element indices, first <= last
        if (first == last) return "[" + std::to_string(declaredIndex(dim, first)) + "]";
        return "[" + std::to_string(declaredIndex(dim, last)) + ":" +
               std::to_string(declaredIndex(dim, first)) + "]";
    };
    const int64_t firstIdx = lo / elem;
    const int64_t lastIdx = hi / elem;
    const bool headPartial = lo % elem != 0;
    const bool tailPartial = (hi + 1) % elem != 0;
    if (firstIdx == lastIdx) {
        if (!headPartial && !tailPartial) {
            out.push_back(prefix + sel(firstIdx, firstIdx));
        } else {
            formatPackedPieces(dims, level + 1, lo % elem, hi % elem,
                               prefix + sel(firstIdx, firstIdx), out);
        }
        return;
    }
    // Most significant bits first, like the 1-D ranges.
    int64_t first = firstIdx;
    int64_t last = lastIdx;
    if (headPartial) ++first;
    if (tailPartial) --last;
    if (tailPartial) {
        formatPackedPieces(dims, level + 1, 0, hi % elem, prefix + sel(lastIdx, lastIdx), out);
    }
    if (first <= last) out.push_back(prefix + sel(first, last));
    if (headPartial) {
        formatPackedPieces(dims, level + 1, lo % elem, elem - 1, prefix + sel(firstIdx, firstIdx), out);
    }
}

// Bits [high:low] (0-based from the LSB) of a value of `type`, in its declared numbering: a
// vector with one packed dimension prints bits [4:1] of `logic [8:1]` as [5:2]; a multi-dimensional
// packed value prints the declared selection per dimension (`[1][3:0]`, or `[0:1]` for whole
// elements, comma-separated when the bits straddle element boundaries).
static std::string formatBitRange(const Type& type, int64_t high, int64_t low) {
    if (type.packedRanges().size() == 1 && type.withoutUnpackedDimensions().outerRange().size() == type.packedElementWidth()) {
        const Dimension dim = type.withoutUnpackedDimensions().outerRange();
        high = declaredIndex(dim, high);
        low = declaredIndex(dim, low);
    } else if (type.packedRanges().size() > 1) {
        int64_t total = 1;
        for (const auto& dim : type.packedRanges()) total *= dim.size();
        if (total == type.packedElementWidth()) {
            std::vector<std::string> pieces;
            formatPackedPieces(type.packedRanges(), 0, low, high, "", pieces);
            std::string joined;
            for (const auto& piece : pieces) joined += (joined.empty() ? "" : ", ") + piece;
            return joined;
        }
    }
    return "[" + std::to_string(high) + ":" + std::to_string(low) + "]";
}

// One MUX per target over the case's arms: the X keys, the `default` item's keys and each
// branch's keys (all disjoint, first match already resolved). The no-match value is the MUX
// default; there is none when the keys cover every selector value. Each source state builds its
// data once, and arms with the same data node share one key list. Zero arms, or one data value
// and no default, build no MUX: the target takes that value.
static void mergeCaseBranches(ResolutionContext& ctx,
                              DFGNode* selectorNode,
                              const std::vector<CaseBranch>& branches,
                              const CaseMuxPlan& plan,
                              const std::optional<PartialDriverMap>& fallbackPartialBranch,
                              const std::optional<WrittenRanges>& fallbackWritten,
                              const DriverSnapshot& baseline,
                              const std::optional<SourceLoc>& loc) {
    std::vector<const BranchDelta*> deltas;
    deltas.reserve(branches.size());
    for (const auto& branch : branches) deltas.push_back(&branch.delta);
    const bool mergingReturn = ctx.returned_key &&
        ((fallbackPartialBranch && fallbackPartialBranch->contains(*ctx.returned_key)) ||
         std::ranges::any_of(deltas, [&](const auto* delta) {
             return delta->partials.contains(*ctx.returned_key);
         }));

    constexpr size_t kDefaultItemState = 0;
    constexpr size_t kXState = 1;
    constexpr size_t kRetainedState = 2;
    constexpr size_t kFirstBranchState = 3;
    const size_t stateCount = kFirstBranchState + branches.size();
    struct ArmSource {
        size_t state;
        const std::vector<DFGMuxKey>* keys;
    };
    std::vector<ArmSource> armSources;
    if (!plan.xKeys.empty()) armSources.push_back({kXState, &plan.xKeys});
    if (!plan.defaultItemKeys.empty()) {
        if (!fallbackPartialBranch) throw CompilerError("[BUG] case default-item keys without a default item", loc);
        armSources.push_back({kDefaultItemState, &plan.defaultItemKeys});
    }
    if (!plan.retainedKeys.empty()) armSources.push_back({kRetainedState, &plan.retainedKeys});
    for (size_t i = 0; i < branches.size(); ++i) {
        if (!branches[i].keys.empty()) armSources.push_back({kFirstBranchState + i, &branches[i].keys});
    }
    std::optional<size_t> defaultState;
    switch (plan.noMatch) {
        case CaseNoMatch::None: break;
        case CaseNoMatch::DefaultItem:
            if (!fallbackPartialBranch) throw CompilerError("[BUG] case no-match on a missing default item", loc);
            defaultState = kDefaultItemState;
            break;
        case CaseNoMatch::X: defaultState = kXState; break;
        case CaseNoMatch::Retained: defaultState = kRetainedState; break;
    }
    if (armSources.empty() && !defaultState) {
        throw CompilerError("[BUG] case MUX with no arms and no default", loc);
    }
    std::vector<bool> stateUsed(stateCount, false);
    for (const auto& source : armSources) stateUsed[source.state] = true;
    if (defaultState) stateUsed[*defaultState] = true;
    // The one state every selector value takes, when there is only one (M1).
    std::optional<size_t> onlyState;
    if (armSources.empty()) onlyState = defaultState;
    else if (!defaultState && armSources.size() == 1) onlyState = armSources.front().state;

    struct Built {
        DFGNode* node;
        bool isMux;
    };
    auto build = [&](const std::vector<DFGNode*>& stateData) -> Built {
        DFGNode* defaultData = defaultState ? stateData[*defaultState] : nullptr;
        std::vector<DFGMuxArm> arms;
        std::unordered_map<DFGNode*, size_t> armForData;
        for (const auto& source : armSources) {
            DFGNode* data = stateData[source.state];
            // An arm selecting the default's own node is the default (node identity only).
            if (data == defaultData) continue;
            auto [it, inserted] = armForData.try_emplace(data, arms.size());
            if (inserted) arms.push_back({{}, DFGOutput(data)});
            auto& keys = arms[it->second].keys;
            keys.insert(keys.end(), source.keys->begin(), source.keys->end());
        }
        if (arms.empty()) return {defaultData, false};
        if (!defaultData && arms.size() == 1) return {arms.front().data.node, false};
        std::optional<DFGOutput> muxDefault;
        if (defaultData) muxDefault = DFGOutput(defaultData);
        DFGNode* result = ctx.graph.mux(selectorNode, std::move(arms), muxDefault, "", loc);
        result->loc = loc;
        return {result, true};
    };

    // One MUX per target over the hull [low, high] of the runs of the participating states; each
    // state's arm data (its value over [low, high]: its runs, else the baseline run, else the
    // base value) is built once. A state with no runs of its own leaves the target as the baseline.
    auto mergePartial = [&](const TargetKey& signalName)
            -> std::optional<PartialTargetState> {
        const Type& targetType =
            partialMergeTargetType(ctx, signalName, deltas, fallbackPartialBranch, baseline, loc);
        const PartialTargetState* retained = nullptr;
        if (auto it = baseline.partialDrivers.find(signalName); it != baseline.partialDrivers.end()) {
            retained = &it->second;
        }
        DFGNode* base = getRetainedDriver(ctx, signalName, baseline, loc);
        std::vector<std::optional<PartialTargetState>> states(stateCount);
        if (stateUsed[kDefaultItemState]) {
            states[kDefaultItemState] = fallbackPartialStateValue(signalName, fallbackPartialBranch);
        }
        for (size_t i = 0; i < branches.size(); ++i) {
            if (!stateUsed[kFirstBranchState + i]) continue;
            states[kFirstBranchState + i] = branchPartialStateValue(signalName, branches[i].delta);
        }
        if (stateUsed[kXState] && (!ctx.returned_key || signalName != *ctx.returned_key)) {
            // Every branch and the `default` item, reachable or not: the bits this case writes.
            std::vector<std::pair<int64_t, int64_t>> writers;
            auto collect = [&](const WrittenRanges& written) {
                if (auto it = written.find(signalName); it != written.end()) {
                    writers.insert(writers.end(), it->second.begin(), it->second.end());
                }
            };
            for (const auto& branch : branches) collect(branch.delta.written);
            if (fallbackWritten) collect(*fallbackWritten);
            states[kXState] = buildXPartialState(ctx, targetType, std::move(writers), loc);
        }

        std::pair<int64_t, int64_t> undriven;
        auto undrivenError = [&](const std::pair<int64_t, int64_t>& range) {
            return CompilerError("case leaves bits " + formatBitRange(targetType, range.first, range.second) +
                                 " of '" + targetLabel(ctx, signalName) + "' undriven in some branch", loc);
        };
        if (onlyState && states[*onlyState]) {
            PartialTargetState merged = *states[*onlyState];
            merged.type = targetType;
            addRetainedOutside(ctx, merged, retained, loc);
            return merged;
        }

        int64_t low = std::numeric_limits<int64_t>::max();
        int64_t high = std::numeric_limits<int64_t>::min();
        for (size_t s = 0; s < stateCount; ++s) {
            if (!stateUsed[s] || !states[s]) continue;
            for (const auto& slice : states[s]->slices) {
                low = std::min(low, slice.low);
                high = std::max(high, slice.high);
            }
        }
        if (low > high) {
            // No participating state writes the target: it stays as the baseline, which must
            // drive it.
            if (!retained && !base && !(mergingReturn && isLocalKey(ctx, signalName))) {
                throw undrivenError({targetType.packedElementWidth() - 1, 0});
            }
            return std::nullopt;
        }

        std::vector<DFGNode*> stateData(stateCount, nullptr);
        // States with equal run lists (e.g. branches that leave the target alone) share one node.
        std::map<std::vector<std::tuple<int64_t, int64_t, DFGNode*>>, DFGNode*> dataBySlices;
        for (size_t s = 0; s < stateCount; ++s) {
            if (!stateUsed[s]) continue;
            std::vector<std::tuple<int64_t, int64_t, DFGNode*>> key;
            if (states[s]) {
                for (const auto& slice : states[s]->slices) key.emplace_back(slice.low, slice.high, slice.expr);
            }
            auto it = dataBySlices.find(key);
            if (it == dataBySlices.end()) {
                DFGNode* data = fillRange(ctx, states[s] ? &*states[s] : nullptr, retained, base,
                                          targetType.packedElementWidth(), low, high, loc, undriven,
                                          mergingReturn && isLocalKey(ctx, signalName));
                if (!data) throw undrivenError(undriven);
                it = dataBySlices.emplace(std::move(key), data).first;
            }
            stateData[s] = it->second;
        }
        PartialTargetState merged;
        merged.type = targetType;
        const Built built = build(stateData);
        if (built.isMux) built.node->value_width = static_cast<int>(high - low + 1);
        merged.slices.push_back({low, high, built.node, std::nullopt, std::nullopt});
        if (ctx.returned_key && isLocalKey(ctx, signalName) && signalName != *ctx.returned_key) {
            std::vector<AssignmentArm> assignmentArms;
            std::vector<const PartialTargetState*> participants{retained};
            for (size_t s = 0; s < stateCount; ++s) {
                if (!stateUsed[s]) continue;
                const PartialDriverMap* arm = nullptr;
                if (s == kDefaultItemState) arm = &*fallbackPartialBranch;
                if (s >= kFirstBranchState) arm = &branches[s - kFirstBranchState].delta.partials;
                const auto* state = states[s] ? &*states[s] : nullptr;
                assignmentArms.push_back({state, branchReturnFlag(ctx, baseline, arm)});
                participants.push_back(state);
            }
            const auto whole = merged.slices.front();
            std::vector<PartialSliceDriver> pieces;
            bool hasGap = false;
            for (auto [lo, hi] : computeRunIntervals(participants, true)) {
                lo = std::max(lo, low);
                hi = std::min(hi, high);
                if (lo > hi) continue;
                PartialSliceDriver piece{lo, hi, nullptr, std::nullopt, std::nullopt};
                mergeAssignmentGaps(ctx, piece, assignmentArms, retained,
                                    [&] { return undrivenError({hi, lo}); });
                hasGap |= bool(piece.active_gap || piece.returned_gap);
                pieces.push_back(std::move(piece));
            }
            if (hasGap) {
                for (auto& piece : pieces) {
                    piece.expr = buildRelativeSliceExpr(ctx, whole, piece.low, piece.high, loc);
                }
                merged.slices = std::move(pieces);
            }
        }
        addRetainedOutside(ctx, merged, retained, loc);
        return merged;
    };

    forEachMergedTarget(ctx, deltas, fallbackPartialBranch, loc, mergePartial);
}

// A constant expression's value at its self-determined type, of any width (no int64 step).
// Errors are located at the expression.
static BitVectorValue evaluateConstantBits(const ExpressionSyntax* expr, ResolutionContext& ctx,
                                           bool readInlineValues = false) {
    try {
        const auto scope = readInlineValues ? ctx.inlineValueScope() : ctx.constScope();
        return evaluateConstant(expr, std::nullopt, ctx.params, &ctx.pkgRegistry,
                                scope.withoutFunctionCalls(), &ctx.sm)
            .toBitVectorValue();
    } catch (const NotConstant& error) {
        if (error.loc) throw;
        throw NotConstant(error.what(), resolveSourceLoc(*expr, ctx.sm));
    } catch (const CompilerError& error) {
        if (error.loc) throw;
        throw CompilerError(error.what(), resolveSourceLoc(*expr, ctx.sm));
    }
}

static std::optional<BitVectorValue> tryEvaluateCaseConstantExpr(const ExpressionSyntax* expr,
                                                                 ResolutionContext& ctx) {
    try {
        return evaluateConstantBits(expr, ctx);
    } catch (const NotConstant&) {
        return std::nullopt;
    }
}

static CaseExpressionKind classifyCaseExpr(const ExpressionSyntax* expr, ResolutionContext& ctx) {
    return tryEvaluateCaseConstantExpr(expr, ctx).has_value()
        ? CaseExpressionKind::Constant
        : CaseExpressionKind::Variable;
}

static DFGNode* normalizeCaseMatchExpr(ResolutionContext& ctx,
                                       const ExpressionSyntax* expr,
                                       const BitVectorValue& selectorValue,
                                       const std::optional<SourceLoc>& loc) {
    ExprValue raw = buildScalarExprValue(expr, ctx);
    if (raw.type.packedElementWidth() != 1 || raw.type.hasUnpackedDimensions()) {
        throw CompilerError("Constant-expression case items must be scalar 1-bit expressions", loc);
    }
    DFGNode* value = lowerTruth(raw, ctx, loc);
    if (selectorValue.isZero()) {
        value = lowerLogicalNot(
            ExprValue{.type = ieee::selfOneBit(), .scalar = value, .leaves = {}, .leaf_paths = {}},
            ctx, loc);
    }
    return value;
}















// Build an ExprValue for a parameter constant. Scalar params become a single
// constant DFG node. Packed-struct params are decomposed into per-field constant
// nodes so the result has the same leaf structure as a module struct variable.








// A run drives exactly the bits it names: its expression is hi-lo+1 wide.
static void requireRunWidth(const std::string& targetName, const PartialSliceDriver& run,
                            const std::optional<SourceLoc>& loc) {
    const int64_t width = run.high - run.low + 1;
    if (!run.expr || !run.expr->hasWidth() || run.expr->width() != width) {
        throw CompilerError(
            std::format("Write to bits [{}:{}] of '{}' needs a {}-bit value, got {}", run.high, run.low,
                        targetName, width,
                        run.expr && run.expr->hasWidth() ? std::to_string(run.expr->width())
                                                        : std::string("an untyped expression")),
            loc);
    }
}

// Records bits [low, high] of a target as assigned by the arm being elaborated.
static void recordWritten(ResolutionContext& ctx, const TargetKey& key, int64_t low, int64_t high) {
    auto& ranges = ctx.write_env->arm_written[key];
    if (ranges.empty() || ranges.back() != std::pair<int64_t, int64_t>{low, high}) ranges.emplace_back(low, high);
}

static void setPartialSlice(ResolutionContext& ctx,
                            const TargetKey& key,
                            int64_t low,
                            int64_t high,
                            DFGNode* expr,
                            const std::optional<SourceLoc>& loc) {
    const std::string targetName = targetLabel(ctx, key);
    requireRunWidth(targetName, {low, high, expr, std::nullopt, std::nullopt}, loc);
    auto& writeState = ctx.write_env->targets[key];
    PartialTargetState& state = writeState.runs;
    for (const auto& claim : writeState.claimed_slices) {
        if (claim.low <= high && low <= claim.high && claim.origin != ctx.current_write_origin) {
            throwWriteConflict(targetName, "Overlapping partial writes", loc, claim.loc);
        }
    }
    for (const auto& committed : writeState.committed_slices) {
        if (committed.high < low || committed.low > high) continue;
        if (committed.origin && *committed.origin != ctx.current_write_origin) {
            throwWriteConflict(targetName, "Overlapping partial writes", loc, committed.loc);
        }
    }
    if (isSequentialFlopWrite(ctx, key)) {
        writeState.block_written.push_back({low, high, loc});
    }
    recordWritten(ctx, key, low, high);
    std::vector<PartialSliceDriver> updated;
    updated.reserve(state.slices.size() + 2);
    for (const auto& slice : state.slices) {
        if (slice.high < low || slice.low > high) {
            updated.push_back(slice);
            continue;
        }
        if (slice.origin && *slice.origin != ctx.current_write_origin) {
            throwWriteConflict(targetName, "Overlapping partial writes", loc, slice.loc);
        }
        if (slice.high > high) {
            updated.push_back({
                high + 1,
                slice.high,
                buildRelativeSliceExpr(ctx, slice, high + 1, slice.high, loc),
                slice.origin,
                slice.loc, slice.active_gap, slice.returned_gap
            });
        }
        if (slice.low < low) {
            updated.push_back({
                slice.low,
                low - 1,
                buildRelativeSliceExpr(ctx, slice, slice.low, low - 1, loc),
                slice.origin,
                slice.loc, slice.active_gap, slice.returned_gap
            });
        }
    }
    updated.push_back({low, high, expr, ctx.current_write_origin, loc});
    state.slices = std::move(updated);
    sortSlices(state);
}

// After the runs of a target changed: refresh its current value (what readCurrent returns in
// this block), and outside a procedural block (nothing commits there) drive the target's node
// now. A sequential block's next state is combined and driven once, at block end.
static void publishTarget(ResolutionContext& ctx, const TargetKey& key,
                          PartialTargetState& state, const std::optional<SourceLoc>& loc) {
    const std::string targetName = targetLabel(ctx, key);
    const bool local = isLocalKey(ctx, key);
    if (!local && ctx.in_procedural_block && ctx.is_sequential) return;
    DFGNode* driver = materializeTarget(ctx, key, state, loc);
    if (!driver) {
        if (local) return;
        throw CompilerError("[BUG] write state of '" + targetName + "' has no runs", loc);
    }
    if (!local && !ctx.in_procedural_block) connectTarget(ctx, key, driver);
    if (local || !ctx.is_sequential) {
        state.current = driver;
        state.current_origin = ctx.current_write_origin;
    }
}

DFGNode* readCurrent(const ResolutionContext& ctx, const TargetKey& key) {
    auto it = ctx.write_env->targets.find(key);
    if (it == ctx.write_env->targets.end()) return nullptr;
    const PartialTargetState& runs = it->second.runs;
    if (!runs.current || runs.current_origin != ctx.current_write_origin) return nullptr;
    return runs.current;
}

// Marks in `out` the bits of leaf `key` the current combinational block assigns (its longest
// static prefixes); false when it assigns none of them.
static bool blockWriteBits(const ResolutionContext& ctx, const TargetKey& key, std::vector<bool>& out) {
    if (!ctx.in_procedural_block || ctx.is_sequential || !ctx.block_write_prefixes) return false;
    auto it = ctx.block_write_prefixes->find(key.sym);
    if (it == ctx.block_write_prefixes->end()) return false;
    bool any = false;
    for (const auto& prefix : it->second) {
        const std::string& p = prefix.leaf;
        const bool covers = key.leaf.starts_with(p) &&
            (key.leaf.size() == p.size() || p.empty() || key.leaf[p.size()] == '.' ||
             key.leaf[p.size()] == '[');
        if (!covers) continue;
        any = true;
        int64_t lo = 0, hi = static_cast<int64_t>(out.size()) - 1;
        if (prefix.bits && p.size() == key.leaf.size()) {
            hi = std::min<int64_t>(prefix.bits->first, hi);
            lo = std::max<int64_t>(prefix.bits->second, 0);
        }
        for (int64_t bit = lo; bit <= hi; ++bit) out[static_cast<size_t>(bit)] = true;
    }
    return any;
}

std::shared_ptr<const UnassignedRead> unassignedBits(const ResolutionContext& ctx,
                                                     const TargetKey& key,
                                                     const std::string& name,
                                                     const Type* declType,
                                                     bool wholeTarget,
                                                     bool includeReturned) {
    const PartialTargetState* runs = nullptr;
    if (auto it = ctx.write_env->targets.find(key); it != ctx.write_env->targets.end()) {
        runs = &it->second.runs;
    }
    const bool haveRuns = runs && !runs->slices.empty();
    const Type* type = declType ? declType : (haveRuns ? &runs->type.value() : nullptr);
    if (!type || type->packedElementWidth() <= 0) return nullptr;
    const bool local = isLocalKey(ctx, key);
    std::vector<bool> expected(static_cast<size_t>(type->packedElementWidth()), false);
    if (local || wholeTarget) {
        expected.assign(expected.size(), true);
    } else if (!blockWriteBits(ctx, key, expected)) {
        return nullptr;
    }
    std::vector<bool> written(expected.size(), false);
    auto out = std::make_shared<UnassignedRead>(UnassignedRead{.name = name, .type = *type});
    if (haveRuns) {
        for (const auto& slice : runs->slices) {
            // A local has no other writer; a combinational target is covered only by this block.
            if (!local && !(slice.origin && *slice.origin == ctx.current_write_origin)) continue;
            auto gap = slice.active_gap ? slice.active_gap : includeReturned ? slice.returned_gap : nullptr;
            if (gap) {
                out->branch_gaps.push_back({slice.low, slice.high, std::move(gap)});
                continue;
            }
            for (int64_t bit = std::max<int64_t>(slice.low, 0);
                 bit <= std::min<int64_t>(slice.high, type->packedElementWidth() - 1); ++bit) {
                written[static_cast<size_t>(bit)] = true;
            }
        }
    }
    int64_t bit = type->packedElementWidth() - 1;
    auto missing = [&](int64_t b) { return expected[static_cast<size_t>(b)] && !written[static_cast<size_t>(b)]; };
    while (bit >= 0) {
        if (!missing(bit)) {
            --bit;
            continue;
        }
        const int64_t high = bit;
        while (bit >= 0 && missing(bit)) --bit;
        out->ranges.emplace_back(high, bit + 1);
    }
    if (out->ranges.empty()) return nullptr;
    return out;
}

void throwReadBeforeAssigned(const UnassignedRead& read,
                             const std::vector<std::pair<int64_t, int64_t>>& ranges,
                             const std::optional<SourceLoc>& loc) {
    std::string bits;
    for (const auto& [high, low] : ranges) {
        for (const auto& gap : read.branch_gaps) {
            if (low + read.offset <= gap.high && gap.low <= high + read.offset) throw *gap.error;
        }
        if (!bits.empty()) bits += ", ";
        bits += formatBitRange(read.type, high + read.offset, low + read.offset);
    }
    throw CompilerError("bits " + bits + " of '" + read.name + "' read before assigned", loc);
}

// A dynamic select on the left side is a read-modify-write of the whole target: the bits the
// index may not hit keep their earlier value, so every bit must already be written by this
// block / call (a flop keeps q instead).
static void requireWholeBeforeDynamicWrite(const ResolutionContext& ctx, const TargetKey& key,
                                           const std::string& name,
                                           const std::optional<SourceLoc>& loc) {
    if (isSequentialFlopWrite(ctx, key)) return;
    const Type* type = lookupKeyType(ctx, key);
    if (auto unassigned = unassignedBits(ctx, key, name, type, /*wholeTarget=*/true)) {
        // Nothing written at all is reported by the caller's "no prior value" error.
        if (hasRuns(const_cast<ResolutionContext&>(ctx), key)) {
            throwReadBeforeAssigned(*unassigned, unassigned->ranges, loc);
        }
    }
}

void writePartialTargetSlice(ResolutionContext& ctx,
                                    const std::string& targetName,
                                    const Type& targetType,
                                    int64_t high,
                                    int64_t low,
                                    DFGNode* expr,
                                    const std::optional<SourceLoc>& loc) {
    const TargetKey key = writeKey(ctx, targetName, loc);
    auto& writeState = ctx.write_env->targets[key];
    if (writeState.full_origin && *writeState.full_origin != ctx.current_write_origin) {
        throwWriteConflict(targetName, "Multiple drivers", loc, writeState.full_loc);
    }
    if (writeState.runs.slices.empty()) writeState.runs.type = targetType;
    if (high < low) std::swap(high, low);
    setPartialSlice(ctx, key, low, high, expr, loc);
    publishTarget(ctx, key, writeState.runs, loc);
}

// A whole-target write: one full-width run replaces every run of the target.
static void writeWholeTarget(ResolutionContext& ctx,
                             const TargetKey& key,
                             DFGNode* expr,
                             const std::optional<SourceLoc>& loc) {
    const std::string targetName = targetLabel(ctx, key);
    auto& writeState = ctx.write_env->targets[key];
    const Type type = !writeState.runs.slices.empty() ? writeState.runs.type.value()
                                                      : lookupTargetTypeOrThrow(key, ctx, loc);
    if (type.packedElementWidth() <= 0) {
        throw CompilerError("Whole write to '" + targetName + "', which has no bits", loc);
    }
    PartialTargetState& state = writeState.runs;
    if (state.slices.empty()) state.type = type;
    if (isLocalKey(ctx, key)) {
        // A subroutine local has no ownership to check: the write replaces every run.
        state.slices.clear();
        state.slices.push_back({0, type.packedElementWidth() - 1, expr, ctx.current_write_origin, loc});
        recordWritten(ctx, key, 0, type.packedElementWidth() - 1);
    } else {
        setPartialSlice(ctx, key, 0, type.packedElementWidth() - 1, expr, loc);
    }
    publishTarget(ctx, key, state, loc);
}

// Build DFG node directly from slang expression syntax
// For sequential blocks (is_sequential=true), flop references on RHS use .q suffix

// Shared assignment lowering. `left` is the LHS syntax; when it is null,
// `netTarget` names a whole-signal target instead (net declaration assignment,
// `wire x = expr;`, which is a continuous assign to the plain identifier).
// Index-compare operands must have equal widths. `idxNode` is the dynamic index; `maxConst`
// is the largest magnitude of any literal it is compared/added with. Returns the index extended
// (never truncated) to at least `minWidth` and to a width that holds `maxConst`. An unsigned index
// is zero-extended; a signed one is sign-extended and kept one bit wider than `maxConst` needs, so
// a negative value never lands inside the constants' unsigned range (it compares out of range).
static DFGNode* indexAtCompareWidth(ResolutionContext& ctx, DFGNode* idxNode, const Type& idxType,
                                    int64_t maxConst, int minWidth,
                                    const std::optional<SourceLoc>& loc) {
    int need = 1;
    while (need < 62 && (maxConst >> need) != 0) ++need;
    const int idxWidth = idxType.packedElementWidth();
    const bool indexSigned = isSigned(idxType);
    if (indexSigned) ++need;
    const int target = std::max({idxWidth, need, minWidth});
    if (target == idxWidth) return idxNode;
    const int extra = target - idxWidth;
    if (indexSigned) {
        std::vector<int64_t> indices;
        indices.reserve(static_cast<size_t>(target));
        for (int b = 0; b < idxWidth; ++b) indices.push_back(b);
        for (int b = 0; b < extra; ++b) indices.push_back(idxWidth - 1);
        auto* ext = ctx.graph.slice(idxNode, std::move(indices));
        ext->value_width = target;
        ext->loc = loc;
        return ext;
    }
    auto* pad = ctx.graph.constant(BitVectorValue::fromU64(0, extra, false));
    pad->value_width = extra;
    pad->loc = loc;
    auto* ext = ctx.graph.concat(std::vector<DFGNode*>{pad, idxNode});
    ext->value_width = target;
    ext->loc = loc;
    return ext;
}

// Constant node of exactly `width` bits (two's complement when negative); throws if `value`
// cannot be represented at that width.
static DFGNode* constantAtWidth(ResolutionContext& ctx, int64_t value, int width,
                                const std::optional<SourceLoc>& loc) {
    const bool fits = value >= 0
        ? (width >= 63 || (value >> width) == 0)
        : (width >= 64 || value >= -(int64_t(1) << (width - 1)));
    if (!fits) {
        throw CompilerError(std::format("constant {} does not fit in {} bits", value, width), loc);
    }
    uint64_t raw = static_cast<uint64_t>(value);
    if (width < 64) raw &= (uint64_t(1) << width) - 1;
    auto* c = ctx.graph.constant(BitVectorValue::fromU64(raw, width, false));
    c->value_width = width;
    c->loc = loc;
    return c;
}

// Keep the shift-based muxes for an unsigned index with a provable base
// offset, such as `{lane, 2'b0} + 8`. The add must also be unable to wrap.
static int64_t runtimeIndexLowerBound(const ExprValue& index) {
    const int width = index.type.packedElementWidth();
    if (isSigned(index.type) && width > 0) {
        return width >= 64 ? std::numeric_limits<int64_t>::min()
                           : -(int64_t{1} << (width - 1));
    }
    if (width <= 0 || width >= 64 || index.scalar->kind() != DFGOp::ADD) return 0;
    const auto operands = index.scalar->binaryInputs();
    const auto lowerBound = [&](const DFGOutput& literal, const DFGOutput& variable) -> int64_t {
        if (literal.port || variable.port || literal.node->kind() != DFGOp::CONST ||
            !literal.node->hasWidth() || literal.node->width() >= 64 || !variable.node->hasWidth()) {
            return 0;
        }
        const uint64_t base = literal.node->constValue().toInt64("unsigned index offset");
        int variableBits = variable.node->width();
        if (variable.node->kind() == DFGOp::CONCAT) {
            for (const auto& part : variable.node->concatParts()) {
                if (part.port || part.node->kind() != DFGOp::CONST || !part.node->hasWidth() ||
                    !part.node->constValue().isZero()) break;
                variableBits -= part.node->width();
            }
        }
        if (variableBits < 0 || variableBits > width) return 0;
        const uint64_t limit = (uint64_t{1} << width) - 1;
        const uint64_t maxVariable = (uint64_t{1} << variableBits) - 1;
        return base <= limit - maxVariable ? static_cast<int64_t>(base) : 0;
    };
    return std::max(lowerBound(operands.lhs, operands.rhs), lowerBound(operands.rhs, operands.lhs));
}

struct StaticWriteSegment {
    LeafSegment part;
    AggregateLeafBinding leaf;
};

// Project a segment through a concatenation so its write depends only on the
// operands that supply its bits. The loop checker treats a concat as one node.
static DFGNode* sliceWriteSegment(ResolutionContext& ctx, DFGNode* source, int64_t low,
                                  int64_t width, const SourceLoc& loc) {
    if (source->kind() == DFGOp::CONCAT) {
        int64_t end = 0;
        for (const auto& input : source->concatParts()) {
            if (input.port != 0 || !input.node->hasWidth() || input.node->width() <= 0) {
                end = 0;
                break;
            }
            end += input.node->width();
        }
        if (low + width <= end) {
            std::vector<DFGNode*> parts;
            for (const auto& input : source->concatParts()) {
                const int64_t start = end - input.node->width();
                const int64_t a = std::max(start, low);
                const int64_t b = std::min(end, low + width);
                if (a < b) {
                    parts.push_back(a == start && b == end ? input.node
                        : sliceWriteSegment(ctx, input.node, a - start, b - a, loc));
                }
                end = start;
            }
            if (parts.size() == 1) return parts.front();
            auto* concat = ctx.graph.concat(parts);
            concat->value_width = static_cast<int>(width);
            concat->loc = loc;
            return concat;
        }
    }
    auto* slice = ctx.graph.slice(source, ctx.graph.constant(low + width - 1),
                                  ctx.graph.constant(low));
    slice->value_width = static_cast<int>(width);
    slice->loc = loc;
    return slice;
}

struct WriteSelection {
    std::string indexSuffix;
    bool hasRangeSelect = false;
    int64_t rangeHigh = 0;
    int64_t rangeLow = 0;
    std::optional<Type> currentSelectedType;
    std::optional<Type> indexedTargetType;
    bool inUnionView = false;
    bool hasDynamicBitSelect = false;
    bool hasDynamicRangeSelect = false;
    DynTerm dynamicStep{};
    std::optional<Type> dynamicBeforeType;
    int64_t dynamicBase = 0;
    std::optional<Type> dynamicTargetType;
    bool structArrayRange = false;
    std::vector<StaticWriteSegment> staticSegments;
    bool unpackedArrayRange = false;
    std::vector<StaticWriteSegment> claimSegments;
    std::optional<Place> dynamicPlace;
    const Type* dynamicRoot = nullptr;
};

static void claimWriteSlice(ResolutionContext& ctx, const TargetKey& key, int64_t low, int64_t high,
                            const SourceLoc& loc) {
    if (isLocalKey(ctx, key)) return;
    auto& state = ctx.write_env->targets[key];
    const auto& origin = ctx.current_write_origin;
    const std::string name = targetLabel(ctx, key);
    if (state.full_origin && state.full_origin != origin) {
        throwWriteConflict(name, "Multiple drivers", loc, state.full_loc);
    }
    const auto check = [&](const auto& slices) {
        for (const auto& slice : slices) {
            if (slice.low <= high && low <= slice.high && slice.origin && slice.origin != origin) {
                throwWriteConflict(name, "Overlapping partial writes", loc, slice.loc);
            }
        }
    };
    check(state.runs.slices);
    check(state.committed_slices);
    check(state.claimed_slices);
    for (const auto& claim : state.claimed_slices) {
        if (claim.low <= low && high <= claim.high && claim.origin == origin) return;
    }
    state.claimed_slices.push_back({low, high, nullptr, origin, loc});
}

static WriteSelection resolveWriteSelection(const AccessPath& access, const std::string& baseName,
                                            const SourceLoc& assignLoc, ResolutionContext& ctx,
                                            bool prefixOnly = false) {
    WriteSelection result;
    const Type* root = lookupDeclaredType(baseName, ctx, assignLoc);
    if (!root) {
        if (!access.steps.empty() && !prefixOnly) {
            throw CompilerError("Cannot resolve the declared type for a select on LHS: " + baseName,
                                assignLoc);
        }
        return result;
    }
    const auto evaluate = [&](const ExpressionSyntax* index, bool required) -> std::optional<int64_t> {
        try {
            return evaluateConstantExpr(index, ctx.params, ctx.sm, *index, &ctx.pkgRegistry,
                required ? ctx.constScope() : ctx.constScope().withoutFunctionCalls());
        } catch (const NotConstant&) {
            if (required) throw;
            return std::nullopt;
        }
    };
    std::vector<Place> prefixes;
    std::optional<Place> location;
    try {
        location = resolvePlace(*root, access.steps, evaluate, &prefixes, true, !prefixOnly);
    } catch (const CompilerError&) {
        if (!prefixOnly) throw;
    }
    const auto collect = [&](const Place& place, std::vector<StaticWriteSegment>& out) {
        std::vector<AggregateLeafBinding> plan;
        const auto parts = segments(*root, place, &plan, baseName);
        for (size_t i = 0; i < parts.size(); ++i) out.push_back({parts[i], std::move(plan[i])});
    };
    if (prefixOnly) {
        if (prefixes.empty()) {
            collect(resolvePlace(*root, {}, evaluate).value(), result.staticSegments);
        } else {
            collect(prefixes.back(), result.staticSegments);
        }
        return result;
    }
    if (!location) throw CompilerError("Cannot resolve assignment selection for " + baseName, assignLoc);
    result.currentSelectedType = location->type;
    for (size_t i = 0; i < prefixes.size(); ++i) {
        const Type& before = i == 0 ? *root : prefixes[i - 1].type;
        if (before.isUnion() && access.steps[i].kind == AccessStep::Kind::Member) {
            result.inUnionView = true;
        }
    }
    if (!access.steps.empty() && access.steps.back().kind != AccessStep::Kind::Index &&
            access.steps.back().kind != AccessStep::Kind::Member) {
        result.structArrayRange = location->type.hasStructBase() && location->type.hasPackedDimensions();
        result.unpackedArrayRange = location->type.hasUnpackedDimensions();
    }
    if (!location->dynamic.empty()) {
        result.dynamicRoot = root;
        const auto first = std::ranges::find_if(prefixes, [](const Place& p) { return !p.dynamic.empty(); });
        const Place prefix = first == prefixes.begin()
            ? resolvePlace(*root, {}, evaluate).value() : *std::prev(first);
        collect(prefix, result.claimSegments);
        const auto& term = location->dynamic.front();
        // Reuse the scalar mux shape for previously supported writes. Its geometry
        // comes from the same Place as the general segmented write.
        const bool element = term.op == SelectOp::Element;
        if (location->dynamic.size() == 1 && first == std::prev(prefixes.end()) &&
                (!prefix.type.usesAggregateStorage() || (element && result.inUnionView)) &&
                !term.unpacked && result.claimSegments.size() == 1 &&
                (element || (term.stride == 1 && term.descending() &&
                             !prefix.packedSelection))) {
            const auto& [part, leaf] = result.claimSegments.front();
            result.indexSuffix = leaf.name.substr(baseName.size());
            result.dynamicTargetType = leaf.leaf_type;
            result.dynamicBeforeType = prefix.type;
            result.dynamicBase = part.leafLow;
            result.hasDynamicBitSelect = element;
            result.hasDynamicRangeSelect = !element;
            result.dynamicStep = term;
        }
        result.dynamicPlace = std::move(location);
        return result;
    }
    collect(*location, result.staticSegments);
    if (result.staticSegments.size() == 1) {
        const auto& [part, leaf] = result.staticSegments.front();
        result.indexSuffix = leaf.name.substr(baseName.size());
        result.indexedTargetType = leaf.leaf_type;
        result.rangeLow = part.leafLow;
        result.rangeHigh = part.leafLow + part.width - 1;
        result.hasRangeSelect = part.leafLow || part.width != leaf.leaf_type.packedElementWidth() ||
            (!location->type.usesAggregateStorage() && location->packedSelection && !result.inUnionView);
    } else {
        result.hasRangeSelect = !location->type.usesAggregateStorage();
    }
    return result;
}

static void writeRuntimePlace(const Type& root, const Place& place, const std::string& base,
                              const ExprValue& rhs, bool outerBySize, bool inUnionView,
                              const ExprValue* firstIndex,
                              const SourceLoc& loc, ResolutionContext& ctx) {
    std::vector<AggregateLeafBinding> plan;
    Place valuePlace = place;
    valuePlace.lowBit = 0;
    valuePlace.dynamic.clear();
    const bool aggregate = place.type.usesAggregateStorage() && !inUnionView;
    const auto rhsLayout = inUnionView ? std::vector<LeafSegment>{{0, 0, place.width, 0}}
                                      : segments(place.type, valuePlace, &plan);
    std::vector<DFGNode*> values;
    if (aggregate && !rhs.leaves.empty()) {
        const bool bySize = rhs.range_value || outerBySize;
        bool compatible = sameAggregateStructTypedefShape(place.type, rhs.type, bySize);
        if (!typeContainsStructValue(place.type) && !typeContainsStructValue(rhs.type)) {
            compatible = sameUnpackedShape(place.type.unpackedRanges(), rhs.type.unpackedRanges(), bySize);
        }
        if (!compatible || rhs.leaves.size() != plan.size() || rhs.leaf_types.size() != plan.size()) {
            throw CompilerError("Dynamic assignment shape mismatch", loc);
        }
        for (size_t i = 0; i < plan.size(); ++i) {
            ExprValue value{.type = rhs.leaf_types[i], .scalar = rhs.leaves[i], .leaves = {}, .leaf_paths = {}};
            values.push_back(coerceAssignmentExprToWidth(ctx, value, plan[i].leaf_type, loc).scalar);
        }
    } else {
        ExprValue value = rhs;
        if (!value.scalar && rhs.type.hasPackedStructBase() && !rhs.type.hasUnpackedDimensions() &&
            !rhs.leaves.empty()) {
            value.scalar = ctx.graph.concat(rhs.leaves);
            value.scalar->value_width = rhs.type.packedElementWidth();
            value.scalar->loc = loc;
            value.type = Type::makeInteger(rhs.type.packedElementWidth(), false);
        }
        if (!value.scalar || place.type.hasUnpackedDimensions() || place.type.isUnpackedStruct()) {
            throw CompilerError("Dynamic assignment requires a compatible value", loc);
        }
        const Type target = place.type.hasStructBase() ? Type::makeInteger(place.type.packedElementWidth(), false) : place.type;
        value = coerceAssignmentExprToWidth(ctx, value, target, loc);
        for (const auto& part : rhsLayout) {
            values.push_back(sliceWriteSegment(ctx, value.scalar, part.valueLow, part.width, loc));
        }
    }

    std::vector<ExprValue> indices;
    std::vector<DFGNode*> selectors;
    int selectorWidth = 0;
    for (const auto& term : place.dynamic) {
        auto index = firstIndex && indices.empty() ? *firstIndex : buildScalarExprValue(term.index, ctx);
        if (!index.scalar || index.type.packedElementWidth() <= 0 || index.type.usesAggregateStorage()) {
            throw CompilerError("Dynamic select index must be a scalar integral expression", loc);
        }
        if (__builtin_add_overflow(selectorWidth, index.type.packedElementWidth(), &selectorWidth)) {
            throw CompilerError("Dynamic index width exceeds the supported limit", loc);
        }
        selectors.push_back(index.scalar);
        indices.push_back(std::move(index));
    }
    auto* selector = selectors.front();
    if (selectors.size() > 1) {
        selector = ctx.graph.concat(selectors);
        selector->value_width = selectorWidth;
        selector->loc = loc;
    }
    struct Arm {
        int64_t low;
        int64_t end;
        int64_t rhsLow;
        DFGNode* value;
        DFGMuxKey key;
    };
    struct LeafWrite {
        Type type;
        std::vector<Arm> arms;
        std::optional<LeafSegment> unreachable;
    };
    std::map<std::string, LeafWrite> writes;
    std::vector<BitVectorValue> keyParts;
    auto visit = [&](auto&& self, size_t at, int64_t offset, int64_t lower,
                     int64_t upper, bool reachable) -> void {
        if (at != place.dynamic.size()) {
            const auto& term = place.dynamic[at];
            const auto& type = indices[at].type;
            const int64_t elems = term.dimension.size();
            const int64_t start = 1 - term.count;
            const int64_t end = elems;
            const int64_t domain = offset + term.domainLow;
            lower = std::max(lower, domain);
            upper = std::min(upper, domain + elems * term.stride);
            if (lower >= upper) return;
            for (int64_t low = start; low < end; ++low) {
                const int64_t index = term.indexAt(low);
                bool representable = true;
                if (isSigned(type) && type.packedElementWidth() < 64) {
                    const int64_t half = int64_t{1} << (type.packedElementWidth() - 1);
                    representable = index >= -half && index < half;
                } else if (!isSigned(type)) {
                    representable = index >= 0 && (type.packedElementWidth() >= 63 || index < (int64_t{1} << type.packedElementWidth()));
                }
                const bool keyed = reachable && representable;
                if (!keyed && !ctx.is_sequential) continue;
                if (keyed) {
                    keyParts.push_back(BitVectorValue::fromI64(index, 64, true).resized(type.packedElementWidth(), true));
                }
                self(self, at + 1, offset + low * term.stride, lower, upper, keyed);
                if (keyed) keyParts.pop_back();
            }
            return;
        }
        const int64_t start = place.lowBit + offset;
        const int64_t lo = std::max(lower, start);
        const int64_t hi = std::min(upper, start + place.width);
        if (lo >= hi) return;
        Place armPlace{place.type, lo, hi - lo};
        std::vector<AggregateLeafBinding> leaves;
        const auto parts = segments(root, armPlace, &leaves, base);
        const auto key = reachable ? std::optional(DFGMuxKey::exact(BitVectorValue::concat(keyParts)))
                                   : std::nullopt;
        size_t rhsIndex = 0;
        for (size_t i = 0; i < parts.size(); ++i) {
            const auto& part = parts[i];
            auto name = leaves[i].name + (ctx.is_sequential ? ".d" : "");
            auto& write = writes.try_emplace(name, LeafWrite{leaves[i].leaf_type, {}, std::nullopt}).first->second;
            if (!key) {
                write.unreachable = part;
                continue;
            }
            const int64_t valueLow = part.valueLow + lo - start;
            while (rhsIndex + 1 < rhsLayout.size() && valueLow < rhsLayout[rhsIndex].valueLow) ++rhsIndex;
            const auto& source = rhsLayout[rhsIndex];
            if (valueLow < source.valueLow || valueLow + part.width > source.valueLow + source.width) {
                throw CompilerError("Dynamic assignment segment does not align with its value", loc);
            }
            write.arms.push_back({part.leafLow, part.leafLow + part.width,
                                  valueLow - source.valueLow, values[rhsIndex], *key});
        }
    };
    visit(visit, 0, 0, 0, std::numeric_limits<int64_t>::max(), true);
    for (const auto& [name, write] : writes) {
        const auto key = writeKey(ctx, name, loc);
        if (write.arms.empty()) {
            // A leaf outside the selector's representable range still needs
            // a D driver. Preserve any earlier run in this block.
            if (hasRuns(ctx, key)) continue;
            auto* q = lookupSequentialQNode(ctx, key);
            if (!q || !write.unreachable) throw CompilerError("Cannot hold flop leaf " + name, loc);
            const auto& part = *write.unreachable;
            auto* held = sliceWriteSegment(ctx, q, part.leafLow, part.width, loc);
            writePartialTargetSlice(ctx, name, write.type, part.leafLow + part.width - 1,
                                    part.leafLow, held, loc);
            continue;
        }
        auto* previous = envDriver(ctx, key);
        if (!previous && ctx.is_sequential) previous = lookupSequentialQNode(ctx, key);
        if (!previous) {
            if (!ctx.in_procedural_block &&
                std::ranges::any_of(place.dynamic, [](const DynTerm& term) {
                    return term.unpacked && term.op == SelectOp::Element;
                })) {
                throw CompilerError("Dynamic index on an unpacked array element on LHS is not supported "
                                    "without a prior value for " + name, loc);
            }
            throw CompilerError("Dynamic write has no prior value for " + name, loc);
        }
        const auto missing = isSequentialFlopWrite(ctx, key) ? nullptr
            : unassignedBits(ctx, key, name, &write.type, true);
        std::vector<std::pair<int64_t, int64_t>> intervals;
        for (const auto& arm : write.arms) intervals.emplace_back(arm.low, arm.end);
        std::ranges::sort(intervals);
        std::vector<std::pair<int64_t, int64_t>> touched;
        for (const auto& [low, end] : intervals) {
            if (touched.empty() || touched.back().second < low) touched.emplace_back(low, end);
            else touched.back().second = std::max(touched.back().second, end);
        }
        const int64_t low = touched.front().first;
        const int64_t end = touched.back().second;
        const auto slice = [&](DFGNode* node, int64_t offset, int64_t width) {
            if (offset == 0 && node->hasWidth() && node->width() == width) return node;
            return sliceWriteSegment(ctx, node, offset, width, loc);
        };
        std::vector<DFGMuxArm> arms;
        for (const auto& arm : write.arms) {
            auto* data = slice(arm.value, arm.rhsLow, arm.end - arm.low);
            if (arm.low != low || arm.end != end) {
                std::vector<DFGNode*> parts;
                if (arm.end < end) parts.push_back(slice(previous, arm.end, end - arm.end));
                parts.push_back(data);
                if (arm.low > low) parts.push_back(slice(previous, low, arm.low - low));
                data = ctx.graph.concat(parts);
                data->value_width = static_cast<int>(end - low);
                data->loc = loc;
            }
            arms.push_back({{arm.key}, DFGOutput(data)});
        }
        auto* mux = ctx.graph.mux(selector, std::move(arms), DFGOutput(slice(previous, low, end - low)), "", loc);
        mux->value_width = static_cast<int>(end - low);
        mux->loc = loc;
        for (const auto& [first, last] : touched) {
            if (missing) {
                for (const auto& [high, lo] : missing->ranges) {
                    if (lo < last && first <= high) throwReadBeforeAssigned(*missing, {{high, lo}}, loc);
                }
            }
            writePartialTargetSlice(ctx, name, write.type, last - 1, first,
                                    slice(mux, first - low, last - first), loc);
        }
    }
}

static void rememberInlineConstant(InlineFormalValues& values, const TargetKey& key,
                                   const DFGNode* node, const ExpressionSyntax* expr,
                                   const Type& type, const ResolutionContext& ctx) {
    if (!expr || ctx.in_unevaluated_operand || node->kind() == DFGOp::CONST) return;
    try {
        auto value = evaluateConstant(expr, type, ctx.params, &ctx.pkgRegistry,
                                      ctx.inlineValueScope().withoutFunctionCalls(), &ctx.sm);
        values.constants.emplace(std::pair{key, node}, std::move(value));
    } catch (const NotConstant&) {
        // The expression is already lowered as a runtime value.
    }
}

// Use the lowered operands, including their actual widths and conversions. The syntax on
// the right of a compound assignment only describes one operand of the value being written.
static void rememberInlineCompound(InlineFormalValues& values, const TargetKey& key,
                                   const DFGNode* node, const Type& type) {
    const auto knownBits = [&](const DFGNode* operand) -> std::optional<BitVectorValue> {
        if (!operand->hasWidth() || operand->width() <= 0) return std::nullopt;
        if (operand->kind() == DFGOp::CONST) return operand->constValue();
        for (const auto& [version, value] : values.constants) {
            if (version.second == operand && value.type().packedElementWidth() == operand->width()) {
                return value.toBitVectorValue();
            }
        }
        return std::nullopt;
    };
    const auto inputs = node->binaryInputs();
    const auto lhs = knownBits(inputs.lhs.node);
    const auto rhs = knownBits(inputs.rhs.node);
    if (!lhs || !rhs) return;
    const auto result = evaluateDFGNode(*node, [&](const DFGNode* operand) {
        return operand == inputs.lhs.node ? *lhs : *rhs;
    });
    values.constants.emplace(std::pair{key, node},
        ConstantValue::bitWords(type, {result.words().begin(), result.words().end()}));
}

static void resolveAssignImpl(const ExpressionSyntax* left,
        const ExpressionSyntax* right,
        const SourceLoc& assignLoc,
        ResolutionContext& ctx,
        const ExprValue* prebuiltRhs,
        const std::string* netTarget,
        bool compound = false){

    // Helper: is this name a flop (module-level or generate-scope)?
    auto isFlopName = [&](const std::string& name) -> bool {
        const Symbol* sym = ctx.symbols->lookup(ctx.current_scope, name, assignLoc);
        return sym && sym->kind == SymKind::Flop;
    };

    // Helper: key used in frontend-private trigger facts for a flop
    auto flopTriggersKey = [&](const std::string& base) -> std::string {
        const Symbol* sym = ctx.symbols->lookup(ctx.current_scope, base, assignLoc);
        if (sym && sym->kind == SymKind::Flop) return sym->qualified;
        return base;
    };

    // Helper: the target's node (resolved through its declaring symbol); it must exist.
    auto requireTargetNode = [&](const TargetKey& key) -> DFGNode* {
        DFGNode* node = targetNode(ctx, key);
        if (!node) {
            throw CompilerError("Cannot assign to undeclared: " + targetLabel(ctx, key), assignLoc);
        }
        return node;
    };

    // Helper: connect a driver to an output/internal node.
    // Outside a procedural block only: inside one, writes are runs (writeWholeTarget).
    auto connectNode = [&](const TargetKey& key, DFGOutput driver) {
        ctx.graph.connectDriver(requireTargetNode(key), driver);
    };

    // The elaborated write name for a target: sequential blocks write the
    // flop's .d leaf and require the base to actually be a flop.
    auto seqWriteName = [&](const std::string& base,
                            const std::string& suffix) -> std::string {
        if (!ctx.is_sequential) return base + suffix;
        if (!isFlopName(base)) {
            throw CompilerError(
                std::format("{} NOT a flop and assigned on seq. block", base),
                assignLoc);
        }
        return base + suffix + ".d";
    };

    // Single write path for a whole-target assignment: multi-driver check, then one full-width
    // run in the target's write state (replacing every earlier run), or, outside a procedural
    // block with no run state, a direct connect. A subroutine local is always a run.
    auto writeTarget = [&](const std::string& outputName, DFGNode* driver) {
        const TargetKey key = writeKey(ctx, outputName, assignLoc);
        const bool local = isLocalKey(ctx, key);
        if (!local) recordFullWriteKey(ctx, key, assignLoc, ctx.current_write_origin);
        if (!local) requireTargetNode(key);
        if (local || ctx.in_procedural_block || hasRuns(ctx, key)) {
            writeWholeTarget(ctx, key, driver, assignLoc);
            return;
        }
        connectNode(key, driver);
    };

    auto enumerateIndices = [](const Dimension& dim) {
        std::vector<int64_t> indices;
        int64_t step = dim.left <= dim.right ? 1 : -1;
        for (int64_t idx = dim.left;; idx += step) {
            indices.push_back(idx);
            if (idx == dim.right) break;
        }
        return indices;
    };

    auto connectWholeUnpackedArray = [&](const std::string& baseName,
                                         const Type& arrayType,
                                         const std::vector<ExprValue>& elementDrivers) {
        const auto suffixes = unpackedIndexSuffixes(arrayType);
        if (suffixes.size() != elementDrivers.size()) {
            throw CompilerError("Whole-array assignment element count mismatch", assignLoc);
        }

        const Type elementType = arrayType.withoutUnpackedDimensions();

        for (size_t i = 0; i < suffixes.size(); ++i) {
            DFGNode* elemNode = coerceAssignmentExprToWidth(ctx, elementDrivers[i],
                                                            elementType, assignLoc).scalar;
            writeTarget(seqWriteName(baseName, suffixes[i]), elemNode);
        }

        if (ctx.is_sequential) {
            recordFlopTriggerFact(ctx, flopTriggersKey(baseName), assignLoc);
        }
    };

    if (right && right->kind == SyntaxKind::AssignmentPatternExpression) {
        // A slice of an unpacked array is an array target too: it is handled below, after the
        // target is resolved.
        bool sliceTarget = false;
        if (left && left->kind != SyntaxKind::IdentifierName) {
            const auto target = parseAccessPath(*left, ctx);
            sliceTarget = !target.steps.empty() &&
                          target.steps.back().kind != AccessStep::Kind::Index &&
                          target.steps.back().kind != AccessStep::Kind::Member;
            if (!sliceTarget) {
                throw CompilerError(
                    "Assignment patterns are only supported for whole-array assignments",
                    assignLoc);
            }
        }

        std::string baseName = sliceTarget ? std::string()
            : left ? std::string(left->as<IdentifierNameSyntax>().identifier.valueText())
                   : *netTarget;
        const auto* declaredType = sliceTarget ? nullptr
            : lookupDeclaredType(baseName, ctx, assignLoc);
        if (!declaredType || !declaredType->hasUnpackedDimensions() || typeContainsStructValue(*declaredType)) {
            // Struct-literal assignment patterns are handled below after full LHS normalization.
        } else {

            const auto suffixes = unpackedIndexSuffixes(*declaredType);
            const auto indices = enumerateIndices(declaredType->outerRange());
            std::vector<ExprValue> elementDrivers;
            auto& patternExpr = right->as<AssignmentPatternExpressionSyntax>();

            if (patternExpr.pattern->kind == SyntaxKind::SimpleAssignmentPattern) {
                // Multi-dimensional arrays use nested ordered patterns
                // ('{'{...}, '{...}}); recurse one dimension at a time and
                // flatten into leaf order.
                std::vector<ExprValue> collected;
                std::function<void(const ExpressionSyntax*, const Type&)> collectLeafDrivers =
                    [&](const ExpressionSyntax* elemExpr, const Type& elemType) {
                        if (!elemType.hasUnpackedDimensions()) {
                            collected.push_back(buildScalarExprValue(elemExpr, ctx));
                            return;
                        }
                        if (elemExpr->kind != SyntaxKind::AssignmentPatternExpression) {
                            throw CompilerError(
                                "Nested assignment pattern expected for unpacked array dimension",
                                assignLoc);
                        }
                        const auto& nestedExpr = elemExpr->as<AssignmentPatternExpressionSyntax>();
                        if (nestedExpr.pattern->kind != SyntaxKind::SimpleAssignmentPattern) {
                            throw CompilerError(
                                "Only ordered patterns are supported in nested array assignment patterns",
                                assignLoc);
                        }
                        const auto& nested = nestedExpr.pattern->as<SimpleAssignmentPatternSyntax>();
                        const auto dim = indexRange(elemType);
                        const Type innerType = indexedType(elemType);
                        const size_t count =
                            static_cast<size_t>(std::abs(dim.right - dim.left)) + 1;
                        if (nested.items.size() != count) {
                            throw CompilerError(
                                std::format("Assignment pattern for '{}' requires {} elements but {} were provided",
                                            baseName, count, nested.items.size()),
                                assignLoc);
                        }
                        for (const auto* item : nested.items) {
                            collectLeafDrivers(item, innerType);
                        }
                    };
                collectLeafDrivers(right, *declaredType);
                if (collected.size() != suffixes.size()) {
                    throw CompilerError(
                        std::format("Assignment pattern for '{}' requires {} elements but {} were provided",
                                    baseName, suffixes.size(), collected.size()),
                        assignLoc);
                }
                elementDrivers = std::move(collected);
            } else if (patternExpr.pattern->kind == SyntaxKind::StructuredAssignmentPattern) {
                if (declaredType->unpackedRanges().size() != 1) {
                    throw CompilerError(
                        "Keyed assignment patterns are currently supported only for 1-D unpacked arrays",
                        assignLoc);
                }
                auto& pattern = patternExpr.pattern->as<StructuredAssignmentPatternSyntax>();
                std::map<int64_t, ExprValue> keyedDrivers;
                std::optional<ExprValue> defaultDriver;

                for (const auto* item : pattern.items) {
                    if (item->key->kind == SyntaxKind::DefaultPatternKeyExpression ||
                        (item->key->kind == SyntaxKind::IdentifierName &&
                         item->key->as<IdentifierNameSyntax>().identifier.valueText() == "default")) {
                        if (defaultDriver) {
                            throw CompilerError("Assignment pattern has multiple default keys",
                                                assignLoc);
                        }
                        defaultDriver = buildScalarExprValue(item->expr, ctx);
                        continue;
                    }

                    int64_t idx = evaluateConstantExpr(item->key, ctx.params, ctx.sm, *item->key,
                                                       &ctx.pkgRegistry, ctx.constScope());
                    if (keyedDrivers.contains(idx)) {
                        throw CompilerError(
                            std::format("Assignment pattern has multiple keys for index {}", idx),
                            assignLoc);
                    }
                    keyedDrivers.insert_or_assign(idx, buildScalarExprValue(item->expr, ctx));
                }

                if (indices.size() != suffixes.size()) {
                    throw CompilerError("Whole-array assignment element count mismatch", assignLoc);
                }
                elementDrivers.reserve(indices.size());
                for (size_t i = 0; i < indices.size(); ++i) {
                    auto it = keyedDrivers.find(indices[i]);
                    if (it != keyedDrivers.end()) {
                        elementDrivers.push_back(it->second);
                    } else if (defaultDriver) {
                        elementDrivers.push_back(*defaultDriver);
                    } else {
                        throw CompilerError(
                            std::format("Assignment pattern for '{}' does not cover index {}",
                                        baseName, indices[i]),
                            assignLoc);
                    }
                }
            } else {
                throw CompilerError("Replicated assignment patterns are not yet supported",
                                    assignLoc);
            }

            connectWholeUnpackedArray(baseName, *declaredType, elementDrivers);
            return;
        }
    }

    // Build the expression value of the RHS. Expressions with untyped assignment
    // patterns may need the LHS type, so defer them until LHS normalization below.
    const bool rhsNeedsAssignmentPatternContext =
        !prebuiltRhs && expressionNeedsAssignmentPatternContext(right);
    // A context-determined chain (`a + b`, `~a`, `c ? a : b`, ...) is evaluated at the target
    // width (§11.6.1), so it is also built after LHS normalization.
    const bool rhsChainNeedsTarget =
        !prebuiltRhs && !rhsNeedsAssignmentPatternContext && right && isContextChainRoot(right);
    std::optional<ExprValue> RHSvalue;
    if (prebuiltRhs) {
        RHSvalue = *prebuiltRhs;
    } else if (!rhsNeedsAssignmentPatternContext && !rhsChainNeedsTarget) {
        RHSvalue = buildExprValue(right, ctx);
    }
    DFGNode* RHSexprNode = RHSvalue ? RHSvalue->scalar : nullptr;

    // Validate the symbol's interface direction before publishing any write.
    const auto checkInterfaceTarget = [&](const AccessRoot& root) {
        if (root.interfaceBase.empty()) return;
        const auto& iface = root.interfaceBase;
        const auto& member = root.interfaceMember;
        if (ctx.is_sequential) {
            throw CompilerError(
                "Assignment to interface member '" + iface + "." + member +
                "' inside a sequential block is not supported; register the value "
                "in a local flop and drive the member with a continuous assign", assignLoc);
        }
        if (const auto* port = lookupIfacePortView(ctx, iface)) {
            const auto dir = port->member_is_output.find(member);
            if (dir != port->member_is_output.end() && !dir->second) {
                throw CompilerError(
                    "Cannot drive interface member '" + iface + "." + member +
                    "': it is an input of modport '" + port->modport_name +
                    "' of interface '" + port->interface_name + "'", assignLoc);
            }
        }
    };

    if (left && left->kind == SyntaxKind::ConcatenationExpression) {
        struct Element {
            std::string name;
            WriteSelection selection;
            bool plain;
        };
        std::vector<Element> elements;
        int totalWidth = 0;
        std::function<void(const ExpressionSyntax&)> collect = [&](const ExpressionSyntax& expr) {
            if (expr.kind == SyntaxKind::ConcatenationExpression) {
                for (const auto* operand : expr.as<ConcatenationExpressionSyntax>().expressions) collect(*operand);
                return;
            }
            const auto path = parseAccessPath(expr, ctx);
            if (path.root.name.empty() || !path.root.package.empty()) {
                throw CompilerError("Invalid LHS concatenation element", resolveSourceLoc(expr, ctx.sm));
            }
            checkInterfaceTarget(path.root);
            auto selection = resolveWriteSelection(path, path.root.name, assignLoc, ctx);
            if (selection.staticSegments.empty() || !selection.currentSelectedType ||
                selection.currentSelectedType->hasUnpackedDimensions() ||
                selection.currentSelectedType->isUnpackedStruct()) {
                throw CompilerError("LHS concatenation requires a static packed target",
                                    resolveSourceLoc(expr, ctx.sm));
            }
            totalWidth = checkedTypeWidth(
                static_cast<int64_t>(totalWidth) + selection.currentSelectedType->packedElementWidth(),
                assignLoc);
            const bool plain = expr.kind == SyntaxKind::IdentifierName &&
                               !selection.currentSelectedType->usesAggregateStorage();
            elements.push_back({path.root.name, std::move(selection), plain});
        };
        collect(*left);
        if (rhsChainNeedsTarget) {
            RHSvalue = buildScalarInContext(right, Type::makeInteger(totalWidth, false), ctx);
        } else if (rhsNeedsAssignmentPatternContext) {
            RHSvalue = buildExprValue(right, ctx);
        }
        if (RHSvalue.value().type.hasPackedStructBase() && !RHSvalue.value().type.hasUnpackedDimensions()) {
            RHSvalue = scalarizeExprValue(std::move(RHSvalue.value()), assignLoc, ctx);
        }
        if (!RHSvalue.value().scalar || RHSvalue.value().type.isUnpackedStruct() ||
            RHSvalue.value().type.hasUnpackedDimensions()) {
            throw CompilerError("LHS concatenation requires a packed RHS", assignLoc);
        }
        if (RHSvalue.value().fill_literal || RHSvalue.value().type.packedElementWidth() < totalWidth) {
            RHSvalue = coerceAssignmentExprToWidth(
                ctx, RHSvalue.value(), Type::makeInteger(totalWidth, false), assignLoc);
        }

        // One statement is one driver, so write state cannot see a bit named twice.
        struct Claim { int64_t low, high; bool plain; };
        std::map<std::string, std::vector<Claim>> claimed;
        for (const auto& elem : elements) {
            for (const auto& [part, leaf] : elem.selection.staticSegments) {
                const Claim bits{part.leafLow, part.leafLow + part.width - 1, elem.plain};
                for (const auto& other : claimed[leaf.name]) {
                    if (!(bits.plain && other.plain) &&
                        bits.low <= other.high && other.low <= bits.high) {
                        throw CompilerError("Concatenation target names a bit of '" + leaf.name +
                                            "' more than once", assignLoc);
                    }
                }
                claimed[leaf.name].push_back(bits);
            }
        }

        const bool projectConcat = RHSvalue.value().scalar->kind() == DFGOp::CONCAT &&
            std::ranges::any_of(elements, [](const Element& elem) { return !elem.plain; });
        int64_t bitOffset = totalWidth;
        for (const auto& elem : elements) {
            bitOffset -= elem.selection.currentSelectedType->packedElementWidth();
            for (const auto& [part, leaf] : elem.selection.staticSegments) {
                const int64_t low = bitOffset + part.valueLow;
                DFGNode* slice;
                if (projectConcat) {
                    slice = sliceWriteSegment(ctx, RHSvalue.value().scalar, low, part.width, assignLoc);
                } else {
                    auto* highConst = ctx.graph.constant(low + part.width - 1);
                    highConst->loc = assignLoc;
                    auto* lowConst = ctx.graph.constant(low);
                    lowConst->loc = assignLoc;
                    slice = ctx.graph.slice(RHSvalue.value().scalar, highConst, lowConst);
                    slice->loc = assignLoc;
                    if (elem.selection.hasRangeSelect) {
                        slice->value_width = static_cast<int>(part.width);
                    }
                }
                const auto name = seqWriteName(elem.name, leaf.name.substr(elem.name.size()));
                if (elem.selection.hasRangeSelect) {
                    writePartialTargetSlice(ctx, name, leaf.leaf_type,
                                            part.leafLow + part.width - 1, part.leafLow, slice, assignLoc);
                } else {
                    writeTarget(name, slice);
                }
            }
        }
        if (ctx.is_sequential) {
            for (const auto& elem : elements) recordFlopTriggerFact(ctx, flopTriggersKey(elem.name), assignLoc);
        }
        return;
    }

    const auto path = left ? parseAccessPath(*left, ctx) : AccessPath{};
    const std::string baseName = left ? path.root.name : *netTarget;
    if (left && (baseName.empty() || !path.root.package.empty())) {
        throw CompilerError("Left can only be variable name: " + std::string(toString(left->kind)),
                            assignLoc);
    }
    checkInterfaceTarget(path.root);

    if (path.steps.empty()) {
        if (const auto* declaredType = lookupDeclaredType(baseName, ctx, assignLoc);
            declaredType && declaredType->hasUnpackedDimensions()) {
            // Deferred assignment patterns are normally built after full LHS
            // normalization, but this whole-array path returns early — build
            // the RHS against the declared array type here.
            if (rhsNeedsAssignmentPatternContext) {
                RHSvalue = buildValueForTargetType(
                    right, *declaredType, ctx, assignLoc, false);
                RHSexprNode = RHSvalue.value().scalar;
            } else if (rhsChainNeedsTarget) {
                RHSvalue = buildExprValue(right, ctx);
                RHSexprNode = RHSvalue.value().scalar;
            }
            if (!sameUnpackedShape(declaredType->unpackedRanges(), RHSvalue.value().type.unpackedRanges(),
                                   RHSvalue.value().range_value) ||
                    RHSvalue.value().leaves.size() != aggregateValueLeafCount(*declaredType)) {
                throw CompilerError("Whole-array assignment shape mismatch (dims/leaf count)", assignLoc);
            }

            if (!typeContainsStructValue(*declaredType)) {
                if (RHSvalue.value().leaf_types.size() != RHSvalue.value().leaves.size()) {
                    throw CompilerError("[BUG] whole-array assignment RHS has no per-leaf types",
                                        assignLoc);
                }
                std::vector<ExprValue> leafValues;
                for (size_t i = 0; i < RHSvalue.value().leaves.size(); ++i) {
                    leafValues.push_back(ExprValue{
                        .type = RHSvalue.value().leaf_types[i],
                        .scalar = RHSvalue.value().leaves[i], .leaves = {}, .leaf_paths = {}});
                }
                connectWholeUnpackedArray(baseName, *declaredType, leafValues);
                return;
            }

            const Type elementType = declaredType->withoutUnpackedDimensions();
            const auto suffixes = unpackedIndexSuffixes(*declaredType);
            std::vector<AggregateLeafBinding> elementPlan;
            collectAggregateLeafPlan(elementType, "", {}, elementPlan);
            const size_t leavesPerElement = elementPlan.size();
            if (leavesPerElement == 0 ||
                RHSvalue.value().leaves.size() != suffixes.size() * leavesPerElement) {
                throw CompilerError("Whole-array assignment shape mismatch (element plan)", assignLoc);
            }

            for (size_t i = 0; i < suffixes.size(); ++i) {
                std::string lhsBase = baseName + suffixes[i];
                std::vector<AggregateLeafBinding> lhsPlan;
                collectAggregateLeafPlan(elementType, lhsBase, {}, lhsPlan);
                if (lhsPlan.size() != leavesPerElement) {
                    throw CompilerError("Whole-array assignment shape mismatch (lhs plan)", assignLoc);
                }

                for (size_t j = 0; j < leavesPerElement; ++j) {
                    const size_t rhsIndex = i * leavesPerElement + j;
                    ExprValue rhsLeafValue{
                        .type = RHSvalue.value().leaf_types.at(rhsIndex),
                        .scalar = RHSvalue.value().leaves[rhsIndex],
                        .leaves = {},
                        .leaf_paths = {},
                    };
                    DFGNode* rhsLeaf = coerceAssignmentExprToWidth(
                        ctx, rhsLeafValue, lhsPlan[j].leaf_type, assignLoc).scalar;

                    writeTarget(lhsPlan[j].name + (ctx.is_sequential ? ".d" : ""), rhsLeaf);
                }
            }

            if (ctx.is_sequential) {
                recordFlopTriggerFact(ctx, flopTriggersKey(baseName), assignLoc);
            }
            return;
        }
    }

    auto selection = resolveWriteSelection(path, baseName, assignLoc, ctx);
    auto& [indexSuffix, hasRangeSelect, rangeHigh, rangeLow, currentSelectedType,
           indexedTargetType, inUnionView, hasDynamicBitSelect, hasDynamicRangeSelect,
           dynamicStep, dynamicBeforeType, dynamicBase, dynamicTargetType, structArrayRange,
           staticSegments, unpackedArrayRange, claimSegments, dynamicPlace, dynamicRoot] = selection;
    for (const auto& [part, leaf] : claimSegments) {
        const auto name = seqWriteName(baseName, leaf.name.substr(baseName.size()));
        claimWriteSlice(ctx, writeKey(ctx, name, assignLoc), part.leafLow,
                        part.leafLow + part.width - 1, assignLoc);
    }
    DFGNode* dynamicIndexNode = nullptr;
    std::optional<Type> dynamicIndexType;
    std::optional<ExprValue> firstRuntimeIndex;
    if (hasDynamicBitSelect || hasDynamicRangeSelect) {
        ExprValue indexValue = buildScalarExprValue(dynamicStep.index, ctx);
        dynamicIndexNode = indexValue.scalar;
        dynamicIndexType = indexValue.type;
        // The shift-based form cannot transfer the in-range lanes of an
        // upward window whose low endpoint is below the declared range.
        const bool clipsLow = dynamicStep.op == SelectOp::IndexedUp && dynamicStep.count > 1 &&
                              runtimeIndexLowerBound(indexValue) < dynamicStep.dimension.right;
        const bool mayWrap = dynamicStep.dimension.right < 0 &&
                             !isSigned(dynamicIndexType.value()) && dynamicIndexType->packedElementWidth() >= 32;
        if (hasDynamicRangeSelect && (clipsLow || mayWrap)) {
            firstRuntimeIndex = std::move(indexValue);
            hasDynamicRangeSelect = false;
        }
        if (hasDynamicRangeSelect && dynamicStep.dimension.right != 0) {
            // Subtract at (at least) 32 bits, result signed so the base may go negative.
            DFGNode* wideIndex = indexAtCompareWidth(ctx, dynamicIndexNode, dynamicIndexType.value(),
                                                     std::abs(static_cast<int64_t>(dynamicStep.dimension.right)),
                                                     32, assignLoc);
            const int subWidth = wideIndex->width();
            dynamicIndexNode = ctx.graph.sub(
                wideIndex, constantAtWidth(ctx, dynamicStep.dimension.right, subWidth, assignLoc));
            dynamicIndexNode->value_width = subWidth;
            dynamicIndexType = Type::makeInteger(subWidth, true);
            dynamicIndexNode->loc = assignLoc;
        }
    }

    const auto& assignmentTargetType = currentSelectedType;
    if (rhsNeedsAssignmentPatternContext) {
        auto isPackedArrayTarget = [&]() {
            return assignmentTargetType && !assignmentTargetType->hasStructBase() &&
                   !assignmentTargetType->hasUnpackedDimensions() &&
                   assignmentTargetType->hasPackedDimensions();
        };
        if ((!hasRangeSelect || inUnionView) && assignmentTargetType &&
            (typeContainsStructValue(*assignmentTargetType) || isPackedArrayTarget() ||
             unpackedArrayRange || assignmentTargetType->isUnion())) {
            RHSvalue = buildValueForTargetType(
                right,
                *assignmentTargetType,
                ctx,
                assignLoc,
                false);
            RHSexprNode = RHSvalue.value().scalar;
        } else if (right->kind == SyntaxKind::AssignmentPatternExpression) {
            throw CompilerError(
                "Assignment patterns are only supported for whole unpacked arrays or struct literals",
                assignLoc);
        } else {
            RHSvalue = buildExprValue(right, ctx);
            RHSexprNode = RHSvalue.value().scalar;
        }
    }
    if (rhsChainNeedsTarget) {
        if (assignmentTargetType && assignmentTargetType->packedElementWidth() > 0 &&
            !assignmentTargetType->hasStructBase() && !assignmentTargetType->hasUnpackedDimensions() &&
            !assignmentTargetType->isEnum()) {
            RHSvalue = buildScalarInContext(right, *assignmentTargetType, ctx);
        } else if (assignmentTargetType && (!hasRangeSelect || inUnionView) && assignmentTargetType->hasPackedStructBase() &&
                   !assignmentTargetType->hasUnpackedDimensions() &&
                   (right->kind != SyntaxKind::ConditionalExpression ||
                    conditionalHasChainArm(right->as<ConditionalExpressionSyntax>()))) {
            // (a bare `c ? x : y` of leaves keeps the struct-conditional path below)
            RHSvalue = buildValueForTargetType(right, *assignmentTargetType, ctx, assignLoc, false);
        } else if (!assignmentTargetType) {
            throw CompilerError("Cannot determine the assignment target type of '" + baseName +
                                    "' for a context-determined right-hand side",
                                assignLoc);
        } else {
            RHSvalue = buildExprValue(right, ctx);
        }
        RHSexprNode = RHSvalue.value().scalar;
    }
    if (dynamicPlace && !hasDynamicBitSelect && !hasDynamicRangeSelect) {
        writeRuntimePlace(*dynamicRoot, *dynamicPlace, baseName, RHSvalue.value(),
                          structArrayRange || unpackedArrayRange, inUnionView,
                          firstRuntimeIndex ? &*firstRuntimeIndex : nullptr, assignLoc, ctx);
        if (ctx.is_sequential) recordFlopTriggerFact(ctx, flopTriggersKey(baseName), assignLoc);
        return;
    }
    if (!hasRangeSelect && !hasDynamicBitSelect && !hasDynamicRangeSelect &&
            !inUnionView && assignmentTargetType &&
            (assignmentTargetType->usesElementLeaves() || typeContainsStructValue(*assignmentTargetType))) {
        if (ctx.is_sequential && !isFlopName(baseName)) {
            throw CompilerError(
                std::format("{} NOT a flop and assigned on seq. block", baseName),
                assignLoc);
        }
        std::vector<AggregateLeafBinding> lhsPlan;
        std::string lhsBase = baseName + indexSuffix;
        if (staticSegments.empty()) {
            collectAggregateLeafPlan(*assignmentTargetType, lhsBase, {}, lhsPlan);
        } else {
            for (const auto& segment : staticSegments) lhsPlan.push_back(segment.leaf);
        }

        const bool outerBySize = structArrayRange || unpackedArrayRange || RHSvalue.value().range_value;
        bool matches = sameAggregateStructTypedefShape(*assignmentTargetType, RHSvalue.value().type, outerBySize);
        if (assignmentTargetType->hasUnpackedDimensions()) {
            const auto& lhsDims = assignmentTargetType->unpackedRanges();
            const auto& rhsDims = RHSvalue.value().type.unpackedRanges();
            if (!sameUnpackedShape(lhsDims, rhsDims, outerBySize) ||
                    RHSvalue.value().leaves.size() != lhsPlan.size()) {
                throw CompilerError("Whole-array assignment shape mismatch (dims/leaf count)", assignLoc);
            }
            if (!typeContainsStructValue(*assignmentTargetType) &&
                !typeContainsStructValue(RHSvalue.value().type)) {
                matches = true;
                // A port or output argument needs equivalent element types (§7.6).
                if (prebuiltRhs && assignmentTargetType->packedElementWidth() != RHSvalue.value().type.packedElementWidth()) {
                    throw CompilerError(std::format(
                        "Array element widths differ: {}-bit source, {}-bit target",
                        RHSvalue.value().type.packedElementWidth(), assignmentTargetType->packedElementWidth()), assignLoc);
                }
            }
        }
        if (!matches || RHSvalue.value().leaves.empty()) {
            if (typeContainsStructValue(RHSvalue.value().type) &&
                    !sameAggregateStructTypedefShape(*assignmentTargetType, RHSvalue.value().type, outerBySize)) {
                throw CompilerError(
                    "whole-struct assignment requires matching typedef names",
                    assignLoc);
            }
            if (assignmentTargetType->hasStructBase() && !assignmentTargetType->hasPackedStructBase()) {
                throw CompilerError(
                    "an integral value cannot be assigned to unpacked struct '" +
                        assignmentTargetType->structInfo().type_name + "' (IEEE 1800-2023 7.2.1)",
                    assignLoc);
            }
            // RHS is a scalar (integer or struct cast) bit-compatible with a packed struct LHS.
            // Slice it into per-field SLICE nodes, MSB-first (declaration order).
            if (!RHSvalue.value().scalar) {
                throw CompilerError("struct/vector assignment is not supported", assignLoc);
            }
            if (right && assignmentTargetType->hasPackedStructBase() && assignmentTargetType->hasPackedDimensions() &&
                RHSvalue.value().type.packedElementWidth() < assignmentTargetType->packedElementWidth()) {
                const auto* operand = right;
                while (operand->kind == SyntaxKind::ParenthesizedExpression) {
                    operand = operand->as<ParenthesizedExpressionSyntax>().expression;
                }
                if (operand->kind == SyntaxKind::ConcatenationExpression ||
                    operand->kind == SyntaxKind::MultipleConcatenationExpression) {
                    throw CompilerError(
                        "Concatenation narrower than its packed struct-array target is not supported",
                        assignLoc);
                }
            }
            // A port or output argument narrower than its target is extended as by any
            // assignment (IEEE 1800-2023 23.3.3).
            if (prebuiltRhs && assignmentTargetType->hasPackedStructBase() &&
                    RHSvalue.value().type.packedElementWidth() < assignmentTargetType->packedElementWidth()) {
                RHSvalue = coerceAssignmentExprToWidth(
                    ctx, RHSvalue.value(), Type::makeInteger(assignmentTargetType->packedElementWidth(), false), assignLoc);
            }
            // Compute each leaf's LSB offset inside the scalar.
            int64_t cursor = 0; // accumulates from LSB end
            std::vector<int64_t> lsbOffsets(lhsPlan.size());
            for (int64_t i = static_cast<int64_t>(lhsPlan.size()) - 1; i >= 0; --i) {
                lsbOffsets[i] = cursor;
                cursor += lhsPlan[i].leaf_type.packedElementWidth();
            }
            RHSvalue.value().leaves.resize(lhsPlan.size());
            RHSvalue.value().leaf_types.clear();
            for (size_t i = 0; i < lhsPlan.size(); ++i) {
                int64_t lo = lsbOffsets[i];
                int64_t hi = lo + lhsPlan[i].leaf_type.packedElementWidth() - 1;
                auto* loNode = ctx.graph.constant(lo);
                auto* hiNode = ctx.graph.constant(hi);
                auto* sliceNode = ctx.graph.slice(RHSvalue.value().scalar, hiNode, loNode);
                sliceNode->value_width = lhsPlan[i].leaf_type.packedElementWidth();
                sliceNode->loc = assignLoc;
                RHSvalue.value().leaves[i] = sliceNode;
                RHSvalue.value().leaf_types.push_back(lhsPlan[i].leaf_type);
            }
        }

        if (RHSvalue.value().leaves.size() != lhsPlan.size()) {
            throw CompilerError("Whole-array assignment shape mismatch (struct leaves)", assignLoc);
        }
        if (RHSvalue.value().leaf_types.size() != lhsPlan.size()) {
            throw CompilerError("[BUG] aggregate assignment RHS has no per-leaf types", assignLoc);
        }

        for (size_t i = 0; i < lhsPlan.size(); ++i) {
            ExprValue rhsLeafValue{
                .type = RHSvalue.value().leaf_types.at(i),
                .scalar = RHSvalue.value().leaves[i],
                .leaves = {},
                .leaf_paths = {},
            };
            DFGNode* rhsLeaf = coerceAssignmentExprToWidth(
                ctx, rhsLeafValue, lhsPlan[i].leaf_type, assignLoc).scalar;

            writeTarget(lhsPlan[i].name + (ctx.is_sequential ? ".d" : ""), rhsLeaf);
        }

        if (ctx.is_sequential) {
            recordFlopTriggerFact(ctx, flopTriggersKey(baseName), assignLoc);
        }
        return;
    }

    if (!RHSexprNode &&
            typeContainsStructValue(RHSvalue.value().type) &&
            (inUnionView || !assignmentTargetType ||
             !typeContainsStructValue(*assignmentTargetType))) {
        // Struct RHS assigned to a scalar LHS: concatenate field leaves MSB-first.
        if (RHSvalue.value().type.hasStructBase() && !RHSvalue.value().type.hasPackedStructBase()) {
            throw CompilerError(
                "an unpacked struct cannot be assigned to a packed vector (IEEE 1800-2023 7.2.1)",
                assignLoc);
        }
        if (RHSvalue.value().leaves.empty()) {
            throw CompilerError("struct/vector assignment is not supported", assignLoc);
        }
        RHSexprNode = ctx.graph.concat(RHSvalue.value().leaves);
        RHSexprNode->value_width = RHSvalue.value().type.packedElementWidth();
        RHSexprNode->loc = assignLoc;
    }

    if (!RHSexprNode) {
        throw CompilerError("Array-valued expression used for scalar assignment", assignLoc);
    }

    if (assignmentTargetType && assignmentTargetType->packedElementWidth() > 0) {
        RHSvalue.value().scalar = RHSexprNode;
        // A struct value assigned to an integral target is read as an unsigned integral vector.
        if (typeContainsStructValue(RHSvalue.value().type)) {
            RHSvalue.value().type = Type::makeInteger(RHSvalue.value().type.packedElementWidth(), false);
        }
        const Type conversionType = inUnionView && assignmentTargetType->hasPackedStructBase()
            ? Type::makeInteger(assignmentTargetType->packedElementWidth(), false) : *assignmentTargetType;
        RHSvalue = coerceAssignmentExprToWidth(ctx, RHSvalue.value(), conversionType, assignLoc);
        RHSexprNode = RHSvalue.value().scalar;
    }

    // Dynamic element LHS select: var[dyn_idx] = rhs (an element is `stride` bits wide).
    // For each valid index k, emit MUX(dyn_idx == k, rhs, prev_element_k); an out-of-range
    // index matches no arm and writes nothing (IEEE 1800 §11.5.1). Cost is O(elems), with one
    // constant compare per valid index regardless of the index width. The pieces are then
    // CONCATed MSB-first to drive the full target.
    if (hasDynamicBitSelect) {
        const std::string outputName = seqWriteName(baseName, indexSuffix);

        // Get the current driver (may come from a whole assignment or a materialized partial state).
        const TargetKey outputKey = writeKey(ctx, outputName, assignLoc);
        requireWholeBeforeDynamicWrite(ctx, outputKey, outputName, assignLoc);
        DFGNode* currentDriver = envDriver(ctx, outputKey);
        if (!currentDriver && ctx.is_sequential) {
            currentDriver = lookupSequentialQNode(ctx, outputKey);
        }
        if (!currentDriver) {
            throw CompilerError(
                "Dynamic bit-select on LHS: no prior driver for " + outputName, assignLoc);
        }

        const Type& dynamicBitTargetType = dynamicTargetType.value();
        DFGNode* dynamicBitSelectorNode = dynamicIndexNode;
        const int64_t totalWidth = dynamicBitTargetType.packedElementWidth();
        const int64_t stride = dynamicStep.stride;

        auto sliceOf = [&](DFGNode* source, int64_t low, int64_t width) {
            auto* node = ctx.graph.slice(
                source, ctx.graph.constant(low + width - 1), ctx.graph.constant(low));
            node->value_width = static_cast<int>(width);
            node->loc = assignLoc;
            return node;
        };

        // Per-element MUX nodes keyed by the element's LSB offset.
        std::map<int64_t, DFGNode*> elementDrivers;
        const int64_t lowIndex = isSigned(dynamicIndexType.value())
            ? dynamicStep.lowIndex() : std::max<int64_t>(dynamicStep.lowIndex(), 0);
        const int64_t maxMagnitude = std::max({dynamicStep.highIndex(), -lowIndex - 1, int64_t{0}});
        DFGNode* eqIndexNode = indexAtCompareWidth(ctx, dynamicBitSelectorNode, dynamicIndexType.value(),
                                                   maxMagnitude, 1, assignLoc);
        const int eqWidth = eqIndexNode->width();
        for (int64_t k = lowIndex; k <= dynamicStep.highIndex(); ++k) {
            const int64_t offset = dynamicBase + std::llabs(k - dynamicStep.dimension.right) * stride;

            auto* condNode = ctx.graph.eq(eqIndexNode, constantAtWidth(ctx, k, eqWidth, assignLoc));
            condNode->value_width = 1;
            condNode->loc = assignLoc;

            auto* newElem = ctx.graph.mux(condNode, RHSexprNode, sliceOf(currentDriver, offset, stride));
            newElem->value_width = static_cast<int>(stride);
            newElem->loc = assignLoc;
            elementDrivers[offset] = newElem;
        }

        // Bits outside the dynamic window keep their previous value.
        std::vector<DFGNode*> parts;
        int64_t next = totalWidth;  // exclusive upper bound of what is still unassembled
        for (auto it = elementDrivers.rbegin(); it != elementDrivers.rend(); ++it) {
            const int64_t offset = it->first;
            if (offset + stride < next) {
                parts.push_back(sliceOf(currentDriver, offset + stride, next - (offset + stride)));
            }
            parts.push_back(it->second);
            next = offset;
        }
        if (next > 0) parts.push_back(sliceOf(currentDriver, 0, next));
        DFGNode* result = ctx.graph.concat(parts);
        result->value_width = dynamicBitTargetType.packedElementWidth();
        result->loc = assignLoc;

        // The result covers the whole target: commit through the single write path so live
        // partial-slice state is replaced rather than left stale.
        writeTarget(outputName, result);
        if (ctx.is_sequential) {
            recordFlopTriggerFact(ctx, flopTriggersKey(baseName), assignLoc);
        }
        return;
    }

    // Dynamic part-select on LHS: target[base +: width] = rhs or
    // target[base -: width] = rhs.
    // Per target bit i: selected_i = (i inside the selected window);
    // when selected, bit i takes the RHS bit shifted into position,
    // otherwise it keeps the previous value. The result covers the whole
    // target, so it is committed as an ordinary whole-target write.
    if (hasDynamicRangeSelect) {
        const std::string outputName = seqWriteName(baseName, indexSuffix);

        // Previous value: earlier accumulation in this block, else the flop's
        // old value for sequential targets.
        const TargetKey outputKey = writeKey(ctx, outputName, assignLoc);
        requireWholeBeforeDynamicWrite(ctx, outputKey, outputName, assignLoc);
        DFGNode* currentDriver = envDriver(ctx, outputKey);
        if (!currentDriver && ctx.is_sequential) {
            currentDriver = lookupSequentialQNode(ctx, outputKey);
        }
        if (!currentDriver) {
            throw CompilerError(
                "Dynamic part-select on LHS: no prior value for " + outputName, assignLoc);
        }

        const bool dynamicRangeIsAscending = dynamicStep.op == SelectOp::IndexedUp;
        const int64_t dynamicRangeWidth = dynamicStep.count;
        const Type& dynamicRangeTargetType = dynamicBeforeType.value();
        DFGNode* dynamicRangeBaseNode = dynamicIndexNode;
        const int64_t totalWidth = dynamicRangeTargetType.packedElementWidth();
        const Type bitType = Type::makeInteger(1, false);

        // Zero-extend the RHS with headroom of width-1 bits above the target
        // so a descending select (window low = base - width + 1, possibly
        // negative) can shift left by base and back right by width-1 without
        // losing top bits. Shift once, so per-bit new values are static
        // slices.
        const int64_t extWidth = totalWidth + dynamicRangeWidth - 1;
        DFGNode* wideValue = RHSexprNode;
        if (dynamicRangeWidth < extWidth) {
            auto* padNode = ctx.graph.constant(0);
            padNode->value_width = static_cast<int>(extWidth - dynamicRangeWidth);
            padNode->loc = assignLoc;
            wideValue = ctx.graph.concat(std::vector<DFGNode*>{padNode, RHSexprNode});
            wideValue->value_width = static_cast<int>(extWidth);
            wideValue->loc = assignLoc;
        }
        DFGNode* shifted = ctx.graph.shl(wideValue, dynamicRangeBaseNode);
        shifted->value_width = static_cast<int>(extWidth);
        shifted->loc = assignLoc;
        if (!dynamicRangeIsAscending && dynamicRangeWidth > 1) {
            shifted = ctx.graph.shr(shifted, ctx.graph.constant(dynamicRangeWidth - 1));
            shifted->value_width = static_cast<int>(extWidth);
            shifted->loc = assignLoc;
        }

        // Compare/add operands share one width wide enough for every literal and for
        // base + width without wrapping.
        const int64_t rangeMaxConst = totalWidth + dynamicRangeWidth;
        DFGNode* rangeBase = indexAtCompareWidth(
            ctx, dynamicRangeBaseNode, dynamicIndexType.value(), rangeMaxConst,
            dynamicIndexType->packedElementWidth() < 32 ? dynamicIndexType->packedElementWidth() + 1 : 1,
            assignLoc);
        const int rangeWidth = rangeBase->width();
        DFGNode* windowEnd = nullptr;
        if (dynamicRangeIsAscending) {
            windowEnd = ctx.graph.add(
                rangeBase, constantAtWidth(ctx, dynamicRangeWidth, rangeWidth, assignLoc));
            windowEnd->value_width = rangeWidth;
            windowEnd->loc = assignLoc;
        }

        // Per-bit muxes, assembled MSB-first. Out-of-range selected lanes
        // simply have no mux arm and therefore retain their previous value.
        std::vector<DFGNode*> parts;
        parts.reserve(static_cast<size_t>(totalWidth));
        for (int64_t i = totalWidth - 1; i >= 0; --i) {
            auto* idxConst = constantAtWidth(ctx, i, rangeWidth, assignLoc);

            // Ascending window is [base, base + width);
            // descending window is (base - width, base], phrased without
            // negative intermediates as base >= i && base < i + width.
            DFGNode* condA = nullptr;
            DFGNode* condB = nullptr;
            if (dynamicRangeIsAscending) {
                condA = ctx.graph.ge(idxConst, rangeBase);
                condB = ctx.graph.lt(idxConst, windowEnd);
            } else {
                condA = ctx.graph.ge(rangeBase, idxConst);
                condB = ctx.graph.lt(rangeBase,
                                     constantAtWidth(ctx, i + dynamicRangeWidth, rangeWidth, assignLoc));
            }
            condA->value_width = bitType.packedElementWidth();
            condA->loc = assignLoc;
            condB->value_width = bitType.packedElementWidth();
            condB->loc = assignLoc;
            auto* selected = ctx.graph.binaryOp(DFGOp::BITWISE_AND, condA, condB);
            selected->value_width = bitType.packedElementWidth();
            selected->loc = assignLoc;

            auto* newBit = ctx.graph.slice(shifted, idxConst, idxConst);
            newBit->value_width = bitType.packedElementWidth();
            newBit->loc = assignLoc;
            auto* storageIndex = ctx.graph.constant(dynamicBase + i);
            auto* prevBit = ctx.graph.slice(currentDriver, storageIndex, storageIndex);
            prevBit->value_width = bitType.packedElementWidth();
            prevBit->loc = assignLoc;

            auto* bitMux = ctx.graph.mux(selected, newBit, prevBit);
            bitMux->value_width = bitType.packedElementWidth();
            bitMux->loc = assignLoc;
            parts.push_back(bitMux);
        }
        DFGNode* result = ctx.graph.concat(parts);
        result->value_width = dynamicRangeTargetType.packedElementWidth();
        result->loc = assignLoc;

        // The result covers every bit of the target, so it is a whole-target
        // write: writeTarget keeps multi-driver conflict detection and any
        // live partial-slice state centralized, and branch merging sees an
        // ordinary whole driver.
        if (dynamicBase != 0 || totalWidth != dynamicTargetType->packedElementWidth()) {
            writePartialTargetSlice(ctx, outputName, dynamicTargetType.value(),
                                    dynamicBase + totalWidth - 1, dynamicBase, result, assignLoc);
        } else {
            writeTarget(outputName, result);
        }

        if (ctx.is_sequential) {
            recordFlopTriggerFact(ctx, flopTriggersKey(baseName), assignLoc);
        }
        return;
    }

    if (hasRangeSelect && staticSegments.size() > 1) {
        for (const auto& [part, leaf] : staticSegments) {
            auto* slice = sliceWriteSegment(ctx, RHSexprNode, part.valueLow, part.width, assignLoc);
            writePartialTargetSlice(ctx, seqWriteName(baseName, leaf.name.substr(baseName.size())),
                                    leaf.leaf_type, part.leafLow + part.width - 1, part.leafLow,
                                    slice, assignLoc);
        }
        if (ctx.is_sequential) recordFlopTriggerFact(ctx, flopTriggersKey(baseName), assignLoc);
        return;
    }

    // Range-select on LHS: canonical partial-write update
    if (hasRangeSelect) {
        const std::string outputName = seqWriteName(baseName, indexSuffix);

        if (!indexedTargetType) {
            throw CompilerError(
                "Could not resolve declared type for range-select target '" +
                baseName + indexSuffix + "'", assignLoc);
        }
        writePartialTargetSlice(ctx, outputName, *indexedTargetType, rangeHigh, rangeLow, RHSexprNode, assignLoc);
    } else {
        // Normal (non-range) assign path
        const auto name = seqWriteName(baseName, indexSuffix);
        if (ctx.inlineFormals && (right || compound) && assignmentTargetType && !inUnionView &&
            assignmentTargetType->baseKind() == TypeKind::Integer) {
            const auto key = writeKey(ctx, name, assignLoc);
            if (ctx.inlineFormals->formalIds.contains(key.sym)) {
                if (!prebuiltRhs) {
                    rememberInlineConstant(*ctx.inlineFormals, key, RHSexprNode, right,
                                           *assignmentTargetType, ctx);
                } else if (compound && RHSexprNode == prebuiltRhs->scalar &&
                           RHSexprNode->width() == assignmentTargetType->packedElementWidth()) {
                    rememberInlineCompound(*ctx.inlineFormals, key, RHSexprNode, *assignmentTargetType);
                }
            }
        }
        writeTarget(name, RHSexprNode);
    }

    // If the assign is sequential, set the triggers of the signal
    if (ctx.is_sequential) {
        recordFlopTriggerFact(ctx, flopTriggersKey(baseName), assignLoc);
    }
}

void resolveAssignExpression(const BinaryExpressionSyntax& assignExpr,
        ResolutionContext& ctx){
    resolveAssignImpl(assignExpr.left, assignExpr.right,
                      resolveSourceLoc(assignExpr, ctx.sm), ctx, nullptr, nullptr);
}

void resolveAssignToTarget(const ExpressionSyntax* left, const ExprValue& value,
        const SourceLoc& loc, ResolutionContext& ctx){
    if (!left || (!value.scalar && value.leaves.empty())) throw CompilerError("Null target or value in assignment to target", loc);
    resolveAssignImpl(left, nullptr, loc, ctx, &value, nullptr);
}

// A write origin identifies the elaborated driver: the same source text in
// different generate iterations (distinct instance_path) is a distinct driver.
static std::string scopedWriteOrigin(const ResolutionContext& ctx, std::string origin) {
    if (!ctx.instance_path.empty()) origin += "@" + ctx.instance_path;
    return origin;
}

// Net declaration assignment (`wire [3:0] x = expr;`): equivalent to
// `assign x = expr;` (IEEE 1800-2023 6.7.1 / 10.3.1).
static void resolveNetDeclAssign(const std::string& netName,
        const ExpressionSyntax* rhs,
        ResolutionContext& ctx){
    if (!rhs) throw CompilerError("Null net declaration initializer");
    const auto loc = resolveSourceLoc(*rhs, ctx.sm);
    ctx.is_sequential = false;
    ctx.current_write_origin = scopedWriteOrigin(
        ctx, std::format("net-decl-assign:{}", loc.str()));
    resolveAssignImpl(nullptr, rhs, loc, ctx, nullptr, &netName);
}

// Resolve a continuous assignment in-place on the shared DFG
void resolveAssignInPlace(
        const ContinuousAssignSyntax* syntax,
        ResolutionContext& ctx
    ){
    if (!syntax) throw CompilerError("Null pointer");
    if (syntax->strength) throw CompilerError("Strength statement not valid.",
                                               resolveSourceLoc(*syntax, ctx.sm));
    if (syntax->delay) throw CompilerError("Delay statement not valid.",
                                            resolveSourceLoc(*syntax, ctx.sm));

    ctx.is_sequential = false;
    auto assignLoc = resolveSourceLoc(*syntax, ctx.sm);

    size_t position = 0;
    for (const auto* assignExpr : syntax->assignments) {
        // Each assignment of a list is its own driver.
        ctx.current_write_origin = scopedWriteOrigin(
            ctx, std::format("continuous-assign:{}#{}", assignLoc.str(), position++));
        if (assignExpr->kind != SyntaxKind::AssignmentExpression) {
            throw CompilerError(
                "Expected assignment expression, got: " +
                std::string(toString(assignExpr->kind)),
                resolveSourceLoc(*assignExpr, ctx.sm));
        }

        const auto& binaryAssign = assignExpr->as<BinaryExpressionSyntax>();
        resolveAssignExpression(binaryAssign, ctx);
    }
}

// While active, a sequential block elaborates a statement that writes a local variable as a
// blocking write (locals are temporaries, not flops).
struct LocalWriteScope {
    ResolutionContext& ctx;
    bool active;
    LocalWriteScope(ResolutionContext& c, bool on) : ctx(c), active(on && c.is_sequential) {
        if (active) ctx.is_sequential = false;
    }
    ~LocalWriteScope() { if (active) ctx.is_sequential = true; }
    LocalWriteScope(const LocalWriteScope&) = delete;
    LocalWriteScope& operator=(const LocalWriteScope&) = delete;
};

// Declare the variables of a DataDeclaration inside a task/function body or a procedural block
// (always_comb / always @* / always_ff). A variable's lifetime is its own `static`/`automatic`
// keyword, else its enclosing subroutine's or block's (IEEE 1800-2023 6.21): subroutine bodies
// take the subroutine's effective lifetime (`subroutine_is_static`), procedural blocks are static. An automatic initializer is a whole-target write at the
// declaration, on every entry; a static initializer runs once (it would be storage), so it is
// an error, as is a static variable in always_ff.
static void declareProceduralLocals(const DataDeclarationSyntax& dataDecl, ResolutionContext& ctx) {
    bool isStatic = !ctx.is_subroutine_scope || ctx.subroutine_is_static;
    for (const auto& mod : dataDecl.modifiers) {
        if (mod.kind == slang::parsing::TokenKind::StaticKeyword) isStatic = true;
        if (mod.kind == slang::parsing::TokenKind::AutomaticKeyword) isStatic = false;
    }
    Type localType = resolveType(*dataDecl.type, ctx.params, ctx.constScope(), &ctx.pkgRegistry, &ctx.sm);
    for (auto* d : dataDecl.declarators) {
        Type declaredType = localType;
        auto unpacked = ResolveDimensions(d->dimensions, ctx.params, &ctx.pkgRegistry, &ctx.sm, ctx.constScope());
        dropLegacySingletonUnpackedDimension(unpacked);
        const SourceLoc declLoc = resolveSourceLoc(*d, ctx.sm);
        declaredType = composeType(std::move(declaredType), {}, unpacked, declLoc);
        std::string localName(d->name.valueText());
        if (isStatic && ctx.is_sequential) {
            throw CompilerError("Static variable declaration '" + localName +
                                "' in always_ff would be storage: declare it automatic", declLoc);
        }
        if (isStatic && d->initializer) {
            throw CompilerError("Initializer on static variable declaration '" + localName +
                                "': it runs once, not on each call", declLoc);
        }
        ctx.declareSymbol(localName, SymKind::SubroutineLocal, declaredType, SymbolTarget{}, declLoc);
        if (declaredType.usesAggregateStorage()) {
            declareLocalAggregateValue(ctx, localName, declaredType);
        }
        if (!d->initializer) continue;
        if (declaredType.hasUnpackedDimensions() || declaredType.isUnpackedStruct() ||
            declaredType.packedElementWidth() <= 0 ||
            declaredType.isArrayOfStructs()) {
            throw CompilerError("Initializer on automatic variable declaration '" + localName +
                                "' is supported only for scalar and single-struct variables", declLoc);
        }
        const ExpressionSyntax* init = d->initializer->expr;
        const SourceLoc initLoc = resolveSourceLoc(*init, ctx.sm);
        // Built exactly like the right side of a blocking assignment to the variable.
        ExprValue value = buildValueForTargetType(init, declaredType, ctx, initLoc, false);
        LocalWriteScope blocking(ctx, true);
        if (declaredType.hasStructBase()) {
            resolveAssignImpl(nullptr, nullptr, initLoc, ctx, &value, &localName);
        } else {
            writeWholeTarget(ctx, writeKey(ctx, localName, std::nullopt), value.scalar, initLoc);
        }
    }
}

// ============================================================================
// Subroutine inlining (automatic functions)
// ============================================================================

// Get the function name from a FunctionDeclarationSyntax
// The environment a function declared in `scope` evaluates its body in.
static SubroutineInfo lookupSubroutine(const ExpressionSyntax* nameExpr, const SourceLoc& loc,
                                      ResolutionContext& ctx, std::string* outFuncName) {
    const Symbol& sym = lookupSubroutineSymbol(nameExpr, loc, *ctx.symbols, ctx.current_scope,
                                               ctx.pkgRegistry);
    const Scope& declaring = ctx.symbols->scope(sym.scope);
    *outFuncName = declaring.kind == ScopeKind::Package ? declaring.package + "::" + sym.name
                                                        : sym.name;
    return {.decl = std::get<FunctionRef>(sym.target).decl,
            .decl_scope = declScopeOf(sym, *ctx.symbols, ctx.pkgRegistry, ctx.module_decl_scope)};
}

// Inline an automatic function call into the current DFG context.
// Returns the result DFGNode* (nullptr for void functions).
// The value of aggregate local `name` (a struct formal or return variable) of `sub`: every leaf
// must have been written, else the aggregate would carry the leaf's unwritten placeholder.
static ExprValue readLocalAggregate(ResolutionContext& sub, const std::string& name,
                                    const Type& type, const SourceLoc& loc,
                                    const std::string& what) {
    std::vector<AggregateLeafBinding> plan;
    collectAggregateLeafPlan(type, name, {}, plan);
    ExprValue value{.type = type, .scalar = nullptr, .leaves = {}, .leaf_paths = {}};
    for (const auto& leaf : plan) {
        DFGNode* node = readCurrent(sub, writeKey(sub, leaf.name, std::nullopt));
        if (!node) {
            throw CompilerError(what + " '" + leaf.name + "' not assigned in the function body",
                                loc);
        }
        if (auto unassigned = unassignedBits(sub, writeKey(sub, leaf.name, std::nullopt), leaf.name,
                                             &leaf.leaf_type, false, true)) {
            throwReadBeforeAssigned(*unassigned, unassigned->ranges, loc);
        }
        value.leaves.push_back(node);
        value.leaf_paths.push_back(leaf.path);
    }
    value.leaf_types = aggregateLeafTypes(type);
    return value;
}

SubroutineResult inlineSubroutineCall(
        const InvocationExpressionSyntax& invoc,
        ResolutionContext& ctx,
        std::optional<Type>* declaredReturn)
{
    // 1. Resolve function name
    std::string funcName;
    const auto callLoc = resolveSourceLoc(invoc, ctx.sm);
    const SubroutineInfo info = lookupSubroutine(invoc.left, callLoc, ctx, &funcName);
    const FunctionDeclarationSyntax* decl = info.decl;

    // 2. Recursion guard
    if (ctx.currently_inlining.count(funcName))
        throw CompilerError("Recursive functions not supported: " + funcName,
                            resolveSourceLoc(invoc, ctx.sm));

    // 3. Build sub-context: copy then reset mutable state. The body resolves names in the
    // scope where the function is declared and constants in that scope's parameters; only
    // the actuals (evaluated below with `ctx`) belong to the call site.
    // Symbols declared from here on are the call's own (formals, return variable, body locals).
    const SymbolId callSymbolMark = static_cast<SymbolId>(ctx.symbols->symbolCount());
    ResolutionContext sub = ctx.child(*info.decl_scope.params);
    InlineFormalValues inlineFormals;
    sub.inlineFormals = &inlineFormals;
    sub.current_scope = info.decl_scope.scope;
    sub.instance_path = sub.symbols->scope(info.decl_scope.scope).path;
    sub.local_aggregate_bindings.clear();
    sub.local_nodes.clear();
    // The body's writes go to the module's shared write environment, checked against the
    // caller's state exactly like the same statements written inline, under the caller's write
    // origin. Its locals are write states of their own symbols, with no Module target.
    sub.triggers = {};
    sub.is_sequential = false;
    sub.is_subroutine_scope = true;
    sub.subroutine_is_static = subroutineIsStatic(*decl);
    sub.currently_inlining.insert(funcName);
    sub.enterScope(ScopeKind::Function, sub.instance_path);
    sub.current_write_origin = ctx.current_write_origin;
    // The implicit return variable has the declared return type (IEEE 1800-2023 §13.4.1; an
    // omitted return type is implicit `logic`).
    std::optional<Type> returnVarType;
    if (decl->kind != SyntaxKind::TaskDeclaration) {
        const auto& returnType = *decl->prototype->returnType;
        if (returnType.kind != SyntaxKind::VoidType) {
            returnVarType = resolveType(returnType, sub.params, sub.constScope(), &sub.pkgRegistry,
                                        &sub.sm);
        }
    }
    if (declaredReturn) *declaredReturn = returnVarType;

    // 4. Bind formals to actual argument DFG nodes.
    std::vector<std::pair<std::string, const ExpressionSyntax*>> outputBindings;

    const auto formals = resolveFunctionFormals(*decl, sub.params, sub.constScope(),
                                                sub.pkgRegistry, sub.sm, callLoc, false);
    const auto actuals = matchFunctionArguments(invoc, *decl, formals, funcName, ctx.sm, false);

    for (size_t i = 0; i < formals.size(); ++i) {
        const auto& formal = formals[i];
        const ExpressionSyntax* actual = actuals[i];
        if (!actual) {
            throw CompilerError(
                "Missing argument '" + formal.name + "' in call to function '" + funcName + "'",
                resolveSourceLoc(invoc, ctx.sm));
        }

        // Formals are innermost-scope names of the body; their value is the bound actual
        // (a whole write of the formal's local state), typed by the formal's declared type.
        if (formal.direction == slang::parsing::TokenKind::InputKeyword &&
            formal.type.isStructType()) {
            // A struct formal is an aggregate local (leaf storage + leaf types). IEEE 1800-2023
            // §13.5: the actual is assigned to the formal, so it must be the same struct type or a
            // packed integral of the same width.
            const auto actualLoc = resolveSourceLoc(*actual, ctx.sm);
            const bool needsTarget =
                expressionNeedsAssignmentPatternContext(actual) ||
                (isContextChainRoot(actual) && formal.type.hasPackedStructBase() &&
                 (actual->kind != SyntaxKind::ConditionalExpression ||
                  conditionalHasChainArm(actual->as<ConditionalExpressionSyntax>())));
            ExprValue actualValue = needsTarget
                ? buildValueForTargetType(actual, formal.type, ctx, actualLoc, false)
                : buildExprValue(actual, ctx);
            if (!actualValue.leaves.empty()) {
                if (!actualValue.type.hasStructBase()) {
                    throw CompilerError("Cannot pass an array to struct formal '" + formal.name +
                                        "' of function '" + funcName + "'", actualLoc);
                }
            } else if (!actualValue.scalar || actualValue.type.hasUnpackedDimensions() ||
                       actualValue.type.hasStructBase() || !formal.type.hasPackedStructBase() ||
                       actualValue.type.packedElementWidth() != formal.type.packedElementWidth()) {
                throw CompilerError(
                    "Argument for struct formal '" + formal.name + "' of function '" + funcName +
                    (formal.type.isUnpackedStruct()
                         ? "' must be a value of unpacked struct '" +
                               formal.type.structInfo().type_name + "'"
                         : "' must be the same struct type or a packed integral of the same width (" +
                               std::to_string(formal.type.packedElementWidth()) + " bits)"), actualLoc);
            }
            const auto id = sub.declareSymbol(
                formal.name, SymKind::SubroutineLocal, formal.type, SymbolTarget{}, formal.loc);
            inlineFormals.formalIds.insert(id);
            declareLocalAggregateValue(sub, formal.name, formal.type);
            resolveAssignImpl(nullptr, nullptr, actualLoc, sub, &actualValue, &formal.name);
            if (!ctx.in_unevaluated_operand &&
                (actualValue.leaves.empty() ||
                 std::ranges::any_of(actualValue.leaves,
                     [](const DFGNode* node) { return node->kind() != DFGOp::CONST; }))) {
                try {
                    const auto value = evaluateConstantValue(actual, formal.type, ctx.params,
                        ctx.pkgRegistry, ctx.inlineValueScope().withoutFunctionCalls(), ctx.sm);
                    const auto leaves = flattenConstantToLeaves(value, formal.type, actualLoc);
                    std::vector<AggregateLeafBinding> plan;
                    collectAggregateLeafPlan(formal.type, "", {}, plan);
                    for (size_t leaf = 0; leaf < plan.size(); ++leaf) {
                        const TargetKey key{.sym = id, .leaf = plan[leaf].name};
                        const auto* node = readCurrent(sub, key);
                        if (!node) throw CompilerError("Missing bound struct formal leaf", actualLoc);
                        const auto words = leaves.at(leaf).words();
                        inlineFormals.constants.emplace(std::pair{key, node},
                            ConstantValue::bitWords(plan[leaf].leaf_type, {words.begin(), words.end()}));
                    }
                } catch (const NotConstant&) {
                    // A runtime aggregate already has its per-leaf drivers.
                }
            }
            continue;
        }
        if (formal.direction == slang::parsing::TokenKind::InputKeyword) {
            // IEEE 1800-2023 §13.5: an input actual is assigned to the formal, so a scalar
            // integral actual is converted to the formal's type (truncated, or extended by the
            // actual's sign) and the formal's value and node agree on width.
            // A chain actual is evaluated at the formal's width (§11.6.1), so `f(ua8 + 8'd1)`
            // into an 8-bit formal truncates the carry.
            ExprValue actualValue =
                ((formal.type.baseKind() == TypeKind::Integer || formal.type.baseKind() == TypeKind::Union) &&
                 !formal.type.hasUnpackedDimensions() && formal.type.packedElementWidth() > 0 &&
                 isContextChainRoot(actual))
                    ? buildScalarInContext(actual, formal.type, ctx)
                    : buildScalarExprValue(actual, ctx);
            Type boundType = formal.type;
            const bool integralScalar =
                (formal.type.baseKind() == TypeKind::Integer || formal.type.baseKind() == TypeKind::Union) &&
                !formal.type.hasUnpackedDimensions() &&
                (actualValue.type.baseKind() == TypeKind::Integer || actualValue.type.baseKind() == TypeKind::Union) &&
                !actualValue.type.hasUnpackedDimensions();
            if (formal.type.hasStructBase()) {
                // Struct arrays are bound flattened: the formal takes the flattened actual's type.
                boundType = actualValue.type;
            } else if (integralScalar && actualValue.type.packedElementWidth() != formal.type.packedElementWidth()) {
                actualValue = convertScalarWidth(std::move(actualValue), formal.type.packedElementWidth(),
                                                 isSigned(formal.type), ctx,
                                                 resolveSourceLoc(*actual, ctx.sm));
            }
            const auto id = sub.declareSymbol(
                formal.name, SymKind::SubroutineLocal, boundType, SymbolTarget{}, formal.loc);
            if (formal.type.hasStructBase()) sub.flattened_struct_array_symbols.insert(id);
            const auto key = writeKey(sub, formal.name, std::nullopt);
            if (integralScalar) {
                inlineFormals.formalIds.insert(id);
                rememberInlineConstant(inlineFormals, key, actualValue.scalar, actual, boundType, ctx);
            }
            writeWholeTarget(sub, key, actualValue.scalar, resolveSourceLoc(*actual, ctx.sm));
            continue;
        }
        sub.declareSymbol(formal.name, SymKind::SubroutineLocal, formal.type, SymbolTarget{},
                          formal.loc);
        if (formal.direction == slang::parsing::TokenKind::OutputKeyword &&
            formal.type.isStructType()) {
            declareLocalAggregateValue(sub, formal.name, formal.type);
        }
        if (formal.direction == slang::parsing::TokenKind::OutputKeyword) {
            outputBindings.emplace_back(formal.name, actual);
        } else if (formal.direction == slang::parsing::TokenKind::InOutKeyword) {
            throw CompilerError(
                "inout ports not supported: " + formal.name,
                resolveSourceLoc(invoc, ctx.sm));
        } else if (formal.direction == slang::parsing::TokenKind::RefKeyword) {
            throw CompilerError(
                "ref ports not supported: " + formal.name,
                resolveSourceLoc(invoc, ctx.sm));
        }
    }

    // 5. Elaborate body items
    std::string retName = getFuncName(*decl);
    if (returnVarType) {
        // A single-struct return variable is an aggregate local (leaf storage + leaf types);
        // struct arrays stay the flattened unsigned integer.
        const Type retVarType = returnVarType->isArrayOfStructs()
                                    ? Type::makeInteger(returnVarType->packedElementWidth(), false)
                                    : *returnVarType;
        const auto id = sub.declareSymbol(retName, SymKind::SubroutineLocal, retVarType, SymbolTarget{},
                                          resolveSourceLoc(*decl->prototype, sub.sm));
        if (returnVarType->isArrayOfStructs()) {
            sub.flattened_struct_array_symbols.insert(id);
        }
        if (returnVarType->isStructType()) {
            declareLocalAggregateValue(sub, retName, retVarType);
        }
    }
    sub.current_return_var = returnVarType ? retName : "";
    if (ctx.in_unevaluated_operand) {
        // The call is never evaluated ($bits operand): only its type is used. The callee is
        // resolved and the actuals above are built (an invalid one is an error), but the body is
        // not inlined and no output is copied out, so nothing is written. The value is an X
        // placeholder of the declared return type.
        for (const auto& binding : outputBindings) {
            if (binding.second->kind != SyntaxKind::IdentifierName)
                throw CompilerError("Output argument must be a simple identifier", callLoc);
            // The actual must be a writable variable, as on the normal write path: an undeclared
            // name, a constant (parameter, localparam, genvar, enum member, loop variable) or a
            // module input port is an error. Nothing is written, so aggregates (struct, array),
            // flops and generate-scope variables are accepted by their declaring symbol.
            const std::string actualName(
                binding.second->as<IdentifierNameSyntax>().identifier.valueText());
            const Symbol* actualSym = ctx.symbols->lookup(
                ctx.current_scope, actualName, resolveSourceLoc(*binding.second, ctx.sm));
            bool writable = actualSym != nullptr;
            if (actualSym) {
                switch (actualSym->kind) {
                    case SymKind::Param: case SymKind::Localparam: case SymKind::Genvar:
                    case SymKind::EnumMember: case SymKind::LoopVar: case SymKind::Typedef:
                    case SymKind::Function:
                    case SymKind::Task:
                        writable = false;
                        break;
                    default:
                        break;
                }
                if (const auto* ref = std::get_if<ModuleNodeRef>(&actualSym->target)) {
                    if (findInputNode(*ctx.thisModule, ref->name)) writable = false;
                }
            }
            if (!writable) throw CompilerError("Cannot assign to undeclared: " + actualName, callLoc);
        }
        DFGNode* placeholder = nullptr;
        std::optional<ExprValue> aggregatePlaceholder;
        if (returnVarType && returnVarType->isStructType()) {
            std::vector<AggregateLeafBinding> plan;
            collectAggregateLeafPlan(*returnVarType, "", {}, plan);
            ExprValue value{.type = *returnVarType, .scalar = nullptr, .leaves = {},
                            .leaf_paths = {}};
            for (const auto& leaf : plan) {
                DFGNode* leafX = ctx.graph.x(leaf.leaf_type.packedElementWidth());
                leafX->loc = callLoc;
                value.leaves.push_back(leafX);
                value.leaf_paths.push_back(leaf.path);
            }
            value.leaf_types = aggregateLeafTypes(*returnVarType);
            aggregatePlaceholder = std::move(value);
        } else if (returnVarType) {
            placeholder = ctx.graph.x(returnVarType->packedElementWidth());
            placeholder->loc = callLoc;
        }
        auto& env = *ctx.write_env;
        for (auto it = env.targets.begin(); it != env.targets.end();) {
            it = it->first.sym >= callSymbolMark ? env.targets.erase(it) : std::next(it);
        }
        for (auto it = env.arm_written.begin(); it != env.arm_written.end();) {
            it = it->first.sym >= callSymbolMark ? env.arm_written.erase(it) : std::next(it);
        }
        return SubroutineResult{placeholder, std::move(aggregatePlaceholder)};
    }
    // The flag is an internal write target. Its type resolves by ID and it has no Module node.
    sub.returned_key = TargetKey{.sym = sub.symbols->declare(sub.current_scope, "",
        SymKind::SubroutineLocal, Type::makeInteger(1, false), SymbolTarget{}, callLoc), .leaf = ""};
    sub.not_returned = ctx.graph.constant(BitVectorValue::fromI64(0, 1, false));
    sub.returned = ctx.graph.constant(BitVectorValue::fromI64(1, 1, false));
    sub.not_returned->value_width = sub.returned->value_width = 1;
    writeWholeTarget(sub, *sub.returned_key, sub.not_returned, callLoc);
    resolveStatementSequence(decl->items.begin(), decl->items.end(), sub, [&](const SyntaxNode* item) {
        if (item->kind == SyntaxKind::DataDeclaration) {
            declareProceduralLocals(item->as<DataDeclarationSyntax>(), sub);
        } else {
            resolveStatementInPlace(&item->as<StatementSyntax>(), sub);
        }
    });
    DFGNode* result = nullptr;
    if (returnVarType && !returnVarType->isStructType()) {
        const auto key = writeKey(sub, retName, callLoc);
        result = readCurrent(sub, key);
        if (auto unassigned = unassignedBits(sub, key, retName, &*returnVarType, false, true)) {
            throwReadBeforeAssigned(*unassigned, unassigned->ranges, callLoc);
        }
    }
    // A struct return was written into the return variable (by `return` or by assignment).
    std::optional<ExprValue> aggregateResult;
    if (returnVarType && returnVarType->isStructType()) {
        aggregateResult = readLocalAggregate(sub, retName, *returnVarType,
                                             resolveSourceLoc(invoc, ctx.sm), "return value");
    }

    // The body's writes to module targets are already in the shared write environment. Copy the
    // output formals to their actuals, then drop the call's locals (formals, return variable,
    // body locals): they have no Module node and die with the call.
    for (const auto& [formalOut, actualExpr] : outputBindings) {
        if (actualExpr->kind != SyntaxKind::IdentifierName)
            throw CompilerError("Output argument must be a simple identifier",
                                resolveSourceLoc(invoc, ctx.sm));
        // Drive the actual through the normal assignment path (IEEE 1800-2023 §13.5: the formal's
        // value is assigned to the actual): a caller local, a net, or (in a sequential block) a
        // flop's .d; the value is coerced to the actual's type; an undeclared actual throws.
        const FormalArg* formalArg = nullptr;
        for (const auto& f : formals) {
            if (f.name == formalOut) formalArg = &f;
        }
        if (!formalArg) throw CompilerError("[BUG] output formal not found: " + formalOut,
                                            resolveSourceLoc(invoc, ctx.sm));
        if (formalArg->type.isStructType()) {
            resolveAssignToTarget(actualExpr,
                                  readLocalAggregate(sub, formalOut, formalArg->type,
                                                     resolveSourceLoc(invoc, ctx.sm),
                                                     "output argument"),
                                  resolveSourceLoc(invoc, ctx.sm), ctx);
            continue;
        }
        DFGNode* outValue = readCurrent(sub, writeKey(sub, formalOut, std::nullopt));
        if (!outValue)
            throw CompilerError("Output argument '" + formalOut + "' not assigned in task body",
                                resolveSourceLoc(invoc, ctx.sm));
        if (auto unassigned = unassignedBits(sub, writeKey(sub, formalOut, std::nullopt), formalOut,
                                             nullptr, false, true)) {
            throwReadBeforeAssigned(*unassigned, unassigned->ranges, resolveSourceLoc(invoc, ctx.sm));
        }
        // A struct array formal is the flattened unsigned integer.
        const Type outType = formalArg->type.hasStructBase()
                                 ? Type::makeInteger(formalArg->type.packedElementWidth(), false)
                                 : formalArg->type;
        resolveAssignToTarget(actualExpr,
                              ExprValue{.type = outType, .scalar = outValue, .leaves = {},
                                        .leaf_paths = {}},
                              resolveSourceLoc(invoc, ctx.sm), ctx);
    }
    {
        auto& env = *ctx.write_env;
        for (auto it = env.targets.begin(); it != env.targets.end();) {
            it = it->first.sym >= callSymbolMark ? env.targets.erase(it) : std::next(it);
        }
        for (auto it = env.arm_written.begin(); it != env.arm_written.end();) {
            it = it->first.sym >= callSymbolMark ? env.arm_written.erase(it) : std::next(it);
        }
    }

    return SubroutineResult{result, std::move(aggregateResult)};
}

// Assignment expression kinds (blocking, nonblocking, compound).
static bool isAssignmentKind(SyntaxKind kind) {
    switch (kind) {
        case SyntaxKind::AssignmentExpression:
        case SyntaxKind::NonblockingAssignmentExpression:
        case SyntaxKind::AddAssignmentExpression:
        case SyntaxKind::SubtractAssignmentExpression:
        case SyntaxKind::MultiplyAssignmentExpression:
        case SyntaxKind::AndAssignmentExpression:
        case SyntaxKind::OrAssignmentExpression:
        case SyntaxKind::XorAssignmentExpression:
        case SyntaxKind::LogicalLeftShiftAssignmentExpression:
        case SyntaxKind::ArithmeticLeftShiftAssignmentExpression:
        case SyntaxKind::ArithmeticRightShiftAssignmentExpression:
            return true;
        default:
            return false;
    }
}


void resolveExpressionStatementInPlace(
        const ExpressionStatementSyntax* exprStatement,
        ResolutionContext& ctx){
    auto& expr = exprStatement->expr;

    // Function calls used as statements (void functions or result discarded)
    if (expr->kind == SyntaxKind::InvocationExpression) {
        inlineSubroutineCall(expr->as<InvocationExpressionSyntax>(), ctx);
        return;
    }

    // In a sequential block, a local variable is a temporary: it is written by blocking
    // assignments (like a subroutine local), never by nonblocking ones (IEEE 1800-2023 10.4.2).
    // Module targets stay nonblocking-only.
    bool localTarget = false;
    if (ctx.is_sequential && isAssignmentKind(expr->kind)) {
        const auto path = parseAccessPath(*expr->as<BinaryExpressionSyntax>().left, ctx);
        const auto& root = path.root.name;
        const Symbol* sym = root.empty() || !path.root.package.empty() ? nullptr :
            ctx.symbols->lookup(ctx.current_scope, root, resolveSourceLoc(*expr, ctx.sm));
        if (sym && sym->kind == SymKind::SubroutineLocal) {
            if (expr->kind == SyntaxKind::NonblockingAssignmentExpression) {
                throw CompilerError("Nonblocking assignment to local variable '" + root +
                                        "': a local variable is assigned with '='",
                                    resolveSourceLoc(*exprStatement, ctx.sm));
            }
            localTarget = true;
        }
    }
    LocalWriteScope blocking(ctx, localTarget);

    const auto expectedKind = ctx.is_sequential ? SyntaxKind::NonblockingAssignmentExpression :
                                                  SyntaxKind::AssignmentExpression;

    // Compound assignment: x op= y  →  x = x op y
    bool lhsDeclaredSigned = false;  // sign of the LHS's IEEE type, set before compoundOp runs
    auto compoundOp = [&]() -> std::optional<std::function<DFGNode*(DFGNode*, DFGNode*)>> {
        switch (expr->kind) {
            case SyntaxKind::AddAssignmentExpression:
                return [&](DFGNode* a, DFGNode* b){ return ctx.graph.add(a, b); };
            case SyntaxKind::SubtractAssignmentExpression:
                return [&](DFGNode* a, DFGNode* b){ return ctx.graph.sub(a, b); };
            case SyntaxKind::MultiplyAssignmentExpression:
                return [&](DFGNode* a, DFGNode* b){ return ctx.graph.mul(a, b); };
            case SyntaxKind::AndAssignmentExpression:
                return [&](DFGNode* a, DFGNode* b){ return ctx.graph.bitwiseAnd(a, b); };
            case SyntaxKind::OrAssignmentExpression:
                return [&](DFGNode* a, DFGNode* b){ return ctx.graph.bitwiseOr(a, b); };
            case SyntaxKind::XorAssignmentExpression:
                return [&](DFGNode* a, DFGNode* b){ return ctx.graph.bitwiseXor(a, b); };
            case SyntaxKind::LogicalLeftShiftAssignmentExpression:
            case SyntaxKind::ArithmeticLeftShiftAssignmentExpression:
                return [&](DFGNode* a, DFGNode* b){ return ctx.graph.shl(a, b); };
            case SyntaxKind::ArithmeticRightShiftAssignmentExpression:
                return [&](DFGNode* a, DFGNode* b){
                    // `>>>=` is arithmetic only for a signed left operand (§11.4.10).
                    return lhsDeclaredSigned ? ctx.graph.asr(a, b) : ctx.graph.shr(a, b);
                };
            default:
                return std::nullopt;
        }
    }();

    if (compoundOp && ctx.is_sequential) {
        // A compound assignment is blocking, like `=`; both are rejected in a sequential block.
        throw CompilerError(
            "Compound assignments are blocking and are not supported in sequential blocks. Current: " +
                std::string(toString(expr->kind)),
            resolveSourceLoc(*exprStatement, ctx.sm));
    }

    if (compoundOp) {
        const auto& assignExpr = expr->as<slang::syntax::BinaryExpressionSyntax>();
        auto loc = resolveSourceLoc(*exprStatement, ctx.sm);
        ExprValue lhsValue = buildScalarExprValue(assignExpr.left, ctx);
        lhsDeclaredSigned = isSigned(lhsValue.type);
        const bool isShift =
            expr->kind == SyntaxKind::LogicalLeftShiftAssignmentExpression ||
            expr->kind == SyntaxKind::ArithmeticLeftShiftAssignmentExpression ||
            expr->kind == SyntaxKind::ArithmeticRightShiftAssignmentExpression;
        // `x op= y` is `x = x op y`: a chain y is evaluated at x's width, and x is an operand of
        // the chain sign (§11.8.1), so the carry of `y += a + b` is kept.
        ExprValue rhsValue = (!isShift && lhsValue.type.packedElementWidth() > 0 &&
                              !lhsValue.type.hasStructBase() && !lhsValue.type.hasUnpackedDimensions() &&
                              isContextChainRoot(assignExpr.right))
            ? buildScalarInContext(assignExpr.right,
                                   Type::makeInteger(lhsValue.type.packedElementWidth(), isSigned(lhsValue.type)),
                                   ctx, isSigned(lhsValue.type))
            : buildScalarExprValue(assignExpr.right, ctx);
        DFGNode* combined = nullptr;
        std::optional<Type> combinedType;
        if (isShift) {
            combined = (*compoundOp)(lhsValue.scalar, rhsValue.scalar);
            rejectFrontendEnum(lhsValue, to_string(combined->kind()), loc);
            // A shift result takes the left operand's type (§11.4.10).
            combinedType = lhsValue.type;
            combined->value_width = combinedType.value().packedElementWidth();
        } else {
            // `x op= y` is `x = x op y`: the operation runs at x's width, both operands
            // converted by the chain sign (§11.8.2, signed only if x and y are both signed).
            const int width = lhsValue.type.packedElementWidth();
            const bool chainSigned = isSigned(lhsValue.type) && isSigned(rhsValue.type);
            const ExprValue lhsOperand = lhsValue;
            const ExprValue rhsOperand = rhsValue;
            DFGNode* lhsNode =
                convertOperandToContext(std::move(lhsValue), width, chainSigned, ctx, loc).scalar;
            DFGNode* rhsNode =
                convertOperandToContext(std::move(rhsValue), width, chainSigned, ctx, loc).scalar;
            combined = (*compoundOp)(lhsNode, rhsNode);
            rejectFrontendEnum(lhsOperand, to_string(combined->kind()), loc);
            rejectFrontendEnum(rhsOperand, to_string(combined->kind()), loc);
            combinedType = Type::makeInteger(width, chainSigned);
            combined->value_width = combinedType.value().packedElementWidth();
        }
        combined->loc = loc;
        const ExprValue combinedValue{.type = combinedType.value(), .scalar = combined,
                                      .leaves = {}, .leaf_paths = {}};
        resolveAssignImpl(assignExpr.left, nullptr, resolveSourceLoc(assignExpr, ctx.sm),
                          ctx, &combinedValue, nullptr, /*compound=*/true);
        return;
    }

    if (expr->kind != expectedKind){
        throw CompilerError(
        "Can only process assign expression. Current: " + std::string(toString(expr->kind)),
        resolveSourceLoc(*exprStatement, ctx.sm));
    }
    const auto& assignExpr = expr->as<slang::syntax::BinaryExpressionSyntax>();
    resolveAssignExpression(assignExpr, ctx);
}

void resolveConditionalStatementInPlace(
        const ConditionalStatementSyntax* conditionalStatement,
        ResolutionContext& ctx){
    const auto& predicate = conditionalStatement->predicate;
    if (conditionalStatement->uniqueOrPriority){
        auto keyword = conditionalStatement->uniqueOrPriority.kind;
        if (keyword == slang::parsing::TokenKind::UniqueKeyword ||
                keyword == slang::parsing::TokenKind::Unique0Keyword) {
            throw CompilerError("unique/unique0 modifiers are not supported on if",
                                resolveSourceLoc(*conditionalStatement, ctx.sm));
        }
    }
    if (predicate->conditions.size()>1){
        throw CompilerError("Support for single predicate on if",
                            resolveSourceLoc(*conditionalStatement, ctx.sm));
    }
    const auto& predicateExpr = predicate->conditions[0]->expr;
    const auto condLoc = resolveSourceLoc(*conditionalStatement, ctx.sm);

    // If the predicate is statically known in the current elaboration context,
    // only elaborate the reachable branch.
    std::optional<BitVectorValue> staticPredicate;
    try {
        staticPredicate = evaluateConstantBits(predicateExpr, ctx, true);
    } catch (const NotConstant&) {
        // Non-constant predicate; fall through to structural branch merging.
    }
    if (staticPredicate) {
        if (!staticPredicate->isZero()) {
            resolveStatementInPlace(conditionalStatement->statement.get(), ctx);
        } else if (conditionalStatement->elseClause) {
            const auto& elseClause = conditionalStatement->elseClause->clause;
            const auto& elseStatement = elseClause->as<StatementSyntax>();
            resolveStatementInPlace(&elseStatement, ctx);
        }
        return;
    }

    // Construct the predicate node used by branch merges.
    auto conditionNode = buildBooleanConditionNode(predicateExpr, ctx, condLoc);
    const auto baselineDrivers = snapshotDrivers(ctx);

    std::optional<PartialDriverMap> elsePartialDrivers;
    WrittenRanges elseWritten;
    if (conditionalStatement->elseClause) {
        const auto& elseClause = conditionalStatement->elseClause->clause;
        restoreDrivers(ctx, baselineDrivers);
        resolveStatementInPlace(&elseClause->as<StatementSyntax>(), ctx);
        elsePartialDrivers = modifiedPartialDriversSince(ctx, baselineDrivers);
        elseWritten = ctx.write_env->arm_written;
    }

    restoreDrivers(ctx, baselineDrivers);
    resolveStatementInPlace(conditionalStatement->statement.get(), ctx);
    PartialDriverMap ifPartialDrivers = modifiedPartialDriversSince(ctx, baselineDrivers);
    WrittenRanges ifWritten = ctx.write_env->arm_written;

    restoreDrivers(ctx, baselineDrivers);
    mergeIfBranches(ctx,
                    {{conditionNode, {std::move(ifPartialDrivers), ifWritten}}},
                    elsePartialDrivers,
                    baselineDrivers,
                    condLoc);
    ctx.write_env->arm_written = baselineDrivers.written;
    addWritten(ctx.write_env->arm_written, ifWritten);
    addWritten(ctx.write_env->arm_written, elseWritten);
}

void resolveCaseStatementInPlace(
        const CaseStatementSyntax* caseStatement,
        ResolutionContext& ctx) {
    // unique and unique0 both make overlapping items X; only unique makes no match X (IEEE 12.5.3).
    bool uniqueCase = false;
    bool unique0Case = false;
    if (caseStatement->uniqueOrPriority) {
        auto keyword = caseStatement->uniqueOrPriority.kind;
        if (keyword == slang::parsing::TokenKind::UniqueKeyword) {
            uniqueCase = true;
        } else if (keyword == slang::parsing::TokenKind::Unique0Keyword) {
            unique0Case = true;
        }
    }
    const bool overlapIsX = uniqueCase || unique0Case;

    auto caseKeyword = caseStatement->caseKeyword.kind;
    const auto caseLoc = resolveSourceLoc(*caseStatement, ctx.sm);
    using slang::parsing::TokenKind;
    const auto modifier = caseStatement->matchesOrInside.kind;
    if (modifier == TokenKind::MatchesKeyword) {
        throw CompilerError("case ... matches is not supported", caseLoc);
    }
    const bool isInside = modifier == TokenKind::InsideKeyword;
    if (isInside && caseKeyword != TokenKind::CaseKeyword) {
        throw CompilerError("inside requires case, not casez or casex", caseLoc);
    }
    bool isCasez = (caseKeyword == slang::parsing::TokenKind::CaseZKeyword);
    if (caseKeyword == slang::parsing::TokenKind::CaseXKeyword) {
        throw CompilerError("casex not supported",
                            resolveSourceLoc(*caseStatement, ctx.sm));
    }

    const auto baselineDrivers = snapshotDrivers(ctx);
    const CaseExpressionKind selectorKind = isInside ? CaseExpressionKind::Variable
        : classifyCaseExpr(caseStatement->expr, ctx);
    const auto selectorConstValue = selectorKind == CaseExpressionKind::Constant
        ? tryEvaluateCaseConstantExpr(caseStatement->expr, ctx)
        : std::optional<BitVectorValue>{};

    if (isCasez && selectorKind == CaseExpressionKind::Constant) {
        throw CompilerError(
            "casez is not supported with a constant-expression selector", caseLoc);
    }

    // A variable selector and all its items are one context (IEEE 1800-2023 §12.5.1, §11.8.1).
    // The selector is built here, before any branch changes the driver state.
    std::optional<SharedContext> sharedCtx;
    size_t selectorRoot = 0;
    if (!isInside && selectorKind != CaseExpressionKind::Constant) {
        sharedCtx.emplace(ctx);
        selectorRoot = sharedCtx->add(caseStatement->expr);
    }

    std::vector<CaseBranch> normalCases;
    std::optional<PartialDriverMap> defaultPartialDrivers;
    std::optional<WrittenRanges> defaultWritten;

    struct PendingConstantSelectorBranch {
        std::vector<DFGNode*> matches;
        PartialDriverMap modifiedPartialDrivers;
        WrittenRanges written;
    };
    std::vector<PendingConstantSelectorBranch> pendingConstantBranches;
    std::vector<DFGNode*> insideMatches;
    if (isInside) {
        std::vector<std::vector<const ExpressionSyntax*>> itemLists;
        for (const auto* item : caseStatement->items) {
            if (item->kind != SyntaxKind::StandardCaseItem) continue;
            auto& list = itemLists.emplace_back();
            for (const auto* expr : item->as<StandardCaseItemSyntax>().expressions) {
                list.push_back(expr);
            }
        }
        insideMatches = buildInsideMatches(caseStatement->expr, itemLists, ctx, caseLoc);
    }

    for (const auto* item : caseStatement->items) {
        if (item->kind == SyntaxKind::DefaultCaseItem) {
            const auto& defaultItem = item->as<DefaultCaseItemSyntax>();
            restoreDrivers(ctx, baselineDrivers);
            resolveStatementInPlace(&defaultItem.clause->as<StatementSyntax>(), ctx);
            defaultPartialDrivers = modifiedPartialDriversSince(ctx, baselineDrivers);
            defaultWritten = ctx.write_env->arm_written;
        } else if (item->kind == SyntaxKind::StandardCaseItem) {
            const auto& caseItem = item->as<StandardCaseItemSyntax>();

            if (caseItem.expressions.empty()) {
                throw CompilerError("Case item must have at least one expression",
                                    resolveSourceLoc(caseItem, ctx.sm));
            }

            if (isInside || selectorKind == CaseExpressionKind::Constant) {
                std::vector<DFGNode*> itemMatches;
                if (isInside) {
                    itemMatches.push_back(insideMatches.at(pendingConstantBranches.size()));
                } else {
                    itemMatches.reserve(caseItem.expressions.size());
                    for (const auto* caseExpr : caseItem.expressions) {
                        if (classifyCaseExpr(caseExpr, ctx) != CaseExpressionKind::Variable) {
                            throw CompilerError(
                                "Constant-expression case requires variable case items",
                                resolveSourceLoc(*caseExpr, ctx.sm));
                        }
                        itemMatches.push_back(normalizeCaseMatchExpr(
                            ctx, caseExpr, *selectorConstValue, resolveSourceLoc(*caseExpr, ctx.sm)));
                    }
                }

                restoreDrivers(ctx, baselineDrivers);
                resolveStatementInPlace(&caseItem.clause->as<StatementSyntax>(), ctx);
                pendingConstantBranches.push_back({
                    std::move(itemMatches),
                    modifiedPartialDriversSince(ctx, baselineDrivers),
                    ctx.write_env->arm_written
                });
                continue;
            }

            std::vector<CaseItemValue> itemValues;
            itemValues.reserve(caseItem.expressions.size());
            for (const auto* caseExpr : caseItem.expressions) {
                if (isCasez) {
                    if (auto pat = evaluateCasezPattern(caseExpr, resolveSourceLoc(*caseExpr, ctx.sm))) {
                        // A pattern with wildcard bits is an unsigned literal of its own width.
                        const size_t root = sharedCtx->addTyped(pat->width, false);
                        itemValues.push_back({root, std::move(pat->value),
                                              std::move(pat->wildcard_mask), pat->fill_from});
                        continue;
                    }
                } else if (classifyCaseExpr(caseExpr, ctx) != CaseExpressionKind::Constant) {
                    throw CompilerError(
                        "Variable-expression case requires constant case items",
                        resolveSourceLoc(*caseExpr, ctx.sm));
                }
                itemValues.push_back({sharedCtx->addConstant(caseExpr),
                                      evaluateConstantBits(caseExpr, ctx), std::nullopt, 0});
            }

            restoreDrivers(ctx, baselineDrivers);
            resolveStatementInPlace(&caseItem.clause->as<StatementSyntax>(), ctx);
            normalCases.push_back({
                {},
                {modifiedPartialDriversSince(ctx, baselineDrivers),
                 ctx.write_env->arm_written},
                std::move(itemValues)
            });
        } else {
            throw CompilerError(
                "Unsupported case item kind: " + std::string(toString(item->kind)),
                resolveSourceLoc(*caseStatement, ctx.sm));
        }
    }

    DFGNode* selectorNode = nullptr;
    const bool hasDefault = defaultPartialDrivers.has_value();
    CaseMuxPlan plan;
    // Every key of one case MUX, disjoint (first claim wins) and budgeted while it is built.
    std::optional<MuxKeyClaims> claims;
    if (isInside || selectorKind == CaseExpressionKind::Constant) {
        if (!isInside) {
            const int constantSelectorWidth = constantExprWidth(
                caseStatement->expr, &ctx.sm, &ctx.params, ctx.constScope(), &ctx.pkgRegistry);
            if (constantSelectorWidth != 1) {
                throw CompilerError("Constant-expression case selector must be exactly 1 bit wide",
                                    caseLoc);
            }
        }
        // A 1-bit selector is 0 or 1 by bit pattern; its int64 may be -1 when signed (1'sb1),
        // so there is no further value check (case (1'sb1) is legal).

        // One selector bit per branch: the OR of the branch's item matches.
        std::vector<DFGNode*> branchBits;
        branchBits.reserve(pendingConstantBranches.size());
        normalCases.clear();
        normalCases.reserve(pendingConstantBranches.size());
        for (auto& branch : pendingConstantBranches) {
            DFGNode* itemMatch = nullptr;
            for (DFGNode* match : branch.matches) {
                itemMatch = itemMatch
                    ? lowerLogicalBinary(DFGOp::BITWISE_OR,
                                         ExprValue{.type = ieee::selfOneBit(), .scalar = itemMatch,
                                                   .leaves = {}, .leaf_paths = {}},
                                         ExprValue{.type = ieee::selfOneBit(), .scalar = match,
                                                   .leaves = {}, .leaf_paths = {}},
                                         ctx, caseLoc)
                    : match;
            }
            if (!itemMatch) {
                throw CompilerError("Case item must have at least one expression", caseLoc);
            }
            branchBits.push_back(itemMatch);
            normalCases.push_back({
                {},
                {std::move(branch.modifiedPartialDrivers),
                 std::move(branch.written)},
                {}
            });
        }

        // Branch i is selector bit i (the CONCAT lists bits MSB first). Every bit is one bit wide
        // (normalizeCaseMatchExpr / lowerLogicalBinary). unique: exactly one bit set selects its
        // branch, none selects the `default` item, several are X (the no-match value). Otherwise
        // the lowest set bit's branch wins.
        const int n = static_cast<int>(branchBits.size());
        if (n > 0) {
            if (n == 1) {
                selectorNode = branchBits.front();
            } else {
                selectorNode = ctx.graph.concat(
                    std::vector<DFGNode*>(branchBits.rbegin(), branchBits.rend()));
                selectorNode->value_width = n;
                selectorNode->loc = caseLoc;
            }
            claims.emplace(n, kMuxKeyBudget, caseLoc, "case statement");
            for (int i = 0; i < n; ++i) {
                normalCases[static_cast<size_t>(i)].keys = claims->claim(
                    overlapIsX ? muxExactOneHotKey(i, n) : muxPriorityOneHotKey(i, n));
            }
            if (overlapIsX && hasDefault) {
                plan.defaultItemKeys = claims->claim(DFGMuxKey::exact(BitVectorValue::zero(n, false)));
            } else if (unique0Case) {
                plan.retainedKeys = claims->claim(DFGMuxKey::exact(BitVectorValue::zero(n, false)));
            }
        }
        plan.noMatch = (overlapIsX && n > 0) ? CaseNoMatch::X
            : hasDefault ? CaseNoMatch::DefaultItem
            : uniqueCase ? CaseNoMatch::X
            : CaseNoMatch::Retained;
    } else {
        SharedContext& shared = *sharedCtx;
        const Type contextType = shared.type();
        const bool contextSigned = isSigned(contextType);
        const auto itemAtContext = [&](const CaseItemValue& item) {
            if (shared.isFill(item.root)) return *shared.constantValue(item.root);
            // The value at the root's self type, then extended to the context by its sign.
            const bool selfSigned = shared.selfSigned(item.root);
            return item.value.resized(shared.selfWidth(item.root), item.value.isSigned())
                .resized(shared.selfWidth(item.root), selfSigned)
                .resized(contextType.packedElementWidth(), contextSigned);
        };
        const auto caseItemText = [](const BitVectorValue& v) {
            if (v.width() > 64) return "0x" + v.toHexString();
            return v.isSigned() ? std::to_string(v.toInt64("case item"))
                                : std::to_string(v.lowU64());
        };
        // Duplicate items are detected at the context width, before any item is narrowed or
        // dropped (casez: first match wins).
        if (!isCasez) {
            std::set<std::string> seen;
            for (const auto& branch : normalCases) {
                for (const auto& item : branch.items) {
                    const BitVectorValue v = itemAtContext(item);
                    if (!seen.insert(v.toBinaryString()).second) {
                        throw CompilerError(std::format("Duplicate case item value {}", caseItemText(v)),
                                            caseLoc);
                    }
                }
            }
        }

        // A leaf selector keeps its own width w; any other selector is built at the context
        // width W.
        const int W = contextType.packedElementWidth();
        int w = W;
        if (const ExprValue* leaf = shared.bareLeaf(selectorRoot)) {
            selectorNode = leaf->scalar;
            w = leaf->type.packedElementWidth();
        } else {
            selectorNode = shared.emit(selectorRoot);
        }
        // An item's key at the selector width, or none when no selector value equals it.
        const auto itemKey = [&](const CaseItemValue& item) -> std::optional<DFGMuxKey> {
            if (item.wildcard) {
                // An unsigned literal of its own width, zero-extended to W: the bits above it are
                // cared with value 0. A cared 1 above the leaf width never matches.
                BitVectorValue wild = item.wildcard->resized(W, false);
                // An unsized literal with a leftmost `?` is wildcard up to the context width.
                if (item.fillFrom > 0) {
                    for (int bit = item.fillFrom; bit < W; ++bit) wild.setBit(bit, true);
                }
                BitVectorValue mask = wild.bitwiseNot();
                BitVectorValue value = item.value.resized(W, false).bitwiseAnd(mask);
                if (w < W) {
                    if (value.shr(static_cast<uint64_t>(w), false).reductionOr()) return std::nullopt;
                    value = value.slice(w - 1, 0);
                    mask = mask.slice(w - 1, 0);
                }
                return DFGMuxKey{value, mask};
            }
            // The item is kept iff it is the leaf value extended to the context by its sign.
            const BitVectorValue v = itemAtContext(item);
            if (!v.resized(w, contextSigned).resized(W, contextSigned).eq(v)) return std::nullopt;
            return DFGMuxKey::exact(v.slice(w - 1, 0));
        };

        std::vector<std::vector<DFGMuxKey>> itemKeys(normalCases.size());
        for (size_t b = 0; b < normalCases.size(); ++b) {
            for (const auto& item : normalCases[b].items) {
                if (auto key = itemKey(item)) itemKeys[b].push_back(std::move(*key));
            }
        }
        claims.emplace(w, kMuxKeyBudget, caseLoc, "case statement");
        if (overlapIsX && isCasez) {
            // unique/unique0: a value matched by items of two branches is X; those keys claim first.
            for (size_t a = 0; a < itemKeys.size(); ++a) {
                for (size_t b = a + 1; b < itemKeys.size(); ++b) {
                    for (const auto& ka : itemKeys[a]) {
                        for (const auto& kb : itemKeys[b]) {
                            if (!muxKeysOverlap(ka, kb)) continue;
                            auto pieces = claims->claim(muxKeyIntersect(ka, kb));
                            plan.xKeys.insert(plan.xKeys.end(), pieces.begin(), pieces.end());
                        }
                    }
                }
            }
        }
        // First match: each item keeps only the values no earlier item (or X key) claimed.
        for (size_t b = 0; b < normalCases.size(); ++b) {
            for (const auto& key : itemKeys[b]) {
                auto pieces = claims->claim(key);
                normalCases[b].keys.insert(normalCases[b].keys.end(), pieces.begin(), pieces.end());
            }
        }
        plan.noMatch = hasDefault ? CaseNoMatch::DefaultItem
            : uniqueCase ? CaseNoMatch::X
            : CaseNoMatch::Retained;
    }
    // Keys that cover every selector value leave no no-match value: the MUX has no default.
    if (claims && claims->coversAll()) plan.noMatch = CaseNoMatch::None;

    restoreDrivers(ctx, baselineDrivers);
    mergeCaseBranches(ctx,
                      selectorNode,
                      normalCases,
                      plan,
                      defaultPartialDrivers,
                      defaultWritten,
                      baselineDrivers,
                      caseLoc);
    ctx.write_env->arm_written = baselineDrivers.written;
    for (const auto& branch : normalCases) addWritten(ctx.write_env->arm_written, branch.delta.written);
    if (defaultWritten) addWritten(ctx.write_env->arm_written, *defaultWritten);
}

void resolveSequentialBlockStatementInPlace(
        const slang::syntax::BlockStatementSyntax* seqStatement,
        ResolutionContext& ctx
){
    // Locals declared in this block live in their own symbol scope, opened lazily
    // so blocks without declarations create none.
    ScopeRestore restoreScope(ctx);
    bool blockScopeOpened = false;
    resolveStatementSequence(seqStatement->items.begin(), seqStatement->items.end(), ctx, [&](const SyntaxNode* item) {
        if (item->kind == SyntaxKind::DataDeclaration) {
            if (!blockScopeOpened) {
                ctx.enterScope(ScopeKind::Block, ctx.instance_path);
                blockScopeOpened = true;
            }
            declareProceduralLocals(item->as<DataDeclarationSyntax>(), ctx);
            return;
        }
        const auto& statement = item->as<StatementSyntax>();
        resolveStatementInPlace(&statement, ctx);
    });
}

void resolveForLoopStatementInPlace(
        const slang::syntax::ForLoopStatementSyntax* forLoop,
        ResolutionContext& ctx
){
    if (forLoop->initializers.size() != 1)
        throw CompilerError(
            "For loop must have exactly one initializer",
            resolveSourceLoc(*forLoop, ctx.sm));
    if (forLoop->steps.size() != 1)
        throw CompilerError(
            "For loop must have exactly one step expression",
            resolveSourceLoc(*forLoop, ctx.sm));
    if (forLoop->initializers[0]->kind != SyntaxKind::ForVariableDeclaration)
        throw CompilerError(
            "For loop initializer must be a variable declaration (e.g. int i = 0)",
            resolveSourceLoc(*forLoop, ctx.sm));

    auto& decl = forLoop->initializers[0]->as<ForVariableDeclarationSyntax>();
    std::string loopVar(decl.declarator->name.valueText());
    if (!decl.declarator->initializer)
        throw CompilerError(
            "For loop variable '" + loopVar + "' must have an initializer",
            resolveSourceLoc(*forLoop, ctx.sm));
    // The loop variable has its declared type (IEEE 1800-2023 12.7.1): `int` is 32-bit signed,
    // `logic [3:0]` is 4-bit unsigned and wraps.
    if (!decl.type) {
        throw CompilerError("For loop variable '" + loopVar + "' must have a declared type",
                            resolveSourceLoc(*forLoop, ctx.sm));
    }
    const Type loopVarType = [&]() -> Type {
        try {
            return resolveType(*decl.type, ctx.params, ctx.constScope(), &ctx.pkgRegistry, &ctx.sm);
        } catch (const CompilerError& error) {
            if (error.loc) throw;
            throw CompilerError(error.what(), resolveSourceLoc(decl, ctx.sm));
        }
    }();
    if (loopVarType.baseKind() != TypeKind::Integer || loopVarType.hasUnpackedDimensions() ||
        loopVarType.packedElementWidth() <= 0) {
        throw CompilerError("For loop variable '" + loopVar +
                                "' must have an integral (non-enum, non-struct) type",
                            resolveSourceLoc(decl, ctx.sm));
    }
    ConstantValue initVal;
    try {
        initVal = ConstantValue::resizedBits(
            evaluateConstant(decl.declarator->initializer->expr.get(), loopVarType,
                             ctx.params, &ctx.pkgRegistry, ctx.inlineValueScope(), &ctx.sm),
            loopVarType);
    } catch (const CompilerError& error) {
        if (error.loc) throw;
        throw CompilerError(error.what(), resolveSourceLoc(*forLoop, ctx.sm));
    }

    // The loop's own scope declares the loop variable, where the stop / step expressions
    // resolve it.
    const ScopeId loopScope = ctx.symbols->addScope(ctx.current_scope, ScopeKind::Block, "");
    const SourceLoc loopVarLoc = resolveSourceLoc(*decl.declarator, ctx.sm);
    ctx.symbols->declare(loopScope, loopVar, SymKind::LoopVar, loopVarType, ParamRef{loopVar},
                         loopVarLoc);
    auto loopConst = ctx.inlineValueScope();
    loopConst.scope = loopScope;

    ParameterContext iterCtx = ctx.params;
    iterCtx.values[loopVar] = std::move(initVal);
    LoopUnrollGuard guard(loopVar, resolveSourceLoc(*forLoop, ctx.sm));

    while (evaluateConstantCondition(forLoop->stopExpr, iterCtx, ctx.sm, *forLoop, &ctx.pkgRegistry, loopConst)) {
        guard.enter(iterCtx.values.at(loopVar));
        ResolutionContext iterBodyCtx = ctx.child(iterCtx);
        iterBodyCtx.enterScope(ScopeKind::Block, ctx.instance_path);
        iterBodyCtx.declareSymbol(loopVar, SymKind::LoopVar, loopVarType, ParamRef{loopVar},
                                  loopVarLoc);
        auto resolveBody = [&] { resolveStatementInPlace(forLoop->statement.get(), iterBodyCtx); };
        auto* flag = ctx.returned_key ? readCurrent(ctx, *ctx.returned_key) : nullptr;
        if (flag == ctx.not_returned) {
            resolveBody();
        } else {
            resolveActiveContinuation(iterBodyCtx, flag, resolveSourceLoc(*forLoop, ctx.sm), resolveBody);
        }
        // The write environment is shared with the iteration: nothing to copy back.
        if (ctx.returned_key && readCurrent(ctx, *ctx.returned_key) == ctx.returned) break;

        iterCtx.values[loopVar] = evaluateStepExpr(
            forLoop->steps[0], loopVar, loopVarType, iterCtx, &ctx.pkgRegistry, loopConst, &ctx.sm);
    }
}

void resolveStatementInPlace(
        const slang::syntax::StatementSyntax* statement,
        ResolutionContext& ctx
){
    switch (statement->kind){
        case SyntaxKind::SequentialBlockStatement:{
            const auto& seqStatement = statement->as<BlockStatementSyntax>();
            resolveSequentialBlockStatementInPlace(&seqStatement, ctx);
            break;
        }
        case SyntaxKind::ExpressionStatement:{
            const auto& exprStatement = statement->as<ExpressionStatementSyntax>();
            resolveExpressionStatementInPlace(&exprStatement, ctx);
            break;
        }
        case SyntaxKind::ConditionalStatement:{
            const auto& conditionalStatement = statement->as<ConditionalStatementSyntax>();
            resolveConditionalStatementInPlace(&conditionalStatement, ctx);
            break;
        }
        case SyntaxKind::CaseStatement:{
            const auto& caseStmt = statement->as<CaseStatementSyntax>();
            resolveCaseStatementInPlace(&caseStmt, ctx);
            break;
        }
        case SyntaxKind::ForLoopStatement:{
            const auto& forLoop = statement->as<ForLoopStatementSyntax>();
            resolveForLoopStatementInPlace(&forLoop, ctx);
            break;
        }

        case SyntaxKind::ReturnStatement: {
            auto& ret = statement->as<ReturnStatementSyntax>();
            const auto loc = resolveSourceLoc(ret, ctx.sm);
            if (!ctx.returned_key) throw CompilerError("return outside a subroutine", loc);
            if (bool(ret.returnValue) != !ctx.current_return_var.empty()) {
                throw CompilerError(ret.returnValue ? "Unexpected return value in void subroutine"
                                                    : "Non-void function requires a return value", loc);
            }
            const ScopeId callScope = ctx.symbols->symbol(ctx.returned_key->sym).scope;
            const Symbol* resultSymbol = ret.returnValue
                ? ctx.symbols->findInScope(callScope, ctx.current_return_var)
                : nullptr;
            if (ret.returnValue && !resultSymbol) {
                throw CompilerError("[BUG] missing implicit return variable", loc);
            }
            const Type* retType = resultSymbol ? &resultSymbol->type.value() : nullptr;
            if (ret.returnValue && retType && retType->isStructType()) {
                // `return x;` assigns the struct return variable (§13.4.1): the same coercion as
                // `f = x;`; inlineSubroutineCall reads the variable back as the call's value.
                const auto valueLoc = resolveSourceLoc(*ret.returnValue, ctx.sm);
                if (ctx.symbols->lookup(ctx.current_scope, ctx.current_return_var, std::nullopt)
                    == resultSymbol) {
                    resolveAssignImpl(nullptr, ret.returnValue, valueLoc,
                                      ctx, nullptr, &ctx.current_return_var);
                } else {
                    // Evaluate the expression before switching to the result's declaring scope.
                    ExprValue value = expressionNeedsAssignmentPatternContext(ret.returnValue) ||
                            (retType->hasPackedStructBase() && isContextChainRoot(ret.returnValue))
                        ? buildValueForTargetType(ret.returnValue, *retType, ctx, valueLoc, false)
                        : buildExprValue(ret.returnValue, ctx);
                    ScopeRestore restore(ctx);
                    ctx.current_scope = callScope;
                    resolveAssignImpl(nullptr, nullptr, valueLoc, ctx, &value, &ctx.current_return_var);
                }
                writeWholeTarget(ctx, *ctx.returned_key, ctx.returned, loc);
                break;
            }
            const bool retScalar = retType && !retType->hasStructBase() && !retType->hasUnpackedDimensions();
            // A chain return value is evaluated at the return variable's width (§11.6.1).
            std::optional<ExprValue> returnValue;
            if (retScalar && !retType->isEnum() && retType->packedElementWidth() > 0 &&
                isContextChainRoot(ret.returnValue)) {
                returnValue = buildScalarInContext(ret.returnValue, *retType, ctx);
            } else if (ret.returnValue) {
                returnValue = buildScalarExprValue(ret.returnValue, ctx);
            }
            // `return x;` assigns the function result (IEEE 1800-2023 §13.4.1), so an enum
            // return type gets the same check as `f = x;` (§6.19.3: no integer→enum without a
            // cast). Every scalar integral return type converts like an assignment (§10.7:
            // extended by the value's own sign); struct return variables stay flattened.
            if (returnValue && retScalar) {
                returnValue = coerceAssignmentExprToWidth(ctx, std::move(*returnValue), *retType,
                                                          resolveSourceLoc(*ret.returnValue, ctx.sm));
            }
            if (returnValue) {
                writeWholeTarget(ctx, TargetKey{.sym = resultSymbol->id, .leaf = ""},
                                 returnValue->scalar, loc);
            }
            writeWholeTarget(ctx, *ctx.returned_key, ctx.returned, loc);
            break;
        }

        case SyntaxKind::EmptyStatement:
            break;

        // Skipped: reported and branch-checked once at extraction (AssertionScanner).
        case SyntaxKind::AssertPropertyStatement:
        case SyntaxKind::AssumePropertyStatement:
        case SyntaxKind::CoverPropertyStatement:
        case SyntaxKind::CoverSequenceStatement:
        case SyntaxKind::RestrictPropertyStatement:
        case SyntaxKind::ImmediateAssertStatement:
        case SyntaxKind::ImmediateAssumeStatement:
        case SyntaxKind::ImmediateCoverStatement:
            break;

        default:
            throw CompilerError(
                "We expect all statements to be expressions. Current: " + std::string(toString(statement->kind)),
                resolveSourceLoc(*statement, ctx.sm));
    }
}

// Unique per block instance: the syntax node alone is shared by every
// iteration of a generate loop, so the instance path is part of the origin.
static std::string proceduralBlockOrigin(const ResolutionContext& ctx, const void* node) {
    return scopedWriteOrigin(
        ctx, std::format("procedural-block:{}", reinterpret_cast<uintptr_t>(node)));
}

namespace {
// The longest static prefixes a block assigns (LRM 9.2.2.2): the left side of every blocking and
// compound assignment, and the actual of every output/inout/ref formal of a user subroutine call.
// A constant index into an unpacked array or a struct field extends the leaf path, a constant bit
// select narrows the bits; a dynamic index stops there (the prefix is everything below it).
class BlockWriteScan : public SyntaxVisitor<BlockWriteScan> {
public:
    explicit BlockWriteScan(ResolutionContext& ctx) : ctx(ctx) {}
    BlockWritePrefixes prefixes;

    void handle(const BinaryExpressionSyntax& node) {
        switch (node.kind) {
            case SyntaxKind::AssignmentExpression:
            case SyntaxKind::AddAssignmentExpression:
            case SyntaxKind::SubtractAssignmentExpression:
            case SyntaxKind::MultiplyAssignmentExpression:
            case SyntaxKind::AndAssignmentExpression:
            case SyntaxKind::OrAssignmentExpression:
            case SyntaxKind::XorAssignmentExpression:
            case SyntaxKind::LogicalLeftShiftAssignmentExpression:
            case SyntaxKind::ArithmeticLeftShiftAssignmentExpression:
            case SyntaxKind::ArithmeticRightShiftAssignmentExpression:
                collect(node.left);
                break;
            default:
                break;
        }
        visitDefault(node);
    }

    // A skipped assertion is never looked into.
    void handle(const ConcurrentAssertionStatementSyntax&) {}
    void handle(const ImmediateAssertionStatementSyntax&) {}

    void handle(const InvocationExpressionSyntax& node) {
        // A $bits operand is never evaluated: calls in it write nothing.
        if (node.left->kind == SyntaxKind::SystemName &&
            node.left->as<SystemNameSyntax>().systemIdentifier.valueText() == "$bits") {
            return;
        }
        collectOutputActuals(node);
        visitDefault(node);
    }

    // A block's own declarations shadow outer names while its items are visited.
    void handle(const BlockStatementSyntax& node) {
        std::set<std::string> names;
        for (const auto* item : node.items) {
            if (item->kind != SyntaxKind::DataDeclaration) continue;
            for (const auto* d : item->as<DataDeclarationSyntax>().declarators) {
                names.insert(std::string(d->name.valueText()));
            }
        }
        scopes.push_back(std::move(names));
        visitDefault(node);
        scopes.pop_back();
    }

    void handle(const ForLoopStatementSyntax& node) {
        std::set<std::string> names;
        for (const auto* init : node.initializers) {
            if (init->kind == SyntaxKind::ForVariableDeclaration) {
                names.insert(std::string(init->as<ForVariableDeclarationSyntax>().declarator->name.valueText()));
            }
        }
        scopes.push_back(std::move(names));
        visitDefault(node);
        scopes.pop_back();
    }

private:
    ResolutionContext& ctx;
    // While scanning a callee body: its formals and locals (not targets of the calling block),
    // and the bodies already entered (recursion guard).
    std::vector<std::set<std::string>> scopes;  // innermost last; callee frames start at calleeBase
    size_t calleeBase = 0;
    std::set<const void*> entered;
    bool shadowed(const std::string& name) const {
        for (size_t i = calleeBase; i < scopes.size(); ++i) {
            if (scopes[i].count(name)) return true;
        }
        return false;
    }


    void collect(const ExpressionSyntax* expr) {
        if (!expr) return;
        while (expr->kind == SyntaxKind::ParenthesizedExpression) {
            expr = expr->as<ParenthesizedExpressionSyntax>().expression;
        }
        if (expr->kind == SyntaxKind::ConcatenationExpression) {
            for (const auto* elem : expr->as<ConcatenationExpressionSyntax>().expressions) collect(elem);
            return;
        }
        if (expr->kind == SyntaxKind::StreamingConcatenationExpression) {
            for (const auto* elem : expr->as<StreamingConcatenationExpressionSyntax>().expressions) {
                collect(elem->expression);
            }
            return;
        }
        auto path = parseAccessPath(*expr, ctx);
        const auto& root = path.root;
        if (root.name.empty() || !root.package.empty() ||
            shadowed(root.interfaceBase.empty() ? root.name : root.interfaceBase)) return;
        const auto loc = resolveSourceLoc(*expr, ctx.sm);
        const Symbol* sym = ctx.symbols->lookup(ctx.current_scope, root.name, loc);
        if (!sym || !sym->typed) return;
        if (sym->kind != SymKind::Net && sym->kind != SymKind::Var && sym->kind != SymKind::Port) return;
        auto selection = resolveWriteSelection(path, root.name, loc, ctx, true);
        if (!selection.staticSegments.empty()) {
            for (const auto& [part, leaf] : selection.staticSegments) {
                BlockWritePrefix prefix{leaf.name.substr(root.name.size()), std::nullopt};
                if (part.leafLow || part.width != leaf.leaf_type.packedElementWidth()) {
                    prefix.bits = {{part.leafLow + part.width - 1, part.leafLow}};
                }
                prefixes[sym->id].push_back(std::move(prefix));
            }
            return;
        }
        BlockWritePrefix prefix{std::move(selection.indexSuffix), std::nullopt};
        if (selection.hasRangeSelect) prefix.bits = {{selection.rangeHigh, selection.rangeLow}};
        if (selection.structArrayRange) {
            const auto dim = indexRange(*selection.currentSelectedType);
            for (int64_t index = std::min(dim.left, dim.right); index <= std::max(dim.left, dim.right); ++index) {
                prefixes[sym->id].push_back({prefix.leaf + "[" + std::to_string(index) + "]", std::nullopt});
            }
            return;
        }
        prefixes[sym->id].push_back(std::move(prefix));
    }

    // The actuals of a user function/task call bound to output, inout or ref formals, and the
    // module-level targets its body writes directly (bodies of module-scope subroutines only).
    void collectOutputActuals(const InvocationExpressionSyntax& invoc) {
        if (invoc.left->kind != SyntaxKind::IdentifierName && invoc.left->kind != SyntaxKind::ScopedName) return;
        SubroutineInfo info;
        try {
            std::string unused;
            info = lookupSubroutine(invoc.left, resolveSourceLoc(invoc, ctx.sm), ctx, &unused);
        } catch (const CompilerError&) {
            return;  // reported when the call itself is elaborated
        }
        const auto* decl = info.decl;
        if (!decl) return;
        if (invoc.arguments && decl->prototype->portList) collectActuals(invoc, decl);
        if (ctx.symbols->scope(info.decl_scope.scope).kind == ScopeKind::Module &&
            entered.insert(decl).second) {
            std::set<std::string> own;
            if (decl->prototype->portList) {
                for (const auto* portBase : decl->prototype->portList->ports) {
                    if (portBase->kind == SyntaxKind::FunctionPort) {
                        own.insert(std::string(portBase->as<FunctionPortSyntax>().declarator->name.valueText()));
                    }
                }
            }
            for (const auto* item : decl->items) {
                if (item->kind != SyntaxKind::DataDeclaration) continue;
                for (const auto* d : item->as<DataDeclarationSyntax>().declarators) {
                    own.insert(std::string(d->name.valueText()));
                }
            }
            const size_t savedBase = calleeBase;
            calleeBase = scopes.size();
            scopes.push_back(std::move(own));
            for (const auto* item : decl->items) {
                if (item->kind != SyntaxKind::DataDeclaration) item->visit(*this);
            }
            scopes.pop_back();
            calleeBase = savedBase;
            entered.erase(decl);
        }
    }

    void collectActuals(const InvocationExpressionSyntax& invoc, const FunctionDeclarationSyntax* decl) {
        using slang::parsing::TokenKind;
        std::vector<std::pair<std::string, bool>> formals;  // name, written by the callee
        TokenKind dir = TokenKind::InputKeyword;
        for (const auto* portBase : decl->prototype->portList->ports) {
            if (portBase->kind != SyntaxKind::FunctionPort) continue;
            const auto& port = portBase->as<FunctionPortSyntax>();
            if (port.direction.kind != TokenKind::Unknown) dir = port.direction.kind;
            formals.emplace_back(std::string(port.declarator->name.valueText()),
                                 dir == TokenKind::OutputKeyword || dir == TokenKind::InOutKeyword ||
                                     dir == TokenKind::RefKeyword);
        }
        size_t ordered = 0;
        for (const auto* arg : invoc.arguments->parameters) {
            const ExpressionSyntax* actual = nullptr;
            size_t idx = formals.size();
            if (arg->kind == SyntaxKind::OrderedArgument) {
                idx = ordered++;
                actual = extractPortExpr(*arg->as<OrderedArgumentSyntax>().expr);
            } else if (arg->kind == SyntaxKind::NamedArgument) {
                const auto& named = arg->as<NamedArgumentSyntax>();
                for (size_t i = 0; i < formals.size(); ++i) {
                    if (formals[i].first == named.name.valueText()) idx = i;
                }
                if (named.expr) actual = extractPortExpr(*named.expr);
            }
            if (actual && idx < formals.size() && formals[idx].second) collect(actual);
        }
    }
};

// Holds the prefixes of the combinational block being elaborated; cleared when the block ends,
// normally or by an exception.
class CombBlockScope {
public:
    CombBlockScope(ResolutionContext& ctx, const StatementSyntax& body) : ctx_(ctx) {
        BlockWriteScan scan(ctx);
        body.visit(scan);
        ctx.block_write_prefixes = std::make_shared<const BlockWritePrefixes>(std::move(scan.prefixes));
    }
    ~CombBlockScope() { ctx_.block_write_prefixes.reset(); }
    CombBlockScope(const CombBlockScope&) = delete;
    CombBlockScope& operator=(const CombBlockScope&) = delete;

private:
    ResolutionContext& ctx_;
};
}  // namespace

// Resolve procedural combo block in-place on shared DFG
void resolveProceduralComboInPlace(
        const UnresolvedTypes::ProceduralCombo& statement,
        ResolutionContext& ctx
){
    // The body is a `begin ... end` block or a single statement (a one-statement block).
    // always_comb is not sequential
    ctx.is_sequential = false;
    ctx.current_write_origin = proceduralBlockOrigin(ctx, statement);
    ctx.in_procedural_block = true;
    {
        CombBlockScope scope(ctx, *statement);
        resolveStatementInPlace(statement, ctx);
    }
    commitBlockDrivers(ctx);
}

static EventTriggerFact extractSignalEventExpression(
        const SignalEventExpressionSyntax& sigEventExpr,
        const slang::SourceManager& sm
){
    // Accepted: a plain identifier, or a single-level dotted reference
    // ("bus.clk") for interface-member clocks/resets. The dotted name is the
    // lowered node name; downstream clock/reset validation rejects anything
    // that does not resolve to a suitable signal.
    const ExpressionSyntax* expr = sigEventExpr.expr.get();
    while (expr->kind == SyntaxKind::ParenthesizedExpression) {
        expr = expr->as<ParenthesizedExpressionSyntax>().expression;
    }
    const std::string name = [&]() -> std::string {
        if (expr->kind == SyntaxKind::IdentifierSelectName ||
            expr->kind == SyntaxKind::ElementSelectExpression ||
            (expr->kind == SyntaxKind::ScopedName &&
             expr->as<ScopedNameSyntax>().right->kind == SyntaxKind::IdentifierSelectName)) {
            throw CompilerError("Bit-selected and part-selected edges are not supported",
                                resolveSourceLoc(*expr, sm));
        }
        if (expr->kind == SyntaxKind::IdentifierName) {
            return std::string(expr->as<IdentifierNameSyntax>().identifier.valueText());
        }
        if (expr->kind == SyntaxKind::MemberAccessExpression) {
            const auto& member = expr->as<MemberAccessExpressionSyntax>();
            if (member.left->kind == SyntaxKind::IdentifierName) {
                return std::string(
                           member.left->as<IdentifierNameSyntax>().identifier.valueText()) +
                       "." + std::string(member.name.valueText());
            }
        }
        if (expr->kind == SyntaxKind::ScopedName) {
            const auto& scoped = expr->as<ScopedNameSyntax>();
            if (!isPackageScopedName(scoped) &&
                scoped.left->kind == SyntaxKind::IdentifierName &&
                scoped.right->kind == SyntaxKind::IdentifierName) {
                return std::string(
                           scoped.left->as<IdentifierNameSyntax>().identifier.valueText()) +
                       "." + std::string(
                           scoped.right->as<IdentifierNameSyntax>().identifier.valueText());
            }
        }
        throw CompilerError(
                "Expression not supported in edge event", resolveSourceLoc(*expr, sm));
    }();
    edge_t edge;
    if (sigEventExpr.edge.valueText() == "posedge"){
        edge = edge_t::POSEDGE;
    } else if (sigEventExpr.edge.valueText() == "negedge"){
        edge = edge_t::NEGEDGE;
    } else{
        throw CompilerError(
                "Edge must be posedge or negedge.", resolveSourceLoc(sigEventExpr, sm));
    }
    return {edge, name, std::nullopt, resolveSourceLoc(sigEventExpr, sm)};
}

static void extractAsyncTriggerFacts(
        const EventExpressionSyntax* expr,
        std::vector<EventTriggerFact>& triggers,
        const SignalEventExpressionSyntax*& firstLevel,
        const slang::SourceManager& sm){
    switch (expr->kind){
        case SyntaxKind::SignalEventExpression: {
            const auto& signal = expr->as<SignalEventExpressionSyntax>();
            if (signal.iffClause) {
                throw CompilerError("Event control 'iff' clauses are not supported",
                                    resolveSourceLoc(*signal.iffClause, sm));
            }
            if (signal.edge.kind == slang::parsing::TokenKind::Unknown) {
                if (!firstLevel) firstLevel = &signal;
            } else {
                triggers.push_back(extractSignalEventExpression(signal, sm));
            }
            return;
        }
        case SyntaxKind::ParenthesizedEventExpression:{
            const auto& eventExpr = expr->as<ParenthesizedEventExpressionSyntax>().expr;
            return extractAsyncTriggerFacts(eventExpr, triggers, firstLevel, sm);
         }
        case SyntaxKind::BinaryEventExpression:{
            const auto& binaryEventExpr = expr->as<BinaryEventExpressionSyntax>();
            const auto& leftExpr = binaryEventExpr.left;
            const auto& rightExpr = binaryEventExpr.right;
            const auto& token = binaryEventExpr.operatorToken;
            const auto op = token.valueText();
            if (op != "or" && op != ","){
                throw CompilerError("Only OR or comma supported in event list.",
                                    resolveSourceLoc(*expr, sm));
            }
            extractAsyncTriggerFacts(leftExpr, triggers, firstLevel, sm);
            return extractAsyncTriggerFacts(rightExpr, triggers, firstLevel, sm);
        }
        default:
            throw CompilerError("Unsupported event expression", resolveSourceLoc(*expr, sm));
    }
}
// Resolve procedural timing block in-place on shared DFG
void resolveProceduralTimingInPlace(
        const UnresolvedTypes::ProceduralTiming& timingStatement,
        ResolutionContext& ctx
){
    const auto& timingControl = timingStatement->timingControl;
    const auto& statement = timingStatement->statement;
    std::vector<EventTriggerFact> triggerFacts;

    switch (timingControl->kind){
        case SyntaxKind::ImplicitEventControl:
            ctx.is_sequential = false;
            break;
        case SyntaxKind::EventControl:
            throw CompilerError("Event controls without edges are not supported",
                                resolveSourceLoc(*timingControl, ctx.sm));
        case SyntaxKind::EventControlWithExpression:{
            const auto& eventControl = timingControl->as<EventControlWithExpressionSyntax>();
            const SignalEventExpressionSyntax* firstLevel = nullptr;
            extractAsyncTriggerFacts(eventControl.expr, triggerFacts, firstLevel, ctx.sm);
            if (firstLevel) {
                throw CompilerError(triggerFacts.empty()
                                        ? "Event controls without edges are not supported"
                                        : "Mixed edge and level event lists are not supported",
                                    resolveSourceLoc(*firstLevel, ctx.sm));
            }
            ctx.is_sequential = true;
            break;
        }
        default:
            throw CompilerError(
                "Not supported timing control: " + std::string(toString(timingControl->kind)),
                resolveSourceLoc(*timingStatement, ctx.sm));

    }
    ctx.triggers = std::move(triggerFacts);
    ctx.current_write_origin = proceduralBlockOrigin(ctx, timingStatement);
    ctx.in_procedural_block = true;
    {
        std::optional<CombBlockScope> scope;
        if (!ctx.is_sequential) scope.emplace(ctx, *statement);
        resolveStatementInPlace(statement, ctx);
    }
    if (ctx.is_sequential) combineSequentialFlopWrites(ctx);
    commitBlockDrivers(ctx);
}




static void declareLocalAggregateValue(ResolutionContext& ctx,
                                       const std::string& name,
                                       const Type& type) {
    std::vector<AggregateLeafBinding> localLeafPlan;
    collectAggregateLeafPlan(type, name, {}, localLeafPlan);
    for (auto& leaf : localLeafPlan) {
        auto* node = ctx.graph.signal("", leaf.name);
        node->value_width = leaf.leaf_type.packedElementWidth();
        leaf.leaf = node;
        ctx.local_nodes[leaf.name] = node;
    }

    ModuleNodeBinding binding;
    binding.aggregate_leaves = localLeafPlan;
    for (const auto& leaf : localLeafPlan) binding.leaves.push_back(leaf.leaf);
    ctx.local_aggregate_bindings[name] = std::move(binding);
}







Module resolveModule(const UnresolvedModule& unresolved, const ParameterContext& topCtx,
                             const ModuleLookup& moduleLookup,
                             const InterfaceLookup& interfaceLookup,
                             const slang::SourceManager& sourceManager,
                             const PackageRegistry& pkgRegistry,
                             const InstancePath& occurrencePath,
                             std::string_view topModuleName,
                             FrontendDomainFacts* domainFacts,
                             LangMetadata* langMeta,
                             bool allowFlopInitialValues,
                             const ParamOverrideSites* overrideSites,
                             const TypeParamOverrides& typeOverrides,
                             InterfacePortDimensions* interfacePortDimensions) {
    const std::string langMetaModulePath = [&] {
        std::string path;
        for (const auto& elem : occurrencePath.elems) {
            if (!path.empty()) path += ".";
            path += elem;
        }
        return path;
    }();
    const std::string enumScopeName = langMetaModulePath.empty()
        ? unresolved.name : std::string(topModuleName) + "." + langMetaModulePath;
    Module resolved;
    resolved.name = unresolved.name;
    // Shadow symbol table (step 3b); one per module, outlives every context below.
    SymbolTable symbolTable;
    // Imports made outside any module live in the compilation-unit scope, the parent of the
    // module scope: a module's own declarations and imports hide them.
    const ScopeId unitScope = symbolTable.addScope(InvalidScope, ScopeKind::CompilationUnit, "");
    const ScopeId moduleScope = symbolTable.addScope(unitScope, ScopeKind::Module, "");
    auto localCtx = std::make_unique<ParameterContext>(topCtx);
    symbolTable.setModuleDefinition(moduleScope, unresolved.name, *localCtx, enumScopeName);
    for (const auto* fn : unresolved.functions) {
        symbolTable.declareFunction(moduleScope, getFuncName(*fn), fn,
                                    resolveSourceLoc(*fn, sourceManager));
    }
    for (const auto* params : {&unresolved.parameters, &unresolved.localparams}) {
        for (const auto& param : *params) {
            if (param.valueParamLoc) {
                symbolTable.indexConstantFunctionName(moduleScope, param.name, SymKind::Localparam,
                                                      *param.valueParamLoc);
            }
        }
    }
    for (const auto* signals : {&unresolved.inputs, &unresolved.outputs,
                                &unresolved.signals, &unresolved.flops}) {
        for (const auto& signal : *signals) {
            if (signal.declarator) {
                symbolTable.indexConstantFunctionName(moduleScope, signal.name, SymKind::Var,
                    resolveSourceLoc(*signal.declarator, sourceManager));
            }
        }
    }
    // The extractor leaves an external module's body empty, so the rest of this
    // function naturally produces exactly the stub an external module needs:
    // parameters and port nodes and nothing else. Only the port node kinds
    // differ, at the pre-population step below.
    resolved.external = unresolved.is_external;
    ModuleOccurrenceKey occurrence{occurrencePath, resolved.name};
    if (domainFacts) domainFacts->getOrCreate(occurrence);
    // Header parameters and ports see only header imports.
    NamedTypeRegistry  namedTypeRegistry;

    // Constant evaluation and type resolution resolve names through the symbol table from the
    // module scope; the values stay in localCtx / mergedCtx and the package registry.
    const ConstScope modScope{&symbolTable, moduleScope};
    auto publishInterfaceParams = [&](const std::string& base,
                                      const ElaboratedInterfaceScope& iface) {
        auto publish = [&](const std::vector<Param>& params, std::vector<Param>& destination,
                           SymKind kind) {
            for (const auto& param : params) {
                Param qualified = param;
                qualified.name = base + "." + param.name;
                localCtx->values[qualified.name] = param.value;
                symbolTable.declare(moduleScope, qualified.name, kind, qualified.type,
                                    ParamRef{qualified.name});
                destination.push_back(std::move(qualified));
            }
        };
        publish(iface.parameters, resolved.parameters, SymKind::Param);
        publish(iface.localparams, resolved.localparams, SymKind::Localparam);
    };
    auto bindInterfaceParams = [&](LangMetaRecord& record, const ElaboratedInterfaceScope& iface) {
        for (const auto* params : {&iface.parameters, &iface.localparams}) {
            for (const auto& param : *params) {
                record.bindings.push_back(LangMetaBinding{
                    .role = "param:" + param.name,
                    .anchor = {langMetaModulePath, "param", record.name + "." + param.name},
                });
            }
        }
    };

    // Seed the header namespace from package imports.
    applyImports(unresolved.headerImports, pkgRegistry, symbolTable, moduleScope);
    applyImports(unresolved.bodyImports, pkgRegistry, symbolTable, moduleScope);

    // Compilation-unit scope typedefs are visible to header parameters and
    // ports; register them before either resolves. They can only reference
    // package imports and earlier file-scope typedefs, never module state.
    namedTypeRegistry = declareFileScopeTypedefs(unresolved.fileScopeTypedefs, unresolved.unitImports,
                                                symbolTable, unitScope, *localCtx, pkgRegistry,
                                                sourceManager);

    // Resolve header parameters before body imports and body-local typedefs.
    // Header localparams are interleaved with header parameters in declaration order.
    std::vector<std::pair<const UnresolvedParam*, bool>> headerParams;
    for (const auto& param : unresolved.parameters) headerParams.push_back({&param, false});
    for (const auto& param : unresolved.localparams) {
        if (param.header_order >= 0) headerParams.push_back({&param, true});
    }
    std::stable_sort(headerParams.begin(), headerParams.end(), [](const auto& x, const auto& y) {
        return x.first->header_order < y.first->header_order;
    });
    for (const auto& [paramPtr, isLocalParam] : headerParams) {
        const auto& param = *paramPtr;
        if (param.kind == UnresolvedParam::Kind::Type) {
            const auto actual = typeOverrides.find(param.name);
            if (actual != typeOverrides.end()) {
                symbolTable.declareTypedef(moduleScope, param.name, actual->second, param.typeParamLoc);
            } else {
                if (!param.defaultType) {
                    throw CompilerError(
                        "Type parameter '" + param.name + "' requires an override", param.typeParamLoc);
                }
                Type type = resolveType(
                    *param.defaultType, *localCtx, modScope, &pkgRegistry, &sourceManager);
                symbolTable.declareTypedef(moduleScope, param.name, std::move(type), param.typeParamLoc);
            }
            continue;
        }
        if (isLocalParam) {
            if (!param.defaultValue) {
                throw CompilerError("localparam '" + param.name + "' has no value");
            }
            resolved.localparams.push_back(resolveParameter(
                param, topCtx, *localCtx, true, modScope, &pkgRegistry, &sourceManager));
            const Param& declared = resolved.localparams.back();
            symbolTable.declare(moduleScope, declared.name, SymKind::Localparam, declared.type,
                                ParamRef{declared.name}, param.valueParamLoc);
            continue;
        }
        resolved.parameters.push_back(resolveParameter(
            param, topCtx, *localCtx, false, modScope, &pkgRegistry, &sourceManager,
            overrideSites));
        const Param& declared = resolved.parameters.back();
        symbolTable.declare(moduleScope, declared.name, SymKind::Param, declared.type,
                            ParamRef{declared.name}, param.valueParamLoc);
    }

    auto mergeLocalCtx = [&]() {
        auto merged = std::make_unique<ParameterContext>(topCtx);
        for (const auto& [k, v] : localCtx->values) {
            merged->values[k] = v;
        }
        return merged;
    };
    // A module-level typedef hides a wildcard-imported or compilation-unit type of the same
    // name; a type imported explicitly is a conflict (reported by declareTypedef); another
    // typedef of this module is a duplicate.
    auto requireFreshTypeName = [&](const std::string& name) {
        if (symbolTable.findInScope(moduleScope, name)) {
            throw CompilerError("Duplicate typedef in module '" + unresolved.name + "': " + name);
        }
    };

    // === Body-local typedefs and localparams, in SOURCE order ===
    // A later declaration may use an earlier one (a localparam sizing a typedef, a typedef
    // sizing a localparam), and a local declaration hides a wildcard-imported name of the
    // same name from its own position on (IEEE 1800-2023 26.3). The extractor groups members
    // by kind, so each kind becomes items ordered by position here. Signals are not part of
    // it: a constant expression cannot name a signal.
    struct BodyItem {
        SourceLoc loc;
        std::function<void()> run;
    };
    std::vector<BodyItem> bodyItems;
    // Where a signal is declared (its type, else its dimensions, else its initializer).
    auto signalLoc = [&](const UnresolvedSignal& sig) -> std::optional<SourceLoc> {
        if (sig.declarator) return resolveSourceLoc(*sig.declarator, sourceManager);
        if (sig.type.syntax) return resolveSourceLoc(*sig.type.syntax, sourceManager);
        if (sig.dimensions.syntax && !sig.dimensions.syntax->empty()) {
            return resolveSourceLoc(*sig.dimensions.syntax->front(), sourceManager);
        }
        if (sig.initializer) return resolveSourceLoc(*sig.initializer, sourceManager);
        return std::nullopt;
    };

    for (const auto& td : unresolved.enumTypedefs) {
        bodyItems.push_back({resolveSourceLoc(*td.syntax, sourceManager), [&]() {
            const auto& typeName = td.name;
            auto* enumSyntax = &td.syntax->as<EnumTypeSyntax>();
            requireFreshTypeName(typeName);
            const Type enumType = resolveEnumType(*enumSyntax, typeName, enumScopeName + "::" + typeName, *localCtx, modScope,
                                                  &pkgRegistry, &sourceManager);
            namedTypeRegistry.insert_or_assign(typeName, composeType(
                enumType, {}, typedefUnpackedDims(td, *localCtx, pkgRegistry, sourceManager, modScope),
                resolveSourceLoc(*td.syntax, sourceManager)));
            symbolTable.declareTypedef(moduleScope, typeName, namedTypeRegistry.at(typeName),
                                       resolveSourceLoc(*td.syntax, sourceManager));

            // Inject member names as integer constants (for evaluateConstantExpr in localparams)
            // and as typed entries (for buildExprDFG)
            for (const auto& member : enumType.enumInfo().members) {
                localCtx->values[member.name] = enumMemberConstant(enumType, member);
                symbolTable.declare(moduleScope, member.name, SymKind::EnumMember, enumType,
                                    ParamRef{member.name}, resolveSourceLoc(*enumSyntax, sourceManager));
            }
            }});
    }
    for (const auto& td : unresolved.structTypedefs) {
        bodyItems.push_back({resolveSourceLoc(*td.syntax, sourceManager), [&]() {
            requireFreshTypeName(td.name);
            namedTypeRegistry.insert_or_assign(td.name, composeType(
                td.syntax->kind == SyntaxKind::UnionType
                    ? resolveUnionTypedef(td, *localCtx, modScope, unresolved.name + "::" + td.name,
                                          &pkgRegistry, sourceManager)
                    : resolveStructTypedef(
                    td, *localCtx, modScope, unresolved.name + "::" + td.name, &pkgRegistry,
                    &sourceManager),
                {}, typedefUnpackedDims(td, *localCtx, pkgRegistry, sourceManager, modScope),
                resolveSourceLoc(*td.syntax, sourceManager)));
            symbolTable.declareTypedef(moduleScope, td.name, namedTypeRegistry.at(td.name),
                                       resolveSourceLoc(*td.syntax, sourceManager));
            }});
    }
    for (const auto& td : unresolved.typedefs) {
        bodyItems.push_back({resolveSourceLoc(*td.syntax, sourceManager), [&]() {
            requireFreshTypeName(td.name);
            namedTypeRegistry.insert_or_assign(td.name, composeType(
                resolveType(*td.syntax, *localCtx, modScope, &pkgRegistry, &sourceManager),
                {}, typedefUnpackedDims(td, *localCtx, pkgRegistry, sourceManager, modScope),
                resolveSourceLoc(*td.syntax, sourceManager)));
            symbolTable.declareTypedef(moduleScope, td.name, namedTypeRegistry.at(td.name),
                                       resolveSourceLoc(*td.syntax, sourceManager));
            }});
    }
    // Resolve localparams (cannot be overridden by instantiation context)
    // Pass enum registry so enum-typed localparams (e.g. localparam op_t X = OP_NOP) are handled
    for (const auto& param : unresolved.localparams) {
        if (param.header_order >= 0) continue;  // resolved with the header parameters
        if (param.kind == UnresolvedParam::Kind::Type) {
            bodyItems.push_back({param.typeParamLoc.value(), [&]() {
                requireFreshTypeName(param.name);
                namedTypeRegistry.insert_or_assign(param.name, resolveLocalparamType(
                    param, *localCtx, modScope, unresolved.name + "::" + param.name,
                    pkgRegistry, sourceManager));
                symbolTable.declareTypedef(moduleScope, param.name, namedTypeRegistry.at(param.name),
                                           param.typeParamLoc);
            }});
            continue;
        }
        if (!param.defaultValue) {
            throw CompilerError("localparam '" + param.name + "' has no value");
        }
        bodyItems.push_back({resolveSourceLoc(*param.defaultValue, sourceManager), [&]() {
            resolved.localparams.push_back(resolveParameter(
                param, topCtx, *localCtx, true, modScope, &pkgRegistry, &sourceManager));
            const Param& declared = resolved.localparams.back();
            symbolTable.declare(moduleScope, declared.name, SymKind::Localparam, declared.type,
                                ParamRef{declared.name}, param.valueParamLoc);
            }});
    }

    for (const auto& item : bodyItems) {
        if (item.loc.member_path.empty()) {
            throw CompilerError("Declaration in module '" + unresolved.name +
                                "' is not a module-body member: cannot order it", item.loc);
        }
    }
    // Syntax-tree member order is source order (includes and macros are already inlined);
    // declarators of one member (localparam A = 1, B = A;) fall back to line/column.
    std::stable_sort(bodyItems.begin(), bodyItems.end(), [](const BodyItem& x, const BodyItem& y) {
        return SourceLoc::before(x.loc, y.loc);
    });
    auto nextBodyItem = bodyItems.begin();
    auto mergedCtx = mergeLocalCtx();

    if (resolved.external && !unresolved.interfacePorts.empty()) {
        throw CompilerError(std::format(
            "External module '{}': interface ports are not supported", resolved.name));
    }

    // Ordinary port types may refer to the connected interfaces' parameters.
    std::map<std::string, ElaboratedInterfaceScope> interfaceScopes;
    for (const auto& ip : unresolved.interfacePorts) {
        const auto ifIt = interfaceLookup.find(ip.interface_name);
        if (ifIt == interfaceLookup.end()) {
            throw CompilerError(
                "Module '" + unresolved.name + "': unknown interface '" +
                ip.interface_name + "' for port '" + ip.port_name + "'");
        }
        const auto& idef = *ifIt->second;
        std::map<std::string, ConstantValue> overrides;
        for (const auto& p : idef.parameters) {
            if (p.isLocalparam || p.kind == UnresolvedParam::Kind::Type) continue;
            if (auto it = mergedCtx->values.find(ip.port_name + "." + p.name);
                it != mergedCtx->values.end()) {
                overrides.emplace(p.name, it->second);
            }
        }
        auto iface = elaborateInterfaceScope(idef, ip.port_name, overrides, pkgRegistry,
                                             sourceManager);
        publishInterfaceParams(ip.port_name, iface);
        interfaceScopes.emplace(ip.port_name, std::move(iface));
    }
    if (!interfaceScopes.empty()) mergedCtx = mergeLocalCtx();

    std::set<const EnumTypeSyntax*> seenInlineEnums;
    auto registerInlineEnum = [&](const UnresolvedSignal& sig) {
        if (!sig.type.syntax || sig.type.syntax->kind != SyntaxKind::EnumType) return;
        auto* enumSyntax = &sig.type.syntax->as<EnumTypeSyntax>();
        if (!seenInlineEnums.insert(enumSyntax).second) return;
        const Type enumType = resolveType(*enumSyntax, *mergedCtx, modScope, &pkgRegistry, &sourceManager);
        const auto& typeName = enumType.enumInfo().type_name;
        namedTypeRegistry.insert_or_assign(typeName, enumType);
        for (const auto& member : enumType.enumInfo().members) {
            // localCtx too: mergedCtx is rebuilt from it, and the body reads these members.
            localCtx->values[member.name] = enumMemberConstant(enumType, member);
            mergedCtx->values[member.name] = localCtx->values[member.name];
            symbolTable.declare(moduleScope, member.name, SymKind::EnumMember, enumType,
                                ParamRef{member.name}, resolveSourceLoc(*enumSyntax, sourceManager));
        }
    };

    const auto resolvePort = [&](const UnresolvedSignal& port) {
        auto node = resolveModuleNode(port, *mergedCtx, modScope, &pkgRegistry, &sourceManager);
        if (port.type.syntax->kind == SyntaxKind::StructType ||
            port.type.syntax->kind == SyntaxKind::UnionType) {
            node.loc = signalLoc(port);
        }
        return node;
    };
    const auto declarePort = [&](const UnresolvedSignal& port, const ModuleNode& node) {
        symbolTable.declare(moduleScope, node.name, SymKind::Port, node.type,
                            ModuleNodeRef{node.name}, signalLoc(port));
    };
    std::map<const UnresolvedSignal*, ModuleNode> nonAnsiPorts;
    // Resolve non-ANSI port types in body order, while keeping the header's port order.
    if (unresolved.hasNonAnsiPorts) {
        std::vector<std::pair<SourceLoc, const UnresolvedSignal*>> ports;
        for (const auto& port : unresolved.inputs) ports.emplace_back(signalLoc(port).value(), &port);
        for (const auto& port : unresolved.outputs) ports.emplace_back(signalLoc(port).value(), &port);
        std::stable_sort(ports.begin(), ports.end(), [](const auto& a, const auto& b) {
            return SourceLoc::before(a.first, b.first);
        });
        for (const auto& [loc, port] : ports) {
            while (nextBodyItem != bodyItems.end() && SourceLoc::before(nextBodyItem->loc, loc)) {
                nextBodyItem->run();
                ++nextBodyItem;
            }
            mergedCtx = mergeLocalCtx();
            registerInlineEnum(*port);
            ModuleNode node = resolvePort(*port);
            declarePort(*port, node);
            nonAnsiPorts.emplace(port, std::move(node));
        }
    } else {
        for (const auto& sig : unresolved.inputs) registerInlineEnum(sig);
        for (const auto& sig : unresolved.outputs) registerInlineEnum(sig);
    }
    for (const auto& input : unresolved.inputs) {
        ModuleNode node = unresolved.hasNonAnsiPorts
            ? std::move(nonAnsiPorts.at(&input)) : resolvePort(input);
        addInputNode(resolved, node);  // reports name/role collisions before the table sees them
        if (!unresolved.hasNonAnsiPorts) declarePort(input, node);
    }
    for (const auto& output : unresolved.outputs) {
        ModuleNode node = unresolved.hasNonAnsiPorts
            ? std::move(nonAnsiPorts.at(&output)) : resolvePort(output);
        addOutputNode(resolved, node);  // reports name/role collisions before the table sees them
        if (!unresolved.hasNonAnsiPorts) declarePort(output, node);
    }

    // External modules carry packed ports: scalars, vectors and packed
    // structs (the DPI wrapper connects a packed struct as one packed net and
    // maps each field leaf to its bit range). Unpacked aggregates would need
    // their own boundary handling, so reject them rather than mis-wire them.
    if (resolved.external) {
        forEachNamedValueNode(resolved, [&](const ModuleNode& port) {
            if (port.type.hasUnpackedDimensions()) {
                throw CompilerError(std::format(
                    "External module '{}': port '{}' has unpacked dimensions, which are "
                    "not supported", resolved.name, port.name));
            }
            if (port.type.hasStructBase() && !port.type.hasPackedStructBase()) {
                throw CompilerError(std::format(
                    "External module '{}': port '{}' has an unpacked struct type, which is "
                    "not supported", resolved.name, port.name));
            }
        });
    }

    // Interface-typed ports: lower each member to a ModuleNode
    // "<port>.<member>" with the direction given by the declaration-site
    // modport. Interface parameters become qualified Params "<port>.<param>"
    // whose values arrive from the instantiation site (or defaults).
    std::map<std::string, IfacePortView> ifacePortViews;
    for (const auto& ip : unresolved.interfacePorts) {
        const UnresolvedInterface& idef = *interfaceLookup.at(ip.interface_name);
        const UnresolvedModport* modport = findModport(idef, ip.modport_name);
        if (!modport) {
            throw CompilerError(
                "Module '" + unresolved.name + "', port '" + ip.port_name +
                "': interface '" + ip.interface_name + "' has no modport '" +
                ip.modport_name + "'");
        }

        const auto& iface = interfaceScopes.at(ip.port_name);

        IfacePortView view;
        view.interface_name = ip.interface_name;
        view.modport_name = ip.modport_name;
        if (ip.dimensions.syntax && !ip.dimensions.syntax->empty()) {
            view.dimensions = ResolveDimensions(*ip.dimensions.syntax, *mergedCtx,
                                                &pkgRegistry, &sourceManager,
                                                modScope);
        }
        if (interfacePortDimensions) {
            interfacePortDimensions->emplace(ip.port_name, view.dimensions);
        }

        auto addMember = [&](const UnresolvedSignal& sig, bool isOutput) {
            ModuleNode node = resolveInterfaceMemberNode(
                ip.port_name + "." + sig.name, iface.members.at(sig.name), view.dimensions,
                view.dimensions.empty() ? std::nullopt
                    : std::optional(resolveSourceLoc(*(*ip.dimensions.syntax)[0], sourceManager)));
            if (isOutput) addOutputNode(resolved, node);
            else addInputNode(resolved, node);
            symbolTable.declare(moduleScope, node.name, SymKind::Port, node.type,
                                ModuleNodeRef{node.name});
            view.member_is_output[sig.name] = isOutput;
        };
        std::map<std::string, bool> modportDirs;
        for (const auto& [name, isOutput] : modport->member_is_output) {
            modportDirs[name] = isOutput;
        }
        for (const auto& sig : idef.input_ports) addMember(sig, false);
        for (const auto& sig : idef.signal_decls) addMember(sig, modportDirs.at(sig.name));

        if (langMeta) {
            LangMetaRecord record;
            record.kind = "sv.interface_port";
            record.name = ip.port_name;
            record.attrs["interface"] = ip.interface_name;
            record.attrs["modport"] = ip.modport_name;
            record.attrs["array_dims"] = formatInterfaceArrayDims(view.dimensions);
            auto memberBinding = [&](const std::string& member) {
                record.bindings.push_back(LangMetaBinding{
                    .role = "member:" + member,
                    .anchor = {langMetaModulePath, "module_node",
                               ip.port_name + "." + member},
                });
            };
            for (const auto& sig : idef.input_ports) memberBinding(sig.name);
            for (const auto& sig : idef.signal_decls) memberBinding(sig.name);
            bindInterfaceParams(record, iface);
            langMeta->records.push_back(std::move(record));
        }

        ifacePortViews.emplace(ip.port_name, std::move(view));
    }

    for (; nextBodyItem != bodyItems.end(); ++nextBodyItem) nextBodyItem->run();

    mergedCtx = mergeLocalCtx();
    for (const auto& sig : unresolved.signals) registerInlineEnum(sig);
    for (const auto& sig : unresolved.flops)   registerInlineEnum(sig);
    resolved.named_types = namedTypeRegistry;

    std::set<std::string> generateParentFlopNames;
    for (const auto* genBlock : unresolved.generateBlocks) {
        collectGenerateNBATargetsFromMember(
            genBlock, *mergedCtx, sourceManager, pkgRegistry, symbolTable, moduleScope,
            generateParentFlopNames);
    }
    for (const auto& flop : unresolved.flops) {
        generateParentFlopNames.erase(flop.name);
    }
    auto isGenerateParentFlop = [&](const UnresolvedSignal& signal) {
        return generateParentFlopNames.contains(signal.name);
    };

    // Resolve signals
    for (const auto& signal : unresolved.signals) {
        if (isGenerateParentFlop(signal)) continue;
        if (signal.initializer) {
            throw CompilerError(
                "Initializer on variable declaration '" + signal.name +
                "' is not supported: only flops (non-blocking assignment "
                "targets) may have declaration initializers",
                resolveSourceLoc(*signal.initializer, sourceManager));
        }
        auto sig = resolveModuleNode(signal, *mergedCtx, modScope, &pkgRegistry, &sourceManager);
        sig.loc = signal.declarator ? std::optional<SourceLoc>(resolveSourceLoc(*signal.declarator, sourceManager))
                                    : signalLoc(signal);
        addInternalNode(resolved, sig);  // reports collisions before the table sees them
        symbolTable.declare(moduleScope, sig.name, SymKind::Var, sig.type,
                            ModuleNodeRef{sig.name}, signalLoc(signal));
    }

    // Resolve flops
    auto addResolvedFlop = [&](const UnresolvedSignal& flop) {
        const auto& resolvedModuleNode = (resolveModuleNode(flop, *mergedCtx, modScope, &pkgRegistry, &sourceManager));
        std::vector<BitVectorValue> initialValues;
        if (flop.initializer) {
            const auto initLoc = resolveSourceLoc(*flop.initializer, sourceManager);
            if (!allowFlopInitialValues) {
                throw CompilerError(
                    "Initializers on variable declarations are not supported "
                    "in ASIC-strict mode (flop '" + flop.name + "'). "
                    "Use an explicit reset instead.",
                    initLoc);
            }
            const ConstantValue initValue = evaluateConstantValue(
                flop.initializer, resolvedModuleNode.type, *mergedCtx,
                pkgRegistry, modScope, sourceManager);
            initialValues = flattenConstantToLeaves(
                initValue, resolvedModuleNode.type, initLoc);
        }
        // A registered output is already declared as a port; promote it.
        if (symbolTable.findInScope(moduleScope, resolvedModuleNode.name)) {
            symbolTable.promoteToFlop(moduleScope, resolvedModuleNode.name,
                                      resolvedModuleNode.type, resolved.flops.size());
        } else {
            symbolTable.declare(moduleScope, resolvedModuleNode.name, SymKind::Flop,
                                resolvedModuleNode.type, FlopIndex{resolved.flops.size()},
                                signalLoc(flop));
        }
        if (!flop.declarator) {
            throw CompilerError("Flop '" + flop.name + "' has no declaration syntax for its source location");
        }
        resolved.flops.push_back(FlopInfo{
                .name = resolvedModuleNode.name,
                .loc = resolveSourceLoc(*flop.declarator, sourceManager),
                .type = resolvedModuleNode.type,
                .flop_type = FLOP_D,
                .reset_value = std::nullopt,
                .initial_values = std::move(initialValues),
                .clock_domain = InvalidClockId,
                .reset_domains = {},
                .binding = {},
                });
    };
    for (const auto& flop : unresolved.flops) {
        addResolvedFlop(flop);
    }
    for (const auto& signal : unresolved.signals) {
        if (isGenerateParentFlop(signal)) {
            addResolvedFlop(signal);
        }
    }
    for (const auto& output : unresolved.outputs) {
        if (isGenerateParentFlop(output)) {
            addResolvedFlop(output);
        }
    }
    // Output ports may only carry declaration initializers when the port is
    // a flop (registered output); combinational outputs have no storage to
    // initialize.
    for (const auto& output : unresolved.outputs) {
        const Symbol* outSym = symbolTable.findInScope(moduleScope, output.name);
        if (output.initializer && !(outSym && outSym->kind == SymKind::Flop)) {
            throw CompilerError(
                "Initializer on output port '" + output.name +
                "' is not supported: only registered outputs (non-blocking "
                "assignment targets) may have declaration initializers",
                resolveSourceLoc(*output.initializer, sourceManager));
        }
    }

    // Interface instances declared in this module: lower each member to an
    // internal ModuleNode "<instance>.<member>". Port connections (e.g. the
    // interface's clk input) are deferred until the resolution context exists.
    std::map<std::string, IfaceInstanceView> ifaceInstanceViews;
    struct PendingIfaceInstance {
        const UnresolvedInterface* idef;
        const slang::syntax::HierarchicalInstanceSyntax* inst;
        std::string instance_name;
    };
    std::vector<PendingIfaceInstance> pendingIfaceInstances;
    for (const auto& moduleInst : unresolved.hierarchyInstantiation) {
        std::string typeName(moduleInst->type.valueText());
        auto ifIt = interfaceLookup.find(typeName);
        if (ifIt == interfaceLookup.end()) continue;
        const UnresolvedInterface& idef = *ifIt->second;

        std::map<std::string, ConstantValue> overrides = parseInterfaceParamOverrides(
            moduleInst->parameters, idef, *mergedCtx, pkgRegistry, sourceManager,
            modScope);

        for (const auto* inst : moduleInst->instances) {
            if (!inst->decl) {
                throw CompilerError(
                    "Interface instance of '" + typeName + "' requires a name",
                    resolveSourceLoc(*inst, sourceManager));
            }
            std::string instName(inst->decl->name.valueText());
            if (ifaceInstanceViews.contains(instName)) {
                throw CompilerError(
                    "Duplicate interface instance name: " + instName,
                    resolveSourceLoc(*inst, sourceManager));
            }
            const auto iface = elaborateInterfaceScope(idef, instName, overrides, pkgRegistry,
                                                       sourceManager);

            IfaceInstanceView view;
            view.interface_name = typeName;
            if (!inst->decl->dimensions.empty()) {
                view.dimensions = ResolveDimensions(inst->decl->dimensions, *mergedCtx,
                                                    &pkgRegistry, &sourceManager,
                                                    modScope);
            }
            for (const auto& param : iface.parameters) {
                view.param_values.emplace(param.name, param.value);
            }
            publishInterfaceParams(instName, iface);

            auto addMember = [&](const UnresolvedSignal& sig) {
                ModuleNode memberNode = resolveInterfaceMemberNode(
                    instName + "." + sig.name, iface.members.at(sig.name), view.dimensions,
                    resolveSourceLoc(*inst->decl, sourceManager));
                if (sig.declarator) {
                    memberNode.loc = resolveSourceLoc(*sig.declarator, sourceManager);
                } else if (sig.type.syntax) {
                    memberNode.loc = resolveSourceLoc(*sig.type.syntax, sourceManager);
                }
                addInternalNode(resolved, memberNode);
                symbolTable.declare(moduleScope, memberNode.name, SymKind::Var,
                                    memberNode.type, ModuleNodeRef{memberNode.name});
                view.member_names.insert(sig.name);
            };
            for (const auto& sig : idef.input_ports)  addMember(sig);
            for (const auto& sig : idef.signal_decls) addMember(sig);

            if (langMeta) {
                LangMetaRecord record;
                record.kind = "sv.interface_instance";
                record.name = instName;
                record.attrs["interface"] = typeName;
                record.attrs["array_dims"] = formatInterfaceArrayDims(view.dimensions);
                auto memberBinding = [&](const std::string& member) {
                    record.bindings.push_back(LangMetaBinding{
                        .role = "member:" + member,
                        .anchor = {langMetaModulePath, "module_node",
                                   instName + "." + member},
                    });
                };
                for (const auto& sig : idef.input_ports)  memberBinding(sig.name);
                for (const auto& sig : idef.signal_decls) memberBinding(sig.name);
                bindInterfaceParams(record, iface);
                langMeta->records.push_back(std::move(record));
            }

            ifaceInstanceViews.emplace(instName, std::move(view));
            pendingIfaceInstances.push_back(PendingIfaceInstance{&idef, inst, instName});
        }
    }
    if (!ifaceInstanceViews.empty()) mergedCtx = mergeLocalCtx();

    // === Module-local functions are Function symbols of the module scope ===
    // A function's body resolves names and constants in the scope that declares it.
    const SubroutineInfo::DeclScope moduleDeclScope{
        .scope = moduleScope,
        .params = &*mergedCtx};

    // === Create single DFG and pre-populate ===
    resolved.dfg = std::make_unique<DFG>();
    DFG& graph = *resolved.dfg;

    // Pre-populate module PARAMETERS
    for (auto& parameter : resolved.parameters) {
        if (parameter.type.usesAggregateStorage()) {
            continue;
        }
        if (!parameter.value.isBits()) continue;  // e.g. real-valued
        parameter.dfg_node =
            graph.named_constant(parameter.value.toBitVectorValue(), "", parameter.name);
        parameter.dfg_node->value_width = parameter.type.packedElementWidth();
    }

    // Pre-populate module LOCALPARAMS
    // For enum-typed localparams, fix the node type so that buildExprDFG returns
    // properly-typed CONST nodes for them.
    for (auto& parameter : resolved.localparams) {
        if (parameter.type.usesAggregateStorage()) {
            continue;
        }
        if (!parameter.value.isBits()) continue;  // e.g. real-valued
        auto* node =
            graph.named_constant(parameter.value.toBitVectorValue(), "", parameter.name);
        parameter.dfg_node = node;
        node->value_width = parameter.type.packedElementWidth();
    }

    // Pre-populate module INPUTS (ports only)
    forEachInputNode(resolved, [&](ModuleNode& input) {
        if (resolved.external) prePopulateExternalInput(graph, input);
        else prePopulateInput(graph, input);
    });

    // Pre-populate module OUTPUTS (ports only, no driver yet)
    forEachOutputNode(resolved, [&](ModuleNode& output) {
        if (resolved.external) prePopulateExternalOutput(graph, output);
        else prePopulateOutput(graph, output);
    });

    // Pre-populate FLOP .d/.q DFG nodes directly from resolved.flops
    for (auto& flop : resolved.flops) {
        prePopulateFlopNodes(graph, flop);
    }

    // Pre-populate internal nodes (not ports, not flops).
    forEachInternalNode(resolved, [&](ModuleNode& module_node) {
        prePopulateModuleNode(graph, module_node);
    });

    // === Resolve all blocks into the shared graph ===
    // Create resolution context
    ResolutionContext resCtx(
        graph, &resolved, *mergedCtx, sourceManager, domainFacts, occurrence,
        pkgRegistry, moduleLookup);
    resCtx.module_decl_scope = &moduleDeclScope;
    resCtx.top_module_name = topModuleName;
    resCtx.symbols = &symbolTable;
    resCtx.current_scope = moduleScope;
    resCtx.interfaceLookup = &interfaceLookup;
    resCtx.interface_ports = std::move(ifacePortViews);
    resCtx.interface_instances = std::move(ifaceInstanceViews);
    resCtx.lang_meta = langMeta;
    resCtx.allow_flop_initial_values = allowFlopInitialValues;

    // Connect the interface's own input ports (e.g. clk) for each interface
    // instance, now that expressions can be built.
    for (const auto& pending : pendingIfaceInstances) {
        std::set<std::string> connected;
        for (const auto* conn : pending.inst->connections) {
            if (conn->kind != SyntaxKind::NamedPortConnection) {
                throw CompilerError(
                    "Interface instance '" + pending.instance_name +
                    "': only named port connections are supported",
                    resolveSourceLoc(*conn, sourceManager));
            }
            const auto& named = conn->as<NamedPortConnectionSyntax>();
            std::string portName(named.name.valueText());
            bool isInputPort = std::any_of(
                pending.idef->input_ports.begin(), pending.idef->input_ports.end(),
                [&](const auto& sig) { return sig.name == portName; });
            if (!isInputPort) {
                throw CompilerError(
                    "Interface '" + pending.idef->name + "' has no input port '" +
                    portName + "'", resolveSourceLoc(named, sourceManager));
            }
            if (!named.expr) {
                throw CompilerError(
                    "Interface instance '" + pending.instance_name + "': input port '" +
                    portName + "' requires a connection expression",
                    resolveSourceLoc(named, sourceManager));
            }
            auto* expr = extractPortExpr(*named.expr);
            auto loc = resolveSourceLoc(*expr, sourceManager);
            auto* driver = buildExprDFG(expr, resCtx);
            const std::string targetName = pending.instance_name + "." + portName;
            recordFullWrite(resCtx, targetName, loc,
                            "iface-input:" + pending.instance_name + ":" + portName);
            auto* target = lookupTargetNode(resCtx, targetName);
            if (!target) {
                throw CompilerError(
                    "Cannot find interface member node: " + targetName, loc);
            }
            graph.connectDriver(target, DFGOutput(driver));
            connected.insert(portName);
        }
        for (const auto& port : pending.idef->input_ports) {
            if (!connected.contains(port.name)) {
                throw CompilerError(
                    "Interface instance '" + pending.instance_name + "': input port '" +
                    port.name + "' must be connected");
            }
        }
    }

    for (const auto& block : unresolved.proceduralComboBlocks) {
        resolveProceduralComboInPlace(block, resCtx);
    }

    for (const auto& block : unresolved.proceduralTimingBlocks) {
        resolveProceduralTimingInPlace(block, resCtx);
    }

    for (const auto& assign : unresolved.assignStatements) {
        resolveAssignInPlace(assign, resCtx);
    }

    // Net declaration assignments are continuous assigns to the declared net.
    for (const auto& signal : unresolved.signals) {
        if (!signal.netInitializer) continue;
        resolveNetDeclAssign(signal.name, signal.netInitializer, resCtx);
    }

    for (const auto& genBlock : unresolved.generateBlocks) {
        resolveGenerateMemberInPlace(genBlock, resCtx);
    }

    // Resolve submodules and record instance bindings for downstream DFG inlining
    for (const auto& moduleInst: unresolved.hierarchyInstantiation){
        std::string submoduleName(moduleInst->type.valueText());
        if (interfaceLookup.contains(submoduleName)) continue;  // lowered above
        auto it = moduleLookup.find(submoduleName);
        if (it == moduleLookup.end()) {
            throw CompilerError(
                "Submodule '" + submoduleName + "' not found in module lookup");
        }

        InstanceParamOverrides overrides;
        if (moduleInst->parameters) {
            overrides = parseParameterValueAssignment(
                *moduleInst->parameters, *it->second, *mergedCtx, pkgRegistry, sourceManager,
                modScope);
        }

        // Process each instance: resolve the submodule fresh per instance so
        // each gets its own independent DFG (required for inlining).
        for (const auto* inst : moduleInst->instances) {
            std::string instanceName;
            if (inst->decl) {
                instanceName = std::string(inst->decl->name.valueText());
            }

            InstancePath childOccurrencePath = appendInstancePath(occurrencePath, instanceName);
            instantiateSubmoduleInstance(*it->second, submoduleName, *inst,
                                         instanceName, overrides,
                                         childOccurrencePath, resCtx);
        }
    }

    validatePartialTargetsFullyDriven(resCtx);
    rebuildModuleNodeIndexRecursively(resolved);
    return resolved;
}

static InterfaceLookup buildInterfaceLookup(
        const std::vector<std::unique_ptr<UnresolvedInterface>>& interfaces,
        const ModuleLookup& moduleLookup) {
    InterfaceLookup interfaceLookup;
    for (const auto& iface : interfaces) {
        if (moduleLookup.contains(iface->name)) {
            throw CompilerError(
                "Name collision between module and interface: " + iface->name);
        }
        if (!interfaceLookup.emplace(iface->name, iface.get()).second) {
            throw CompilerError("Duplicate interface declaration: " + iface->name);
        }
    }
    return interfaceLookup;
}

Module resolveModules(
    const std::vector<std::unique_ptr<UnresolvedModule>>& modules,
    const std::vector<std::unique_ptr<UnresolvedPackage>>& packages,
    const std::vector<std::unique_ptr<UnresolvedInterface>>& interfaces,
    const slang::SourceManager& sourceManager,
    FrontendDomainFacts* domainFacts,
    LangMetadata* langMeta,
    bool allowFlopInitialValues) {

    // Filter out package declarations from module count
    if (modules.size() != 1) {
        throw CompilerError(std::format(
            "Multiple modules found ({}); use --top to specify the top module",
            modules.size()));
    }

    PackageRegistry pkgRegistry = resolvePackages(packages, sourceManager);

    ModuleLookup moduleLookup;
    for (const auto& module : modules) {
        moduleLookup[module->name] = module.get();
    }
    InterfaceLookup interfaceLookup = buildInterfaceLookup(interfaces, moduleLookup);

    ParameterContext emptyCtx;
    return resolveModule(*modules[0], emptyCtx, moduleLookup, interfaceLookup,
                         sourceManager, pkgRegistry,
                         {}, modules[0]->name, domainFacts, langMeta,
                         allowFlopInitialValues);
}

Module resolveModules(
    const std::vector<std::unique_ptr<UnresolvedModule>>& modules,
    const std::vector<std::unique_ptr<UnresolvedPackage>>& packages,
    const std::vector<std::unique_ptr<UnresolvedInterface>>& interfaces,
    const slang::SourceManager& sourceManager,
    const std::string& topModuleName,
    const ParameterContext& topParams,
    FrontendDomainFacts* domainFacts,
    LangMetadata* langMeta,
    bool allowFlopInitialValues) {

    PackageRegistry pkgRegistry = resolvePackages(packages, sourceManager);

    ModuleLookup moduleLookup;
    for (const auto& module : modules) {
        moduleLookup[module->name] = module.get();
    }
    InterfaceLookup interfaceLookup = buildInterfaceLookup(interfaces, moduleLookup);

    auto it = moduleLookup.find(topModuleName);
    if (it == moduleLookup.end()) {
        throw CompilerError(std::format(
            "Top module '{}' not found in input files", topModuleName));
    }

    // A --params name must be a parameter of the top module.
    for (const auto& [name, value] : topParams.values) {
        const auto formal = std::find_if(it->second->parameters.begin(), it->second->parameters.end(),
                                         [&](const UnresolvedParam& p) { return p.name == name; });
        if (formal == it->second->parameters.end()) {
            throw CompilerError(std::format(
                "--params {}: top module '{}' has no parameter '{}'{}", name, topModuleName, name,
                std::any_of(it->second->localparams.begin(), it->second->localparams.end(),
                            [&](const UnresolvedParam& p) { return p.name == name; })
                    ? " (it is a localparam, which cannot be overridden)" : ""));
        }
        if (formal->kind == UnresolvedParam::Kind::Type) {
            throw CompilerError("--params cannot override type parameter '" + name + "'",
                                formal->typeParamLoc);
        }
    }

    return resolveModule(*it->second, topParams, moduleLookup, interfaceLookup,
                         sourceManager, pkgRegistry,
                         {}, it->second->name, domainFacts, langMeta,
                         allowFlopInitialValues);
}

} // namespace mate
