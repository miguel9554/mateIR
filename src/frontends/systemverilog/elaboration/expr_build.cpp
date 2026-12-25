#include "frontends/systemverilog/elaboration/expr_build.h"
#include "mateir/type_rules.h"

#include "frontends/systemverilog/elaboration/access_path.h"
#include "frontends/systemverilog/elaboration/constant_eval.h"
#include "frontends/systemverilog/elaboration/expr_types.h"
#include "frontends/systemverilog/elaboration/select_path.h"
#include "frontends/systemverilog/elaboration/type_resolve.h"
#include "frontends/systemverilog/passes/type_propagation.h"
#include "frontends/systemverilog/syntax_helpers.h"
#include "frontends/systemverilog/unresolved.h"
#include "mateir/dfg.h"
#include "mateir/module.h"
#include "util/source_loc_resolve.h"

#include "slang/syntax/AllSyntax.h"
#include "slang/syntax/SyntaxKind.h"
#include "slang/syntax/SyntaxVisitor.h"

#include <algorithm>
#include <cstdint>
#include <format>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <unordered_map>
#include <string>
#include <vector>

using namespace slang::syntax;

namespace mate {

// Forward declarations for file-local helpers (definitions below, original order).

std::vector<Type> aggregateLeafTypes(const Type& type) {
    std::vector<AggregateLeafBinding> plan;
    collectAggregateLeafPlan(type, "", {}, plan);
    std::vector<Type> types;
    types.reserve(plan.size());
    for (const auto& leaf : plan) types.push_back(leaf.leaf_type);
    return types;
}

// A scalar ExprValue for a node reused from elsewhere (an operand, a call result): the node
// keeps whatever type it already has.
static ExprValue sharedScalarValue(const Type& type, DFGNode* node) {
    return ExprValue{.type = type, .scalar = node, .leaves = {}, .leaf_paths = {}};
}

// A CONST holding a bit-vector constant (packed structs flattened) of any width; values that fit
// an int64 keep the int64 form (T3a.4 decision 3).
static DFGNode* constantNodeOfValue(ResolutionContext& ctx, const ConstantValue& value) {
    if (const auto small = value.asInt64()) return ctx.graph.constant(*small);
    return ctx.graph.constant(value.toBitVectorValue());
}

// A scalar ExprValue carrying its IEEE self-determined type. A node freshly built by the
// expression and still untyped takes that type here; a typed node (or a CONST, which carries
// its own sign handling) is never retyped.
static ExprValue scalarValue(const Type& type, DFGNode* node) {
    if (node && !node->hasWidth() && node->kind() != DFGOp::CONST && type.packedElementWidth() > 0 &&
        !type.hasUnpackedDimensions() && !type.hasStructBase()) {
        node->value_width = type.packedElementWidth();
    }
    return sharedScalarValue(type, node);
}

// True for `{0{...}}`; evaluates only the multiplier, never the operand.
static bool isZeroReplication(const ExpressionSyntax* e, ResolutionContext& ctx) {
    if (e->kind != SyntaxKind::MultipleConcatenationExpression) return false;
    auto& rep = e->as<MultipleConcatenationExpressionSyntax>();
    return evaluateConstantExpr(rep.expression, ctx.params, ctx.sm, *e,
                                &ctx.pkgRegistry, ctx.constScope()) == 0;
}
static ExprValue exprValueFromConstantParam(const std::string& baseName,
                                            const ConstantValue& cv,
                                            const std::optional<SourceLoc>& loc,
                                            DFG& graph);
static std::string frontendTypeName(const Type& type);
static Type mergeFrontendDataTypes(const ExprValue& lhs,
                                   const ExprValue& rhs,
                                   const std::optional<SourceLoc>& loc);
static bool aggregatePathElemEqual(const AggregatePathElem& lhs, const AggregatePathElem& rhs);
static const ExpressionSyntax* stripParens(const ExpressionSyntax* expr);

static ExprValue buildConditionalExprValue(const ConditionalExpressionSyntax& cond,
                                           ResolutionContext& ctx);
static ExprValue muxAggregates(DFGNode* condNode, const ExprValue& trueValue,
                               const ExprValue& falseValue, ResolutionContext& ctx,
                               const std::optional<SourceLoc>& loc);
static ExprValue retagConstOrReturnValue(ExprValue value,
                                         const Type& targetType,
                                         ResolutionContext& ctx,
                                         const std::optional<SourceLoc>& loc);
static ExprValue constantValueToExprValue(const ConstantValue& value,
                                          ResolutionContext& ctx,
                                          const SourceLoc& loc,
                                          std::string_view name);
static ExprValue buildStructLiteralExprValue(const AssignmentPatternExpressionSyntax& patternExpr,
                                             const Type& structType,
                                             ResolutionContext& ctx,
                                             const std::optional<SourceLoc>& loc,
                                             const ExpressionSyntax* forcedDefault = nullptr);
static ExprValue buildPackedArrayPatternExprValue(
    const AssignmentPatternExpressionSyntax& patternExpr,
    const Type& targetType,
    ResolutionContext& ctx,
    const std::optional<SourceLoc>& loc);

DFGNode* lowerTruth(const ExprValue& value,
                           ResolutionContext& ctx,
                           const std::optional<SourceLoc>& loc) {
    if (!value.scalar || value.type.hasUnpackedDimensions()) {
        throw CompilerError("Truth value of a non-scalar expression", loc);
    }
    if (value.type.packedElementWidth() == 1) return value.scalar;

    auto* node = ctx.graph.reductionOr(value.scalar);
    node->value_width = 1;
    if (loc) node->loc = *loc;
    return node;
}

DFGNode* lowerLogicalNot(const ExprValue& value,
                                ResolutionContext& ctx,
                                const std::optional<SourceLoc>& loc) {
    auto* node = ctx.graph.bitwiseNot(lowerTruth(value, ctx, loc));
    node->value_width = 1;
    if (loc) node->loc = *loc;
    return node;
}

DFGNode* lowerLogicalBinary(DFGOp op,
                                   const ExprValue& lhs,
                                   const ExprValue& rhs,
                                   ResolutionContext& ctx,
                                   const std::optional<SourceLoc>& loc) {
    auto* truthLhs = lowerTruth(lhs, ctx, loc);
    auto* truthRhs = lowerTruth(rhs, ctx, loc);

    DFGNode* node = nullptr;
    switch (op) {
        case DFGOp::BITWISE_AND:
            node = ctx.graph.bitwiseAnd(truthLhs, truthRhs);
            break;
        case DFGOp::BITWISE_OR:
            node = ctx.graph.bitwiseOr(truthLhs, truthRhs);
            break;
        default:
            throw CompilerError(
                std::format("Unsupported logical binary lowering op {}", op), loc);
    }

    node->value_width = 1;
    if (loc) node->loc = *loc;
    return node;
}

// Declared types come from the symbol table only (never from DFG node types).
// nullptr means the name is not declared in this scope chain.
const Type* lookupDeclaredType(const std::string& baseName,
                               const ResolutionContext& ctx,
                               const std::optional<SourceLoc>& loc) {
    if (!ctx.symbols) throw CompilerError("lookupDeclaredType: no symbol table in this context");
    const Type* type = ctx.symbols->lookupType(ctx.current_scope, baseName, loc);
    if (type) return type;
    // A symbol the elaborator leaves untyped (function formal): no declared type to report.
    if (const Symbol* sym = ctx.symbols->lookup(ctx.current_scope, baseName, loc); sym && !sym->typed) {
        return nullptr;
    }
    // Null path only: a name the module knows about must have a table entry.
    bool known = ctx.local_nodes.contains(baseName);
    if (!known && ctx.thisModule) {
        known = findNode(*ctx.thisModule, baseName) != nullptr;
        if (!known) {
            for (const auto& flop : ctx.thisModule->flops) {
                if (flop.name == baseName) { known = true; break; }
            }
        }
    }
    if (known) {
        throw CompilerError("Symbol table has no declared type for '" + baseName +
                            "' known to module '" +
                            (ctx.thisModule ? ctx.thisModule->name : std::string()) + "'");
    }
    return nullptr;
}

const Type* lookupDeclaredTypeWithSuffix(const std::string& baseName,
                                         const std::string& indexSuffix,
                                         const ResolutionContext& ctx,
                                         const std::optional<SourceLoc>& loc) {
    return lookupDeclaredType(baseName + indexSuffix, ctx, loc);
}

// Leaf nodes of an aggregate-valued symbol's current value, in collectAggregateLeafPlan order.
// The storage comes from the resolved Symbol, never from a same-named entry of another scope:
//   Flop            the .q leaves of Module::flops[FlopIndex]
//   ModuleNodeRef   the leaves of that Module node (module-level and named generate-scope signals)
//   no target       function/task local or unnamed-generate-scope local: local_aggregate_bindings
// In a combinational context an earlier write of the same block (readCurrent of the leaf's
// target) wins over the storage node.
static std::vector<DFGNode*> readAggregateLeaves(ResolutionContext& ctx, const Symbol& sym,
                                                 const std::string& baseName, const Type& type,
                                                 const std::vector<AggregateLeafBinding>& plan,
                                                 std::vector<std::shared_ptr<const UnassignedRead>>& unassigned,
                                                 const std::optional<SourceLoc>& loc) {
    unassigned.assign(plan.size(), nullptr);
    if (sym.kind == SymKind::Flop) {
        const auto* fi = std::get_if<FlopIndex>(&sym.target);
        if (!fi || fi->index >= ctx.thisModule->flops.size()) {
            throw CompilerError("Flop symbol '" + baseName + "' has no flop storage", loc);
        }
        const auto& q = ctx.thisModule->flops[fi->index].binding.q_leaves;
        if (q.size() != plan.size()) {
            throw CompilerError("Flop '" + baseName + "' has " + std::to_string(q.size()) +
                                " q leaves, declared type '" + describeType(type) + "' has " +
                                std::to_string(plan.size()), loc);
        }
        return q;
    }
    const ModuleNodeBinding* binding = nullptr;
    if (const auto* ref = std::get_if<ModuleNodeRef>(&sym.target)) {
        const ModuleNode* node = findNode(*ctx.thisModule, ref->name);
        if (!node) throw CompilerError("Module has no node '" + ref->name + "' for '" + baseName + "'", loc);
        binding = &node->binding;
    } else if (std::holds_alternative<std::monostate>(sym.target)) {
        auto it = ctx.local_aggregate_bindings.find(baseName);
        if (it == ctx.local_aggregate_bindings.end()) {
            throw CompilerError("Local aggregate '" + baseName + "' has no storage in this scope", loc);
        }
        binding = &it->second;
    } else {
        throw CompilerError("Aggregate symbol '" + baseName + "' has no value storage", loc);
    }
    if (binding->aggregate_leaves.size() != plan.size()) {
        throw CompilerError("Aggregate '" + baseName + "' has " +
                            std::to_string(binding->aggregate_leaves.size()) +
                            " stored leaves, declared type '" + describeType(type) + "' has " +
                            std::to_string(plan.size()), loc);
    }
    std::vector<DFGNode*> leaves;
    leaves.reserve(plan.size());
    for (size_t i = 0; i < plan.size(); ++i) {
        // A subroutine local is always a run state, whatever the calling block is.
        if (!ctx.is_sequential || sym.kind == SymKind::SubroutineLocal) {
            if (!plan[i].name.starts_with(baseName)) {
                throw CompilerError("Aggregate leaf '" + plan[i].name + "' is not a leaf of '" +
                                    baseName + "'", loc);
            }
            const TargetKey leafKey{sym.id, plan[i].name.substr(baseName.size()), TargetRole::Value};
            unassigned[i] = unassignedBits(ctx, leafKey, plan[i].name, &plan[i].leaf_type);
            if (DFGNode* current = readCurrent(ctx, leafKey)) {
                leaves.push_back(current);
                continue;
            }
        }
        DFGNode* leaf = binding->aggregate_leaves[i].leaf;
        if (!leaf) throw CompilerError("Aggregate '" + baseName + "' has no node for leaf '" + plan[i].name + "'", loc);
        leaves.push_back(leaf);
    }
    return leaves;
}

// Storage node of a scalar Net / Var / Port / Flop symbol (same rules as readAggregateLeaves).
static DFGNode* scalarStorageNode(ResolutionContext& ctx, const Symbol& sym,
                                  const std::string& baseName,
                                  const std::optional<SourceLoc>& loc) {
    DFGNode* node = nullptr;
    if (sym.kind == SymKind::Flop) {
        const auto* fi = std::get_if<FlopIndex>(&sym.target);
        if (!fi || fi->index >= ctx.thisModule->flops.size()) {
            throw CompilerError("Flop symbol '" + baseName + "' has no flop storage", loc);
        }
        const auto& q = ctx.thisModule->flops[fi->index].binding.q_leaves;
        if (q.size() != 1) {
            throw CompilerError("Scalar flop '" + baseName + "' has " + std::to_string(q.size()) +
                                " q leaves", loc);
        }
        node = q.front();
    } else if (const auto* ref = std::get_if<ModuleNodeRef>(&sym.target)) {
        node = lookupNamedNodeInModule(ctx, ref->name);
    } else if (std::holds_alternative<std::monostate>(sym.target)) {
        if (auto it = ctx.local_nodes.find(baseName); it != ctx.local_nodes.end()) node = it->second;
    }
    if (!node || !node->hasWidth()) {
        throw CompilerError("Symbol '" + baseName + "' has no typed storage node", loc);
    }
    return node;
}

static ExprValue exprValueFromConstantParam(const std::string& baseName,
                                            const ConstantValue& cv,
                                            const std::optional<SourceLoc>& loc,
                                            DFG& graph) {
    const Type& type = cv.type();
    if (type.usesAggregateStorage()) {
        std::vector<AggregateLeafBinding> plan;
        collectAggregateLeafPlan(type, baseName, {}, plan);
        const auto fieldLeafValues = cv.scalarLeaves();
        if (fieldLeafValues.size() != plan.size()) {
            throw CompilerError(
                "Aggregate constant leaf count mismatch for parameter '" + baseName + "'", loc);
        }
        std::vector<DFGNode*> leaves;
        leaves.reserve(plan.size());
        std::vector<AggregatePath> leafPaths;
        leafPaths.reserve(plan.size());
        for (size_t i = 0; i < plan.size(); ++i) {
            auto* n = graph.constant(fieldLeafValues[i]->toBitVectorValue());
            n->value_width = plan[i].leaf_type.packedElementWidth();
            if (loc) n->loc = *loc;
            leaves.push_back(n);
            leafPaths.push_back(plan[i].path);
        }
        return ExprValue{
            .type = type,
            .scalar = nullptr,
            .leaves = leaves,
            .leaf_paths = leafPaths,
            .leaf_types = aggregateLeafTypes(type),
        };
    }
    auto* n = graph.constant(cv.toBitVectorValue());
    n->value_width = type.packedElementWidth();
    if (loc) n->loc = *loc;
    return ExprValue{.type = type, .scalar = n, .leaves = {}, .leaf_paths = {}};
}

// The one identifier resolver: name -> Symbol through the scope chain (innermost declaration
// wins, IEEE 1800-2023 23.9), then the value follows from Symbol.kind:
//   Param / Localparam / Genvar / EnumMember / LoopVar  constant from the scope's ParameterContext
//   Net / Var / Port / Flop / SubroutineLocal  current value (a Flop reads its .q leaf)
// Throws when `value` still carries bits that were never written (no select dropped them).
// An unevaluated operand ($bits argument, IEEE 1800-2023 20.6.2) reads nothing: skipped there.
static void requireAssigned(const ResolutionContext& ctx, const ExprValue& value,
                            const std::optional<SourceLoc>& loc) {
    if (ctx.in_unevaluated_operand) return;
    if (value.unassigned) throwReadBeforeAssigned(*value.unassigned, value.unassigned->ranges, loc);
    for (const auto& leaf : value.leaf_unassigned) {
        if (leaf) throwReadBeforeAssigned(*leaf, leaf->ranges, loc);
    }
}

// The target's value before any select: may carry unassigned bits (see ExprValue::unassigned).
static ExprValue exprValueFromIdentifierRaw(const std::string& baseName,
                                            const std::optional<SourceLoc>& loc,
                                            ResolutionContext& ctx);

ExprValue exprValueFromIdentifier(const std::string& baseName,
                                         const std::optional<SourceLoc>& loc,
                                         ResolutionContext& ctx) {
    ExprValue value = exprValueFromIdentifierRaw(baseName, loc, ctx);
    requireAssigned(ctx, value, loc);
    return value;
}

static ExprValue exprValueFromIdentifierRaw(const std::string& baseName,
                                            const std::optional<SourceLoc>& loc,
                                            ResolutionContext& ctx) {
    if (!ctx.symbols) throw CompilerError("exprValueFromIdentifier: no symbol table in this context", loc);
    const Symbol* sym = ctx.symbols->lookup(ctx.current_scope, baseName, loc);
    if (!sym) {
        throw CompilerError("Undeclared or untyped signal: '" + baseName + "'", loc);
    }

    switch (sym->kind) {
        case SymKind::Param:
        case SymKind::Localparam:
        case SymKind::Genvar:
        case SymKind::EnumMember:
        case SymKind::LoopVar: {
            // A package constant (imported or referenced inside its package) is read from the
            // package, not from this scope's ParameterContext.
            if (const Scope& declaring = ctx.symbols->scope(sym->scope);
                declaring.kind == ScopeKind::Package) {
                const PackageEntry& entry = ctx.pkgRegistry.at(declaring.package);
                if (auto c = entry.constants.find(sym->name); c != entry.constants.end()) {
                    return exprValueFromConstantParam(sym->name, c->second, loc, ctx.graph);
                }
                if (auto m = entry.enumMembers.find(sym->name); m != entry.enumMembers.end()) {
                    return exprValueFromConstantParam(sym->name, m->second, loc, ctx.graph);
                }
                throw CompilerError("Package '" + declaring.package + "' has no value for '" +
                                    sym->name + "'", loc);
            }
            auto it = ctx.params.values.find(baseName);
            if (it == ctx.params.values.end()) {
                throw CompilerError("Constant '" + baseName + "' has no value in this scope", loc);
            }
            return exprValueFromConstantParam(baseName, it->second, loc, ctx.graph);
        }
        case SymKind::Net:
        case SymKind::Var:
        case SymKind::Port:
        case SymKind::Flop:
        case SymKind::SubroutineLocal:
            break;
        case SymKind::Typedef:
            throw CompilerError("'" + baseName + "' is a type name, not a value", loc);
        case SymKind::Function:
            throw CompilerError("'" + baseName + "' is a function, not a value", loc);
        case SymKind::Task:
            throw CompilerError("'" + baseName + "' is a task, not a value", loc);
    }

    const Type* declaredType = sym->typed ? &sym->type.value() : nullptr;
    if (declaredType && (declaredType->usesAggregateStorage())) {
        std::vector<AggregateLeafBinding> plan;
        collectAggregateLeafPlan(*declaredType, baseName, {}, plan);
        std::vector<AggregatePath> paths;
        paths.reserve(plan.size());
        for (const auto& leaf : plan) paths.push_back(leaf.path);
        std::vector<std::shared_ptr<const UnassignedRead>> unassigned;
        auto leaves = readAggregateLeaves(ctx, *sym, baseName, *declaredType, plan, unassigned, loc);
        return ExprValue{
            .type = *declaredType,
            .scalar = nullptr,
            .leaves = std::move(leaves),
            .leaf_paths = std::move(paths),
            .leaf_types = aggregateLeafTypes(*declaredType),
            .fill_literal = false,
            .unassigned = nullptr,
            .leaf_unassigned = std::move(unassigned),
        };
    }

    // A function/task local, formal or return variable only has a value once assigned.
    if (sym->kind == SymKind::SubroutineLocal) {
        DFGNode* current = readCurrent(ctx, TargetKey{sym->id, "", TargetRole::Value});
        if (!declaredType) {
            throw CompilerError("Function local '" + baseName + "' has no declared type", loc);
        }
        if (!current && ctx.in_unevaluated_operand) {
            // Only the type is used: an X placeholder stands in for the never-evaluated value.
            current = ctx.graph.x(declaredType->packedElementWidth());
            current->loc = loc;
        }
        if (!current) {
            throw CompilerError("Function local '" + baseName + "' is read before it is assigned", loc);
        }
        return ExprValue{.type = *declaredType, .scalar = current, .leaves = {}, .leaf_paths = {},
                         .leaf_types = {}, .fill_literal = false,
                         .unassigned = unassignedBits(ctx, TargetKey{sym->id, "", TargetRole::Value},
                                                      baseName)};
    }

    // An earlier write of the same combinational block wins over the storage node. Bits this
    // block assigns but has not written yet carry a marker (another block's bits do not: they
    // read the target's own node).
    const TargetKey valueKey{sym->id, "", TargetRole::Value};
    DFGNode* current = (!ctx.is_sequential && sym->kind != SymKind::Flop) ? readCurrent(ctx, valueKey)
                                                                         : nullptr;
    DFGNode* node = current ? current : scalarStorageNode(ctx, *sym, baseName, loc);
    if (!declaredType) {
        throw CompilerError("Symbol '" + baseName + "' has no declared type", loc);
    }
    ExprValue value{.type = *declaredType, .scalar = node, .leaves = {}, .leaf_paths = {}};
    if (!ctx.is_sequential && sym->kind != SymKind::Flop) {
        value.unassigned = unassignedBits(ctx, valueKey, baseName, declaredType);
    }
    return value;
}

// The unassigned marker of leaf `i` of `value` (null when the value carries none).
static std::shared_ptr<const UnassignedRead> leafUnassigned(const ExprValue& value, size_t i) {
    return i < value.leaf_unassigned.size() ? value.leaf_unassigned[i] : nullptr;
}

// Keys of a dynamic read on a self-determined selector (IEEE 1800-2023 §11.5.1). The index of
// each key is a source index (not an offset); only indices the selector type can represent get
// a key, and the key is the index's raw bit pattern at the selector width.
struct DynamicReadSelector {
    DFGNode* node;
    int width;
    bool isSigned;

    bool representable(int64_t idx) const {
        if (isSigned) {
            if (width >= 64) return true;
            const int64_t half = int64_t{1} << (width - 1);
            return idx >= -half && idx < half;
        }
        if (width >= 63) return idx >= 0;
        return idx >= 0 && idx < (int64_t{1} << width);
    }
    DFGMuxKey key(int64_t idx) const {
        return DFGMuxKey::exact(BitVectorValue::fromI64(idx, 64, true).resized(width, true));
    }
};

static DynamicReadSelector dynamicReadSelector(const ExprValue& selector,
                                               const std::optional<SourceLoc>& loc) {
    if (!selector.scalar || selector.type.packedElementWidth() <= 0 || selector.type.hasUnpackedDimensions()) {
        throw CompilerError("Dynamic select index must be a scalar integral expression", loc);
    }
    return {selector.scalar, selector.type.packedElementWidth(), isSigned(selector.type)};
}

// MUX(sel, X, {key(idx) -> data}) over `reads` (one entry per representable in-range index).
// Arms with the same data node share one arm. No reads: the X node itself (M1). Keys covering
// every selector value: no default (B1). Dynamic reads have no key budget.
static DFGNode* buildDynamicReadMux(ResolutionContext& ctx, const DynamicReadSelector& sel,
                                    const std::vector<std::pair<int64_t, DFGNode*>>& reads,
                                    const Type& resultType,
                                    const std::optional<SourceLoc>& loc) {
    DFG& graph = ctx.graph;
    auto makeX = [&] { return ctx.sharedX(graph, resultType.packedElementWidth()); };
    if (reads.empty()) return makeX();
    std::vector<DFGMuxArm> arms;
    std::unordered_map<DFGNode*, size_t> armForData;
    for (const auto& [idx, data] : reads) {
        auto [it, inserted] = armForData.try_emplace(data, arms.size());
        if (inserted) arms.push_back({{}, DFGOutput(data)});
        arms[it->second].keys.push_back(sel.key(idx));
    }
    const bool covered = sel.width < 63 && reads.size() == (uint64_t{1} << sel.width);
    if (covered && arms.size() == 1) return arms.front().data.node;
    std::optional<DFGOutput> fallback;
    if (!covered) fallback = DFGOutput(makeX());
    auto* mux = graph.mux(sel.node, std::move(arms), fallback, "", loc);
    mux->value_width = resultType.packedElementWidth();
    if (loc) mux->loc = *loc;
    return mux;
}

std::pair<Type, int64_t> packedMemberView(const Type& type, const std::string& name,
                                         const std::optional<SourceLoc>& loc) {
    if (type.isUnion()) {
        return {fieldType(type, name, loc), 0};
    }
    if (type.isStructType() && type.hasPackedStructBase()) {
        const auto& selected = fieldType(type, name, loc);
        int64_t low = type.packedElementWidth();
        for (const auto& field : type.structInfo().fields.values()) {
            low -= field.type.packedElementWidth();
            if (field.name == name) break;
        }
        return {selected, low};
    }
    throw CompilerError("Member access requires a packed struct or union view", loc);
}

static std::shared_ptr<const UnassignedRead> sliceUnassigned(
    const std::shared_ptr<const UnassignedRead>& marker, int64_t low, int64_t width) {
    if (!marker) return nullptr;
    const int64_t high = low + width - 1;
    auto narrowed = std::make_shared<UnassignedRead>(*marker);
    narrowed->ranges.clear();
    narrowed->offset += low;
    for (const auto& [rangeHigh, rangeLow] : marker->ranges) {
        if (rangeHigh < low || rangeLow > high) continue;
        narrowed->ranges.emplace_back(std::min(rangeHigh, high) - low,
                                      std::max(rangeLow, low) - low);
    }
    if (narrowed->ranges.empty()) return nullptr;
    return narrowed;
}

// A later selector can discard gaps, but it must see the gaps of every
// possible runtime arm in coordinates of the mux result.
static void mergeReadGaps(std::shared_ptr<UnassignedRead>& result,
                          const std::shared_ptr<const UnassignedRead>& input,
                          const Type& type, int64_t valueLow) {
    if (!input) return;
    if (!result) {
        result = std::make_shared<UnassignedRead>(UnassignedRead{.name = input->name, .type = type});
    } else if (result->name != input->name) {
        result->name = "dynamic selection";
    }
    for (const auto& [high, low] : input->ranges) {
        result->ranges.emplace_back(high + valueLow, low + valueLow);
    }
    for (const auto& gap : input->branch_gaps) {
        const int64_t offset = valueLow - input->offset;
        result->branch_gaps.push_back({gap.low + offset, gap.high + offset, gap.error});
    }
}

static ExprValue readStaticPlace(const ExprValue& value, const Place& place,
                                 ResolutionContext& ctx, const std::optional<SourceLoc>& loc,
                                 bool rangeRead, bool deferGaps = false) {
    const bool aggregate = place.type.usesAggregateStorage();
    ExprValue result{.type = place.type, .scalar = nullptr, .leaves = {}, .leaf_paths = {}};
    std::vector<AggregateLeafBinding> selectedPlan;
    if (aggregate) collectAggregateLeafPlan(place.type, "", {}, selectedPlan);
    const auto layout = segments(value.type, place);
    std::shared_ptr<UnassignedRead> joinedGaps;
    for (const auto& segment : layout) {
        DFGNode* node = value.scalar ? value.scalar : value.leaves.at(segment.leaf);
        const Type& sourceType = value.scalar ? value.type : value.leaf_types.at(segment.leaf);
        auto marker = value.scalar ? value.unassigned : leafUnassigned(value, segment.leaf);
        const bool fullLeaf = !segment.leafLow && segment.width == sourceType.packedElementWidth();
        const bool preserveSlice = place.packedSelection && !aggregate && layout.size() == 1;
        if (!fullLeaf || preserveSlice) {
            node = ctx.graph.slice(node, ctx.graph.constant(segment.leafLow + segment.width - 1),
                                   ctx.graph.constant(segment.leafLow));
            node->value_width = preserveSlice ? place.type.packedElementWidth()
                                       : static_cast<int>(segment.width);
            node->loc = loc;
            marker = sliceUnassigned(marker, segment.leafLow, segment.width);
        }
        if (aggregate) {
            result.leaf_paths.push_back(selectedPlan.at(result.leaves.size()).path);
            result.leaf_types.push_back(fullLeaf ? sourceType : selectedPlan.at(result.leaves.size()).leaf_type);
            result.leaf_unassigned.push_back(std::move(marker));
            result.leaves.push_back(node);
        } else if (layout.size() == 1) {
            result.scalar = node;
            result.unassigned = std::move(marker);
        } else {
            if (deferGaps) mergeReadGaps(joinedGaps, marker, place.type, segment.valueLow);
            else if (marker && !ctx.in_unevaluated_operand) throwReadBeforeAssigned(*marker, marker->ranges, loc);
            result.leaves.push_back(node);
        }
    }
    if (!aggregate && !result.scalar) {
        result.scalar = ctx.graph.concat(result.leaves);
        result.scalar->value_width = place.type.packedElementWidth();
        result.scalar->loc = loc;
        result.leaves.clear();
        result.unassigned = std::move(joinedGaps);
    }
    result.range_value = rangeRead && aggregate &&
                         (place.type.hasUnpackedDimensions() ||
                          (place.type.hasStructBase() && place.type.hasPackedDimensions()));
    return result;
}


// Lower one runtime step using a static place per representable selector key.
// A partly out-of-range window keeps its in-range bits and reads X for the rest.
static ExprValue applyRuntimeSelector(ExprValue value, const AccessStep& access,
                                      ResolutionContext& ctx,
                                      const std::optional<SourceLoc>& loc,
                                      bool followedBySelect) {
    const auto place = resolvePlace(value.type, {&access, 1},
        [&](const ExpressionSyntax* operand, bool required) -> std::optional<int64_t> {
            if (!required) return std::nullopt;
            return evaluateConstantExpr(operand, ctx.params, ctx.sm, *operand,
                                        &ctx.pkgRegistry, ctx.constScope());
        }, nullptr, false, true).value();
    const auto& term = place.dynamic.front();
    const auto selector = buildScalarExprValue(term.index, ctx);
    if (term.op == SelectOp::Element && value.scalar &&
            !value.type.hasStructBase() &&
            (selector.type.packedElementWidth() <= 0 || selector.type.packedElementWidth() > 64)) {
        throw CompilerError("Dynamic packed bit-select selector must be an integer of 1 to 64 bits", loc);
    }
    const auto sel = dynamicReadSelector(selector, loc);
    if (!followedBySelect || value.scalar) requireAssigned(ctx, value, loc);
    if (value.scalar && value.type.hasStructBase()) {
        value = buildAggregateLeavesFromScalar(value, value.type, ctx, loc);
    }

    const bool aggregate = place.type.usesAggregateStorage();
    std::vector<AggregateLeafBinding> plan;
    if (aggregate) collectAggregateLeafPlan(place.type, "", {}, plan);
    std::vector<std::vector<std::pair<int64_t, DFGNode*>>> arms(aggregate ? plan.size() : 1);
    std::vector<std::shared_ptr<UnassignedRead>> missing(arms.size());
    const int64_t elements = term.dimension.size();
    const int64_t lowStart = 1 - term.count;
    const int64_t lowEnd = elements - 1;
    for (int64_t n = lowStart; n <= lowEnd; ++n) {
        // Element muxes historically enumerate keys in numeric index order.
        const int64_t low = term.op == SelectOp::Element && !term.descending()
            ? lowEnd - (n - lowStart) : n;
        const int64_t index = term.indexAt(low);
        if (!sel.representable(index)) continue;
        const int64_t inLow = std::max<int64_t>(low, 0);
        const int64_t inEnd = std::min(low + term.count, elements);
        Place arm = place;
        arm.dynamic.clear();
        arm.lowBit = inLow * term.stride;
        arm.width = (inEnd - inLow) * term.stride;
        if (arm.width != place.width) {
            // A clipped unpacked slice stays an array, so it is read leaf by leaf.
            if (term.unpacked) {
                arm.type = slicedType(arm.type, {0, static_cast<int>(inEnd - inLow - 1)});
            } else {
                arm.type = Type::makeInteger(checkedTypeWidth(arm.width, loc), false);
            }
        }
        auto selected = readStaticPlace(value, arm, ctx, loc, false, followedBySelect);
        if (aggregate) {
            // Leaves are in declaration order: the window's top elements come first.
            const size_t skipped = (low + term.count - inEnd) * (arms.size() / term.count);
            for (size_t i = 0; i < arms.size(); ++i) {
                if (i < skipped || i - skipped >= selected.leaves.size()) {
                    arms[i].emplace_back(index, ctx.sharedX(ctx.graph, plan[i].leaf_type.packedElementWidth()));
                    continue;
                }
                arms[i].emplace_back(index, selected.leaves[i - skipped]);
                mergeReadGaps(missing[i], leafUnassigned(selected, i - skipped), plan[i].leaf_type, 0);
            }
        } else {
            DFGNode* data = selected.scalar;
            if (arm.width != place.width) {
                std::vector<DFGNode*> parts;
                if (inEnd < low + term.count) {
                    parts.push_back(ctx.sharedX(ctx.graph, (low + term.count - inEnd) * term.stride));
                }
                parts.push_back(data);
                if (inLow > low) parts.push_back(ctx.sharedX(ctx.graph, (inLow - low) * term.stride));
                data = ctx.graph.concat(parts);
                data->value_width = place.type.packedElementWidth();
                data->loc = loc;
            }
            mergeReadGaps(missing[0], selected.unassigned, place.type, (inLow - low) * term.stride);
            arms[0].emplace_back(index, data);
        }
    }
    if (!aggregate) {
        auto result = sharedScalarValue(place.type, buildDynamicReadMux(ctx, sel, arms[0], place.type, loc));
        result.unassigned = std::move(missing[0]);
        return result;
    }
    ExprValue result{.type = place.type, .scalar = nullptr, .leaves = {}, .leaf_paths = {}};
    for (size_t i = 0; i < plan.size(); ++i) {
        result.leaves.push_back(buildDynamicReadMux(ctx, sel, arms[i], plan[i].leaf_type, loc));
        result.leaf_paths.push_back(std::move(plan[i].path));
        result.leaf_types.push_back(std::move(plan[i].leaf_type));
        result.leaf_unassigned.push_back(std::move(missing[i]));
    }
    result.range_value = term.unpacked && term.op != SelectOp::Element;
    return result;
}


static std::string frontendTypeName(const Type& type) {
    if (type.isEnum()) return type.enumInfo().type_name;
    if (type.hasStructBase()) return type.structInfo().type_name;
    return "integer";
}

static Type mergeFrontendDataTypes(const ExprValue& lhs,
                                   const ExprValue& rhs,
                                   const std::optional<SourceLoc>& loc) {
    bool lhsEnum = lhs.type.isEnum();
    bool rhsEnum = rhs.type.isEnum();
    if (lhsEnum || rhsEnum) {
        if (lhsEnum && rhsEnum) {
            if (lhs.type.enumInfo().type_name != rhs.type.enumInfo().type_name) {
                throw CompilerError(std::format(
                    "Type error: MUX branches have incompatible types '{}' and '{}'",
                    frontendTypeName(lhs.type), frontendTypeName(rhs.type)), loc);
            }
            return lhs.type;
        }
    }
    return ieee::selfArithmetic("?:", lhs.type, rhs.type, loc);
}

bool typeContainsStructValue(const Type& type) {
    if (type.hasStructBase()) return true;
    if (!type.hasUnpackedDimensions()) return false;
    return typeContainsStructValue(indexedType(type));
}

bool sameUnpackedShape(const std::vector<Dimension>& lhs, const std::vector<Dimension>& rhs,
                       bool outerSizeOnly) {
    if (lhs == rhs) return true;
    return outerSizeOnly && !lhs.empty() && lhs.size() == rhs.size() &&
           lhs.front().size() == rhs.front().size() &&
           std::equal(lhs.begin() + 1, lhs.end(), rhs.begin() + 1);
}

bool sameAggregateStructTypedefShape(const Type& lhs, const Type& rhs, bool outerSizeOnly) {
    if (lhs.packedElementWidth() != rhs.packedElementWidth() ||
        !sameUnpackedShape(lhs.unpackedRanges(), rhs.unpackedRanges(), outerSizeOnly)) {
        return false;
    }
    // Integral elements (a union is one) connect by width even when their packed ranges or
    // signs differ.
    if (!lhs.hasStructBase() && !rhs.hasStructBase()) return true;
    if (!lhs.hasStructBase() || !rhs.hasStructBase()) return false;
    if (outerSizeOnly && !lhs.hasUnpackedDimensions() && lhs.packedRanges() != rhs.packedRanges()) {
        // Both ranges of equal size, or a one-element range against a single struct (the widths
        // are equal, so the extra outer dimension has size one).
        const auto& longer = lhs.packedRanges().size() >= rhs.packedRanges().size() ? lhs : rhs;
        const auto& shorter = &longer == &lhs ? rhs : lhs;
        const size_t extra = longer.packedRanges().size() - shorter.packedRanges().size();
        if (extra > 1 || !longer.hasPackedDimensions()) return false;
        if (!extra && indexRange(longer).size() != indexRange(shorter).size()) return false;
        const auto longerRanges = longer.packedRanges();
        const auto shorterRanges = shorter.packedRanges();
        if (!std::equal(longerRanges.begin() + 1, longerRanges.end(),
                        shorterRanges.begin() + (extra ? 0 : 1))) return false;
    } else if (lhs.packedRanges() != rhs.packedRanges()) {
        return false;
    }

    const auto& left = lhs.structInfo();
    const auto& right = rhs.structInfo();
    if (left.type_identity != right.type_identity || left.is_packed != right.is_packed ||
        left.fields.size() != right.fields.size()) return false;
    for (size_t i = 0; i < left.fields.size(); ++i) {
        const Type& leftField = left.fields[i].type;
        const Type& rightField = right.fields[i].type;
        if (left.fields[i].name != right.fields[i].name ||
            !sameAggregateStructTypedefShape(leftField, rightField)) {
            return false;
        }
        if ((leftField.baseKind() == TypeKind::Union || rightField.baseKind() == TypeKind::Union) &&
            (leftField.baseKind() != rightField.baseKind() ||
             leftField.packedRanges() != rightField.packedRanges() ||
             leftField.unionInfo().type_identity != rightField.unionInfo().type_identity)) {
            return false;
        }
    }
    return true;
}

static bool aggregatePathElemEqual(const AggregatePathElem& lhs, const AggregatePathElem& rhs) {
    if (lhs.kind != rhs.kind) return false;
    if (lhs.kind == AggregatePathElemKind::Field) return lhs.field_name == rhs.field_name;
    return lhs.index == rhs.index;
}

bool aggregatePathEqual(const AggregatePath& lhs, const AggregatePath& rhs) {
    if (lhs.size() != rhs.size()) return false;
    for (size_t i = 0; i < lhs.size(); ++i) {
        if (!aggregatePathElemEqual(lhs[i], rhs[i])) return false;
    }
    return true;
}

DFGNode* buildBooleanConditionNode(const ExpressionSyntax* expr,
                                          ResolutionContext& ctx,
                                          const std::optional<SourceLoc>& loc) {
    ExprValue value = buildExprValue(expr, ctx);
    if (typeContainsStructValue(value.type)) {
        throw CompilerError("whole struct cannot be used as a boolean condition", loc);
    }
    if (value.type.hasUnpackedDimensions() || !value.scalar) {
        throw CompilerError("Array-valued expression used where scalar expression is required", loc);
    }
    return value.scalar;
}

// The condition of `c ? a : b`, built self-determined (§11.4.11).
static DFGNode* buildConditionalPredicate(const ConditionalExpressionSyntax& cond,
                                          ResolutionContext& ctx,
                                          const std::optional<SourceLoc>& loc) {
    if (cond.predicate->conditions.size() != 1) {
        throw CompilerError("Only single condition supported in ternary expression", loc);
    }
    if (cond.predicate->conditions[0]->matchesClause) {
        throw CompilerError("matches clause not supported in ternary expression", loc);
    }
    return buildBooleanConditionNode(cond.predicate->conditions[0]->expr, ctx, loc);
}

// A ?: arm at the merged result width: IEEE 1800-2023 11.4.11 gives the arms the result type,
// so a narrower arm is extended by the RESULT sign (an unsigned result zero-extends). The DFG MUX
// requires arms of the result width.
static DFGNode* muxArmAtMergedWidth(ExprValue arm, const Type& merged,
                                    ResolutionContext& ctx,
                                    const std::optional<SourceLoc>& loc) {
    if (arm.type.packedElementWidth() == merged.packedElementWidth()) return arm.scalar;
    return convertScalarWidth(std::move(arm), merged.packedElementWidth(), isSigned(merged), ctx, loc,
                              isSigned(merged)).scalar;
}

static ExprValue buildConditionalExprValue(const ConditionalExpressionSyntax& cond,
                                           ResolutionContext& ctx) {
    auto loc = resolveSourceLoc(cond, ctx.sm);
    DFGNode* condNode = buildConditionalPredicate(cond, ctx, loc);
    ExprValue trueValue = buildExprValue(cond.left, ctx);
    ExprValue falseValue = buildExprValue(cond.right, ctx);

    if (trueValue.type.hasUnpackedDimensions() || falseValue.type.hasUnpackedDimensions()) {
        return muxAggregates(condNode, trueValue, falseValue, ctx, loc);
    }
    bool trueHasStruct = typeContainsStructValue(trueValue.type);
    bool falseHasStruct = typeContainsStructValue(falseValue.type);
    if (trueHasStruct != falseHasStruct) {
        throw CompilerError("struct/vector assignment is not supported", loc);
    }
    if (!trueHasStruct) {
        if (!trueValue.scalar || !falseValue.scalar) {
            throw CompilerError("Array-valued expression used where scalar expression is required", loc);
        }
        Type mergedType = mergeFrontendDataTypes(trueValue, falseValue, loc);
        auto* node = ctx.graph.mux(condNode,
                                   muxArmAtMergedWidth(trueValue, mergedType, ctx, loc),
                                   muxArmAtMergedWidth(falseValue, mergedType, ctx, loc));
        node->loc = loc;
        node->value_width = mergedType.packedElementWidth();
        return ExprValue{.type = mergedType, .scalar = node, .leaves = {}, .leaf_paths = {}};
    }

    return muxAggregates(condNode, trueValue, falseValue, ctx, loc);
}

static bool equivalentUnpackedArrays(const Type& lhs, const Type& rhs, bool exactBounds) {
    const auto left = lhs.unpackedRanges();
    const auto right = rhs.unpackedRanges();
    if (left.empty() || left.size() != right.size()) return false;
    for (size_t i = 0; i < left.size(); ++i) {
        if (exactBounds ? left[i] != right[i] : left[i].size() != right[i].size()) return false;
    }
    const Type a = lhs.withoutUnpackedDimensions();
    const Type b = rhs.withoutUnpackedDimensions();
    if (a.isEnum() || b.isEnum()) {
        if (!a.isEnum() || !b.isEnum() || a.enumInfo().type_identity != b.enumInfo().type_identity) {
            return false;
        }
    }
    return isSigned(a) == isSigned(b) && sameAggregateStructTypedefShape(a, b);
}

bool equivalentUnpackedArrayAssignmentTypes(const Type& lhs, const Type& rhs) {
    if (!lhs.hasUnpackedDimensions() || !rhs.hasUnpackedDimensions()) return false;
    const auto left = lhs.unpackedRanges();
    const auto right = rhs.unpackedRanges();
    if (left.size() != right.size()) return false;
    for (size_t i = 0; i < left.size(); ++i) {
        if (left[i].size() != right[i].size()) return false;
    }
    const Type a = lhs.withoutUnpackedDimensions();
    const Type b = rhs.withoutUnpackedDimensions();
    if (a.isUnpackedStruct() || b.isUnpackedStruct() ||
        a.isEnum() || b.isEnum()) {
        return equivalentUnpackedArrays(lhs, rhs, false);
    }
    return a.packedElementWidth() == b.packedElementWidth() && isSigned(a) == isSigned(b);
}

bool hasExplicitAggregateArm(const ExpressionSyntax* expr) {
    expr = stripParens(expr);
    switch (expr->kind) {
        case SyntaxKind::CastExpression:
            return true;
        case SyntaxKind::AssignmentPatternExpression:
            return expr->as<AssignmentPatternExpressionSyntax>().type != nullptr;
        case SyntaxKind::ConditionalExpression: {
            const auto& cond = expr->as<ConditionalExpressionSyntax>();
            return hasExplicitAggregateArm(cond.left) || hasExplicitAggregateArm(cond.right);
        }
        default:
            return false;
    }
}

static ExprValue structBits(const ExprValue& value, ResolutionContext& ctx,
                            const std::optional<SourceLoc>& loc);

static ExprValue convertUnpackedArray(ExprValue value, const Type& target, ResolutionContext& ctx,
                                      const std::optional<SourceLoc>& loc) {
    std::vector<AggregateLeafBinding> plan;
    collectAggregateLeafPlan(target, "", {}, plan);
    const bool sameLayout = std::ranges::equal(plan, value.leaf_types,
        [](const AggregateLeafBinding& leaf, const Type& type) {
            return leaf.leaf_type.packedElementWidth() == type.packedElementWidth();
        });
    if (!sameLayout) {
        const ExprValue bits = structBits(value, ctx, loc);
        return buildAggregateLeavesFromScalar(bits, target, ctx, loc);
    }
    value.type = target;
    value.leaf_paths.clear();
    value.leaf_types.clear();
    for (const auto& leaf : plan) {
        value.leaf_paths.push_back(leaf.path);
        value.leaf_types.push_back(leaf.leaf_type);
    }
    return value;
}

void checkUnpackedExpressionTarget(const ExpressionSyntax* expr, const Type& target,
                                   ExprValue& value, ResolutionContext& ctx, bool targetSlice) {
    if (!expr || !target.hasUnpackedDimensions()) return;
    expr = stripParens(expr);
    if (expr->kind == SyntaxKind::ConditionalExpression &&
        !equivalentUnpackedArrays(target, value.type, false)) {
        throw CompilerError("unpacked array conditional does not match the target type",
                            resolveSourceLoc(*expr, ctx.sm));
    }
    if (expr->kind == SyntaxKind::CastExpression && value.type.hasUnpackedDimensions()) {
        const auto loc = resolveSourceLoc(*expr, ctx.sm);
        if (!equivalentUnpackedArrayAssignmentTypes(value.type, target) ||
            !sameUnpackedShape(value.type.unpackedRanges(), target.unpackedRanges(), targetSlice)) {
            throw CompilerError("unpacked array cast does not match the target type", loc);
        }
        value = convertUnpackedArray(std::move(value), target, ctx, loc);
    }
}

// One MUX per leaf between two equivalent aggregate values.
static ExprValue muxAggregates(DFGNode* condNode, const ExprValue& trueValue,
                               const ExprValue& falseValue, ResolutionContext& ctx,
                               const std::optional<SourceLoc>& loc) {
    const bool rangeArm = trueValue.range_value || falseValue.range_value;
    const bool array = trueValue.type.hasUnpackedDimensions() || falseValue.type.hasUnpackedDimensions();
    if (array && (!equivalentUnpackedArrays(trueValue.type, falseValue.type, !rangeArm) ||
                  !sameUnpackedShape(trueValue.type.unpackedRanges(), falseValue.type.unpackedRanges(),
                                     rangeArm))) {
        throw CompilerError("the arms of ?: are not values of the same unpacked type", loc);
    }
    if (!array && !sameAggregateStructTypedefShape(trueValue.type, falseValue.type, rangeArm)) {
        throw CompilerError("whole-struct conditional requires matching typedef names", loc);
    }
    if (trueValue.leaves.size() != falseValue.leaves.size() ||
        trueValue.leaf_paths.size() != falseValue.leaf_paths.size()) {
        throw CompilerError("whole-struct conditional leaf shape mismatch", loc);
    }

    std::vector<DFGNode*> leaves;
    std::vector<Type> leafTypes;
    leaves.reserve(trueValue.leaves.size());
    for (size_t i = 0; i < trueValue.leaves.size(); ++i) {
        // The arms of a range keep their own numbering; leaves pair by position.
        if (!rangeArm && !aggregatePathEqual(trueValue.leaf_paths[i], falseValue.leaf_paths[i])) {
            throw CompilerError("whole-struct conditional leaf path mismatch", loc);
        }
        ExprValue lhsLeaf{.type = trueValue.leaf_types.at(i), .scalar = trueValue.leaves[i],
                          .leaves = {}, .leaf_paths = {}};
        ExprValue rhsLeaf{.type = falseValue.leaf_types.at(i), .scalar = falseValue.leaves[i],
                          .leaves = {}, .leaf_paths = {}};
        const Type mergedType = mergeFrontendDataTypes(lhsLeaf, rhsLeaf, loc);
        auto* mux = ctx.graph.mux(condNode,
                                  muxArmAtMergedWidth(lhsLeaf, mergedType, ctx, loc),
                                  muxArmAtMergedWidth(rhsLeaf, mergedType, ctx, loc));
        if (loc) mux->loc = *loc;
        mux->value_width = mergedType.packedElementWidth();
        leafTypes.push_back(mergedType);
        leaves.push_back(mux);
    }
    return ExprValue{
        .type = trueValue.type,
        .scalar = nullptr,
        .leaves = std::move(leaves),
        .leaf_paths = trueValue.leaf_paths,
        .leaf_types = std::move(leafTypes),
        .range_value = rangeArm,
    };
}

ExprValue buildConditionalExprValueForTarget(
    const ConditionalExpressionSyntax& cond,
    const Type& targetType,
    ResolutionContext& ctx,
    const std::optional<SourceLoc>& loc,
    bool allowAggregateScalarBroadcast) {
    if (targetType.hasUnpackedDimensions()) {
        const auto conditionalLoc = resolveSourceLoc(cond, ctx.sm);
        DFGNode* predicate = buildConditionalPredicate(cond, ctx, conditionalLoc);
        auto buildArm = [&](const ExpressionSyntax* arm) {
            arm = stripParens(arm);
            if (arm->kind == SyntaxKind::AssignmentPatternExpression &&
                !arm->as<AssignmentPatternExpressionSyntax>().type) {
                return buildValueForTargetType(arm, targetType, ctx, conditionalLoc, false);
            }
            if (arm->kind == SyntaxKind::ConditionalExpression) {
                return buildConditionalExprValueForTarget(arm->as<ConditionalExpressionSyntax>(),
                                                          targetType, ctx, conditionalLoc, false);
            }
            return buildExprValue(arm, ctx);
        };
        const ExprValue trueValue = buildArm(cond.left);
        const ExprValue falseValue = buildArm(cond.right);
        ExprValue value = muxAggregates(predicate, trueValue, falseValue, ctx, conditionalLoc);
        checkUnpackedExpressionTarget(&cond, targetType, value, ctx);
        return value;
    }
    if (!targetType.hasStructBaseWithoutUnpackedDimensions()) {
        throw CompilerError("struct/vector assignment is not supported", loc);
    }
    if (cond.predicate->conditions.size() != 1) {
        throw CompilerError("Only single condition supported in ternary expression", loc);
    }
    if (cond.predicate->conditions[0]->matchesClause) {
        throw CompilerError("matches clause not supported in ternary expression", loc);
    }

    DFGNode* condNode = buildBooleanConditionNode(cond.predicate->conditions[0]->expr, ctx, loc);
    ExprValue trueValue = buildValueForTargetType(
        cond.left, targetType, ctx, loc, allowAggregateScalarBroadcast);
    ExprValue falseValue = buildValueForTargetType(
        cond.right, targetType, ctx, loc, allowAggregateScalarBroadcast);

    const bool rangeArm = trueValue.range_value || falseValue.range_value;
    if (!sameAggregateStructTypedefShape(trueValue.type, falseValue.type, rangeArm)) {
        throw CompilerError("whole-struct conditional requires matching typedef names", loc);
    }
    if (trueValue.leaves.size() != falseValue.leaves.size() ||
        trueValue.leaf_paths.size() != falseValue.leaf_paths.size()) {
        throw CompilerError("whole-struct conditional leaf shape mismatch", loc);
    }

    std::vector<DFGNode*> leaves;
    std::vector<Type> leafTypes;
    leaves.reserve(trueValue.leaves.size());
    for (size_t i = 0; i < trueValue.leaves.size(); ++i) {
        if (!aggregatePathEqual(trueValue.leaf_paths[i], falseValue.leaf_paths[i])) {
            throw CompilerError("whole-struct conditional leaf path mismatch", loc);
        }
        ExprValue lhsLeaf{.type = trueValue.leaf_types.at(i), .scalar = trueValue.leaves[i],
                          .leaves = {}, .leaf_paths = {}};
        ExprValue rhsLeaf{.type = falseValue.leaf_types.at(i), .scalar = falseValue.leaves[i],
                          .leaves = {}, .leaf_paths = {}};
        const Type mergedType = mergeFrontendDataTypes(lhsLeaf, rhsLeaf, loc);
        auto* mux = ctx.graph.mux(condNode,
                                  muxArmAtMergedWidth(lhsLeaf, mergedType, ctx, loc),
                                  muxArmAtMergedWidth(rhsLeaf, mergedType, ctx, loc));
        mux->loc = loc;
        mux->value_width = mergedType.packedElementWidth();
        leafTypes.push_back(mergedType);
        leaves.push_back(mux);
    }

    return ExprValue{
        .type = targetType,
        .scalar = nullptr,
        .leaves = std::move(leaves),
        .leaf_paths = trueValue.leaf_paths,
        .leaf_types = std::move(leafTypes),
    };
}

// IEEE 1800-2023 §6.24.1: `T'(x)` of an integral type converts as an assignment would: the
// value is truncated to T's width, or extended by the operand's sign (sign-extended when the
// operand is signed, else zero-extended). The result is a node of `width` bits typed
// Integer(width, sign); extension uses existing ops only (zero: CONCAT(CONST 0, x);
// sign: SLICE repeating the MSB index). `extendSigned` overrides the extension sign (default:
// the value's own sign).
ExprValue convertScalarWidth(ExprValue value,
                                    int width,
                                    bool resultSigned,
                                    ResolutionContext& ctx,
                                    const std::optional<SourceLoc>& loc,
                                    std::optional<bool> extendSigned) {
    const int sourceWidth = value.type.packedElementWidth();
    if (sourceWidth <= 0) {
        throw CompilerError("Cast operand has no width", loc);
    }
    if (sourceWidth == width) return value;
    DFGNode* node = nullptr;
    if (sourceWidth > width) {
        node = ctx.graph.slice(value.scalar, width - 1, 0);
    } else if (extendSigned.value_or(value.type.integralSigned())) {
        std::vector<int64_t> indices;
        indices.reserve(static_cast<size_t>(width));
        for (int i = 0; i < sourceWidth; ++i) indices.push_back(i);
        for (int i = sourceWidth; i < width; ++i) indices.push_back(sourceWidth - 1);
        node = ctx.graph.slice(value.scalar, std::move(indices));
    } else {
        auto* pad = ctx.graph.constant(0);
        pad->value_width = width - sourceWidth;
        if (loc) pad->loc = *loc;
        node = ctx.graph.concat(std::vector<DFGNode*>{pad, value.scalar});
    }
    node->value_width = width;
    if (loc) node->loc = *loc;
    value.scalar = node;
    value.type = Type::makeInteger(width, resultSigned);
    return value;
}

// Retypes CONST `node`, typed `from`, to `to` as a conversion: its value, read at `from` with
// its integral sign (an enum's base sign, IEEE 1800-2023 6.19.3), is truncated or extended to
// `to`'s width (the node type is width-only). The node keeps its name.
static void retypeConst(DFGNode* node, const Type& from, const Type& to) {
    const bool fromSigned = from.integralSigned();
    const BitVectorValue value = node->constValue()
                                     .resized(from.packedElementWidth(), fromSigned)
                                     .resized(to.packedElementWidth(), fromSigned);
    const std::string name = node->name;
    node->rewriteToConst(value);
    node->name = name;
    node->value_width = to.packedElementWidth();
}

static ExprValue retagConstOrReturnValue(ExprValue value,
                                         const Type& targetType,
                                         ResolutionContext& ctx,
                                         const std::optional<SourceLoc>& loc) {
    if (!value.scalar) {
        throw CompilerError("Named-type cast requires a scalar expression", loc);
    }
    if (value.scalar->kind() == DFGOp::CONST && value.type.packedElementWidth() >= targetType.packedElementWidth()) {
        // A constant at least as wide as the target is retyped in place; the payload is
        // truncated to the target width so no stale high bits remain.
        retypeConst(value.scalar, value.type, targetType);
    } else {
        value = convertScalarWidth(std::move(value), targetType.packedElementWidth(), isSigned(targetType),
                                   ctx, loc);
    }
    value.type = targetType;
    return value;
}

static const ExpressionSyntax* stripParens(const ExpressionSyntax* expr) {
    while (expr->kind == SyntaxKind::ParenthesizedExpression) {
        expr = expr->as<ParenthesizedExpressionSyntax>().expression;
    }
    return expr;
}

// A context-determined chain is an operator whose context-determined operands the DFG can build
// at one context width (operand roles: ieee::operatorForm). The DFG has no DIV/MOD/POW nodes, so
// `/ % **` are not chain operators: a constant one is a folded chain leaf (isFoldedLeafKind),
// evaluated by the constant evaluator at the chain's context.
static bool isContextChainKind(SyntaxKind kind) {
    const auto form = ieee::operatorForm(kind);
    if (!form) return false;
    switch (*form) {
        case ieee::OperatorForm::Arithmetic:
            return kind != SyntaxKind::DivideExpression && kind != SyntaxKind::ModExpression;
        case ieee::OperatorForm::Unary:
        case ieee::OperatorForm::Shift:
        case ieee::OperatorForm::Conditional:
            return true;
        case ieee::OperatorForm::Power:
        case ieee::OperatorForm::Compare:
        case ieee::OperatorForm::Logical:
        case ieee::OperatorForm::Concat:
            return false;
    }
    return false;
}

static bool isFoldedLeafKind(SyntaxKind kind) {
    return kind == SyntaxKind::DivideExpression || kind == SyntaxKind::ModExpression ||
           kind == SyntaxKind::PowerExpression;
}

// A conditional whose arms (through parentheses and nested conditionals) include an arithmetic,
// bitwise or shift operator, or a constant `/ % **`: its arms share one context width (§11.6.1). A conditional of plain
// leaves keeps the leaf path (also used for enum and whole-struct arms).
bool conditionalHasChainArm(const ConditionalExpressionSyntax& cond) {
    auto armHasChain = [](const ExpressionSyntax* arm) {
        arm = stripParens(arm);
        if (arm->kind == SyntaxKind::ConditionalExpression) {
            return conditionalHasChainArm(arm->as<ConditionalExpressionSyntax>());
        }
        return arm->kind != SyntaxKind::UnaryPlusExpression &&
               (isContextChainKind(arm->kind) || isFoldedLeafKind(arm->kind));
    };
    return armHasChain(cond.left) || armHasChain(cond.right);
}

bool isContextChainRoot(const ExpressionSyntax* expr) {
    const SyntaxKind kind = stripParens(expr)->kind;
    return isContextChainKind(kind) || isFoldedLeafKind(kind);
}

ExprValue convertOperandToContext(ExprValue value,
                                  int width,
                                  bool chainSigned,
                                  ResolutionContext& ctx,
                                  const std::optional<SourceLoc>& loc) {
    if (value.scalar && !value.fill_literal) {
        const Type wanted = Type::makeInteger(width, chainSigned);
        if (value.type.baseKind() == wanted.baseKind() && value.type.packedElementWidth() == width &&
            isSigned(value.type) == chainSigned) {
            return value;  // already the context type: never retype a shared node
        }
    }
    if (value.scalar && value.scalar->kind() == DFGOp::CONST) {
        // A fresh CONST at the context width (the original may be shared with other readers).
        // A fill literal fills the width; any other constant is truncated, or extended by the
        // chain sign.
        const BitVectorValue own = value.scalar->constValue();
        const BitVectorValue wanted = value.fill_literal
            ? (own.isZero() ? BitVectorValue::zero(width, chainSigned)
                            : BitVectorValue::ones(width, chainSigned))
            : own.resized(width, chainSigned);
        auto* fresh = ctx.graph.constant(wanted);
        fresh->value_width = width;
        if (loc) fresh->loc = *loc;
        value.scalar = fresh;
        value.type = Type::makeInteger(width, chainSigned);
        value.fill_literal = false;
        return value;
    }
    value.fill_literal = false;
    return convertScalarWidth(std::move(value), width, chainSigned, ctx, loc, chainSigned);
}

namespace {

// State of one context-determined chain (IEEE 1800-2023 §11.6.1, §11.8.2). Leaves and
// conditions are built once, in source order, at their self width; the chain sign is known only
// after every leaf is built, so the chain's own ops are emitted afterwards.
struct ContextChain {
    ResolutionContext& ctx;
    int width;
    struct Leaf {
        std::optional<ExprValue> value;        // empty for a runtime division's constant divisor
        std::optional<BitVectorValue> literal; // literal leaves: the parsed value
        // A constant `/ % **` (the DFG has no such ops): value.type is its self type; its value
        // is evaluated at the chain's (width, sign) when emitted (evaluateConstantAt).
        bool folded = false;
    };
    std::unordered_map<const ExpressionSyntax*, Leaf> leaves;
    std::unordered_map<const ExpressionSyntax*, DFGNode*> conditions;
    std::unordered_map<const ExpressionSyntax*, DFGNode*> shiftCounts;  // self-determined
    std::set<const ExpressionSyntax*> runtimeDivisions;
    // The context accepts an unpacked aggregate operand (== / !=, a type cast): such a leaf, the
    // root itself or an arm of a root `?:`, is kept whole in `aggregates` instead of being
    // rejected as non-integral (emitAggregate). The operand's type is known only once it is built.
    bool keepAggregates = false;
    std::unordered_map<const ExpressionSyntax*, ExprValue> aggregates;
    bool chainSigned = false;
    bool hasRightShift = false;
    // The leaves' combined self type (ieee::selfArithmetic over every leaf): its width is the
    // chain's self-determined width (§11.6.1, the widest leaf), its sign signed iff every leaf is
    // (§11.8.1). Null before the first leaf.
    std::optional<Type> self;

    int maxWidth() const { return self ? self->packedElementWidth() : 0; }
    bool allSigned() const { return !self || isSigned(*self); }

    // `leafSelf`: the leaf's flat self type (a fill literal: 1 unsigned bit, §5.7.1).
    void addLeaf(const ExpressionSyntax* expr, Leaf leaf, const Type& leafSelf) {
        self = self ? ieee::selfArithmetic("context-determined operand", *self, leafSelf,
                                           resolveSourceLoc(*expr, ctx.sm))
                    : leafSelf;
        leaves.emplace(expr, std::move(leaf));
    }
};

// Conditional arms inherit the enclosing operator's aggregate context.
void collectContextChain(const ExpressionSyntax* expr, ContextChain& chain, bool scalarOperands) {
    expr = stripParens(expr);
    auto& ctx = chain.ctx;
    if (isContextChainKind(expr->kind)) {
        switch (*ieee::operatorForm(expr->kind)) {
            case ieee::OperatorForm::Arithmetic: {
                const auto& binary = expr->as<BinaryExpressionSyntax>();
                collectContextChain(binary.left, chain, true);
                collectContextChain(binary.right, chain, true);
                return;
            }
            case ieee::OperatorForm::Shift: {
                // The left operand is part of the chain; the count is self-determined, never
                // converted and does not take part in the chain sign (§11.4.10).
                const auto& binary = expr->as<BinaryExpressionSyntax>();
                if (expr->kind == SyntaxKind::LogicalShiftRightExpression ||
                    expr->kind == SyntaxKind::ArithmeticShiftRightExpression) {
                    chain.hasRightShift = true;
                }
                collectContextChain(binary.left, chain, true);
                chain.shiftCounts[expr] = buildExprDFG(binary.right, ctx);
                return;
            }
            case ieee::OperatorForm::Unary:
                collectContextChain(expr->as<PrefixUnaryExpressionSyntax>().operand, chain,
                                    expr->kind != SyntaxKind::UnaryPlusExpression);
                return;
            case ieee::OperatorForm::Conditional: {
                const auto& cond = expr->as<ConditionalExpressionSyntax>();
                const auto loc = resolveSourceLoc(cond, ctx.sm);
                chain.conditions[expr] = buildConditionalPredicate(cond, ctx, loc);
                collectContextChain(cond.left, chain, scalarOperands);
                collectContextChain(cond.right, chain, scalarOperands);
                return;
            }
            default:
                throw CompilerError("[BUG] context chain kind without a chain operand form",
                                    resolveSourceLoc(*expr, ctx.sm));
        }
    }
    switch (expr->kind) {
        case SyntaxKind::IntegerLiteralExpression:
        case SyntaxKind::IntegerVectorExpression: {
            // Literals are parsed, not built: the one CONST is created at W in emit.
            const ConstantValue lit = parseIntegerLiteral(*expr, &ctx.sm);
            ExprValue value{.type = lit.type()};
            const Type leafSelf = Type::makeInteger(value.type.packedElementWidth(), isSigned(value.type));
            chain.addLeaf(expr, ContextChain::Leaf{std::move(value), lit.toBitVectorValue()},
                          leafSelf);
            return;
        }
        case SyntaxKind::UnbasedUnsizedLiteralExpression: {
            // '0 / '1 fill the context width; like the self-determined build, a 32-bit unsigned.
            const auto text = expr->as<LiteralExpressionSyntax>().literal.rawText();
            const char ch = text.empty() ? '0' : text[1];
            ExprValue value{.type = Type::makeInteger(32, false)};
            value.fill_literal = true;
            chain.addLeaf(
                expr,
                ContextChain::Leaf{std::move(value),
                                   BitVectorValue::fromI64(ch == '1' ? -1 : 0, 32, false)},
                Type::makeInteger(1, false));
            return;
        }
        case SyntaxKind::DivideExpression:
        case SyntaxKind::ModExpression:
        case SyntaxKind::PowerExpression: {
            // Preserve the constant path. A runtime quotient or remainder needs its
            // operands in the same chain so the enclosing context determines their sign.
            auto scope = ctx.inlineValueScope().withoutFunctionCalls();
            scope.checkSelfDeterminedOperands = expr->kind != SyntaxKind::PowerExpression;
            std::optional<Type> self;
            try {
                self = constantSelfType(expr, ctx.params, &ctx.pkgRegistry, scope, &ctx.sm);
            } catch (const NotConstant&) {
                const auto loc = resolveSourceLoc(*expr, ctx.sm);
                if (expr->kind == SyntaxKind::PowerExpression) {
                    throw CompilerError("POWER operation requires constant operands", loc);
                }
                const auto& binary = expr->as<BinaryExpressionSyntax>();
                const bool divide = expr->kind == SyntaxKind::DivideExpression;
                const Type divisor = [&]() -> Type {
                    try {
                        auto divisorScope = ctx.inlineValueScope();
                        divisorScope.checkSelfDeterminedOperands = true;
                        return constantSelfType(binary.right, ctx.params, &ctx.pkgRegistry,
                                                divisorScope, &ctx.sm);
                    } catch (const NotConstant&) {
                        throw CompilerError(divide ? "DIV operation requires constant operands"
                                                   : "MOD operation requires constant operands", loc);
                    }
                }();
                chain.addLeaf(stripParens(binary.right), ContextChain::Leaf{}, divisor);
                collectContextChain(binary.left, chain, true);
                chain.runtimeDivisions.insert(expr);
                chain.hasRightShift = true;
                return;
            }
            ExprValue value{.type = self.value()};
            chain.addLeaf(expr, ContextChain::Leaf{std::move(value), std::nullopt, true}, self.value());
            return;
        }
        default: {
            ExprValue leaf = buildExprValue(expr, ctx);
            if (chain.keepAggregates && !scalarOperands &&
                (leaf.type.isUnpackedStruct() || leaf.type.hasUnpackedDimensions())) {
                chain.aggregates.emplace(expr, std::move(leaf));
                return;
            }
            leaf = scalarizeExprValue(std::move(leaf), resolveSourceLoc(*expr, ctx.sm), ctx);
            const Type leafSelf = Type::makeInteger(leaf.type.packedElementWidth(), leaf.type.integralSigned());
            chain.addLeaf(expr, ContextChain::Leaf{std::move(leaf), std::nullopt}, leafSelf);
            return;
        }
    }
}

// A folded leaf's value at the chain's (width, sign). Its operands are context-determined, so they
// are evaluated at the full context width (max of the chain width and its widest leaf: a quotient
// depends on the high operand bits), then truncated to the chain width.
BitVectorValue foldedLeafValue(const ExpressionSyntax* expr, const ContextChain& chain) {
    auto& ctx = chain.ctx;
    return evaluateConstantAt(expr, std::max(chain.width, chain.maxWidth()), chain.chainSigned,
                              ctx.params, &ctx.pkgRegistry, ctx.inlineValueScope(), &ctx.sm)
        .resized(chain.width, chain.chainSigned);
}

DFGNode* emitContextChain(const ExpressionSyntax* expr, ContextChain& chain) {
    expr = stripParens(expr);
    auto& ctx = chain.ctx;
    const auto loc = resolveSourceLoc(*expr, ctx.sm);
    const Type opType = Type::makeInteger(chain.width, chain.chainSigned);
    auto finish = [&](DFGNode* node) {
        node->value_width = opType.packedElementWidth();
        node->loc = loc;
        return node;
    };
    if (chain.runtimeDivisions.contains(expr)) {
        const auto& binary = expr->as<BinaryExpressionSyntax>();
        const bool divide = expr->kind == SyntaxKind::DivideExpression;
        BitVectorValue divisor;
        try {
            divisor = evaluateConstantAt(binary.right, chain.width, chain.chainSigned,
                                         ctx.params, &ctx.pkgRegistry,
                                         ctx.inlineValueScope(), &ctx.sm);
        } catch (const NotConstant&) {
            throw CompilerError(divide ? "DIV operation requires constant operands"
                                       : "MOD operation requires constant operands", loc);
        }
        if (divisor.isZero()) {
            throw CompilerError(divide ? "Division by zero" : "Modulo by zero", loc);
        }
        const auto mask = divisor.sub(BitVectorValue::fromU64(1, chain.width, chain.chainSigned));
        if (!divisor.bitwiseAnd(mask).isZero() ||
            (chain.chainSigned && divisor.getBit(chain.width - 1))) {
            throw CompilerError("Runtime division and modulo require a positive power-of-two divisor",
                                loc);
        }
        int shift = 0;
        while (!divisor.getBit(shift)) ++shift;
        DFGNode* lhs = emitContextChain(binary.left, chain);
        if (shift == 0) {
            return divide ? lhs : finish(ctx.graph.constant(mask));
        }
        auto* maskNode = finish(ctx.graph.constant(mask));
        auto* count = ctx.graph.constant(shift);
        if (!chain.chainSigned) {
            return finish(divide ? ctx.graph.shr(lhs, count)
                                 : ctx.graph.bitwiseAnd(lhs, maskNode));
        }
        // Arithmetic shift rounds down. Bias negative dividends by 2**shift - 1
        // before shifting to truncate toward zero, then recover the signed remainder.
        auto* negative = ctx.graph.slice(lhs, chain.width - 1, chain.width - 1);
        negative->value_width = 1;
        negative->loc = loc;
        auto* zero = finish(ctx.graph.constant(BitVectorValue::zero(chain.width, true)));
        auto* bias = finish(ctx.graph.mux(negative, maskNode, zero));
        auto* adjusted = finish(ctx.graph.add(lhs, bias));
        auto* quotient = finish(ctx.graph.asr(adjusted, count));
        if (divide) return quotient;
        return finish(ctx.graph.sub(lhs, finish(ctx.graph.shl(quotient, count))));
    }
    if (isContextChainKind(expr->kind)) {
        switch (*ieee::operatorForm(expr->kind)) {
            case ieee::OperatorForm::Arithmetic: {
                const auto& binary = expr->as<BinaryExpressionSyntax>();
                DFGNode* lhs = emitContextChain(binary.left, chain);
                DFGNode* rhs = emitContextChain(binary.right, chain);
                switch (expr->kind) {
                    case SyntaxKind::AddExpression: return finish(ctx.graph.add(lhs, rhs));
                    case SyntaxKind::SubtractExpression: return finish(ctx.graph.sub(lhs, rhs));
                    case SyntaxKind::MultiplyExpression: return finish(ctx.graph.mul(lhs, rhs));
                    case SyntaxKind::BinaryAndExpression: return finish(ctx.graph.bitwiseAnd(lhs, rhs));
                    case SyntaxKind::BinaryOrExpression: return finish(ctx.graph.bitwiseOr(lhs, rhs));
                    case SyntaxKind::BinaryXorExpression: return finish(ctx.graph.bitwiseXor(lhs, rhs));
                    case SyntaxKind::BinaryXnorExpression: return finish(ctx.graph.bitwiseXnor(lhs, rhs));
                    default: break;
                }
                break;
            }
            case ieee::OperatorForm::Shift: {
                const auto& binary = expr->as<BinaryExpressionSyntax>();
                DFGNode* lhs = emitContextChain(binary.left, chain);
                DFGNode* count = chain.shiftCounts.at(expr);
                switch (expr->kind) {
                    case SyntaxKind::LogicalShiftLeftExpression:
                    case SyntaxKind::ArithmeticShiftLeftExpression:
                        return finish(ctx.graph.shl(lhs, count));
                    case SyntaxKind::LogicalShiftRightExpression:
                        return finish(ctx.graph.shr(lhs, count));
                    default:
                        // `>>>` is arithmetic only in a signed chain (§11.4.10).
                        return finish(chain.chainSigned ? ctx.graph.asr(lhs, count)
                                                        : ctx.graph.shr(lhs, count));
                }
            }
            case ieee::OperatorForm::Unary: {
                DFGNode* operand =
                    emitContextChain(expr->as<PrefixUnaryExpressionSyntax>().operand, chain);
                switch (expr->kind) {
                    case SyntaxKind::UnaryMinusExpression:
                        return finish(ctx.graph.unaryNegate(operand));
                    case SyntaxKind::UnaryBitwiseNotExpression:
                        return finish(ctx.graph.bitwiseNot(operand));
                    default:
                        return operand;  // unary plus
                }
            }
            case ieee::OperatorForm::Conditional: {
                const auto& cond = expr->as<ConditionalExpressionSyntax>();
                auto lit = chain.leaves.find(stripParens(cond.left));
                auto rit = chain.leaves.find(stripParens(cond.right));
                if (lit != chain.leaves.end() && rit != chain.leaves.end() &&
                    lit->second.value && rit->second.value) {
                    // Arms of mismatched enum types are an error, as in the self-determined build.
                    (void)mergeFrontendDataTypes(lit->second.value.value(), rit->second.value.value(), loc);
                }
                DFGNode* t = emitContextChain(cond.left, chain);
                DFGNode* f = emitContextChain(cond.right, chain);
                return finish(ctx.graph.mux(chain.conditions.at(expr), t, f));
            }
            default:
                break;
        }
        throw CompilerError("[BUG] context chain kind without a chain operand form", loc);
    }
    switch (expr->kind) {
        default: {
            auto it = chain.leaves.find(expr);
            if (it == chain.leaves.end()) {
                throw CompilerError("[BUG] context chain leaf was not built", loc);
            }
            if (it->second.folded) {
                auto* node = ctx.graph.constant(foldedLeafValue(expr, chain));
                node->value_width = opType.packedElementWidth();
                node->loc = loc;
                return node;
            }
            if (it->second.literal) {
                const BitVectorValue& own = *it->second.literal;
                const BitVectorValue wanted = it->second.value.value().fill_literal
                    ? (own.isZero() ? BitVectorValue::zero(chain.width, chain.chainSigned)
                                    : BitVectorValue::ones(chain.width, chain.chainSigned))
                    : own.resized(chain.width, chain.chainSigned);
                auto* node = ctx.graph.constant(wanted);
                node->value_width = opType.packedElementWidth();
                node->loc = loc;
                return node;
            }
            return convertOperandToContext(it->second.value.value(), chain.width, chain.chainSigned, ctx,
                                           loc).scalar;
        }
    }
}

// The value of a collected chain that has aggregate leaves: the leaf itself, or the `?:` over
// them. Anything else mixes an unpacked aggregate with an integral value.
ExprValue emitAggregate(const ExpressionSyntax* expr, ContextChain& chain) {
    expr = stripParens(expr);
    if (auto it = chain.aggregates.find(expr); it != chain.aggregates.end()) return it->second;
    const auto loc = resolveSourceLoc(*expr, chain.ctx.sm);
    if (expr->kind != SyntaxKind::ConditionalExpression) {
        throw CompilerError("an unpacked struct or array cannot be combined with an integral "
                            "operand (IEEE 1800-2023 7.2.1)", loc);
    }
    const auto& cond = expr->as<ConditionalExpressionSyntax>();
    const ExprValue trueValue = emitAggregate(cond.left, chain);
    const ExprValue falseValue = emitAggregate(cond.right, chain);
    return muxAggregates(chain.conditions.at(expr), trueValue, falseValue, chain.ctx, loc);
}

// Builds `expr` as one chain. `contextWidth` is the width of the context; without one the chain is
// self-determined: its width is the widest leaf (`selfChainType`: collect phase only, which equals
// the IEEE self type of the root) and its sign is signed iff every leaf is.
// `keepAggregates`: the context accepts an unpacked aggregate, returned as such.
static ExprValue buildChain(const ExpressionSyntax* expr, std::optional<int> contextWidth,
                            ResolutionContext& ctx, bool operandsSigned,
                            bool keepAggregates = false) {
    const auto loc = resolveSourceLoc(*expr, ctx.sm);
    ContextChain chain{.ctx = ctx, .width = 0};
    chain.keepAggregates = keepAggregates;
    collectContextChain(expr, chain, false);
    if (!chain.aggregates.empty()) return emitAggregate(expr, chain);
    chain.chainSigned = operandsSigned && chain.allSigned();
    const int resultWidth = contextWidth ? *contextWidth : chain.maxWidth();
    if (resultWidth <= 0) {
        throw CompilerError("context-determined expression has no width", loc);
    }
    // +-*&|^~ and left shifts are exact at the context width (their low bits depend only on low
    // operand bits). A right shift needs the operand bits above it, so a chain with one is
    // evaluated at max(context, widest leaf), as IEEE does, and truncated at the end.
    chain.width = chain.hasRightShift ? std::max(resultWidth, chain.maxWidth()) : resultWidth;
    DFGNode* root = emitContextChain(expr, chain);
    const Type result = Type::makeVector(resultWidth, chain.chainSigned);
    if (!root->hasWidth() || root->width() != result.packedElementWidth()) {
        // A right-shift chain is truncated to the context width (a passthrough leaf is already
        // W wide; node types are width-only, so a sign difference needs no node).
        auto* truncated = ctx.graph.slice(root, result.packedElementWidth() - 1, 0);
        truncated->value_width = result.packedElementWidth();
        if (root->loc) truncated->loc = root->loc;
        root = truncated;
    }
    return ExprValue{.type = result, .scalar = root, .leaves = {}, .leaf_paths = {}};
}

}  // namespace

// ---- shared context over several roots (IEEE 1800-2023 §11.6.1, §11.8.1) ----

struct SharedContextState {
    ResolutionContext& ctx;
    struct Root {
        const ExpressionSyntax* expr = nullptr;  // null for a typed root
        std::unique_ptr<ContextChain> chain;
        int typedWidth = 0;
        bool typedSigned = false;
        DFGNode* emitted = nullptr;
        std::optional<ExprValue> aggregate;  // an unpacked aggregate operand (addComparable)
    };
    std::vector<Root> roots;
    std::optional<Type> type;
};

SharedContext::SharedContext(ResolutionContext& ctx)
    : state_(new SharedContextState{.ctx = ctx, .roots = {}, .type = std::nullopt}) {}
SharedContext::~SharedContext() = default;

static size_t addRoot(SharedContextState& st, const ExpressionSyntax* root, bool keepAggregates) {
    if (st.type) {
        throw CompilerError("[BUG] SharedContext::add after type()",
                            resolveSourceLoc(*root, st.ctx.sm));
    }
    SharedContextState::Root r;
    r.expr = root;
    r.chain.reset(new ContextChain{.ctx = st.ctx, .width = 0});
    r.chain->keepAggregates = keepAggregates;
    collectContextChain(root, *r.chain, false);
    if (!r.chain->aggregates.empty()) r.aggregate = emitAggregate(root, *r.chain);
    st.roots.push_back(std::move(r));
    return st.roots.size() - 1;
}

size_t SharedContext::add(const ExpressionSyntax* root) { return addRoot(*state_, root, false); }

size_t SharedContext::addComparable(const ExpressionSyntax* root) {
    return addRoot(*state_, root, true);
}

const ExprValue* SharedContext::aggregateOperand(size_t i) const {
    const auto& r = state_->roots.at(i);
    return r.aggregate ? &*r.aggregate : nullptr;
}

size_t SharedContext::addTyped(int width, bool isSigned) {
    auto& st = *state_;
    if (st.type) throw CompilerError("[BUG] SharedContext::addTyped after type()", std::nullopt);
    SharedContextState::Root r;
    r.typedWidth = width;
    r.typedSigned = isSigned;
    st.roots.push_back(std::move(r));
    return st.roots.size() - 1;
}

// The self type of a constant name or concatenation read without building a node, or nullopt.
static std::optional<Type> constantItemSelfType(const ExpressionSyntax* expr,
                                                ResolutionContext& ctx) {
    expr = stripParens(expr);
    const auto isScalar = [](const Type& t) { return !t.hasStructBase() && !t.hasUnpackedDimensions(); };
    switch (expr->kind) {
        case SyntaxKind::ConcatenationExpression:
            return ieee::selfConcat(
                constantExprWidth(expr, &ctx.sm, &ctx.params, ctx.constScope(), &ctx.pkgRegistry),
                resolveSourceLoc(*expr, ctx.sm));
        case SyntaxKind::IdentifierName: {
            if (!ctx.symbols) return std::nullopt;
            const std::string name(expr->as<IdentifierNameSyntax>().identifier.valueText());
            const Symbol* sym =
                ctx.symbols->lookup(ctx.current_scope, name, resolveSourceLoc(*expr, ctx.sm));
            if (!sym) return std::nullopt;
            switch (sym->kind) {
                case SymKind::Param:
                case SymKind::Localparam:
                case SymKind::Genvar:
                case SymKind::EnumMember:
                case SymKind::LoopVar: break;
                default: return std::nullopt;
            }
            if (const Scope& declaring = ctx.symbols->scope(sym->scope);
                declaring.kind == ScopeKind::Package) {
                const PackageEntry& entry = ctx.pkgRegistry.at(declaring.package);
                if (auto c = entry.constants.find(sym->name); c != entry.constants.end()) {
                    return isScalar(c->second.type()) ? std::optional<Type>(c->second.type())
                                                      : std::nullopt;
                }
                if (auto m = entry.enumMembers.find(sym->name); m != entry.enumMembers.end()) {
                    return m->second.type();
                }
                return std::nullopt;
            }
            auto it = ctx.params.values.find(name);
            if (it == ctx.params.values.end() || !isScalar(it->second.type())) return std::nullopt;
            return it->second.type();
        }
        case SyntaxKind::ScopedName: {
            const auto& scoped = expr->as<ScopedNameSyntax>();
            if (scoped.separator.rawText() != "::" ||
                scoped.left->kind != SyntaxKind::IdentifierName ||
                scoped.right->kind != SyntaxKind::IdentifierName) {
                return std::nullopt;
            }
            const std::string pkgName(scoped.left->as<IdentifierNameSyntax>().identifier.valueText());
            const std::string itemName(scoped.right->as<IdentifierNameSyntax>().identifier.valueText());
            auto pkgIt = ctx.pkgRegistry.find(pkgName);
            if (pkgIt == ctx.pkgRegistry.end()) return std::nullopt;
            if (auto m = pkgIt->second.enumMembers.find(itemName);
                m != pkgIt->second.enumMembers.end()) {
                return m->second.type();
            }
            if (auto c = pkgIt->second.constants.find(itemName);
                c != pkgIt->second.constants.end() && isScalar(c->second.type())) {
                return c->second.type();
            }
            return std::nullopt;
        }
        default: return std::nullopt;
    }
}

size_t SharedContext::addConstant(const ExpressionSyntax* root) {
    const auto* e = stripParens(root);
    if (e->kind != SyntaxKind::IntegerLiteralExpression &&
        e->kind != SyntaxKind::IntegerVectorExpression &&
        e->kind != SyntaxKind::UnbasedUnsizedLiteralExpression) {
        if (auto t = constantItemSelfType(e, state_->ctx)) {
            return addTyped(t->packedElementWidth(), t->integralSigned());
        }
    }
    return add(root);
}

int SharedContext::selfWidth(size_t i) const {
    const auto& r = state_->roots.at(i);
    return r.chain ? r.chain->maxWidth() : r.typedWidth;
}

bool SharedContext::selfSigned(size_t i) const {
    const auto& r = state_->roots.at(i);
    return r.chain ? r.chain->allSigned() : r.typedSigned;
}

const Type& SharedContext::type() {
    auto& st = *state_;
    if (st.type) return *st.type;
    if (st.roots.empty()) throw CompilerError("[BUG] SharedContext has no roots", std::nullopt);
    const auto rootLoc = [&](size_t i) -> std::optional<SourceLoc> {
        const auto* e = st.roots[i].expr;
        return e ? std::optional<SourceLoc>(resolveSourceLoc(*e, st.ctx.sm)) : std::nullopt;
    };
    const auto rootSelf = [&](size_t i) { return Type::makeInteger(selfWidth(i), selfSigned(i)); };
    Type shared = rootSelf(0);
    for (size_t i = 1; i < st.roots.size(); ++i) {
        shared = ieee::compareContext("shared context", shared, rootSelf(i), rootLoc(i));
    }
    if (shared.packedElementWidth() <= 0) {
        throw CompilerError("context-determined expression has no width", rootLoc(0));
    }
    for (auto& r : st.roots) {
        if (!r.chain) continue;
        r.chain->chainSigned = isSigned(shared);
        r.chain->width = r.chain->hasRightShift ? std::max(shared.packedElementWidth(), r.chain->maxWidth())
                                                : shared.packedElementWidth();
    }
    st.type = shared;
    return *st.type;
}

static const ContextChain::Leaf* rootLeaf(const SharedContextState::Root& r) {
    if (!r.chain || !r.expr) return nullptr;
    auto it = r.chain->leaves.find(stripParens(r.expr));
    return it == r.chain->leaves.end() ? nullptr : &it->second;
}

bool SharedContext::isFill(size_t i) const {
    const auto* leaf = rootLeaf(state_->roots.at(i));
    return leaf && leaf->value && leaf->value->fill_literal;
}

const ExprValue* SharedContext::bareLeaf(size_t i) const {
    const auto* leaf = rootLeaf(state_->roots.at(i));
    if (!leaf || !leaf->value || leaf->literal || leaf->value->fill_literal || !leaf->value->scalar)
        return nullptr;
    return &*leaf->value;
}

std::optional<BitVectorValue> SharedContext::constantValue(size_t i) {
    const Type& W = type();
    const auto* leaf = rootLeaf(state_->roots.at(i));
    if (!leaf || !leaf->value) return std::nullopt;
    if (leaf->value->fill_literal) {
        const bool zero = leaf->literal->isZero();
        return zero ? BitVectorValue::zero(W.packedElementWidth(), isSigned(W))
                    : BitVectorValue::ones(W.packedElementWidth(), isSigned(W));
    }
    if (leaf->literal) return leaf->literal->resized(W.packedElementWidth(), isSigned(W));
    if (leaf->folded) return foldedLeafValue(stripParens(state_->roots.at(i).expr), *state_->roots.at(i).chain);
    if (leaf->value->scalar && leaf->value->scalar->kind() == DFGOp::CONST) {
        return leaf->value->scalar->constValue().resized(W.packedElementWidth(), isSigned(W));
    }
    return std::nullopt;
}

DFGNode* SharedContext::emit(size_t i) {
    type();
    auto& r = state_->roots.at(i);
    if (!r.chain) throw CompilerError("[BUG] SharedContext::emit of a typed root", std::nullopt);
    if (!r.emitted) r.emitted = emitContextChain(r.expr, *r.chain);
    return r.emitted;
}

enum class CompareKind { Eq, Ne, Lt, Le, Gt, Ge };

static const char* compareSymbol(CompareKind kind) {
    switch (kind) {
        case CompareKind::Eq: return "==";
        case CompareKind::Ne: return "!=";
        case CompareKind::Lt: return "<";
        case CompareKind::Le: return "<=";
        case CompareKind::Gt: return ">";
        default: return ">=";
    }
}

// One comparison between roots `li` and `ri` of `sc`, evaluated in the shared context (W, S): both
// operands are converted to W by S (§11.8.2) and compared as S says. Enum operands compare by
// value, as their base integral type (§6.19.3); two different enum types are rejected.
// A leaf compared with a constant that fits the leaf's own width is compared at that width: the
// extension by S is order-preserving, so the result is the same with no extension node. A
// constant that does not fit never equals the leaf (== is 0, != is 1).
static DFGNode* emitComparison(SharedContext& sc, CompareKind kind, size_t li, size_t ri,
                               ResolutionContext& ctx, const std::optional<SourceLoc>& loc) {
    const Type W = sc.type();
    const ExprValue* lleaf = sc.bareLeaf(li);
    const ExprValue* rleaf = sc.bareLeaf(ri);
    const bool lEnum = lleaf && lleaf->type.isEnum();
    const bool rEnum = rleaf && rleaf->type.isEnum();
    if (lEnum && rEnum && lleaf->type.enumInfo().type_name != rleaf->type.enumInfo().type_name) {
        throw CompilerError(std::format("Type error: cannot compare '{}' and '{}' with {}",
                                        lleaf->type.enumInfo().type_name,
                                        rleaf->type.enumInfo().type_name, compareSymbol(kind)),
                            loc);
    }
    const bool enumInvolved = lEnum || rEnum;
    const bool equality = kind == CompareKind::Eq || kind == CompareKind::Ne;
    const Type one = ieee::selfOneBit();

    auto freshConst = [&](const BitVectorValue& value, int width, bool isSigned) {
        auto* node = ctx.graph.constant(value.resized(width, isSigned));
        node->value_width = width;
        if (loc) node->loc = *loc;
        return node;
    };
    auto finish = [&](DFGNode* eqOrRel) -> DFGNode* {
        if (!eqOrRel->hasWidth() || enumInvolved) eqOrRel->value_width = one.packedElementWidth();
        if (loc) eqOrRel->loc = *loc;
        if (kind == CompareKind::Ne) {
            return lowerLogicalNot(
                ExprValue{.type = one, .scalar = eqOrRel, .leaves = {}, .leaf_paths = {}}, ctx,
                loc);
        }
        return eqOrRel;
    };
    auto build = [&](DFGNode* a, DFGNode* b) -> DFGNode* {
        switch (kind) {
            case CompareKind::Eq:
            case CompareKind::Ne: return finish(ctx.graph.eq(a, b));
            // The relational op itself carries the chain sign S (§11.8.1); operand node types
            // are not consulted by the compare.
            case CompareKind::Lt: return finish(isSigned(W) ? ctx.graph.slt(a, b) : ctx.graph.lt(a, b));
            case CompareKind::Le: return finish(isSigned(W) ? ctx.graph.sle(a, b) : ctx.graph.le(a, b));
            case CompareKind::Gt: return finish(isSigned(W) ? ctx.graph.sgt(a, b) : ctx.graph.gt(a, b));
            default: return finish(isSigned(W) ? ctx.graph.sge(a, b) : ctx.graph.ge(a, b));
        }
    };

    // Leaf (non-constant, narrower than W) against a constant.
    const auto lc = sc.constantValue(li);
    const auto rc = sc.constantValue(ri);
    auto leafAgainstConstant = [&](const ExprValue* leaf, const BitVectorValue& constant,
                                   bool leafIsLeft) -> DFGNode* {
        const int wx = leaf->type.packedElementWidth();
        if (wx >= W.packedElementWidth()) return nullptr;
        if (!equality && leaf->type.isEnum()) return nullptr;
        const bool fits =
            constant.resized(wx, isSigned(W)).resized(W.packedElementWidth(), isSigned(W)).eq(constant);
        if (!fits) {
            if (!equality) return nullptr;
            auto* folded = ctx.graph.constant(kind == CompareKind::Ne ? 1 : 0);
            folded->value_width = one.packedElementWidth();
            if (loc) folded->loc = *loc;
            return folded;
        }
        DFGNode* narrow = freshConst(constant, wx, isSigned(W));
        return leafIsLeft ? build(leaf->scalar, narrow) : build(narrow, leaf->scalar);
    };
    if (lleaf && rc && !lc) {
        if (auto* node = leafAgainstConstant(lleaf, *rc, true)) return node;
    } else if (rleaf && lc && !rc) {
        if (auto* node = leafAgainstConstant(rleaf, *lc, false)) return node;
    }

    DFGNode* a = sc.emit(li);
    DFGNode* b = sc.emit(ri);
    return build(a, b);
}

std::vector<DFGNode*> buildInsideMatches(
    const ExpressionSyntax* selector,
    const std::vector<std::vector<const ExpressionSyntax*>>& itemLists,
    ResolutionContext& ctx, const std::optional<SourceLoc>& loc) {
    if (itemLists.empty()) return {};
    AllSyntaxVisitor rejectWildcards([&](const SyntaxNode& node) {
        std::string_view digits;
        if (node.kind == SyntaxKind::IntegerVectorExpression) {
            digits = node.as<IntegerVectorExpressionSyntax>().value.rawText();
        } else if (node.kind == SyntaxKind::UnbasedUnsizedLiteralExpression) {
            digits = node.as<LiteralExpressionSyntax>().literal.rawText();
        }
        if (digits.find_first_of("xXzZ?") != std::string_view::npos) {
            throw CompilerError("inside: wildcard literals are not supported",
                                resolveSourceLoc(node, ctx.sm));
        }
    });
    SharedContext sc(ctx);
    const size_t li = sc.add(selector);
    struct InsideItem {
        size_t valueOrLow;
        std::optional<size_t> high;
    };
    std::vector<std::vector<InsideItem>> itemsByList;
    for (const auto& list : itemLists) {
        auto& items = itemsByList.emplace_back();
        for (const auto* expr : list) {
            rejectWildcards.visit(*expr);
            if (expr->kind == SyntaxKind::ValueRangeExpression) {
                const auto& range = expr->as<ValueRangeExpressionSyntax>();
                if (range.op.kind != slang::parsing::TokenKind::Colon) {
                    throw CompilerError("inside: only [lo:hi] ranges are supported, not +/- forms",
                                        resolveSourceLoc(range, ctx.sm));
                }
                items.push_back({sc.add(range.left), sc.add(range.right)});
            } else {
                items.push_back({sc.add(expr), std::nullopt});
            }
        }
    }
    sc.type();
    std::vector<DFGNode*> matches;
    for (const auto& items : itemsByList) {
        DFGNode* result = nullptr;
        for (const auto& item : items) {
            DFGNode* match;
            if (item.high) {
                auto* geq = emitComparison(sc, CompareKind::Ge, li, item.valueOrLow, ctx, loc);
                auto* leq = emitComparison(sc, CompareKind::Le, li, *item.high, ctx, loc);
                match = ctx.graph.bitwiseAnd(geq, leq);
                match->value_width = 1;
                match->loc = loc;
            } else {
                match = emitComparison(sc, CompareKind::Eq, li, item.valueOrLow, ctx, loc);
            }
            result = result ? ctx.graph.bitwiseOr(result, match) : match;
            result->value_width = 1;
        }
        if (!result) result = ctx.graph.constant(0);
        result->value_width = 1;
        result->loc = loc;
        matches.push_back(result);
    }
    return matches;
}

// Compare aggregate leaves in declaration order for equivalent struct operands.
static DFGNode* emitAggregateEquality(const ExprValue* lhs, const ExprValue* rhs, bool negate,
                                      ResolutionContext& ctx,
                                      const std::optional<SourceLoc>& loc) {
    if ((lhs && lhs->type.hasUnpackedDimensions()) || (rhs && rhs->type.hasUnpackedDimensions())) {
        if (!lhs || !rhs || !equivalentUnpackedArrays(lhs->type, rhs->type, false)) {
            throw CompilerError("unpacked array equality requires equivalent operand types", loc);
        }
    } else {
        requireComparableStructs(lhs ? &lhs->type : nullptr, rhs ? &rhs->type : nullptr, loc);
    }
    if (lhs->leaves.empty() || lhs->leaves.size() != rhs->leaves.size()) {
        throw CompilerError("[BUG] unpacked struct comparison operands have different leaf shapes",
                            loc);
    }
    const Type one = ieee::selfOneBit();
    DFGNode* all = nullptr;
    for (size_t i = 0; i < lhs->leaves.size(); ++i) {
        DFGNode* same = ctx.graph.eq(lhs->leaves[i], rhs->leaves[i]);
        if (!same->hasWidth()) same->value_width = one.packedElementWidth();
        if (loc) same->loc = *loc;
        if (!all) {
            all = same;
            continue;
        }
        all = ctx.graph.bitwiseAnd(all, same);
        all->value_width = one.packedElementWidth();
        if (loc) all->loc = *loc;
    }
    if (negate) {
        return lowerLogicalNot(ExprValue{.type = one, .scalar = all, .leaves = {}, .leaf_paths = {}},
                               ctx, loc);
    }
    return all;
}

ExprValue buildScalarInContext(const ExpressionSyntax* expr, const Type& W,
                               ResolutionContext& ctx, bool operandsSigned) {
    const auto loc = resolveSourceLoc(*expr, ctx.sm);
    if (W.packedElementWidth() <= 0 || W.usesAggregateStorage()) {
        throw CompilerError("[BUG] buildScalarInContext needs a scalar integral context type",
                            loc);
    }
    if (!isContextChainRoot(expr)) {
        throw CompilerError("[BUG] buildScalarInContext on an expression that is not a "
                            "context-determined chain", loc);
    }
    return buildChain(expr, W.packedElementWidth(), ctx, operandsSigned);
}

ExprValue buildSelfDeterminedChain(const ExpressionSyntax* expr, ResolutionContext& ctx) {
    if (!isContextChainRoot(expr)) {
        throw CompilerError("[BUG] buildSelfDeterminedChain on an expression that is not a "
                            "context-determined chain", resolveSourceLoc(*expr, ctx.sm));
    }
    return buildChain(expr, std::nullopt, ctx, true);
}

ExprValue coerceAssignmentExprToWidth(ResolutionContext& ctx,
                                             ExprValue value,
                                             const std::optional<Type>& targetType,
                                             const std::optional<SourceLoc>& loc) {
    DFGNode* expr = value.scalar;
    if (targetType && (targetType->usesAggregateStorage())) {
        throw CompilerError(
            "[BUG] scalar coercion used for aggregate assignment target",
            loc);
    }
    int targetWidth = targetType ? targetType->packedElementWidth() : 0;
    bool targetSigned = targetType ? isSigned(*targetType) : false;
    if (!expr || targetWidth <= 0) return value;

    if (expr->kind() == DFGOp::CONST) {
        if (targetType && targetType->isEnum()) {
            if (!value.type.isEnum() ||
                value.type.enumInfo().type_name != targetType->enumInfo().type_name) {
                throw CompilerError(std::format(
                    "Type error: cannot assign integer to enum type '{}' without cast",
                    targetType->enumInfo().type_name), loc);
            }
        }
        // The value is resized by the constant's OWN sign (§10.7); retyping in place reads the
        // raw bits at the new width (zero-extended). When the two agree the node is retyped
        // as before; otherwise a fresh CONST carries the correct value (the original may be
        // shared with other readers, so it is left untouched).
        const Type newType = targetType ? *targetType : Type::makeInteger(targetWidth, targetSigned);
        const bool ownSigned = value.type.integralSigned();
        // Read at the value's visible width: the stored payload may carry stale high bits.
        const BitVectorValue own = value.type.packedElementWidth() > 0
            ? expr->constValue().resized(value.type.packedElementWidth(), false)
            : expr->constValue();
        const BitVectorValue inPlace = own.resized(targetWidth, false);
        // A fill literal ('0/'1) fills the target at its full width (its width is
        // context-determined). Identified by the syntax-set flag, never by the stored bits (a
        // cast can leave stale high bits).
        const BitVectorValue wanted = value.fill_literal
            ? (own.isZero() ? BitVectorValue::zero(targetWidth, false)
                            : BitVectorValue::ones(targetWidth, false))
            : own.resized(targetWidth, ownSigned);
        if (wanted.toHexString() == inPlace.toHexString()) {
            expr->value_width = newType.packedElementWidth();
            value.type = newType;
            return value;
        }
        auto* fresh = ctx.graph.constant(wanted);
        fresh->value_width = newType.packedElementWidth();
        fresh->loc = expr->loc;
        value.scalar = fresh;
        value.type = newType;
        return value;
    }

    if (!expr->hasWidth()) {
        throw CompilerError(std::format("[BUG] untyped {} expression reached an assignment",
                                        to_string(expr->kind())), loc);
    }
    if (targetType && value.type.baseKind() == targetType->baseKind() &&
        value.type.packedElementWidth() == targetWidth && isSigned(value.type) == targetSigned) {
        value.type = *targetType;
        return value;
    }

    if (value.type.packedElementWidth() > targetWidth) {
        auto* highNode = ctx.graph.constant(targetWidth - 1);
        auto* lowNode = ctx.graph.constant(0);
        if (loc) {
            highNode->loc = *loc;
            lowNode->loc = *loc;
        }
        auto* truncated = ctx.graph.slice(expr, highNode, lowNode);
        truncated->value_width = targetWidth;
        if (loc) truncated->loc = *loc;
        expr = truncated;
        value.scalar = expr;
        value.type = Type::makeInteger(targetWidth, targetSigned);
    }

    if (targetType && targetType->isEnum()) {
        if (value.type.packedElementWidth() != targetWidth) {
            throw CompilerError(std::format(
                "Type error: cast width mismatch: source is {} bits, target '{}' is {} bits",
                value.type.packedElementWidth(), targetType->enumInfo().type_name, targetWidth), loc);
        }
        if (!value.type.isEnum() ||
            value.type.enumInfo().type_name != targetType->enumInfo().type_name) {
            throw CompilerError(std::format(
                "Type error: cannot assign integer to enum type '{}' without cast",
                targetType->enumInfo().type_name), loc);
        }
        value.type = *targetType;
        return value;
    }

    if (targetType && value.type.packedElementWidth() > 0 && value.type.packedElementWidth() < targetWidth) {
        // A narrower typed scalar is extended by its OWN sign (§10.7), not the target's.
        if (value.type.packedElementWidth() != expr->width()) {
            throw CompilerError(std::format(
                "[BUG] assignment operand type is {} bits but its node is {} bits",
                value.type.packedElementWidth(), expr->width()), loc);
        }
        value = convertScalarWidth(std::move(value), targetWidth, isSigned(value.type), ctx, loc,
                                   value.type.integralSigned());
        value.type = *targetType;
        return value;
    }

    if (targetType && value.type.packedElementWidth() == targetWidth) {
        // Only the IEEE kind/sign differs: node types are width-only, so the node is reused.
        value.type = *targetType;
        return value;
    }

    return value;
}

static ExprValue constantValueToExprValue(const ConstantValue& value,
                                          ResolutionContext& ctx,
                                          const SourceLoc& loc,
                                          std::string_view name) {
    if (value.type().hasUnpackedDimensions()) {
        return exprValueFromConstantParam(std::string(name), value, loc, ctx.graph);
    }
    if (!value.isBits() && !(value.isAggregate() && value.type().hasPackedStructBase())) {
        throw CompilerError(
            "Aggregate constant field is not scalar: " + std::string(name),
            loc);
    }
    auto* node = constantNodeOfValue(ctx, value);
    node->value_width = value.type().packedElementWidth();
    node->loc = loc;
    return ExprValue{.type = value.type(), .scalar = node, .leaves = {}, .leaf_paths = {}};
}

// The value of `expr` before its selects are all applied: a read straight from a target may still
// carry unassigned bits (ExprValue::unassigned), which a select chain checks bit-precisely.
static ExprValue buildExprValueRaw(const ExpressionSyntax* expr, ResolutionContext& ctx);

// The operand of a type cast, whatever its type: a chain at `contextWidth` (self-determined
// without one), or any other value, unpacked aggregates kept whole.
static ExprValue buildCastOperand(const ExpressionSyntax* operand, std::optional<int> contextWidth,
                                  ResolutionContext& ctx) {
    return isContextChainRoot(operand) ? buildChain(operand, contextWidth, ctx, true, true)
                                       : buildExprValue(operand, ctx);
}

// A struct value as one integral vector, first member in the MSBs (IEEE 1800-2023 6.24.3).
static ExprValue structBits(const ExprValue& value, ResolutionContext& ctx,
                            const std::optional<SourceLoc>& loc) {
    const int width = bitstreamWidth(value.type, loc);
    DFGNode* node = value.scalar;
    if (!node) {
        if (value.leaves.empty()) throw CompilerError("[BUG] struct value has no leaves", loc);
        node = value.leaves.front();
        if (value.leaves.size() > 1) {
            node = ctx.graph.concat(value.leaves);
            node->value_width = width;
            if (loc) node->loc = *loc;
        }
    }
    return ExprValue{.type = Type::makeInteger(width, false), .scalar = node, .leaves = {},
                     .leaf_paths = {}};
}

// `S'(x)` for an unpacked struct S: the identity on a value of S itself, otherwise a bit-stream
// cast of an integral or struct value (IEEE 1800-2023 6.24.3), whose bit count must equal S's:
// the sum over its leaves (S has no packed width of its own).
static ExprValue buildUnpackedStructCast(const ExpressionSyntax* operand, const Type& castType,
                                         ResolutionContext& ctx,
                                         const std::optional<SourceLoc>& loc) {
    operand = stripParens(operand);
    const int targetWidth = bitstreamWidth(castType, loc);
    if (castType.hasUnpackedDimensions() &&
        (operand->kind == SyntaxKind::ConcatenationExpression ||
         operand->kind == SyntaxKind::MultipleConcatenationExpression)) {
        const auto message = "cast with array concatenation requires one exact-width item per element";
        if (operand->kind != SyntaxKind::ConcatenationExpression) throw CompilerError(message, loc);
        const auto& items = operand->as<ConcatenationExpressionSyntax>().expressions;
        if (items.size() != static_cast<size_t>(indexRange(castType).size())) {
            throw CompilerError(message, loc);
        }
        const int width = bitstreamWidth(castType.arrayElementType(), loc);
        std::vector<DFGNode*> parts;
        for (const auto* item : items) {
            ExprValue value = buildExprValue(item, ctx);
            if (value.type.hasUnpackedDimensions() || value.type.isUnpackedStruct() ||
                value.fill_literal || bitstreamWidth(value.type, loc) != width) {
                throw CompilerError(message, loc);
            }
            parts.push_back(structBits(value, ctx, loc).scalar);
        }
        auto* bits = parts.size() == 1 ? parts.front() : ctx.graph.concat(parts);
        if (parts.size() > 1) {
            bits->value_width = targetWidth;
            bits->loc = loc;
        }
        return buildAggregateLeavesFromScalar(scalarValue(Type::makeInteger(targetWidth, false), bits),
                                              castType, ctx, loc);
    }
    ExprValue inner = buildCastOperand(operand, std::nullopt, ctx);
    if (castType.isUnpackedStruct() && sameAggregateStructTypedefShape(inner.type, castType) &&
        !inner.leaves.empty()) {
        return inner;
    }
    const Type from = inner.type;
    if (from.hasUnpackedDimensions() && castType.isUnpackedStruct()) {
        throw CompilerError("cast to unpacked struct '" + castType.structInfo().type_name +
                                "' requires an integral or struct value",
                            loc);
    }
    if (from.usesAggregateStorage()) inner = structBits(inner, ctx, loc);
    // A fill literal has no width of its own (a 1-bit self type): it never matches.
    requireBitstreamCastSize(from, inner.fill_literal ? 1 : bitstreamWidth(from, loc),
                             castType, targetWidth, loc);
    inner.fill_literal = false;
    return buildAggregateLeavesFromScalar(inner, castType, ctx, loc);
}

ExprValue buildExprValue(
        const ExpressionSyntax* expr,
        ResolutionContext& ctx
) {
    ExprValue value = buildExprValueRaw(expr, ctx);
    if (expr) requireAssigned(ctx, value, resolveSourceLoc(*expr, ctx.sm));
    return value;
}

static ExprValue buildExprValueRaw(const ExpressionSyntax* expr, ResolutionContext& ctx) {
    if (!expr) {
        throw CompilerError("Cannot build DFG from null expression");
    }

    if (expr->kind == SyntaxKind::ParenthesizedExpression) {
        auto& paren = expr->as<ParenthesizedExpressionSyntax>();
        return buildExprValueRaw(paren.expression, ctx);
    }

    if (expr->kind == SyntaxKind::CastExpression) {
        auto loc = resolveSourceLoc(*expr, ctx.sm);
        auto& castExpr = expr->as<CastExpressionSyntax>();
        CastTargetResolution castTarget = resolveCastTarget(
            *castExpr.left, ctx.params, &ctx.pkgRegistry, ctx.constScope(), &ctx.sm);
        Type castType = castTarget.type;
        const bool typeCast = castTarget.kind == CastTargetResolution::Kind::NamedType;
        if (typeCast && (castType.isUnpackedStruct() || castType.hasUnpackedDimensions())) {
            return buildUnpackedStructCast(castExpr.right->expression, castType, ctx, loc);
        }
        // A chain operand is evaluated at the cast width (§6.24.1 casts convert as an assignment
        // would; §11.6.1), so `9'(a8 + b8)` keeps the carry and `9'(~a8)` sets bit 8.
        const ExpressionSyntax* operand = castExpr.right->expression;
        const bool inContext = castType.packedElementWidth() > 0 && !castType.hasUnpackedDimensions();
        ExprValue inner = [&]() -> ExprValue {
            if (typeCast && inContext) {
                ExprValue built = buildCastOperand(operand, castType.packedElementWidth(), ctx);
                if (!built.type.isUnpackedStruct() && !built.type.hasUnpackedDimensions()) {
                    return scalarizeExprValue(std::move(built), resolveSourceLoc(*operand, ctx.sm), ctx);
                }
                // A bit-stream cast (§6.24.3): equal bit counts, no truncation or extension.
                const Type from = built.type;
                ExprValue bits = structBits(built, ctx, loc);
                requireBitstreamCastSize(from, bits.type.packedElementWidth(), castType, castType.packedElementWidth(), loc);
                return bits;
            }
            if (inContext && isContextChainRoot(operand)) return buildScalarInContext(operand, castType, ctx);
            return buildScalarExprValue(operand, ctx);
        }();
        if (inner.fill_literal && inner.scalar && castType.packedElementWidth() > 0 &&
            !castType.hasUnpackedDimensions()) {
            // A fill literal fills the cast width (§6.24.1: a cast converts as an assignment
            // would).
            const int fillWidth = castType.packedElementWidth();
            auto* fill = ctx.graph.constant(inner.scalar->constValue().isZero()
                                                ? BitVectorValue::zero(fillWidth, false)
                                                : BitVectorValue::ones(fillWidth, false));
            fill->value_width = fillWidth;
            fill->loc = loc;
            inner = scalarValue(Type::makeInteger(fillWidth, false), fill);
        }
        inner.fill_literal = false;
        if (typeCast) {
            // No width-equality rule: the conversion truncates or extends (§6.24.1), for enum
            // and packed struct targets alike; an enum target takes any value (static cast).
            if (castType.hasStructBase() && !castType.hasUnpackedDimensions()) {
                if (!inner.scalar) {
                    throw CompilerError("Named-type cast requires a scalar expression", loc);
                }
                // An unsigned constant narrower than the struct is widened by
                // buildAggregateLeavesFromScalar (a wider CONST), so no extension node is built.
                if (!(inner.scalar->kind() == DFGOp::CONST && !isSigned(inner.type) &&
                      inner.type.packedElementWidth() < castType.packedElementWidth())) {
                    inner = convertScalarWidth(std::move(inner), castType.packedElementWidth(), false, ctx, loc);
                }
                return buildAggregateLeavesFromScalar(inner, castType, ctx, loc);
            }
            return retagConstOrReturnValue(inner, castType, ctx, loc);
        }

        if (!inner.scalar) {
            throw CompilerError("Width cast requires a scalar expression", loc);
        }

        const int sourceWidth = inner.type.packedElementWidth();
        if (inner.scalar->kind() == DFGOp::CONST) {
            retypeConst(inner.scalar, inner.type, castType);
        } else if (sourceWidth > castType.packedElementWidth()) {
            auto* highNode = ctx.graph.constant(castType.packedElementWidth() - 1);
            auto* lowNode = ctx.graph.constant(0);
            highNode->loc = loc;
            lowNode->loc = loc;
            auto* truncated = ctx.graph.slice(inner.scalar, highNode, lowNode);
            truncated->value_width = castType.packedElementWidth();
            truncated->loc = loc;
            inner.scalar = truncated;
        } else {
            // Equal width: the node is reused (node types are width-only). A narrower operand is
            // extended by its own sign (§6.24.1).
            if (sourceWidth != castType.packedElementWidth()) {
                inner = convertScalarWidth(std::move(inner), castType.packedElementWidth(),
                                           isSigned(inner.type), ctx, loc,
                                           inner.type.integralSigned());
            }
        }
        // §6.24.1: N'(x) keeps the operand's sign. The node above stays unsigned, as it
        // always was (constant_eval.cpp types the width cast unsigned); T2.2 reconciles.
        inner.type = ieee::selfSizeCast(castType.packedElementWidth(), inner.type);
        return inner;
    }

    if (expr->kind == SyntaxKind::SignedCastExpression) {
        auto& castExpr = expr->as<SignedCastExpressionSyntax>();
        bool makeSigned = castExpr.signing.valueText() == "signed";
        ExprValue inner = buildScalarExprValue(castExpr.inner->expression, ctx);
        inner.fill_literal = false;
        Type newType = inner.type.integerWithSign(makeSigned);
        if (inner.scalar->kind() == DFGOp::CONST) {
            retypeConst(inner.scalar, inner.type, newType);
        }
        inner.type = newType;
        return inner;
    }

    if (expr->kind == SyntaxKind::InvocationExpression) {
        const auto& invocation = expr->as<InvocationExpressionSyntax>();
        if (invocation.left->kind == SyntaxKind::SystemName) {
            const std::string sysName(
                invocation.left->as<SystemNameSyntax>().systemIdentifier.valueText());
            if (sysName == "$signed" || sysName == "$unsigned") {
                bool makeSigned = (sysName == "$signed");
                const auto* arg = singleOrderedSystemFunctionArg(invocation, sysName);
                ExprValue inner = buildScalarExprValue(arg, ctx);
                Type newType = inner.type.integerWithSign(makeSigned);
                if (inner.scalar->kind() == DFGOp::CONST) {
                    retypeConst(inner.scalar, inner.type, newType);
                }
                inner.type = newType;
                return inner;
            }
        }
    }

    if (expr->kind == SyntaxKind::ConditionalExpression) {
        const auto& cond = expr->as<ConditionalExpressionSyntax>();
        if (conditionalHasChainArm(cond)) return buildSelfDeterminedChain(expr, ctx);
        return buildConditionalExprValue(cond, ctx);
    }

    if (expr->kind == SyntaxKind::AssignmentPatternExpression) {
        const auto& patternExpr = expr->as<AssignmentPatternExpressionSyntax>();
        auto loc = resolveSourceLoc(*expr, ctx.sm);
        if (!patternExpr.type) {
            throw CompilerError("Struct literal requires assignment context or explicit typedef prefix", loc);
        }
        Type targetType = resolveType(*patternExpr.type, ctx.params, ctx.constScope(),
                                      &ctx.pkgRegistry, &ctx.sm);
        if (!targetType.hasStructBase() && !targetType.hasUnpackedDimensions() &&
            !targetType.hasPackedDimensions()) {
            throw CompilerError("Only struct literals are supported for explicit typed assignment patterns", loc);
        }
        return buildAssignmentPatternExprValueForTarget(patternExpr, targetType, ctx, loc);
    }

    switch (expr->kind) {
        case SyntaxKind::IdentifierName:
            return exprValueFromIdentifierRaw(
                std::string(expr->as<IdentifierNameSyntax>().identifier.valueText()),
                resolveSourceLoc(*expr, ctx.sm), ctx);
        case SyntaxKind::IdentifierSelectName:
        case SyntaxKind::ElementSelectExpression:
        case SyntaxKind::MemberAccessExpression:
        case SyntaxKind::ScopedName: {
            const auto path = parseAccessPath(*expr, ctx);
            const auto& root = path.root;
            size_t firstStep = 0;
            std::optional<ExprValue> rootValue;
            if (!root.package.empty()) {
                const auto pkg = ctx.pkgRegistry.find(root.package);
                if (pkg == ctx.pkgRegistry.end()) {
                    throw CompilerError("Unknown package: " + root.package, root.loc);
                }
                const auto member = pkg->second.enumMembers.find(root.name);
                const auto constant = pkg->second.constants.find(root.name);
                if (member == pkg->second.enumMembers.end() && constant == pkg->second.constants.end()) {
                    throw CompilerError("Unknown package member: " + root.package + "::" + root.name,
                                        root.loc);
                }
                const bool isEnum = member != pkg->second.enumMembers.end();
                const ConstantValue& data = isEnum ? member->second : constant->second;
                const bool selected = root.expression->kind == SyntaxKind::IdentifierSelectName;
                if (selected || (!data.isBits() && !data.type().hasPackedStructBase() &&
                                 (data.type().usesAggregateStorage()))) {
                    rootValue = exprValueFromConstantParam(root.name, data, root.loc, ctx.graph);
                } else {
                    if (!data.isBits() && !(data.isAggregate() && data.type().hasPackedStructBase())) {
                        throw CompilerError("Package constant " + root.package + "::" + root.name +
                                                " is not a bit-vector constant", root.loc);
                    }
                    auto* node = isEnum ? ctx.graph.constant(data.toBitVectorValue())
                                        : constantNodeOfValue(ctx, data);
                    node->value_width = data.type().packedElementWidth();
                    node->loc = root.loc;
                    rootValue = scalarValue(data.type(), node);
                }
            } else if (root.name.empty()) {
                rootValue = buildExprValueRaw(root.expression, ctx);
            } else {
                if (!path.steps.empty()) {
                    const auto& step = path.steps.front();
                    if (step.kind == AccessStep::Kind::Member &&
                        step.owner->kind == SyntaxKind::ScopedName &&
                        root.expression->kind == SyntaxKind::IdentifierName &&
                        step.owner->as<ScopedNameSyntax>().right->kind == SyntaxKind::IdentifierName) {
                        const auto loc = resolveSourceLoc(*step.owner, ctx.sm);
                        const Symbol* sym = ctx.symbols->lookup(ctx.current_scope, root.name, loc);
                        const bool scopeConstant = sym &&
                            ctx.symbols->scope(sym->scope).kind != ScopeKind::Package &&
                            (sym->kind == SymKind::Param || sym->kind == SymKind::Localparam ||
                             sym->kind == SymKind::Genvar || sym->kind == SymKind::EnumMember ||
                             sym->kind == SymKind::LoopVar);
                        const auto data = ctx.params.values.find(root.name);
                        if (scopeConstant && data != ctx.params.values.end()) {
                            if (data->second.type().isUnion()) {
                                throw CompilerError("member select of a union constant is not supported", loc);
                            }
                            rootValue = constantValueToExprValue(data->second.field(step.member), ctx, loc,
                                                            root.name + "." + step.member);
                            firstStep = 1;
                        }
                    }
                }
                if (firstStep == 0) rootValue = exprValueFromIdentifierRaw(root.name, root.loc, ctx);
            }
            ExprValue value = std::move(rootValue).value();
            while (firstStep < path.steps.size()) {
                const auto remaining = std::span(path.steps).subspan(firstStep);
                std::vector<Place> prefixes;
                resolvePlace(value.type, remaining,
                    [&](const ExpressionSyntax* index, bool required) -> std::optional<int64_t> {
                        try {
                            return evaluateConstantExpr(index, ctx.params, ctx.sm, *index,
                                &ctx.pkgRegistry, required ? ctx.constScope()
                                                           : ctx.constScope().withoutFunctionCalls());
                        } catch (const NotConstant&) {
                            if (required) throw;
                            return std::nullopt;
                        }
                    }, &prefixes);

                // Preserve the field slice nodes generated at scalar view boundaries.
                int64_t viewLow = 0;
                if (!prefixes.empty() && value.scalar && value.type.hasStructBase()) {
                    value = buildAggregateLeavesFromScalar(value, value.type, ctx,
                        resolveSourceLoc(*remaining.front().owner, ctx.sm));
                }
                bool viewIsFinal = false;
                for (size_t i = 0; i < prefixes.size(); ++i) {
                    const Type& before = i == 0 ? value.type : prefixes[i - 1].type;
                    if (!before.isUnion() || !prefixes[i].type.hasStructBase()) continue;
                    if (i != 0) {
                        Place parent = prefixes[i - 1];
                        parent.lowBit -= viewLow;
                        value = readStaticPlace(value, parent, ctx,
                            resolveSourceLoc(*remaining[i - 1].owner, ctx.sm), false);
                    }
                    value.type = prefixes[i].type;
                    value = buildAggregateLeavesFromScalar(value, value.type, ctx,
                        resolveSourceLoc(*remaining[i].owner, ctx.sm));
                    viewLow = prefixes[i].lowBit;
                    viewIsFinal = i + 1 == prefixes.size();
                }
                if (!prefixes.empty() && !viewIsFinal) {
                    auto selected = prefixes.back();
                    selected.lowBit -= viewLow;
                    const auto& step = remaining[prefixes.size() - 1];
                    value = readStaticPlace(value, selected, ctx, resolveSourceLoc(*step.owner, ctx.sm),
                                            step.kind != AccessStep::Kind::Index &&
                                            step.kind != AccessStep::Kind::Member);
                }

                firstStep += prefixes.size();
                if (firstStep < path.steps.size()) {
                    const auto& runtime = path.steps[firstStep++];
                    value = applyRuntimeSelector(value, runtime, ctx,
                                                 resolveSourceLoc(*runtime.owner, ctx.sm),
                                                 firstStep < path.steps.size());
                }
            }
            if (!root.package.empty() && ieee::checkEnabled() && value.scalar) {
                ieee::recordExpr(toString(expr->kind), *value.scalar, value.type);
            }
            return value;
        }
        default:
            break;
    }

    ExprValue value = buildExprScalarImpl(expr, ctx);
    if (ieee::checkEnabled() && value.scalar) {
        ieee::recordExpr(toString(expr->kind), *value.scalar, value.type);
    }
    return value;
}

DFGNode* buildExprDFG(
        const ExpressionSyntax* expr,
        ResolutionContext& ctx
) {
    ExprValue value = buildScalarExprValue(expr, ctx);
    return value.scalar;
}

ExprValue buildScalarExprValue(
        const ExpressionSyntax* expr,
        ResolutionContext& ctx
) {
    ExprValue value = buildExprValue(expr, ctx);
    return scalarizeExprValue(std::move(value), resolveSourceLoc(*expr, ctx.sm), ctx);
}

// A packed struct used as an integral operand is flattened.
ExprValue scalarizeExprValue(ExprValue value, const std::optional<SourceLoc>& loc,
                             ResolutionContext& ctx) {
    if (value.type.isUnpackedStruct()) {
        throw CompilerError("unpacked struct '" + value.type.structInfo().type_name +
                                "' cannot be used as an integral operand (IEEE 1800-2023 7.2.1)",
                            loc);
    }
    if (value.type.hasUnpackedDimensions()) {
        throw CompilerError("Array-valued expression used where scalar expression is required",
                            loc);
    }
    if (value.type.hasPackedStructBase() && !value.leaves.empty()) {
        // Packed struct in scalar context: flatten leaves MSB-first into a single integer.
        auto* node = value.leaves.size() == 1
            ? value.leaves[0]
            : ctx.graph.concat(value.leaves);
        node->value_width = value.type.packedElementWidth();
        node->loc = loc;
        return ExprValue{.type = Type::makeInteger(value.type.packedElementWidth(), false), .scalar = node,
                         .leaves = {}, .leaf_paths = {}};
    }
    if (value.type.hasPackedStructBase() && value.scalar) {
        value.type = Type::makeInteger(value.type.packedElementWidth(), false);
        return value;
    }
    if (value.type.hasStructBase()) {
        throw CompilerError("Array-valued expression used where scalar expression is required",
                            loc);
    }
    if (!value.scalar) {
        throw CompilerError("Expression did not produce a scalar DFG node",
                            loc);
    }
    return value;
}

// A `default:` expression reaching a member or element that is the unpacked struct `type`: its whole
// value when the expression has that type (or takes it from its context, as a pattern does), else
// nullopt and the default descends to the leaves (IEEE 1800-2023 10.9.2).
static std::optional<ExprValue> defaultOfStructType(const ExpressionSyntax* defaultExpr,
                                                    const Type& type, ResolutionContext& ctx,
                                                    const std::optional<SourceLoc>& loc) {
    if (expressionNeedsAssignmentPatternContext(defaultExpr)) {
        return buildValueForTargetType(defaultExpr, type, ctx, loc, true);
    }
    ExprValue value = buildExprValue(defaultExpr, ctx);
    if (!sameAggregateStructTypedefShape(value.type, type, value.range_value)) return std::nullopt;
    return value;
}

static ExprValue buildMemberDefault(const ExpressionSyntax* expr, const Type& type,
                                    const AssignmentPatternExpressionSyntax& patternExpr,
                                    ResolutionContext& ctx, const std::optional<SourceLoc>& loc) {
    if (type.isUnpackedStruct()) {
        if (auto whole = defaultOfStructType(expr, type, ctx, loc)) return *whole;
        return buildStructLiteralExprValue(patternExpr, type, ctx, loc, expr);
    }
    if (!type.hasUnpackedDimensions() || expressionNeedsAssignmentPatternContext(expr)) {
        return buildValueForTargetType(expr, type, ctx, loc, true);
    }
    ExprValue whole = buildExprValue(expr, ctx);
    if (sameAggregateStructTypedefShape(whole.type, type, whole.range_value)) return whole;

    const ExprValue element = buildMemberDefault(expr, type.arrayElementType(), patternExpr, ctx, loc);
    std::vector<DFGNode*> leaves;
    for (int64_t i = 0; i < indexRange(type).size(); ++i) {
        if (element.leaves.empty()) {
            if (!element.scalar) throw CompilerError("Array default element has no value", loc);
            leaves.push_back(element.scalar);
        } else {
            leaves.insert(leaves.end(), element.leaves.begin(), element.leaves.end());
        }
    }
    std::vector<AggregateLeafBinding> plan;
    collectAggregateLeafPlan(type, "", {}, plan);
    std::vector<AggregatePath> paths;
    for (const auto& leaf : plan) paths.push_back(leaf.path);
    return ExprValue{.type = type, .scalar = nullptr, .leaves = std::move(leaves),
                     .leaf_paths = std::move(paths), .leaf_types = aggregateLeafTypes(type)};
}

// `forcedDefault`: a `default:` expression descending into a nested unpacked struct member;
// every field takes it and the pattern's own items are not read again.
static ExprValue buildStructLiteralExprValue(const AssignmentPatternExpressionSyntax& patternExpr,
                                             const Type& structType,
                                             ResolutionContext& ctx,
                                             const std::optional<SourceLoc>& loc,
                                             const ExpressionSyntax* forcedDefault) {
    if (!structType.isStructType()) {
        throw CompilerError("Struct literal target type is invalid", loc);
    }

    const auto& fields = structType.structInfo().fields;
    std::vector<DFGNode*> leaves;

    auto appendFieldValue = [&](const ExprValue& value, const Type& fieldType) {
        if (fieldType.usesAggregateStorage()) {
            if (value.leaves.empty()) {
                throw CompilerError("Struct literal field expression did not produce aggregate leaves", loc);
            }
            leaves.insert(leaves.end(), value.leaves.begin(), value.leaves.end());
            return;
        }
        if (!value.scalar) {
            throw CompilerError("Struct literal field expression did not produce a scalar DFG node", loc);
        }
        leaves.push_back(value.scalar);
    };

    // IEEE 1800-2023 10.9.2: only `default:` descends into an unpacked aggregate member.
    auto buildDefaultField = [&](const ExpressionSyntax* defaultExpr,
                                 const FieldView& field) -> ExprValue {
        return buildMemberDefault(defaultExpr, field.type, patternExpr, ctx, loc);
    };

    if (forcedDefault) {
        for (const auto& field : fields.values()) {
            appendFieldValue(buildDefaultField(forcedDefault, field), field.type);
        }
    } else if (patternExpr.pattern->kind == SyntaxKind::SimpleAssignmentPattern) {
        const auto& pattern = patternExpr.pattern->as<SimpleAssignmentPatternSyntax>();
        if (pattern.items.size() != fields.size()) {
            throw CompilerError(
                std::format("Struct literal for '{}' requires {} fields but {} were provided",
                            structType.structInfo().type_name, fields.size(), pattern.items.size()),
                loc);
        }
        for (size_t i = 0; i < fields.size(); ++i) {
            ExprValue fieldValue = buildValueForTargetType(
                pattern.items[i], fields[i].type, ctx, loc, true);
            appendFieldValue(fieldValue, fields[i].type);
        }
    } else if (patternExpr.pattern->kind == SyntaxKind::StructuredAssignmentPattern) {
        const auto& pattern = patternExpr.pattern->as<StructuredAssignmentPatternSyntax>();
        std::map<std::string, const ExpressionSyntax*> namedValues;
        const ExpressionSyntax* defaultExpr = nullptr;

        for (const auto* item : pattern.items) {
            if (item->key->kind == SyntaxKind::DefaultPatternKeyExpression ||
                (item->key->kind == SyntaxKind::IdentifierName &&
                 item->key->as<IdentifierNameSyntax>().identifier.valueText() == "default")) {
                if (defaultExpr) {
                    throw CompilerError("Assignment pattern has multiple default keys", loc);
                }
                defaultExpr = item->expr;
                continue;
            }

            if (item->key->kind != SyntaxKind::IdentifierName) {
                throw CompilerError("Type-keyed struct literals are not supported", loc);
            }
            std::string fieldName = std::string(item->key->as<IdentifierNameSyntax>().identifier.valueText());
            if (namedValues.contains(fieldName)) {
                throw CompilerError(
                    std::format("Struct literal has duplicate field '{}'", fieldName),
                    loc);
            }
            bool knownField = false;
            for (const auto& field : fields.values()) {
                if (field.name == fieldName) {
                    knownField = true;
                    break;
                }
            }
            if (!knownField) {
                throw CompilerError(
                    std::format("Unknown field '{}' on struct type '{}'", fieldName, structType.structInfo().type_name),
                    loc);
            }
            namedValues[fieldName] = item->expr;
        }

        for (const auto& field : fields.values()) {
            const ExpressionSyntax* expr = nullptr;
            if (auto it = namedValues.find(field.name); it != namedValues.end()) {
                expr = it->second;
            } else if (defaultExpr) {
                appendFieldValue(buildDefaultField(defaultExpr, field), field.type);
                continue;
            } else {
                throw CompilerError(
                    std::format("Struct literal for '{}' does not cover field '{}'",
                                structType.structInfo().type_name, field.name),
                    loc);
            }
            ExprValue fieldValue = buildValueForTargetType(expr, field.type, ctx, loc, true);
            appendFieldValue(fieldValue, field.type);
        }
    } else if (patternExpr.pattern->kind == SyntaxKind::ReplicatedAssignmentPattern) {
        throw CompilerError("Replicated struct literals are not supported", loc);
    } else {
        throw CompilerError("Unsupported assignment pattern kind for struct literal", loc);
    }

    std::vector<AggregateLeafBinding> plan;
    collectAggregateLeafPlan(structType, "", {}, plan);
    if (plan.size() != leaves.size()) {
        throw CompilerError("Struct literal leaf shape mismatch", loc);
    }
    std::vector<AggregatePath> leafPaths;
    leafPaths.reserve(plan.size());
    for (const auto& leaf : plan) {
        leafPaths.push_back(leaf.path);
    }

    return ExprValue{
        .type = structType,
        .scalar = nullptr,
        .leaves = std::move(leaves),
        .leaf_paths = std::move(leafPaths),
        .leaf_types = aggregateLeafTypes(structType),
    };
}

ExprValue buildAggregateLeavesFromScalar(const ExprValue& scalarValue,
                                                const Type& targetType,
                                                ResolutionContext& ctx,
                                                const std::optional<SourceLoc>& loc) {
    if (!targetType.hasStructBaseWithoutUnpackedDimensions() && !targetType.hasUnpackedDimensions()) {
        throw CompilerError("Struct literal target type is invalid", loc);
    }
    if (!scalarValue.scalar) {
        throw CompilerError("struct/vector assignment is not supported", loc);
    }

    // The source may be narrower than the target struct (a constant, or a value coerced by an
    // assignment-pattern context). Zero-extend to struct width so all field SLICEs are
    // in-bounds (matches SV zero-extension semantics).
    DFGNode* sourceScalar = scalarValue.scalar;
    if (sourceScalar->kind() == DFGOp::CONST &&
        scalarValue.type.packedElementWidth() > 0 && scalarValue.type.packedElementWidth() < targetType.packedElementWidth()) {
        if (isSigned(scalarValue.type)) {
            throw CompilerError(
                "[BUG] sign extension of a narrower signed constant into a packed struct", loc);
        }
        auto* wider = ctx.graph.constant(sourceScalar->constValue());
        wider->value_width = targetType.packedElementWidth();
        wider->loc = loc;
        sourceScalar = wider;
    } else if (sourceScalar->kind() != DFGOp::CONST &&
               scalarValue.type.packedElementWidth() > 0 && scalarValue.type.packedElementWidth() < targetType.packedElementWidth()) {
        // Non-constant narrower value: zero-extend so field SLICEs are in-bounds.
        if (isSigned(scalarValue.type)) {
            throw CompilerError(
                "Sign extension of a narrower signed value into a packed struct is not supported",
                loc);
        }
        auto* pad = ctx.graph.constant(0);
        pad->value_width = targetType.packedElementWidth() - scalarValue.type.packedElementWidth();
        pad->loc = loc;
        auto* wider = ctx.graph.concat(std::vector<DFGNode*>{pad, sourceScalar});
        wider->value_width = targetType.packedElementWidth();
        wider->loc = loc;
        sourceScalar = wider;
    }

    std::vector<AggregateLeafBinding> plan;
    collectAggregateLeafPlan(targetType, "", {}, plan);

    int64_t cursor = 0;
    std::vector<int64_t> lsbOffsets(plan.size());
    for (int64_t i = static_cast<int64_t>(plan.size()) - 1; i >= 0; --i) {
        lsbOffsets[i] = cursor;
        cursor += plan[i].leaf_type.packedElementWidth();
    }

    std::vector<DFGNode*> leaves;
    leaves.reserve(plan.size());
    std::vector<std::shared_ptr<const UnassignedRead>> markers;
    if (scalarValue.unassigned) markers.reserve(plan.size());
    for (size_t i = 0; i < plan.size(); ++i) {
        int64_t lo = lsbOffsets[i];
        int64_t hi = lo + plan[i].leaf_type.packedElementWidth() - 1;
        auto* loNode = ctx.graph.constant(lo);
        auto* hiNode = ctx.graph.constant(hi);
        auto* sliceNode = ctx.graph.slice(sourceScalar, hiNode, loNode);
        sliceNode->value_width = plan[i].leaf_type.packedElementWidth();
        sliceNode->loc = loc;
        leaves.push_back(sliceNode);
        if (scalarValue.unassigned) {
            markers.push_back(sliceUnassigned(scalarValue.unassigned, lo, plan[i].leaf_type.packedElementWidth()));
        }
    }

    std::vector<AggregatePath> leafPaths;
    leafPaths.reserve(plan.size());
    for (const auto& leaf : plan) {
        leafPaths.push_back(leaf.path);
    }

    return ExprValue{
        .type = targetType,
        .scalar = nullptr,
        .leaves = std::move(leaves),
        .leaf_paths = std::move(leafPaths),
        .leaf_types = aggregateLeafTypes(targetType),
        .leaf_unassigned = std::move(markers),
    };
}

ExprValue buildValueForTargetType(const ExpressionSyntax* expr,
                                         const Type& targetType,
                                         ResolutionContext& ctx,
                                         const std::optional<SourceLoc>& loc,
                                         bool allowAggregateScalarBroadcast) {
    expr = stripParens(expr);
    if (targetType.isUnion() && expr->kind == SyntaxKind::AssignmentPatternExpression) {
        throw CompilerError("assignment patterns for unions are not supported; assign a member", loc);
    }
    if (targetType.usesAggregateStorage()) {
        if (expr->kind == SyntaxKind::AssignmentPatternExpression) {
            return buildAssignmentPatternExprValueForTarget(
                expr->as<AssignmentPatternExpressionSyntax>(), targetType, ctx, loc);
        }
        if ((targetType.hasStructBase() || targetType.hasUnpackedDimensions()) &&
            expr->kind == SyntaxKind::ConditionalExpression &&
            !(targetType.hasPackedStructBase() && !targetType.hasUnpackedDimensions() &&
              conditionalHasChainArm(expr->as<ConditionalExpressionSyntax>()))) {
            return buildConditionalExprValueForTarget(
                expr->as<ConditionalExpressionSyntax>(),
                targetType,
                ctx,
                loc,
                allowAggregateScalarBroadcast);
        }
        if (targetType.hasPackedStructBase() && !targetType.hasUnpackedDimensions() &&
            isContextChainRoot(expr)) {
            // An arithmetic / bitwise chain is an integral value: evaluated at the struct's
            // width as an unsigned vector (§11.6.1), as the cast path does.
            ExprValue inContext = buildScalarInContext(
                expr, Type::makeInteger(targetType.packedElementWidth(), false), ctx);
            ExprValue coerced = coerceAssignmentExprToWidth(
                ctx, std::move(inContext), Type::makeInteger(targetType.packedElementWidth(), false), loc);
            return buildAggregateLeavesFromScalar(coerced, targetType, ctx, loc);
        }
        ExprValue value = buildExprValue(expr, ctx);
        checkUnpackedExpressionTarget(expr, targetType, value, ctx);
        if (!sameAggregateStructTypedefShape(value.type, targetType, value.range_value)) {
            bool rhsStructAggregate = typeContainsStructValue(value.type);
            if (rhsStructAggregate) {
                throw CompilerError("whole-struct assignment requires matching typedef names", loc);
            }
            if (targetType.hasPackedStructBase() && !targetType.hasUnpackedDimensions() &&
                (allowAggregateScalarBroadcast || targetType.hasPackedDimensions()) &&
                value.scalar && value.leaves.empty() && !value.type.usesAggregateStorage()) {
                // Packed aggregate (packed struct or packed array of structs):
                // an integral value is the whole member value, coerced to its
                // width, never broadcast per leaf. The flag marks an assignment
                // pattern item context; a plain scalar assigned to a packed
                // struct (e.g. a port connection) is still rejected below.
                ExprValue coerced = coerceAssignmentExprToWidth(
                    ctx, std::move(value), Type::makeInteger(targetType.packedElementWidth(), false), loc);
                return buildAggregateLeavesFromScalar(coerced, targetType, ctx, loc);
            }
            if (targetType.isUnpackedStruct()) {
                // No bit pattern: only a `default:` item descends (buildStructLiteralExprValue).
                throw CompilerError(
                    "an integral value cannot initialize unpacked struct '" +
                        targetType.structInfo().type_name + "' (IEEE 1800-2023 7.2.1)",
                    loc);
            }
            if (allowAggregateScalarBroadcast && targetType.hasStructBase() && !targetType.hasUnpackedDimensions()) {
                return buildBroadcastValueFromScalar(value, targetType, ctx, loc);
            }
            throw CompilerError("struct/vector assignment is not supported", loc);
        }
        if (targetType.hasStructBase() && value.scalar && value.leaves.empty()) {
            return buildAggregateLeavesFromScalar(value, targetType, ctx, loc);
        }
        if (value.range_value) {
            // The value takes the target's numbering.
            if (!value.leaves.empty()) {
                std::vector<AggregateLeafBinding> plan;
                collectAggregateLeafPlan(targetType, "", {}, plan);
                value.leaf_paths.clear();
                for (const auto& leaf : plan) value.leaf_paths.push_back(leaf.path);
            }
            value.type = targetType;
            value.range_value = false;
        }
        return value;
    }

    if (targetType.hasPackedDimensions() && !targetType.hasStructBase() &&
        !targetType.hasUnpackedDimensions() &&
        expr->kind == SyntaxKind::AssignmentPatternExpression) {
        return buildAssignmentPatternExprValueForTarget(
            expr->as<AssignmentPatternExpressionSyntax>(), targetType, ctx, loc);
    }

    // The chain is evaluated at the target width (§11.6.1); an enum target takes the self-
    // determined path (its assignment rules are checked by coerce).
    if (targetType.packedElementWidth() > 0 && !targetType.isEnum() && isContextChainRoot(expr)) {
        ExprValue inContext = buildScalarInContext(expr, targetType, ctx);
        return coerceAssignmentExprToWidth(ctx, std::move(inContext), targetType, loc);
    }

    ExprValue scalar = buildScalarExprValue(expr, ctx);
    return coerceAssignmentExprToWidth(ctx, std::move(scalar), targetType, loc);
}

static ExprValue buildPackedArrayPatternExprValue(
    const AssignmentPatternExpressionSyntax& patternExpr,
    const Type& targetType,
    ResolutionContext& ctx,
    const std::optional<SourceLoc>& loc) {

    const Dimension outerDim = targetType.withoutUnpackedDimensions().outerRange();
    int numElements = outerDim.size();

    const Type elemType = targetType.arrayElementType();

    // MSB-first index order matches declaration order
    std::vector<int> indices;
    if (outerDim.left >= outerDim.right) {
        for (int i = outerDim.left; i >= outerDim.right; --i)
            indices.push_back(i);
    } else {
        for (int i = outerDim.left; i <= outerDim.right; ++i)
            indices.push_back(i);
    }

    std::vector<DFGNode*> elementNodes(numElements, nullptr);

    if (patternExpr.pattern->kind == SyntaxKind::SimpleAssignmentPattern) {
        const auto& pattern = patternExpr.pattern->as<SimpleAssignmentPatternSyntax>();
        if ((int)pattern.items.size() != numElements) {
            throw CompilerError(
                std::format("Assignment pattern requires {} elements but {} were provided",
                            numElements, pattern.items.size()),
                loc);
        }
        for (int i = 0; i < numElements; ++i) {
            ExprValue ev = buildValueForTargetType(pattern.items[i], elemType, ctx, loc, false);
            if (!ev.scalar)
                throw CompilerError("Packed array pattern element is not scalar", loc);
            elementNodes[i] = ev.scalar;
        }
    } else if (patternExpr.pattern->kind == SyntaxKind::StructuredAssignmentPattern) {
        const auto& pattern = patternExpr.pattern->as<StructuredAssignmentPatternSyntax>();
        std::map<int64_t, const ExpressionSyntax*> keyedExprs;
        const ExpressionSyntax* defaultExpr = nullptr;

        for (const auto* item : pattern.items) {
            if (item->key->kind == SyntaxKind::DefaultPatternKeyExpression ||
                (item->key->kind == SyntaxKind::IdentifierName &&
                 item->key->as<IdentifierNameSyntax>().identifier.valueText() == "default")) {
                if (defaultExpr)
                    throw CompilerError("Assignment pattern has multiple default keys", loc);
                defaultExpr = item->expr;
                continue;
            }
            int64_t idx = evaluateConstantExpr(item->key, ctx.params, ctx.sm, *item->key,
                                               &ctx.pkgRegistry, ctx.constScope());
            if (keyedExprs.contains(idx)) {
                throw CompilerError(
                    std::format("Assignment pattern has multiple keys for index {}", idx), loc);
            }
            keyedExprs[idx] = item->expr;
        }

        for (int i = 0; i < numElements; ++i) {
            int idx = indices[i];
            const ExpressionSyntax* expr = nullptr;
            if (auto it = keyedExprs.find(idx); it != keyedExprs.end()) {
                expr = it->second;
            } else if (defaultExpr) {
                expr = defaultExpr;
            } else {
                throw CompilerError(
                    std::format("Assignment pattern does not cover index {}", idx), loc);
            }
            ExprValue ev = buildValueForTargetType(expr, elemType, ctx, loc, false);
            if (!ev.scalar)
                throw CompilerError("Packed array pattern element is not scalar", loc);
            elementNodes[i] = ev.scalar;
        }
    } else {
        throw CompilerError("Replicated assignment patterns are not supported for packed arrays", loc);
    }

    DFGNode* result = (numElements == 1) ? elementNodes[0] : ctx.graph.concat(elementNodes);
    result->value_width = targetType.packedElementWidth();

    return ExprValue{.type = targetType, .scalar = result, .leaves = {}, .leaf_paths = {}};
}

static ExprValue buildAssignmentPattern(
    const AssignmentPatternExpressionSyntax& patternExpr,
    const Type& targetType,
    ResolutionContext& ctx,
    const std::optional<SourceLoc>& loc) {
    if (targetType.isStructType()) {
        return buildStructLiteralExprValue(patternExpr, targetType, ctx, loc);
    }

    if (!targetType.hasStructBase() && !targetType.hasUnpackedDimensions() && targetType.hasPackedDimensions()) {
        return buildPackedArrayPatternExprValue(patternExpr, targetType, ctx, loc);
    }

    if (targetType.usesElementLeaves()) {
        // Unpacked array or packed array of structs: one pattern item per
        // outer element (ordered, first item = first/MSB element), or a single
        // '{default: <expr>} replicated across the dimension. Each element is
        // built recursively so struct and nested-array elements work.
        const Dimension dim = indexRange(targetType);
        const Type elementType = targetType.arrayElementType();
        const size_t count = static_cast<size_t>(std::abs(dim.right - dim.left)) + 1;

        // An item targeting a packed element (packed struct) is that element's
        // whole value; buildValueForTargetType applies that rule.
        auto buildElement = [&](const ExpressionSyntax* item) -> ExprValue {
            return buildValueForTargetType(item, elementType, ctx, loc,
                                           elementType.hasPackedStructBase());
        };

        std::vector<ExprValue> elements;
        if (patternExpr.pattern->kind == SyntaxKind::SimpleAssignmentPattern) {
            const auto& pattern = patternExpr.pattern->as<SimpleAssignmentPatternSyntax>();
            if (pattern.items.size() != count) {
                throw CompilerError(
                    std::format("Assignment pattern requires {} elements but {} were provided",
                                count, pattern.items.size()),
                    loc);
            }
            elements.reserve(count);
            for (const auto* item : pattern.items) {
                elements.push_back(buildElement(item));
            }
        } else if (patternExpr.pattern->kind == SyntaxKind::StructuredAssignmentPattern) {
            const auto& pattern = patternExpr.pattern->as<StructuredAssignmentPatternSyntax>();
            std::map<int64_t, const ExpressionSyntax*> indexed;
            const ExpressionSyntax* defaultItem = nullptr;
            for (const auto* item : pattern.items) {
                if (item->key->kind == SyntaxKind::DefaultPatternKeyExpression) {
                    if (defaultItem) throw CompilerError("Assignment pattern has multiple default keys", loc);
                    defaultItem = item->expr;
                    continue;
                }
                const int64_t index = evaluateConstantExpr(item->key, ctx.params, ctx.sm, *item->key,
                                                            &ctx.pkgRegistry, ctx.constScope());
                if (index < std::min(dim.left, dim.right) || index > std::max(dim.left, dim.right)) {
                    throw CompilerError(std::format("Assignment pattern index {} is out of bounds", index), loc);
                }
                if (!indexed.emplace(index, item->expr).second) {
                    throw CompilerError(std::format("Assignment pattern has multiple keys for index {}", index), loc);
                }
            }
            std::optional<ExprValue> defaultValue;
            const int64_t step = dim.left <= dim.right ? 1 : -1;
            for (size_t i = 0; i < count; ++i) {
                const int64_t index = dim.left + static_cast<int64_t>(i) * step;
                if (auto it = indexed.find(index); it != indexed.end()) {
                    elements.push_back(buildElement(it->second));
                    continue;
                }
                if (!defaultItem) {
                    throw CompilerError(std::format("Assignment pattern does not cover index {}", index), loc);
                }
                if (!defaultValue) {
                    const bool descend = (elementType.hasUnpackedDimensions() || elementType.isUnpackedStruct()) &&
                        !expressionNeedsAssignmentPatternContext(defaultItem);
                    defaultValue = descend ? buildMemberDefault(defaultItem, elementType, patternExpr, ctx, loc)
                                           : buildElement(defaultItem);
                }
                elements.push_back(*defaultValue);
            }
        } else {
            throw CompilerError("Replicated assignment patterns are not yet supported", loc);
        }

        std::vector<DFGNode*> leaves;
        std::vector<Type> leafTypes;
        for (const auto& element : elements) {
            if (!element.leaves.empty()) {
                leaves.insert(leaves.end(), element.leaves.begin(), element.leaves.end());
                leafTypes.insert(leafTypes.end(), element.leaf_types.begin(),
                                 element.leaf_types.end());
            } else if (element.scalar) {
                leaves.push_back(element.scalar);
                leafTypes.push_back(element.type);
            } else {
                throw CompilerError("Assignment pattern element has no value", loc);
            }
        }
        std::vector<AggregateLeafBinding> plan;
        collectAggregateLeafPlan(targetType, "", {}, plan);
        std::vector<AggregatePath> paths;
        paths.reserve(plan.size());
        for (const auto& leaf : plan) paths.push_back(leaf.path);
        return ExprValue{
            .type = targetType,
            .scalar = nullptr,
            .leaves = std::move(leaves),
            .leaf_paths = std::move(paths),
            .leaf_types = std::move(leafTypes),
        };
    }

    throw CompilerError("Assignment patterns are only supported for whole unpacked arrays or struct literals", loc);
}

ExprValue buildAssignmentPatternExprValueForTarget(
    const AssignmentPatternExpressionSyntax& patternExpr,
    const Type& targetType,
    ResolutionContext& ctx,
    const std::optional<SourceLoc>& loc) {
    if (!patternExpr.type) return buildAssignmentPattern(patternExpr, targetType, ctx, loc);
    const Type prefix = resolveType(*patternExpr.type, ctx.params, ctx.constScope(),
                                    &ctx.pkgRegistry, &ctx.sm);
    if (targetType.hasUnpackedDimensions() || prefix.hasUnpackedDimensions()) {
        if (!equivalentUnpackedArrayAssignmentTypes(prefix, targetType)) {
            throw CompilerError("assignment pattern prefix does not match the array type",
                                resolveSourceLoc(patternExpr, ctx.sm));
        }
        return convertUnpackedArray(buildAssignmentPattern(patternExpr, prefix, ctx, loc),
                                     targetType, ctx, loc);
    }
    if (sameAggregateStructTypedefShape(prefix, targetType)) {
        ExprValue value = buildAssignmentPattern(patternExpr, prefix, ctx, loc);
        value.type = targetType;
        return value;
    }
    if (prefix.isUnpackedStruct() || targetType.isUnpackedStruct() ||
        (!targetType.hasStructBase() && targetType.packedRanges().size() == 1)) {
        throw CompilerError("whole-struct assignment requires matching typedef names", loc);
    }
    ExprValue value = buildAssignmentPattern(patternExpr, prefix, ctx, loc);
    if (prefix.hasPackedStructBase()) {
        value = structBits(value, ctx, loc);
        value.type = value.type.integerWithSign(isSigned(prefix));
    }
    if (targetType.hasPackedStructBase()) {
        const Type bits = Type::makeInteger(targetType.packedElementWidth(), isSigned(targetType));
        value = coerceAssignmentExprToWidth(ctx, std::move(value), bits, loc);
        return buildAggregateLeavesFromScalar(value, targetType, ctx, loc);
    }
    return coerceAssignmentExprToWidth(ctx, std::move(value), targetType, loc);
}

bool expressionNeedsAssignmentPatternContext(const ExpressionSyntax* expr) {
    if (!expr) return false;
    switch (expr->kind) {
        case SyntaxKind::AssignmentPatternExpression:
            return true;
        case SyntaxKind::ParenthesizedExpression:
            return expressionNeedsAssignmentPatternContext(
                expr->as<ParenthesizedExpressionSyntax>().expression);
        case SyntaxKind::ConditionalExpression: {
            const auto& conditional = expr->as<ConditionalExpressionSyntax>();
            return expressionNeedsAssignmentPatternContext(conditional.left) ||
                   expressionNeedsAssignmentPatternContext(conditional.right);
        }
        default:
            return false;
    }
}

ExprValue buildExprScalarImpl(
        const ExpressionSyntax* expr,
        ResolutionContext& ctx
) {
    if (!expr) {
        throw CompilerError("Cannot build DFG from null expression");
    }

    switch (expr->kind) {
        case SyntaxKind::IntegerLiteralExpression:
        case SyntaxKind::IntegerVectorExpression: {
            const ConstantValue lit = parseIntegerLiteral(*expr, &ctx.sm);
            auto* node = ctx.graph.constant(lit.toBitVectorValue());
            node->value_width = lit.type().packedElementWidth();
            node->loc = resolveSourceLoc(*expr, ctx.sm);
            return scalarValue(lit.type(), node);
        }

        case SyntaxKind::UnbasedUnsizedLiteralExpression: {
            // '0, '1 — fill literal; value is 0 or ~0; width determined by context.
            // Treat as an untyped constant (width propagated by type_propagation).
            auto& literal = expr->as<LiteralExpressionSyntax>();
            char ch = literal.literal.rawText().empty() ? '0'
                                                        : literal.literal.rawText()[1];
            int64_t value = (ch == '1') ? -1 : 0;
            auto* node = ctx.graph.constant(value);
            node->loc = resolveSourceLoc(*expr, ctx.sm);
            // Context sizing is Step T3a; the fill literal is a 32-bit unsigned.
            ExprValue fill = scalarValue(Type::makeInteger(32, false), node);
            fill.fill_literal = true;
            return fill;
        }


        case SyntaxKind::ParenthesizedExpression: {
            auto& paren = expr->as<ParenthesizedExpressionSyntax>();
            return buildScalarExprValue(paren.expression, ctx);
        }

        case SyntaxKind::ConcatenationExpression: {
            auto& concat = expr->as<ConcatenationExpressionSyntax>();
            std::vector<DFGNode*> parts;
            int64_t totalWidth = 0;
            for (const auto* elemExpr : concat.expressions) {
                // IEEE 1800-2023 11.4.12.1: a zero-multiplier replication has size zero and is
                // ignored inside a concatenation. Skip it without building its operand
                // (operands are pure in the DFG).
                if (isZeroReplication(elemExpr, ctx)) continue;
                ExprValue part = buildScalarExprValue(elemExpr, ctx);
                totalWidth += part.type.packedElementWidth();
                parts.push_back(part.scalar);
            }
            if (parts.empty())
                throw CompilerError("Concatenation has no positive-size operands (all operands are zero replications)",
                                    resolveSourceLoc(*expr, ctx.sm));
            auto* node = ctx.graph.concat(parts);
            node->loc = resolveSourceLoc(*expr, ctx.sm);
            return scalarValue(ieee::selfConcat(totalWidth, resolveSourceLoc(*expr, ctx.sm)), node);
        }

        case SyntaxKind::MultipleConcatenationExpression: {
            // {N{expr}} — repeat expr N times, concatenated MSB-first
            auto& multiConcat = expr->as<MultipleConcatenationExpressionSyntax>();
            int64_t N = evaluateConstantExpr(multiConcat.expression, ctx.params, ctx.sm, *expr,
                                             &ctx.pkgRegistry, ctx.constScope());
            if (N < 0)
                throw CompilerError("Negative multiple concatenation count", resolveSourceLoc(*expr, ctx.sm));
            if (N == 0)
                throw CompilerError("Zero replication is only legal inside a concatenation with a positive-size operand",
                                    resolveSourceLoc(*expr, ctx.sm));
            // Build each operand once and reuse the node N times (DAG fan-out).
            std::vector<DFGNode*> operand;
            int64_t operandWidth = 0;
            for (const auto* elemExpr : multiConcat.concatenation->expressions) {
                if (isZeroReplication(elemExpr, ctx)) continue;
                ExprValue part = buildScalarExprValue(elemExpr, ctx);
                operandWidth += part.type.packedElementWidth();
                operand.push_back(part.scalar);
            }
            if (operand.empty())
                throw CompilerError("Replicated concatenation has no positive-size operands",
                                    resolveSourceLoc(*expr, ctx.sm));
            std::vector<DFGNode*> parts;
            parts.reserve(static_cast<size_t>(N) * operand.size());
            for (int64_t i = 0; i < N; i++) {
                parts.insert(parts.end(), operand.begin(), operand.end());
            }
            const Type replType =
                ieee::selfConcat(N * operandWidth, resolveSourceLoc(*expr, ctx.sm));
            if (parts.size() == 1) return sharedScalarValue(replType, parts[0]);
            auto* node = ctx.graph.concat(parts);
            node->loc = resolveSourceLoc(*expr, ctx.sm);
            return scalarValue(replType, node);
        }

        // Unary operations
        case SyntaxKind::UnaryPlusExpression: {
            auto& unary = expr->as<PrefixUnaryExpressionSyntax>();
            auto loc = resolveSourceLoc(*expr, ctx.sm);
            ExprValue operand = buildScalarExprValue(unary.operand, ctx);
            // IEEE types `+e` as the operand's base integral type (an enum operand included);
            // the node is the operand's own.
            const Type type = ieee::selfUnary("+", operand.type, loc);
            return sharedScalarValue(type, operand.scalar);
        }

        case SyntaxKind::UnaryBitwiseAndExpression: {
            auto& unary = expr->as<PrefixUnaryExpressionSyntax>();
            auto* node = ctx.graph.reductionAnd(buildExprDFG(unary.operand, ctx));
            node->loc = resolveSourceLoc(*expr, ctx.sm);
            return scalarValue(ieee::selfOneBit(), node);
        }

        case SyntaxKind::UnaryBitwiseNandExpression: {
            auto& unary = expr->as<PrefixUnaryExpressionSyntax>();
            auto* node = ctx.graph.reductionNand(buildExprDFG(unary.operand, ctx));
            node->loc = resolveSourceLoc(*expr, ctx.sm);
            return scalarValue(ieee::selfOneBit(), node);
        }

        case SyntaxKind::UnaryBitwiseOrExpression: {
            auto& unary = expr->as<PrefixUnaryExpressionSyntax>();
            auto* node = ctx.graph.reductionOr(buildExprDFG(unary.operand, ctx));
            node->loc = resolveSourceLoc(*expr, ctx.sm);
            return scalarValue(ieee::selfOneBit(), node);
        }

        case SyntaxKind::UnaryBitwiseNorExpression: {
            auto& unary = expr->as<PrefixUnaryExpressionSyntax>();
            auto* node = ctx.graph.reductionNor(buildExprDFG(unary.operand, ctx));
            node->loc = resolveSourceLoc(*expr, ctx.sm);
            return scalarValue(ieee::selfOneBit(), node);
        }

        case SyntaxKind::UnaryBitwiseXorExpression: {
            auto& unary = expr->as<PrefixUnaryExpressionSyntax>();
            auto* node = ctx.graph.reductionXor(buildExprDFG(unary.operand, ctx));
            node->loc = resolveSourceLoc(*expr, ctx.sm);
            return scalarValue(ieee::selfOneBit(), node);
        }

        case SyntaxKind::UnaryBitwiseXnorExpression: {
            auto& unary = expr->as<PrefixUnaryExpressionSyntax>();
            auto* node = ctx.graph.reductionXnor(buildExprDFG(unary.operand, ctx));
            node->loc = resolveSourceLoc(*expr, ctx.sm);
            return scalarValue(ieee::selfOneBit(), node);
        }

        case SyntaxKind::UnaryLogicalNotExpression: {
            auto& unary = expr->as<PrefixUnaryExpressionSyntax>();
            auto loc = resolveSourceLoc(*expr, ctx.sm);
            return scalarValue(ieee::selfOneBit(),
                               lowerLogicalNot(buildScalarExprValue(unary.operand, ctx), ctx, loc));
        }

        // Binary operations
        // Context-determined chains are sized as a whole at their own (self-determined) width.
        case SyntaxKind::AddExpression:
        case SyntaxKind::SubtractExpression:
        case SyntaxKind::MultiplyExpression:
        case SyntaxKind::UnaryMinusExpression:
        case SyntaxKind::UnaryBitwiseNotExpression:
        case SyntaxKind::BinaryAndExpression:
        case SyntaxKind::BinaryOrExpression:
        case SyntaxKind::BinaryXorExpression:
        case SyntaxKind::BinaryXnorExpression:
        case SyntaxKind::LogicalShiftLeftExpression:
        case SyntaxKind::ArithmeticShiftLeftExpression:
        case SyntaxKind::LogicalShiftRightExpression:
        case SyntaxKind::ArithmeticShiftRightExpression:
            return buildSelfDeterminedChain(expr, ctx);

        case SyntaxKind::DivideExpression:
        case SyntaxKind::ModExpression:
            return buildSelfDeterminedChain(expr, ctx);

        case SyntaxKind::EqualityExpression:
        case SyntaxKind::InequalityExpression:
        case SyntaxKind::LessThanExpression:
        case SyntaxKind::LessThanEqualExpression:
        case SyntaxKind::GreaterThanExpression:
        case SyntaxKind::GreaterThanEqualExpression: {
            // Both operands are one shared context (IEEE 1800-2023 §11.8.1), not each its own.
            auto& binary = expr->as<BinaryExpressionSyntax>();
            auto loc = resolveSourceLoc(*expr, ctx.sm);
            CompareKind kind = CompareKind::Eq;
            switch (expr->kind) {
                case SyntaxKind::InequalityExpression: kind = CompareKind::Ne; break;
                case SyntaxKind::LessThanExpression: kind = CompareKind::Lt; break;
                case SyntaxKind::LessThanEqualExpression: kind = CompareKind::Le; break;
                case SyntaxKind::GreaterThanExpression: kind = CompareKind::Gt; break;
                case SyntaxKind::GreaterThanEqualExpression: kind = CompareKind::Ge; break;
                default: break;
            }
            SharedContext sc(ctx);
            const bool equality = kind == CompareKind::Eq || kind == CompareKind::Ne;
            const size_t li = equality ? sc.addComparable(binary.left) : sc.add(binary.left);
            const size_t ri = equality ? sc.addComparable(binary.right) : sc.add(binary.right);
            if (equality) {
                const ExprValue* la = sc.aggregateOperand(li);
                const ExprValue* ra = sc.aggregateOperand(ri);
                if (la || ra) {
                    return scalarValue(ieee::selfOneBit(),
                                       emitAggregateEquality(la, ra, kind == CompareKind::Ne, ctx, loc));
                }
            }
            return scalarValue(ieee::selfOneBit(), emitComparison(sc, kind, li, ri, ctx, loc));
        }

        case SyntaxKind::PowerExpression:
            // Constant only: a folded chain leaf at its self type (a non-constant operand is a
            // located error).
            return buildSelfDeterminedChain(expr, ctx);

        case SyntaxKind::LogicalAndExpression: {
            auto& binary = expr->as<BinaryExpressionSyntax>();
            auto loc = resolveSourceLoc(*expr, ctx.sm);
            return scalarValue(ieee::selfOneBit(),
                               lowerLogicalBinary(DFGOp::BITWISE_AND,
                                                  buildScalarExprValue(binary.left, ctx),
                                                  buildScalarExprValue(binary.right, ctx),
                                                  ctx,
                                                  loc));
        }

        case SyntaxKind::LogicalOrExpression: {
            auto& binary = expr->as<BinaryExpressionSyntax>();
            auto loc = resolveSourceLoc(*expr, ctx.sm);
            return scalarValue(ieee::selfOneBit(),
                               lowerLogicalBinary(DFGOp::BITWISE_OR,
                                                  buildScalarExprValue(binary.left, ctx),
                                                  buildScalarExprValue(binary.right, ctx),
                                                  ctx,
                                                  loc));
        }

        case SyntaxKind::InsideExpression: {
            const auto& inside = expr->as<InsideExpressionSyntax>();
            std::vector<const ExpressionSyntax*> items;
            for (const auto* item : inside.ranges->valueRanges) items.push_back(item);
            return scalarValue(ieee::selfOneBit(),
                buildInsideMatches(inside.expr, {std::move(items)}, ctx,
                                   resolveSourceLoc(*expr, ctx.sm)).front());
        }

        case SyntaxKind::ConditionalExpression: {
            return buildScalarExprValue(expr, ctx);
        }

        case SyntaxKind::CastExpression: {
            return buildScalarExprValue(expr, ctx);
        }

        case SyntaxKind::InvocationExpression: {
            const auto& invocation = expr->as<InvocationExpressionSyntax>();
            if (invocation.left->kind == SyntaxKind::SystemName) {
                const std::string sysName(
                    invocation.left->as<SystemNameSyntax>().systemIdentifier.valueText());
                if (sysName == "$clog2") {
                    const auto loc = resolveSourceLoc(*expr, ctx.sm);
                    try {
                        const auto bits = evaluateConstantAt(expr, 32, true, ctx.params,
                            &ctx.pkgRegistry, ctx.inlineValueScope(), &ctx.sm);
                        auto* node = ctx.graph.constant(bits);
                        node->value_width = 32;
                        node->loc = loc;
                        return scalarValue(Type::makeInteger(32, true), node);
                    } catch (const NotConstant&) {
                        throw CompilerError("$clog2 requires a constant argument", loc);
                    }
                }
                if (sysName == "$bits" || sysName == "$high") {
                    const auto loc = resolveSourceLoc(*expr, ctx.sm);
                    const auto* argument = singleOrderedSystemFunctionArg(invocation, sysName, loc);
                    std::optional<Type> argumentType;
                    if (auto staticType = staticSystemOperandType(
                            argument, ctx.params, &ctx.pkgRegistry, ctx.constScope(), &ctx.sm)) {
                        argumentType = std::move(*staticType);
                    } else if (sysName == "$high" && expressionDataType(*argument)) {
                        argumentType = resolveType(argument->as<DataTypeSyntax>(), ctx.params,
                                           ctx.constScope(), &ctx.pkgRegistry, &ctx.sm);
                    } else {
                        // Only the argument's type is used; it is never evaluated, so reading
                        // not-yet-assigned bits of it is legal.
                        const bool saved = ctx.in_unevaluated_operand;
                        ctx.in_unevaluated_operand = true;
                        try {
                            argumentType = buildExprValue(argument, ctx).type;
                        } catch (...) {
                            ctx.in_unevaluated_operand = saved;
                            throw;
                        }
                        ctx.in_unevaluated_operand = saved;
                    }
                    const Type type = argumentType.value();
                    if (sysName == "$high" && (type.isUnpackedStruct() || type.packedElementWidth() <= 0) &&
                        !type.hasUnpackedDimensions()) {
                        throw CompilerError("$high requires an integral or array argument", loc);
                    }
                    const int result = sysName == "$bits" ? bitstreamWidth(type, loc)
                        : std::max(indexRange(type).left, indexRange(type).right);
                    auto* node = ctx.graph.constant(result);
                    node->value_width = 32;
                    node->loc = loc;
                    return scalarValue(Type::makeInteger(32, true), node);
                }
                if (sysName == "$signed" || sysName == "$unsigned") {
                    return buildExprValue(expr, ctx);
                }
            }
            const auto callLoc = resolveSourceLoc(*expr, ctx.sm);
            std::optional<Type> declaredReturn;
            SubroutineResult call =
                inlineSubroutineCall(expr->as<InvocationExpressionSyntax>(), ctx, &declaredReturn);
            // A struct return is an aggregate value (leaves + leaf types), like a struct variable.
            if (call.aggregate) return std::move(*call.aggregate);
            DFGNode* result = call.scalar;
            if (!result) {
                throw CompilerError("Expression did not produce a scalar DFG node", callLoc);
            }
            if (!declaredReturn) {
                throw CompilerError("function call used as a value has no return type", callLoc);
            }
            return sharedScalarValue(*declaredReturn, result);
        }

        default:
            throw CompilerError(
                "Unsupported expression kind in DFG building: " +
                std::string(toString(expr->kind)),
                resolveSourceLoc(*expr, ctx.sm));
    }
}


// A CONST scalar is retyped in place by coerceAssignmentExprToWidth, so each field of a broadcast
// takes its own copy; a non-constant node is only read.
static ExprValue freshScalarCopy(const ExprValue& value, ResolutionContext& ctx) {
    ExprValue copy = value;
    if (copy.scalar && copy.scalar->kind() == DFGOp::CONST) {
        auto* fresh = ctx.graph.constant(copy.scalar->constValue());
        if (copy.scalar->hasWidth()) fresh->value_width = copy.scalar->value_width;
        fresh->loc = copy.scalar->loc;
        copy.scalar = fresh;
    }
    return copy;
}

ExprValue buildBroadcastValueFromScalar(
    const ExprValue& scalarValue,
    const Type& targetType,
    ResolutionContext& ctx,
    const std::optional<SourceLoc>& loc) {
    if (targetType.isStructType()) {
        std::vector<DFGNode*> leaves;
        const auto& fields = targetType.structInfo().fields;
        for (const auto& field : fields.values()) {
            // A packed member (packed struct / packed array of structs) takes
            // the scalar as its whole value; only unpacked structs are descended.
            const ExprValue fieldValue = [&]() -> ExprValue {
                if (!(field.type.hasPackedStructBase() && !field.type.hasUnpackedDimensions() &&
                      scalarValue.scalar && scalarValue.leaves.empty())) {
                    return buildBroadcastValueFromScalar(scalarValue, field.type, ctx, loc);
                }
                ExprValue scalarCopy = freshScalarCopy(scalarValue, ctx);
                ExprValue coerced = coerceAssignmentExprToWidth(
                    ctx, std::move(scalarCopy), Type::makeInteger(field.type.packedElementWidth(), false), loc);
                return buildAggregateLeavesFromScalar(coerced, field.type, ctx, loc);
            }();
            if (field.type.usesAggregateStorage()) {
                if (fieldValue.leaves.empty()) {
                    throw CompilerError("Struct literal field expression did not produce aggregate leaves", loc);
                }
                leaves.insert(leaves.end(), fieldValue.leaves.begin(), fieldValue.leaves.end());
            } else {
                if (!fieldValue.scalar) {
                    throw CompilerError("Struct literal field expression did not produce a scalar DFG node", loc);
                }
                leaves.push_back(fieldValue.scalar);
            }
        }

        std::vector<AggregateLeafBinding> plan;
        collectAggregateLeafPlan(targetType, "", {}, plan);
        if (plan.size() != leaves.size()) {
            throw CompilerError("Struct literal leaf shape mismatch", loc);
        }
        std::vector<AggregatePath> leafPaths;
        leafPaths.reserve(plan.size());
        for (const auto& leaf : plan) {
            leafPaths.push_back(leaf.path);
        }

        return ExprValue{
            .type = targetType,
            .scalar = nullptr,
            .leaves = std::move(leaves),
            .leaf_paths = std::move(leafPaths),
            .leaf_types = aggregateLeafTypes(targetType),
        };
    }

    ExprValue scalarCopy = freshScalarCopy(scalarValue, ctx);
    return coerceAssignmentExprToWidth(ctx, std::move(scalarCopy), targetType, loc);
}

} // namespace mate
