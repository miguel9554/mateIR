#include "frontends/systemverilog/elaboration/expr_build.h"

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
    if (node && !node->hasType() && node->kind() != DFGOp::CONST && type.width > 0 &&
        type.unpacked_dims.empty() && !type.isStruct()) {
        node->type = dfgWidthType(type);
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
static ExprValue selectStaticElement(const ExprValue& value, int64_t idx,
                                    const std::optional<SourceLoc>& loc);
static ExprValue selectDynamicElement(const ExprValue& value,
                                       const ExprValue& selector,
                                       ResolutionContext& ctx,
                                       const std::optional<SourceLoc>& loc);
static ExprValue selectDynamicPackedElement(const ExprValue& value,
                                              const SelectStep& step,
                                              const ExprValue& selector,
                                              ResolutionContext& ctx,
                                              const std::optional<SourceLoc>& loc);
static ExprValue selectStructField(const ExprValue& value,
                                   const std::string& fieldName,
                                   ResolutionContext& ctx,
                                   const std::optional<SourceLoc>& loc);
static ExprValue applySelector(const ExprValue& input,
                               const SelectorSyntax& selector,
                               ResolutionContext& ctx,
                               const std::optional<SourceLoc>& loc);
static std::string frontendTypeName(const Type& type);
static Type mergeFrontendDataTypes(const ExprValue& lhs,
                                   const ExprValue& rhs,
                                   const std::optional<SourceLoc>& loc);
static bool aggregatePathElemEqual(const AggregatePathElem& lhs, const AggregatePathElem& rhs);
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
static ExprValue scalarizeExprValue(ExprValue value, const std::optional<SourceLoc>& loc,
                                    ResolutionContext& ctx);
static ExprValue buildPackedArrayPatternExprValue(
    const AssignmentPatternExpressionSyntax& patternExpr,
    const Type& targetType,
    ResolutionContext& ctx,
    const std::optional<SourceLoc>& loc);

DFGNode* lowerTruth(const ExprValue& value,
                           ResolutionContext& ctx,
                           const std::optional<SourceLoc>& loc) {
    if (!value.scalar || !value.type.unpacked_dims.empty()) {
        throw CompilerError("Truth value of a non-scalar expression", loc);
    }
    if (value.type.width == 1) return value.scalar;

    auto* node = ctx.graph.reductionOr(value.scalar);
    node->type = Type::makeInteger(1, false);
    if (loc) node->loc = *loc;
    return node;
}

DFGNode* lowerLogicalNot(const ExprValue& value,
                                ResolutionContext& ctx,
                                const std::optional<SourceLoc>& loc) {
    auto* node = ctx.graph.bitwiseNot(lowerTruth(value, ctx, loc));
    node->type = Type::makeInteger(1, false);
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

    node->type = Type::makeInteger(1, false);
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

int64_t packedSuffixWidth(const Type& type, size_t fromDim) {
    // Width of the packed dims from `fromDim` inward, times the base width:
    // type.width divided by the sizes of the stripped leading dims.
    int64_t stripped = 1;
    const size_t end = std::min(fromDim, type.packed_dims.size());
    for (size_t i = 0; i < end; ++i) {
        stripped *= type.packed_dims[i].size();
    }
    if (stripped <= 0 || type.width % stripped != 0) {
        throw CompilerError("Packed type width is not a multiple of its packed dimensions");
    }
    return type.width / stripped;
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
    if (!node || !node->hasType()) {
        throw CompilerError("Symbol '" + baseName + "' has no typed storage node", loc);
    }
    return node;
}

static ExprValue exprValueFromConstantParam(const std::string& baseName,
                                            const ConstantValue& cv,
                                            const std::optional<SourceLoc>& loc,
                                            DFG& graph) {
    const Type& type = cv.type();
    if (type.isStruct() || !type.unpacked_dims.empty()) {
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
            n->type = dfgWidthType(plan[i].leaf_type);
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
    n->type = dfgWidthType(type);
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

    const Type* declaredType = sym->typed ? &sym->type : nullptr;
    if (declaredType && (declaredType->isStruct() || !declaredType->unpacked_dims.empty())) {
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
            current = ctx.graph.x(dfgWidthType(declaredType->width));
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

// The markers of leaves [start, start + count) of `value`; empty when none is set.
static std::vector<std::shared_ptr<const UnassignedRead>> leafUnassignedRange(
        const ExprValue& value, size_t start, size_t count) {
    std::vector<std::shared_ptr<const UnassignedRead>> out;
    bool any = false;
    for (size_t i = 0; i < count; ++i) {
        out.push_back(leafUnassigned(value, start + i));
        any = any || out.back();
    }
    if (!any) out.clear();
    return out;
}

static ExprValue selectStaticElement(const ExprValue& value, int64_t idx,
                                    const std::optional<SourceLoc>& loc) {
    if (!value.type.hasElementLeaves()) {
        throw CompilerError("Static element index on non-array expression");
    }
    const Dimension dim = value.type.outerDim();
    size_t pos;
    try {
        pos = linearUnpackedIndex({dim}, {idx});
    } catch (const CompilerError& error) {
        throw CompilerError(error.what(), loc);
    }
    Type childType = value.type.elementType();
    size_t groupSize = aggregateValueLeafCount(childType);
    size_t start = pos * groupSize;
    if (start + groupSize > value.leaves.size()) {
        throw CompilerError("Static unpacked index leaf range out of bounds");
    }
    if (childType.unpacked_dims.empty() && !childType.isStruct()) {
        return ExprValue{.type = childType, .scalar = value.leaves[start], .leaves = {}, .leaf_paths = {},
                         .leaf_types = {}, .fill_literal = false,
                         .unassigned = leafUnassigned(value, start)};
    }
    std::vector<AggregatePath> childPaths;
    childPaths.reserve(groupSize);
    for (size_t i = 0; i < groupSize; ++i) {
        AggregatePath path = value.leaf_paths[start + i];
        if (!path.empty()) path.erase(path.begin());
        childPaths.push_back(std::move(path));
    }
    return ExprValue{
        .type = childType,
        .scalar = nullptr,
        .leaves = std::vector<DFGNode*>(value.leaves.begin() + start,
                                        value.leaves.begin() + start + groupSize),
        .leaf_paths = std::move(childPaths),
        .leaf_types = std::vector<Type>(value.leaf_types.begin() + start,
                                        value.leaf_types.begin() + start + groupSize),
        .fill_literal = false,
        .unassigned = nullptr,
        .leaf_unassigned = leafUnassignedRange(value, start, groupSize),
    };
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
    if (!selector.scalar || selector.type.width <= 0 || !selector.type.unpacked_dims.empty()) {
        throw CompilerError("Dynamic select index must be a scalar integral expression", loc);
    }
    return {selector.scalar, selector.type.width, selector.type.isSigned()};
}

// MUX(sel, X, {key(idx) -> data}) over `reads` (one entry per representable in-range index).
// Arms with the same data node share one arm. No reads: the X node itself (M1). Keys covering
// every selector value: no default (B1). Dynamic reads have no key budget.
static DFGNode* buildDynamicReadMux(ResolutionContext& ctx, const DynamicReadSelector& sel,
                                    const std::vector<std::pair<int64_t, DFGNode*>>& reads,
                                    const Type& resultType,
                                    const std::optional<SourceLoc>& loc) {
    DFG& graph = ctx.graph;
    auto makeX = [&] { return ctx.sharedX(graph, resultType.width); };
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
    mux->type = dfgWidthType(resultType);
    if (loc) mux->loc = *loc;
    return mux;
}

static ExprValue selectDynamicElement(const ExprValue& value,
                                       const ExprValue& selector,
                                       ResolutionContext& ctx,
                                       const std::optional<SourceLoc>& loc) {
    if (!value.type.hasElementLeaves()) {
        throw CompilerError("Dynamic element index on non-array expression", loc);
    }
    requireAssigned(ctx, value, loc);  // any element can be read

    const Dimension dim = value.type.outerDim();
    int64_t lo = std::min<int64_t>(dim.left, dim.right);
    int64_t hi = std::max<int64_t>(dim.left, dim.right);
    Type childType = value.type.elementType();
    size_t groupSize = aggregateValueLeafCount(childType);
    const DynamicReadSelector sel = dynamicReadSelector(selector, loc);

    std::vector<AggregateLeafBinding> childPlan;
    collectAggregateLeafPlan(childType, "", {}, childPlan);

    std::vector<DFGNode*> resultLeaves;
    resultLeaves.reserve(groupSize);
    for (size_t leafOffset = 0; leafOffset < groupSize; ++leafOffset) {
        std::vector<std::pair<int64_t, DFGNode*>> reads;
        for (int64_t idx = lo; idx <= hi; ++idx) {
            if (!sel.representable(idx)) continue;
            size_t pos = linearUnpackedIndex({dim}, {idx});
            reads.emplace_back(idx, value.leaves[pos * groupSize + leafOffset]);
        }
        resultLeaves.push_back(
            buildDynamicReadMux(ctx, sel, reads, childPlan.at(leafOffset).leaf_type, loc));
    }

    if (childType.unpacked_dims.empty() && !childType.isStruct()) {
        return ExprValue{.type = childType, .scalar = resultLeaves.at(0), .leaves = {}, .leaf_paths = {}};
    }
    std::vector<AggregatePath> childPaths;
    childPaths.reserve(groupSize);
    for (size_t i = 0; i < groupSize; ++i) {
        AggregatePath path = value.leaf_paths[i];
        if (!path.empty()) path.erase(path.begin());
        childPaths.push_back(std::move(path));
    }
    std::vector<Type> childLeafTypes;
    childLeafTypes.reserve(groupSize);
    for (const auto& leaf : childPlan) childLeafTypes.push_back(leaf.leaf_type);
    return ExprValue{.type = childType, .scalar = nullptr, .leaves = std::move(resultLeaves),
                     .leaf_paths = std::move(childPaths), .leaf_types = std::move(childLeafTypes)};
}

// Dynamic packed element/bit select: one exact key per valid index indexLo..indexHi that the
// selector can represent (key = the index's raw bits); any other selector value yields X.
static ExprValue selectDynamicPackedElement(const ExprValue& value,
                                              const SelectStep& step,
                                              const ExprValue& selector,
                                              ResolutionContext& ctx,
                                              const std::optional<SourceLoc>& loc) {
    if (!value.scalar) {
        throw CompilerError("Dynamic packed index on non-packed scalar expression", loc);
    }
    requireAssigned(ctx, value, loc);  // any element can be read

    // The selector is self-determined (IEEE 1800-2023 §11.6.1): its width and sign are the
    // IEEE type of the index expression.
    const Type selType = selector.type;
    const int selectorWidth = selType.width;
    if (selectorWidth <= 0 || selectorWidth > 64) {
        throw CompilerError(
            std::format("Dynamic packed bit-select selector width {} is unsupported", selectorWidth),
            loc);
    }
    if (selType.isEnum() || selType.isStruct() || !selType.unpacked_dims.empty()) {
        throw CompilerError("Dynamic packed bit-select selector must be an integer expression", loc);
    }
    const DynamicReadSelector sel = dynamicReadSelector(selector, loc);
    const Type& narrowed = step.after;

    std::vector<std::pair<int64_t, DFGNode*>> reads;
    for (int64_t idx = step.indexLo; idx <= step.indexHi; ++idx) {
        if (!sel.representable(idx)) continue;
        const int64_t low = dynamicElementOffset(step, idx) * step.stride;
        auto* bit = ctx.graph.slice(value.scalar, ctx.graph.constant(low + step.stride - 1), ctx.graph.constant(low));
        bit->type = dfgWidthType(narrowed);
        if (loc) bit->loc = *loc;
        reads.emplace_back(idx, bit);
    }
    DFGNode* result = buildDynamicReadMux(ctx, sel, reads, narrowed, loc);
    return ExprValue{.type = narrowed, .scalar = result, .leaves = {}, .leaf_paths = {}};
}

std::pair<Type, int64_t> packedMemberView(const Type& type, const std::string& name,
                                         const std::optional<SourceLoc>& loc) {
    if (type.isUnion()) {
        for (const auto& member : type.unionInfo().members) {
            if (member.name == name) return {*member.type, 0};
        }
        throw CompilerError(std::format("Unknown member '{}' on union type '{}'",
                                        name, type.unionInfo().type_name), loc);
    }
    if (type.isSingleStruct() && type.isPackedStruct()) {
        int64_t low = type.width;
        for (const auto& field : type.structInfo().fields) {
            low -= field.type->width;
            if (field.name == name) return {*field.type, low};
        }
        throw CompilerError(std::format("Unknown field '{}' on struct type '{}'",
                                        name, type.structInfo().type_name), loc);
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

static ExprValue selectStructField(const ExprValue& value,
                                   const std::string& fieldName,
                                   ResolutionContext& ctx,
                                   const std::optional<SourceLoc>& loc) {
    if (value.type.isUnion()) {
        const auto [type, low] = packedMemberView(value.type, fieldName, loc);
        ExprValue view = value;
        view.type = type;
        if (type.isStruct()) return buildAggregateLeavesFromScalar(view, type, ctx, loc);
        return view;
    }
    if (!value.type.isStruct()) {
        throw CompilerError("Member access on non-struct expression", loc);
    }
    if (value.type.isPackedStruct() && value.type.isSingleStruct() && value.scalar) {
        return selectStructField(buildAggregateLeavesFromScalar(value, value.type, ctx, loc),
                                 fieldName, ctx, loc);
    }
    const auto& fields = value.type.structInfo().fields;
    const Type* fieldType = nullptr;
    for (const auto& field : fields) {
        if (field.name == fieldName) {
            fieldType = field.type.get();
            break;
        }
    }
    if (!fieldType) {
        throw CompilerError(
            std::format("Unknown field '{}' on struct type '{}'", fieldName, value.type.structInfo().type_name),
            loc);
    }

    AggregatePathElem elem{
        .kind = AggregatePathElemKind::Field,
        .field_name = fieldName,
        .index = 0,
    };
    std::vector<DFGNode*> leaves;
    std::vector<AggregatePath> paths;
    std::vector<Type> leafTypes;
    std::vector<std::shared_ptr<const UnassignedRead>> leafMarkers;
    bool anyMarker = false;
    for (size_t i = 0; i < value.leaves.size(); ++i) {
        if (i >= value.leaf_paths.size() || value.leaf_paths[i].empty()) continue;
        const auto& head = value.leaf_paths[i].front();
        if (head.kind == elem.kind && head.field_name == elem.field_name) {
            leafMarkers.push_back(leafUnassigned(value, i));
            anyMarker = anyMarker || leafMarkers.back();
            leaves.push_back(value.leaves[i]);
            leafTypes.push_back(value.leaf_types.at(i));
            AggregatePath tail = value.leaf_paths[i];
            tail.erase(tail.begin());
            paths.push_back(std::move(tail));
        }
    }
    if (leaves.empty()) {
        throw CompilerError(
            std::format("Unknown field '{}' on struct type '{}'", fieldName, value.type.structInfo().type_name),
            loc);
    }
    Type outType = *fieldType;
    if (!outType.unpacked_dims.empty() || outType.isStruct()) {
        if (!anyMarker) leafMarkers.clear();
        return ExprValue{.type = outType, .scalar = nullptr, .leaves = std::move(leaves),
                         .leaf_paths = std::move(paths), .leaf_types = std::move(leafTypes),
                         .fill_literal = false, .unassigned = nullptr,
                         .leaf_unassigned = std::move(leafMarkers)};
    }
    return ExprValue{.type = outType, .scalar = leaves.front(), .leaves = {}, .leaf_paths = {},
                     .leaf_types = {}, .fill_literal = false, .unassigned = leafMarkers.front()};
}

// Lowers one dynamic indexed part-select ([i +: w] / [i -: w]) over `value`: one exact key per
// start index the selector can represent whose window intersects the dimension. A partly
// out-of-range window keeps its in-range bits; the rest read X (IEEE 1800-2023 §11.5.1).
static DFGNode* lowerDynamicIndexedPart(const ExprValue& value, const SelectStep& step,
                                        ResolutionContext& ctx,
                                        const std::optional<SourceLoc>& loc) {
    requireAssigned(ctx, value, loc);  // the window moves over the whole value
    const int64_t count = step.count;
    const int64_t elems = step.elems;
    const DynamicReadSelector sel = dynamicReadSelector(buildScalarExprValue(step.index, ctx), loc);
    const Type flat = step.after;

    auto xBits = [&](int64_t bits) {
        return ctx.sharedX(ctx.graph, static_cast<int>(bits));
    };
    std::vector<std::pair<int64_t, DFGNode*>> reads;
    // lowElem: element offset (from the LSB end) of the window's low element.
    for (int64_t lowElem = -(count - 1); lowElem <= elems - 1; ++lowElem) {
        const int64_t startOffset = step.offsetGrows ? lowElem : lowElem + count - 1;
        const int64_t idx = step.indexDescending ? step.indexBase + startOffset
                                                 : step.indexBase - startOffset;
        if (!sel.representable(idx)) continue;
        const int64_t highElem = lowElem + count - 1;
        const int64_t inLo = std::max<int64_t>(lowElem, 0);
        const int64_t inHi = std::min<int64_t>(highElem, elems - 1);
        auto* slice = ctx.graph.slice(value.scalar,
                                      ctx.graph.constant((inHi + 1) * step.stride - 1),
                                      ctx.graph.constant(inLo * step.stride));
        slice->loc = loc;
        DFGNode* data = slice;
        if (inLo == lowElem && inHi == highElem) {
            slice->type = dfgWidthType(flat);
        } else {
            slice->type = Type::makeInteger(static_cast<int>((inHi - inLo + 1) * step.stride), false);
            std::vector<DFGNode*> parts;
            if (inHi < highElem) parts.push_back(xBits((highElem - inHi) * step.stride));
            parts.push_back(slice);
            if (inLo > lowElem) parts.push_back(xBits((inLo - lowElem) * step.stride));
            data = ctx.graph.concat(parts);
            data->type = dfgWidthType(flat);
            data->loc = loc;
        }
        reads.emplace_back(idx, data);
    }
    return buildDynamicReadMux(ctx, sel, reads, flat, loc);
}

static ExprValue applySelector(const ExprValue& input,
                               const SelectorSyntax& selector,
                               ResolutionContext& ctx,
                               const std::optional<SourceLoc>& loc) {
    ExprValue value = input;
    if (selector.kind == SyntaxKind::BitSelect && value.type.hasElementLeaves()) {
        const auto& bitSelect = selector.as<BitSelectSyntax>();
        std::optional<int64_t> constIdx;
        try {
            constIdx = evaluateConstantExpr(bitSelect.expr, ctx.params, ctx.sm, *bitSelect.expr, &ctx.pkgRegistry, ctx.constScope().withoutFunctionCalls());
        } catch (const NotConstant&) {
            // Not a constant index: dynamic select below.
        }
        if (constIdx) {
            return selectStaticElement(value, *constIdx, loc);
        }
        const ExprValue selectorValue = buildScalarExprValue(bitSelect.expr, ctx);
        return selectDynamicElement(value, selectorValue, ctx, loc);
    }
    if (selector.kind == SyntaxKind::BitSelect) {
        if (!value.scalar) {
            throw CompilerError("Packed bit-select on aggregate-valued expression", loc);
        }
    } else if (selector.kind == SyntaxKind::SimpleRangeSelect ||
               selector.kind == SyntaxKind::AscendingRangeSelect ||
               selector.kind == SyntaxKind::DescendingRangeSelect) {
        if (value.type.hasElementLeaves()) {
            validateArraySliceDirection(value.type.outerDim(), selector, ctx, loc);
        }
        if (value.type.isStruct() && !value.type.packed_dims.empty() &&
            value.type.unpacked_dims.empty()) {
            throw CompilerError(
                "Range-select on a packed array of structs is not supported", loc);
        }
        if (value.type.isUnpackedStruct()) {
            throw CompilerError("Range-select of an unpacked struct is not allowed", loc);
        }
        if (!value.scalar || !value.type.unpacked_dims.empty() || value.type.isStruct()) {
            throw CompilerError("Range-select on unpacked array is not supported", loc);
        }
    } else {
        throw CompilerError("Unsupported selector kind: " + std::string(toString(selector.kind)), loc);
    }

    // Offsets and result types come only from the SelectPath.
    const SelectPath path = resolveSelectPath(value.type, {&selector}, ctx, loc);
    const SelectStep& step = path.steps.front();
    if (step.kind == SelectStep::Kind::Static) {
        auto selected = sliceUnassigned(value.unassigned, step.lowOffset, step.width);
        auto* sliceNode = ctx.graph.slice(value.scalar,
                                          ctx.graph.constant(step.lowOffset + step.width - 1),
                                          ctx.graph.constant(step.lowOffset));
        sliceNode->loc = loc;
        sliceNode->type = dfgWidthType(step.after);
        return ExprValue{.type = step.after, .scalar = sliceNode, .leaves = {}, .leaf_paths = {},
                         .leaf_types = {}, .fill_literal = false, .unassigned = std::move(selected)};
    }
    if (step.op == SelectOp::Element) {
        const ExprValue selector = buildScalarExprValue(step.index, ctx);
        return selectDynamicPackedElement(value, step, selector, ctx, loc);
    }
    DFGNode* node = lowerDynamicIndexedPart(value, step, ctx, loc);
    node->type = dfgWidthType(step.after);
    return ExprValue{.type = step.after, .scalar = node, .leaves = {}, .leaf_paths = {}};
}

static ExprValue applyNameSelectors(ExprValue value, const IdentifierSelectNameSyntax& name,
                                    ResolutionContext& ctx, const SourceLoc& loc) {
    for (const auto* elemSelect : name.selectors) {
        if (!elemSelect->selector) {
            throw CompilerError("Empty selector not allowed.", loc);
        }
        value = applySelector(value, *elemSelect->selector, ctx, loc);
    }
    if (value.type.hasElementLeaves() && value.leaves.empty()) {
        throw CompilerError("Array expression has no leaf binding", loc);
    }
    return value;
}

static std::string frontendTypeName(const Type& type) {
    if (type.isEnum()) return type.enumInfo().type_name;
    if (type.isStruct()) return type.structInfo().type_name;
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
    if (type.isStruct()) return true;
    if (type.unpacked_dims.empty()) return false;
    Type elem = type;
    elem.unpacked_dims.erase(elem.unpacked_dims.begin());
    return typeContainsStructValue(elem);
}

bool sameAggregateStructTypedefShape(const Type& lhs, const Type& rhs) {
    if (lhs.width != rhs.width || lhs.unpacked_dims != rhs.unpacked_dims) {
        return false;
    }
    // Integral elements (a union is one) connect by width even when their packed ranges or
    // signs differ.
    if (!lhs.isStruct() && !rhs.isStruct()) return true;
    if (!lhs.isStruct() || !rhs.isStruct() || lhs.packed_dims != rhs.packed_dims) return false;

    const auto& left = lhs.structInfo();
    const auto& right = rhs.structInfo();
    if (left.type_identity != right.type_identity || left.is_packed != right.is_packed ||
        left.fields.size() != right.fields.size()) return false;
    for (size_t i = 0; i < left.fields.size(); ++i) {
        const Type& leftField = *left.fields[i].type;
        const Type& rightField = *right.fields[i].type;
        if (left.fields[i].name != right.fields[i].name ||
            !sameAggregateStructTypedefShape(leftField, rightField)) {
            return false;
        }
        if ((leftField.kind == TypeKind::Union || rightField.kind == TypeKind::Union) &&
            (leftField.kind != rightField.kind ||
             leftField.packed_dims != rightField.packed_dims ||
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
    if (!value.type.unpacked_dims.empty() || !value.scalar) {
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
    if (arm.type.width == merged.width) return arm.scalar;
    return convertScalarWidth(std::move(arm), merged.width, merged.isSigned(), ctx, loc,
                              merged.isSigned()).scalar;
}

static ExprValue buildConditionalExprValue(const ConditionalExpressionSyntax& cond,
                                           ResolutionContext& ctx) {
    auto loc = resolveSourceLoc(cond, ctx.sm);
    DFGNode* condNode = buildConditionalPredicate(cond, ctx, loc);
    ExprValue trueValue = buildExprValue(cond.left, ctx);
    ExprValue falseValue = buildExprValue(cond.right, ctx);

    bool trueHasStruct = typeContainsStructValue(trueValue.type);
    bool falseHasStruct = typeContainsStructValue(falseValue.type);
    if (trueHasStruct != falseHasStruct) {
        throw CompilerError("struct/vector assignment is not supported", loc);
    }
    if (!trueHasStruct) {
        if ((!trueValue.type.unpacked_dims.empty() || !falseValue.type.unpacked_dims.empty()) ||
            !trueValue.scalar || !falseValue.scalar) {
            throw CompilerError("Array-valued expression used where scalar expression is required", loc);
        }
        Type mergedType = mergeFrontendDataTypes(trueValue, falseValue, loc);
        auto* node = ctx.graph.mux(condNode,
                                   muxArmAtMergedWidth(trueValue, mergedType, ctx, loc),
                                   muxArmAtMergedWidth(falseValue, mergedType, ctx, loc));
        node->loc = loc;
        node->type = dfgWidthType(mergedType);
        return ExprValue{.type = mergedType, .scalar = node, .leaves = {}, .leaf_paths = {}};
    }

    return muxAggregates(condNode, trueValue, falseValue, ctx, loc);
}

// `c ? a : b` between two values of the same struct type: one MUX per leaf.
static ExprValue muxAggregates(DFGNode* condNode, const ExprValue& trueValue,
                               const ExprValue& falseValue, ResolutionContext& ctx,
                               const std::optional<SourceLoc>& loc) {
    if (!sameAggregateStructTypedefShape(trueValue.type, falseValue.type)) {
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
        if (loc) mux->loc = *loc;
        mux->type = dfgWidthType(mergedType);
        leafTypes.push_back(mergedType);
        leaves.push_back(mux);
    }
    return ExprValue{
        .type = trueValue.type,
        .scalar = nullptr,
        .leaves = std::move(leaves),
        .leaf_paths = trueValue.leaf_paths,
        .leaf_types = std::move(leafTypes),
    };
}

ExprValue buildConditionalExprValueForTarget(
    const ConditionalExpressionSyntax& cond,
    const Type& targetType,
    ResolutionContext& ctx,
    const std::optional<SourceLoc>& loc,
    bool allowAggregateScalarBroadcast) {
    if (!targetType.isStruct() || !targetType.unpacked_dims.empty()) {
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

    if (!sameAggregateStructTypedefShape(trueValue.type, falseValue.type)) {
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
        mux->type = dfgWidthType(mergedType);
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
    const int sourceWidth = value.type.width;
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
        pad->type = Type::makeInteger(width - sourceWidth, false);
        if (loc) pad->loc = *loc;
        node = ctx.graph.concat(std::vector<DFGNode*>{pad, value.scalar});
    }
    node->type = dfgWidthType(width);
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
                                     .resized(from.width, fromSigned)
                                     .resized(to.width, fromSigned);
    const std::string name = node->name;
    node->rewriteToConst(value);
    node->name = name;
    node->type = dfgWidthType(to);
}

static ExprValue retagConstOrReturnValue(ExprValue value,
                                         const Type& targetType,
                                         ResolutionContext& ctx,
                                         const std::optional<SourceLoc>& loc) {
    if (!value.scalar) {
        throw CompilerError("Named-type cast requires a scalar expression", loc);
    }
    if (value.scalar->kind() == DFGOp::CONST && value.type.width >= targetType.width) {
        // A constant at least as wide as the target is retyped in place; the payload is
        // truncated to the target width so no stale high bits remain.
        retypeConst(value.scalar, value.type, targetType);
    } else {
        value = convertScalarWidth(std::move(value), targetType.width, targetType.isSigned(),
                                   ctx, loc);
    }
    value.type = targetType;
    return value;
}

void rejectFrontendEnum(const ExprValue& value,
                               const char* opName,
                               const std::optional<SourceLoc>& loc) {
    if (value.type.isEnum()) {
        throw CompilerError(std::format(
            "Type error: enum type '{}' cannot be used with operator {}",
            value.type.enumInfo().type_name, opName), loc);
    }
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
        if (value.type.kind == wanted.kind && value.type.width == width &&
            value.type.isSigned() == chainSigned) {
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
        fresh->type = dfgWidthType(width);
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
        ExprValue value;                       // literal and folded leaves: type only, no node
        std::optional<BitVectorValue> literal; // literal leaves: the parsed value
        // A constant `/ % **` (the DFG has no such ops): value.type is its self type; its value
        // is evaluated at the chain's (width, sign) when emitted (evaluateConstantAt).
        bool folded = false;
    };
    std::unordered_map<const ExpressionSyntax*, Leaf> leaves;
    std::unordered_map<const ExpressionSyntax*, DFGNode*> conditions;
    std::unordered_map<const ExpressionSyntax*, DFGNode*> shiftCounts;  // self-determined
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

    int maxWidth() const { return self ? self->width : 0; }
    bool allSigned() const { return !self || self->isSigned(); }

    // `leafSelf`: the leaf's flat self type (a fill literal: 1 unsigned bit, §5.7.1).
    void addLeaf(const ExpressionSyntax* expr, Leaf leaf, const Type& leafSelf) {
        self = self ? ieee::selfArithmetic("context-determined operand", *self, leafSelf,
                                           resolveSourceLoc(*expr, ctx.sm))
                    : leafSelf;
        leaves.emplace(expr, std::move(leaf));
    }
};

const char* chainOpName(SyntaxKind kind) {
    switch (kind) {
        case SyntaxKind::AddExpression: return "ADD";
        case SyntaxKind::SubtractExpression: return "SUB";
        case SyntaxKind::MultiplyExpression: return "MUL";
        case SyntaxKind::UnaryMinusExpression: return "UNARY_NEGATE";
        case SyntaxKind::UnaryBitwiseNotExpression: return "BITWISE_NOT";
        case SyntaxKind::LogicalShiftLeftExpression:
        case SyntaxKind::ArithmeticShiftLeftExpression: return "SHL";
        case SyntaxKind::LogicalShiftRightExpression: return "SHR";
        case SyntaxKind::ArithmeticShiftRightExpression: return "ASR";
        case SyntaxKind::BinaryAndExpression: return "BITWISE_AND";
        case SyntaxKind::BinaryOrExpression: return "BITWISE_OR";
        case SyntaxKind::BinaryXorExpression: return "BITWISE_XOR";
        case SyntaxKind::BinaryXnorExpression: return "BITWISE_XNOR";
        default: return nullptr;
    }
}

// `parentOp`: the operator a leaf is the direct operand of (enum operands are rejected, as in
// the self-determined builders); a conditional arm inherits its parent's; null for a transparent unary plus.
void collectContextChain(const ExpressionSyntax* expr, ContextChain& chain, const char* parentOp) {
    expr = stripParens(expr);
    auto& ctx = chain.ctx;
    if (isContextChainKind(expr->kind)) {
        switch (*ieee::operatorForm(expr->kind)) {
            case ieee::OperatorForm::Arithmetic: {
                const auto& binary = expr->as<BinaryExpressionSyntax>();
                const char* op = chainOpName(expr->kind);
                collectContextChain(binary.left, chain, op);
                collectContextChain(binary.right, chain, op);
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
                collectContextChain(binary.left, chain, chainOpName(expr->kind));
                chain.shiftCounts[expr] = buildExprDFG(binary.right, ctx);
                return;
            }
            case ieee::OperatorForm::Unary:
                // Unary plus has no op name: it is transparent (null parentOp).
                collectContextChain(expr->as<PrefixUnaryExpressionSyntax>().operand, chain,
                                    chainOpName(expr->kind));
                return;
            case ieee::OperatorForm::Conditional: {
                const auto& cond = expr->as<ConditionalExpressionSyntax>();
                const auto loc = resolveSourceLoc(cond, ctx.sm);
                chain.conditions[expr] = buildConditionalPredicate(cond, ctx, loc);
                collectContextChain(cond.left, chain, parentOp);
                collectContextChain(cond.right, chain, parentOp);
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
            ExprValue value;
            value.type = lit.type();
            const Type leafSelf = Type::makeInteger(value.type.width, value.type.isSigned());
            chain.addLeaf(expr, ContextChain::Leaf{std::move(value), lit.toBitVectorValue()},
                          leafSelf);
            return;
        }
        case SyntaxKind::UnbasedUnsizedLiteralExpression: {
            // '0 / '1 fill the context width; like the self-determined build, a 32-bit unsigned.
            const auto text = expr->as<LiteralExpressionSyntax>().literal.rawText();
            const char ch = text.empty() ? '0' : text[1];
            ExprValue value;
            value.type = Type::makeInteger(32, false);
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
            // Constant only: a leaf typed by its self type, valued at the chain's context.
            Type self;
            try {
                self = constantSelfType(expr, ctx.params, &ctx.pkgRegistry, ctx.constScope().withoutFunctionCalls(),
                                        &ctx.sm);
            } catch (const NotConstant&) {
                const char* op = expr->kind == SyntaxKind::DivideExpression ? "DIV"
                                 : expr->kind == SyntaxKind::ModExpression  ? "MOD"
                                                                            : "POWER";
                throw CompilerError(std::format("{} operation requires constant operands", op),
                                    resolveSourceLoc(*expr, ctx.sm));
            }
            ExprValue value;
            value.type = self;
            chain.addLeaf(expr, ContextChain::Leaf{std::move(value), std::nullopt, true}, self);
            return;
        }
        default: {
            ExprValue leaf = buildExprValue(expr, ctx);
            if (chain.keepAggregates && !parentOp &&
                (leaf.type.isUnpackedStruct() || !leaf.type.unpacked_dims.empty())) {
                chain.aggregates.emplace(expr, std::move(leaf));
                return;
            }
            leaf = scalarizeExprValue(std::move(leaf), resolveSourceLoc(*expr, ctx.sm), ctx);
            if (parentOp) rejectFrontendEnum(leaf, parentOp, resolveSourceLoc(*expr, ctx.sm));
            const Type leafSelf = Type::makeInteger(leaf.type.width, leaf.type.integralSigned());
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
                              ctx.params, &ctx.pkgRegistry, ctx.constScope(), &ctx.sm)
        .resized(chain.width, chain.chainSigned);
}

DFGNode* emitContextChain(const ExpressionSyntax* expr, ContextChain& chain) {
    expr = stripParens(expr);
    auto& ctx = chain.ctx;
    const auto loc = resolveSourceLoc(*expr, ctx.sm);
    const Type opType = Type::makeInteger(chain.width, chain.chainSigned);
    auto finish = [&](DFGNode* node) {
        node->type = dfgWidthType(opType);
        node->loc = loc;
        return node;
    };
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
                if (lit != chain.leaves.end() && rit != chain.leaves.end()) {
                    // Arms of mismatched enum types are an error, as in the self-determined build.
                    (void)mergeFrontendDataTypes(lit->second.value, rit->second.value, loc);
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
                node->type = dfgWidthType(opType);
                node->loc = loc;
                return node;
            }
            if (it->second.literal) {
                const BitVectorValue& own = *it->second.literal;
                const BitVectorValue wanted = it->second.value.fill_literal
                    ? (own.isZero() ? BitVectorValue::zero(chain.width, chain.chainSigned)
                                    : BitVectorValue::ones(chain.width, chain.chainSigned))
                    : own.resized(chain.width, chain.chainSigned);
                auto* node = ctx.graph.constant(wanted);
                node->type = dfgWidthType(opType);
                node->loc = loc;
                return node;
            }
            return convertOperandToContext(it->second.value, chain.width, chain.chainSigned, ctx,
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
    collectContextChain(expr, chain, nullptr);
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
    const Type result = Type::makeInteger(resultWidth, chain.chainSigned);
    if (!root->hasType() || root->type->width != result.width) {
        // A right-shift chain is truncated to the context width (a passthrough leaf is already
        // W wide; node types are width-only, so a sign difference needs no node).
        auto* truncated = ctx.graph.slice(root, result.width - 1, 0);
        truncated->type = dfgWidthType(result);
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
    collectContextChain(root, *r.chain, nullptr);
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
    const auto isScalar = [](const Type& t) { return !t.isStruct() && t.unpacked_dims.empty(); };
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
            return addTyped(t->width, t->integralSigned());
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
    if (shared.width <= 0) {
        throw CompilerError("context-determined expression has no width", rootLoc(0));
    }
    for (auto& r : st.roots) {
        if (!r.chain) continue;
        r.chain->chainSigned = shared.isSigned();
        r.chain->width = r.chain->hasRightShift ? std::max(shared.width, r.chain->maxWidth())
                                                : shared.width;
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
    return leaf && leaf->value.fill_literal;
}

const ExprValue* SharedContext::bareLeaf(size_t i) const {
    const auto* leaf = rootLeaf(state_->roots.at(i));
    if (!leaf || leaf->literal || leaf->value.fill_literal || !leaf->value.scalar) return nullptr;
    return &leaf->value;
}

std::optional<BitVectorValue> SharedContext::constantValue(size_t i) {
    const Type& W = type();
    const auto* leaf = rootLeaf(state_->roots.at(i));
    if (!leaf) return std::nullopt;
    if (leaf->value.fill_literal) {
        const bool zero = leaf->literal->isZero();
        return zero ? BitVectorValue::zero(W.width, W.isSigned())
                    : BitVectorValue::ones(W.width, W.isSigned());
    }
    if (leaf->literal) return leaf->literal->resized(W.width, W.isSigned());
    if (leaf->folded) return foldedLeafValue(stripParens(state_->roots.at(i).expr), *state_->roots.at(i).chain);
    if (leaf->value.scalar && leaf->value.scalar->kind() == DFGOp::CONST) {
        return leaf->value.scalar->constValue().resized(W.width, W.isSigned());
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
        node->type = dfgWidthType(width);
        if (loc) node->loc = *loc;
        return node;
    };
    auto finish = [&](DFGNode* eqOrRel) -> DFGNode* {
        if (!eqOrRel->hasType() || enumInvolved) eqOrRel->type = dfgWidthType(one);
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
            case CompareKind::Lt: return finish(W.isSigned() ? ctx.graph.slt(a, b) : ctx.graph.lt(a, b));
            case CompareKind::Le: return finish(W.isSigned() ? ctx.graph.sle(a, b) : ctx.graph.le(a, b));
            case CompareKind::Gt: return finish(W.isSigned() ? ctx.graph.sgt(a, b) : ctx.graph.gt(a, b));
            default: return finish(W.isSigned() ? ctx.graph.sge(a, b) : ctx.graph.ge(a, b));
        }
    };

    // Leaf (non-constant, narrower than W) against a constant.
    const auto lc = sc.constantValue(li);
    const auto rc = sc.constantValue(ri);
    auto leafAgainstConstant = [&](const ExprValue* leaf, const BitVectorValue& constant,
                                   bool leafIsLeft) -> DFGNode* {
        const int wx = leaf->type.width;
        if (wx >= W.width) return nullptr;
        if (!equality && leaf->type.isEnum()) return nullptr;  // the narrow compare would be unsigned
        const bool fits =
            constant.resized(wx, W.isSigned()).resized(W.width, W.isSigned()).eq(constant);
        if (!fits) {
            if (!equality) return nullptr;
            auto* folded = ctx.graph.constant(kind == CompareKind::Ne ? 1 : 0);
            folded->type = dfgWidthType(one);
            if (loc) folded->loc = *loc;
            return folded;
        }
        DFGNode* narrow = freshConst(constant, wx, W.isSigned());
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
                match->type = Type::makeInteger(1, false);
                match->loc = loc;
            } else {
                match = emitComparison(sc, CompareKind::Eq, li, item.valueOrLow, ctx, loc);
            }
            result = result ? ctx.graph.bitwiseOr(result, match) : match;
            result->type = Type::makeInteger(1, false);
        }
        if (!result) result = ctx.graph.constant(0);
        result->type = Type::makeInteger(1, false);
        result->loc = loc;
        matches.push_back(result);
    }
    return matches;
}

// `a == b` / `a != b` between two unpacked struct values of the same type: every leaf compared,
// the results AND-ed (IEEE 1800-2023 7.2.1: structs are equal when every member is). A non-struct
// operand, or a different struct type, is an error.
static DFGNode* emitAggregateEquality(const ExprValue* lhs, const ExprValue* rhs, bool negate,
                                      ResolutionContext& ctx,
                                      const std::optional<SourceLoc>& loc) {
    requireComparableStructs(lhs ? &lhs->type : nullptr, rhs ? &rhs->type : nullptr, loc);
    if (lhs->leaves.empty() || lhs->leaves.size() != rhs->leaves.size()) {
        throw CompilerError("[BUG] unpacked struct comparison operands have different leaf shapes",
                            loc);
    }
    const Type one = ieee::selfOneBit();
    DFGNode* all = nullptr;
    for (size_t i = 0; i < lhs->leaves.size(); ++i) {
        DFGNode* same = ctx.graph.eq(lhs->leaves[i], rhs->leaves[i]);
        if (!same->hasType()) same->type = dfgWidthType(one);
        if (loc) same->loc = *loc;
        if (!all) {
            all = same;
            continue;
        }
        all = ctx.graph.bitwiseAnd(all, same);
        all->type = dfgWidthType(one);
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
    if (W.width <= 0 || W.isStruct() || !W.unpacked_dims.empty()) {
        throw CompilerError("[BUG] buildScalarInContext needs a scalar integral context type",
                            loc);
    }
    if (!isContextChainRoot(expr)) {
        throw CompilerError("[BUG] buildScalarInContext on an expression that is not a "
                            "context-determined chain", loc);
    }
    return buildChain(expr, W.width, ctx, operandsSigned);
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
    if (targetType && (targetType->isStruct() || !targetType->unpacked_dims.empty())) {
        throw CompilerError(
            "[BUG] scalar coercion used for aggregate assignment target",
            loc);
    }
    int targetWidth = targetType ? targetType->width : 0;
    bool targetSigned = targetType ? targetType->isSigned() : false;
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
        const BitVectorValue own = value.type.width > 0
            ? expr->constValue().resized(value.type.width, false)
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
            expr->type = dfgWidthType(newType);
            value.type = newType;
            return value;
        }
        auto* fresh = ctx.graph.constant(wanted);
        fresh->type = dfgWidthType(newType);
        fresh->loc = expr->loc;
        value.scalar = fresh;
        value.type = newType;
        return value;
    }

    if (!expr->hasType()) {
        throw CompilerError(std::format("[BUG] untyped {} expression reached an assignment",
                                        to_string(expr->kind())), loc);
    }
    if (targetType && value.type.kind == targetType->kind &&
        value.type.width == targetWidth && value.type.isSigned() == targetSigned) {
        value.type = *targetType;
        return value;
    }

    if (value.type.width > targetWidth) {
        auto* highNode = ctx.graph.constant(targetWidth - 1);
        auto* lowNode = ctx.graph.constant(0);
        if (loc) {
            highNode->loc = *loc;
            lowNode->loc = *loc;
        }
        auto* truncated = ctx.graph.slice(expr, highNode, lowNode);
        truncated->type = dfgWidthType(targetWidth);
        if (loc) truncated->loc = *loc;
        expr = truncated;
        value.scalar = expr;
        value.type = Type::makeInteger(targetWidth, targetSigned);
    }

    if (targetType && targetType->isEnum()) {
        if (value.type.width != targetWidth) {
            throw CompilerError(std::format(
                "Type error: cast width mismatch: source is {} bits, target '{}' is {} bits",
                value.type.width, targetType->enumInfo().type_name, targetWidth), loc);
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

    if (targetType && value.type.width > 0 && value.type.width < targetWidth) {
        // A narrower typed scalar is extended by its OWN sign (§10.7), not the target's.
        if (value.type.width != expr->type->width) {
            throw CompilerError(std::format(
                "[BUG] assignment operand type is {} bits but its node is {} bits",
                value.type.width, expr->type->width), loc);
        }
        value = convertScalarWidth(std::move(value), targetWidth, value.type.isSigned(), ctx, loc,
                                   value.type.integralSigned());
        value.type = *targetType;
        return value;
    }

    if (targetType && value.type.width == targetWidth) {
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
    if (!value.type().unpacked_dims.empty()) {
        return exprValueFromConstantParam(std::string(name), value, loc, ctx.graph);
    }
    if (!value.isBits() && !(value.isAggregate() && value.type().isPackedStruct())) {
        throw CompilerError(
            "Aggregate constant field is not scalar: " + std::string(name),
            loc);
    }
    auto* node = constantNodeOfValue(ctx, value);
    node->type = dfgWidthType(value.type());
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
    const int width = static_cast<int>(bitstreamWidth(value.type));
    DFGNode* node = value.scalar;
    if (!node) {
        if (value.leaves.empty()) throw CompilerError("[BUG] struct value has no leaves", loc);
        node = value.leaves.front();
        if (value.leaves.size() > 1) {
            node = ctx.graph.concat(value.leaves);
            node->type = dfgWidthType(width);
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
    ExprValue inner = buildCastOperand(operand, std::nullopt, ctx);
    if (sameAggregateStructTypedefShape(inner.type, castType) && !inner.leaves.empty()) {
        return inner;
    }
    const Type from = inner.type;
    if (from.isStruct() && from.unpacked_dims.empty()) inner = structBits(inner, ctx, loc);
    if (!inner.scalar || !inner.type.unpacked_dims.empty()) {
        throw CompilerError("cast to unpacked struct '" + castType.structInfo().type_name +
                                "' requires an integral or struct value",
                            loc);
    }
    // A fill literal has no width of its own (a 1-bit self type): it never matches.
    requireBitstreamCastSize(from, inner.fill_literal ? 1 : inner.type.width, castType,
                             bitstreamWidth(castType), loc);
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
        if (typeCast && castType.isUnpackedStruct()) {
            return buildUnpackedStructCast(castExpr.right->expression, castType, ctx, loc);
        }
        // A chain operand is evaluated at the cast width (§6.24.1 casts convert as an assignment
        // would; §11.6.1), so `9'(a8 + b8)` keeps the carry and `9'(~a8)` sets bit 8.
        const ExpressionSyntax* operand = castExpr.right->expression;
        const bool inContext = castType.width > 0 && castType.unpacked_dims.empty();
        ExprValue inner;
        if (typeCast && inContext) {
            inner = buildCastOperand(operand, castType.width, ctx);
            if (inner.type.isUnpackedStruct()) {
                // A bit-stream cast (§6.24.3): equal bit counts, no truncation or extension.
                const Type from = inner.type;
                inner = structBits(inner, ctx, loc);
                requireBitstreamCastSize(from, inner.type.width, castType, castType.width, loc);
            } else {
                inner = scalarizeExprValue(std::move(inner), resolveSourceLoc(*operand, ctx.sm), ctx);
            }
        } else if (inContext && isContextChainRoot(operand)) {
            inner = buildScalarInContext(operand, castType, ctx);
        } else {
            inner = buildScalarExprValue(operand, ctx);
        }
        if (inner.fill_literal && inner.scalar && castType.width > 0 &&
            castType.unpacked_dims.empty()) {
            // A fill literal fills the cast width (§6.24.1: a cast converts as an assignment
            // would).
            const int fillWidth = castType.width;
            auto* fill = ctx.graph.constant(inner.scalar->constValue().isZero()
                                                ? BitVectorValue::zero(fillWidth, false)
                                                : BitVectorValue::ones(fillWidth, false));
            fill->type = Type::makeInteger(fillWidth, false);
            fill->loc = loc;
            inner = scalarValue(*fill->type, fill);
        }
        inner.fill_literal = false;
        if (typeCast) {
            // No width-equality rule: the conversion truncates or extends (§6.24.1), for enum
            // and packed struct targets alike; an enum target takes any value (static cast).
            if (castType.isStruct() && castType.unpacked_dims.empty()) {
                if (!inner.scalar) {
                    throw CompilerError("Named-type cast requires a scalar expression", loc);
                }
                // An unsigned constant narrower than the struct is widened by
                // buildAggregateLeavesFromScalar (a wider CONST), so no extension node is built.
                if (!(inner.scalar->kind() == DFGOp::CONST && !inner.type.isSigned() &&
                      inner.type.width < castType.width)) {
                    inner = convertScalarWidth(std::move(inner), castType.width, false, ctx, loc);
                }
                return buildAggregateLeavesFromScalar(inner, castType, ctx, loc);
            }
            return retagConstOrReturnValue(inner, castType, ctx, loc);
        }

        if (!inner.scalar) {
            throw CompilerError("Width cast requires a scalar expression", loc);
        }

        const int sourceWidth = inner.type.width;
        if (inner.scalar->kind() == DFGOp::CONST) {
            retypeConst(inner.scalar, inner.type, castType);
        } else if (sourceWidth > castType.width) {
            auto* highNode = ctx.graph.constant(castType.width - 1);
            auto* lowNode = ctx.graph.constant(0);
            highNode->loc = loc;
            lowNode->loc = loc;
            auto* truncated = ctx.graph.slice(inner.scalar, highNode, lowNode);
            truncated->type = dfgWidthType(castType);
            truncated->loc = loc;
            inner.scalar = truncated;
        } else {
            // Equal width: the node is reused (node types are width-only). A narrower operand is
            // extended by its own sign (§6.24.1).
            if (sourceWidth != castType.width) {
                inner = convertScalarWidth(std::move(inner), castType.width,
                                           inner.type.isSigned(), ctx, loc,
                                           inner.type.integralSigned());
            }
        }
        // §6.24.1: N'(x) keeps the operand's sign. The node above stays unsigned, as it
        // always was (constant_eval.cpp types the width cast unsigned); T2.2 reconciles.
        inner.type = ieee::selfSizeCast(castType.width, inner.type);
        return inner;
    }

    if (expr->kind == SyntaxKind::SignedCastExpression) {
        auto& castExpr = expr->as<SignedCastExpressionSyntax>();
        bool makeSigned = castExpr.signing.valueText() == "signed";
        ExprValue inner = buildScalarExprValue(castExpr.inner->expression, ctx);
        inner.fill_literal = false;
        Type newType = Type::makeInteger(inner.type.width, makeSigned,
                                        inner.type.packed_dims, inner.type.unpacked_dims);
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
                Type newType = Type::makeInteger(inner.type.width, makeSigned,
                                                inner.type.packed_dims, inner.type.unpacked_dims);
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
        if (!targetType.isStruct() || !targetType.unpacked_dims.empty()) {
            throw CompilerError("Only struct literals are supported for explicit typed assignment patterns", loc);
        }
        return buildAssignmentPatternExprValueForTarget(patternExpr, targetType, ctx, loc);
    }

    if (expr->kind == SyntaxKind::IdentifierName) {
        auto& name = expr->as<IdentifierNameSyntax>();
        return exprValueFromIdentifierRaw(
            std::string(name.identifier.valueText()),
            resolveSourceLoc(*expr, ctx.sm), ctx);
    }

    if (expr->kind == SyntaxKind::IdentifierSelectName) {
        auto& name = expr->as<IdentifierSelectNameSyntax>();
        std::string baseName(name.identifier.valueText());
        const auto loc = resolveSourceLoc(*expr, ctx.sm);
        return applyNameSelectors(exprValueFromIdentifierRaw(baseName, loc, ctx), name, ctx, loc);
    }

    if (expr->kind == SyntaxKind::ElementSelectExpression) {
        const auto& selectExpr = expr->as<ElementSelectExpressionSyntax>();
        ExprValue value = buildExprValueRaw(selectExpr.left, ctx);
        if (!selectExpr.select->selector) {
            throw CompilerError("Empty selector not allowed.", resolveSourceLoc(*expr, ctx.sm));
        }
        return applySelector(value, *selectExpr.select->selector, ctx, resolveSourceLoc(*expr, ctx.sm));
    }

    if (expr->kind == SyntaxKind::MemberAccessExpression) {
        const auto& member = expr->as<MemberAccessExpressionSyntax>();
        // Interface member access: `bus.sig` resolves directly to the lowered
        // node "bus.sig" (or qualified parameter "bus.W").
        if (member.left->kind == SyntaxKind::IdentifierName) {
            std::string baseName(
                member.left->as<IdentifierNameSyntax>().identifier.valueText());
            if (isIfaceBaseName(ctx, baseName)) {
                auto loc = resolveSourceLoc(*expr, ctx.sm);
                return exprValueFromIdentifierRaw(
                    resolveIfaceMemberName(
                        ctx, baseName, std::string(member.name.valueText()), loc),
                    loc, ctx);
            }
        }
        if (member.left->kind == SyntaxKind::IdentifierSelectName) {
            const auto& name = member.left->as<IdentifierSelectNameSyntax>();
            std::string baseName(name.identifier.valueText());
            if (isIfaceBaseName(ctx, baseName)) {
                auto loc = resolveSourceLoc(*expr, ctx.sm);
                ExprValue value = exprValueFromIdentifierRaw(
                    resolveIfaceMemberName(
                        ctx, baseName, std::string(member.name.valueText()), loc),
                    loc, ctx);
                for (const auto& elemSelect : name.selectors) {
                    if (!elemSelect->selector) {
                        throw CompilerError("Empty selector not allowed.", loc);
                    }
                    value = applySelector(value, *elemSelect->selector, ctx, loc);
                }
                return value;
            }
        }
        if (member.left->kind == SyntaxKind::ElementSelectExpression) {
            std::vector<const ElementSelectSyntax*> selectors;
            const ExpressionSyntax* baseExpr = member.left;
            while (baseExpr->kind == SyntaxKind::ElementSelectExpression) {
                const auto& selectExpr = baseExpr->as<ElementSelectExpressionSyntax>();
                selectors.push_back(selectExpr.select);
                baseExpr = selectExpr.left;
            }
            if (baseExpr->kind == SyntaxKind::IdentifierName) {
                std::string baseName(baseExpr->as<IdentifierNameSyntax>().identifier.valueText());
                if (isIfaceBaseName(ctx, baseName)) {
                    auto loc = resolveSourceLoc(*expr, ctx.sm);
                    ExprValue value = exprValueFromIdentifierRaw(
                        resolveIfaceMemberName(
                            ctx, baseName, std::string(member.name.valueText()), loc),
                        loc, ctx);
                    for (auto it = selectors.rbegin(); it != selectors.rend(); ++it) {
                        if (!(*it)->selector) {
                            throw CompilerError("Empty selector not allowed.", loc);
                        }
                        value = applySelector(value, *(*it)->selector, ctx, loc);
                    }
                    return value;
                }
            }
        }
        ExprValue base = buildExprValueRaw(member.left, ctx);
        return selectStructField(base, std::string(member.name.valueText()), ctx, resolveSourceLoc(*expr, ctx.sm));
    }

    if (expr->kind == SyntaxKind::ScopedName) {
        const auto& scoped = expr->as<ScopedNameSyntax>();
        bool treatAsFieldAccess = !isPackageScopedName(scoped) ||
                                  scoped.left->kind != SyntaxKind::IdentifierName;
        if (!treatAsFieldAccess && scoped.left->kind == SyntaxKind::IdentifierName) {
            std::string baseName(scoped.left->as<IdentifierNameSyntax>().identifier.valueText());
            treatAsFieldAccess = lookupDeclaredType(baseName, ctx, resolveSourceLoc(*expr, ctx.sm)) != nullptr;
        }
        if (treatAsFieldAccess) {
            // Interface member access ("bus.sig" parses as ScopedName in some
            // contexts): resolve directly to the lowered node "bus.sig".
            if (scoped.left->kind == SyntaxKind::IdentifierName) {
                std::string baseName(scoped.left->as<IdentifierNameSyntax>().identifier.valueText());
                if (isIfaceBaseName(ctx, baseName)) {
                    auto loc = resolveSourceLoc(*expr, ctx.sm);
                    std::string memberName;
                    if (scoped.right->kind == SyntaxKind::IdentifierName) {
                        memberName = std::string(
                            scoped.right->as<IdentifierNameSyntax>().identifier.valueText());
                    } else if (scoped.right->kind == SyntaxKind::IdentifierSelectName) {
                        memberName = std::string(
                            scoped.right->as<IdentifierSelectNameSyntax>().identifier.valueText());
                    } else {
                        throw CompilerError("Unsupported interface member selector", loc);
                    }
                    ExprValue value = exprValueFromIdentifierRaw(
                        resolveIfaceMemberName(ctx, baseName, memberName, loc), loc, ctx);
                    if (scoped.right->kind == SyntaxKind::IdentifierSelectName) {
                        const auto& name = scoped.right->as<IdentifierSelectNameSyntax>();
                        for (const auto& elemSelect : name.selectors) {
                            if (!elemSelect->selector) {
                                throw CompilerError("Empty selector not allowed.", loc);
                            }
                            value = applySelector(value, *elemSelect->selector, ctx, loc);
                        }
                    }
                    return value;
                }
            }
            if (scoped.left->kind == SyntaxKind::IdentifierSelectName) {
                const auto& leftName = scoped.left->as<IdentifierSelectNameSyntax>();
                std::string baseName(leftName.identifier.valueText());
                if (isIfaceBaseName(ctx, baseName)) {
                    auto loc = resolveSourceLoc(*expr, ctx.sm);
                    std::string memberName;
                    if (scoped.right->kind == SyntaxKind::IdentifierName) {
                        memberName = std::string(
                            scoped.right->as<IdentifierNameSyntax>().identifier.valueText());
                    } else if (scoped.right->kind == SyntaxKind::IdentifierSelectName) {
                        memberName = std::string(
                            scoped.right->as<IdentifierSelectNameSyntax>().identifier.valueText());
                    } else {
                        throw CompilerError("Unsupported interface member selector", loc);
                    }
                    ExprValue value = exprValueFromIdentifierRaw(
                        resolveIfaceMemberName(ctx, baseName, memberName, loc), loc, ctx);
                    for (const auto& elemSelect : leftName.selectors) {
                        if (!elemSelect->selector) {
                            throw CompilerError("Empty selector not allowed.", loc);
                        }
                        value = applySelector(value, *elemSelect->selector, ctx, loc);
                    }
                    if (scoped.right->kind == SyntaxKind::IdentifierSelectName) {
                        const auto& name = scoped.right->as<IdentifierSelectNameSyntax>();
                        for (const auto& elemSelect : name.selectors) {
                            if (!elemSelect->selector) {
                                throw CompilerError("Empty selector not allowed.", loc);
                            }
                            value = applySelector(value, *elemSelect->selector, ctx, loc);
                        }
                    }
                    return value;
                }
            }
            if (scoped.left->kind == SyntaxKind::IdentifierName &&
                scoped.right->kind == SyntaxKind::IdentifierName) {
                std::string baseName(scoped.left->as<IdentifierNameSyntax>().identifier.valueText());
                std::string fieldName(scoped.right->as<IdentifierNameSyntax>().identifier.valueText());
                // A constant of this scope (not shadowed by a signal, not a package constant:
                // those resolve through exprValueFromIdentifier below).
                const Symbol* baseSym =
                    ctx.symbols->lookup(ctx.current_scope, baseName, resolveSourceLoc(*expr, ctx.sm));
                const bool scopeConstant = baseSym &&
                    ctx.symbols->scope(baseSym->scope).kind != ScopeKind::Package &&
                    (baseSym->kind == SymKind::Param || baseSym->kind == SymKind::Localparam ||
                     baseSym->kind == SymKind::Genvar || baseSym->kind == SymKind::EnumMember ||
                     baseSym->kind == SymKind::LoopVar);
                auto valueIt = ctx.params.values.find(baseName);
                if (scopeConstant && valueIt != ctx.params.values.end()) {
                    if (valueIt->second.type().kind == TypeKind::Union) {
                        throw CompilerError("member select of a union constant is not supported",
                                            resolveSourceLoc(*expr, ctx.sm));
                    }
                    return constantValueToExprValue(
                        valueIt->second.field(fieldName),
                        ctx,
                        resolveSourceLoc(*expr, ctx.sm),
                        baseName + "." + fieldName);
                }
            }
            ExprValue base = buildExprValueRaw(&scoped.left->as<ExpressionSyntax>(), ctx);
            if (scoped.right->kind == SyntaxKind::IdentifierName) {
                return selectStructField(
                    base,
                    std::string(scoped.right->as<IdentifierNameSyntax>().identifier.valueText()),
                    ctx,
                    resolveSourceLoc(*expr, ctx.sm));
            }
            if (scoped.right->kind == SyntaxKind::IdentifierSelectName) {
                const auto& name = scoped.right->as<IdentifierSelectNameSyntax>();
                ExprValue value = selectStructField(
                    base,
                    std::string(name.identifier.valueText()),
                    ctx,
                    resolveSourceLoc(*expr, ctx.sm));
                for (const auto& elemSelect : name.selectors) {
                    if (!elemSelect->selector) {
                        throw CompilerError("Empty selector not allowed.", resolveSourceLoc(*expr, ctx.sm));
                    }
                    value = applySelector(value, *elemSelect->selector, ctx, resolveSourceLoc(*expr, ctx.sm));
                }
                return value;
            }
        }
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
static ExprValue scalarizeExprValue(ExprValue value, const std::optional<SourceLoc>& loc,
                                    ResolutionContext& ctx) {
    if (value.type.isUnpackedStruct()) {
        throw CompilerError("unpacked struct '" + value.type.structInfo().type_name +
                                "' cannot be used as an integral operand (IEEE 1800-2023 7.2.1)",
                            loc);
    }
    if (!value.type.unpacked_dims.empty()) {
        throw CompilerError("Array-valued expression used where scalar expression is required",
                            loc);
    }
    if (value.type.isPackedStruct() && !value.leaves.empty()) {
        // Packed struct in scalar context: flatten leaves MSB-first into a single integer.
        auto* node = value.leaves.size() == 1
            ? value.leaves[0]
            : ctx.graph.concat(value.leaves);
        node->type = dfgWidthType(value.type.width);
        node->loc = loc;
        return ExprValue{.type = Type::makeInteger(value.type.width, false), .scalar = node,
                         .leaves = {}, .leaf_paths = {}};
    }
    if (value.type.isPackedStruct() && value.scalar) {
        value.type = Type::makeInteger(value.type.width, false);
        return value;
    }
    if (value.type.isStruct()) {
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
    if (!sameAggregateStructTypedefShape(value.type, type)) return std::nullopt;
    return value;
}

static ExprValue buildMemberDefault(const ExpressionSyntax* expr, const Type& type,
                                    const AssignmentPatternExpressionSyntax& patternExpr,
                                    ResolutionContext& ctx, const std::optional<SourceLoc>& loc) {
    if (type.isUnpackedStruct()) {
        if (auto whole = defaultOfStructType(expr, type, ctx, loc)) return *whole;
        return buildStructLiteralExprValue(patternExpr, type, ctx, loc, expr);
    }
    if (type.unpacked_dims.empty() || expressionNeedsAssignmentPatternContext(expr)) {
        return buildValueForTargetType(expr, type, ctx, loc, true);
    }
    ExprValue whole = buildExprValue(expr, ctx);
    if (sameAggregateStructTypedefShape(whole.type, type)) return whole;

    const ExprValue element = buildMemberDefault(expr, type.elementType(), patternExpr, ctx, loc);
    std::vector<DFGNode*> leaves;
    for (int64_t i = 0; i < type.outerDim().size(); ++i) {
        if (element.leaves.empty()) {
            if (!element.scalar) throw CompilerError("Array default element has no value", loc);
            leaves.push_back(element.scalar);
        } else {
            leaves.insert(leaves.end(), element.leaves.begin(), element.leaves.end());
        }
    }
    return ExprValue{.type = type, .scalar = nullptr, .leaves = std::move(leaves),
                     .leaf_paths = {}, .leaf_types = aggregateLeafTypes(type)};
}

// `forcedDefault`: a `default:` expression descending into a nested unpacked struct member;
// every field takes it and the pattern's own items are not read again.
static ExprValue buildStructLiteralExprValue(const AssignmentPatternExpressionSyntax& patternExpr,
                                             const Type& structType,
                                             ResolutionContext& ctx,
                                             const std::optional<SourceLoc>& loc,
                                             const ExpressionSyntax* forcedDefault) {
    if (!structType.isSingleStruct()) {
        throw CompilerError("Struct literal target type is invalid", loc);
    }

    const auto& fields = structType.structInfo().fields;
    std::vector<DFGNode*> leaves;

    auto appendFieldValue = [&](const ExprValue& value, const Type& fieldType) {
        if (fieldType.isStruct() || !fieldType.unpacked_dims.empty()) {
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
                                 const StructField& field) -> ExprValue {
        return buildMemberDefault(defaultExpr, *field.type, patternExpr, ctx, loc);
    };

    if (forcedDefault) {
        for (const auto& field : fields) {
            appendFieldValue(buildDefaultField(forcedDefault, field), *field.type);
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
                pattern.items[i], *fields[i].type, ctx, loc, true);
            appendFieldValue(fieldValue, *fields[i].type);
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
            for (const auto& field : fields) {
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

        for (const auto& field : fields) {
            const ExpressionSyntax* expr = nullptr;
            if (auto it = namedValues.find(field.name); it != namedValues.end()) {
                expr = it->second;
            } else if (defaultExpr) {
                appendFieldValue(buildDefaultField(defaultExpr, field), *field.type);
                continue;
            } else {
                throw CompilerError(
                    std::format("Struct literal for '{}' does not cover field '{}'",
                                structType.structInfo().type_name, field.name),
                    loc);
            }
            ExprValue fieldValue = buildValueForTargetType(expr, *field.type, ctx, loc, true);
            appendFieldValue(fieldValue, *field.type);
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
    if (!targetType.isStruct() || !targetType.unpacked_dims.empty()) {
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
        scalarValue.type.width > 0 && scalarValue.type.width < targetType.width) {
        if (scalarValue.type.isSigned()) {
            throw CompilerError(
                "[BUG] sign extension of a narrower signed constant into a packed struct", loc);
        }
        auto* wider = ctx.graph.constant(sourceScalar->constValue());
        wider->type = Type::makeInteger(targetType.width, false);
        wider->loc = loc;
        sourceScalar = wider;
    } else if (sourceScalar->kind() != DFGOp::CONST &&
               scalarValue.type.width > 0 && scalarValue.type.width < targetType.width) {
        // Non-constant narrower value: zero-extend so field SLICEs are in-bounds.
        if (scalarValue.type.isSigned()) {
            throw CompilerError(
                "Sign extension of a narrower signed value into a packed struct is not supported",
                loc);
        }
        auto* pad = ctx.graph.constant(0);
        pad->type = Type::makeInteger(targetType.width - scalarValue.type.width, false);
        pad->loc = loc;
        auto* wider = ctx.graph.concat(std::vector<DFGNode*>{pad, sourceScalar});
        wider->type = Type::makeInteger(targetType.width, false);
        wider->loc = loc;
        sourceScalar = wider;
    }

    std::vector<AggregateLeafBinding> plan;
    collectAggregateLeafPlan(targetType, "", {}, plan);

    int64_t cursor = 0;
    std::vector<int64_t> lsbOffsets(plan.size());
    for (int64_t i = static_cast<int64_t>(plan.size()) - 1; i >= 0; --i) {
        lsbOffsets[i] = cursor;
        cursor += plan[i].leaf_type.width;
    }

    std::vector<DFGNode*> leaves;
    leaves.reserve(plan.size());
    std::vector<std::shared_ptr<const UnassignedRead>> markers;
    if (scalarValue.unassigned) markers.reserve(plan.size());
    for (size_t i = 0; i < plan.size(); ++i) {
        int64_t lo = lsbOffsets[i];
        int64_t hi = lo + plan[i].leaf_type.width - 1;
        auto* loNode = ctx.graph.constant(lo);
        auto* hiNode = ctx.graph.constant(hi);
        auto* sliceNode = ctx.graph.slice(sourceScalar, hiNode, loNode);
        sliceNode->type = dfgWidthType(plan[i].leaf_type);
        sliceNode->loc = loc;
        leaves.push_back(sliceNode);
        if (scalarValue.unassigned) {
            markers.push_back(sliceUnassigned(scalarValue.unassigned, lo, plan[i].leaf_type.width));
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
    if (targetType.isUnion() && expr->kind == SyntaxKind::AssignmentPatternExpression) {
        throw CompilerError("assignment patterns for unions are not supported; assign a member", loc);
    }
    if (targetType.isStruct() || !targetType.unpacked_dims.empty()) {
        if (expr->kind == SyntaxKind::AssignmentPatternExpression) {
            return buildAssignmentPatternExprValueForTarget(
                expr->as<AssignmentPatternExpressionSyntax>(), targetType, ctx, loc);
        }
        if (targetType.isStruct() && expr->kind == SyntaxKind::ConditionalExpression &&
            !(targetType.isPackedStruct() && targetType.unpacked_dims.empty() &&
              conditionalHasChainArm(expr->as<ConditionalExpressionSyntax>()))) {
            return buildConditionalExprValueForTarget(
                expr->as<ConditionalExpressionSyntax>(),
                targetType,
                ctx,
                loc,
                allowAggregateScalarBroadcast);
        }
        if (targetType.isPackedStruct() && targetType.unpacked_dims.empty() &&
            isContextChainRoot(expr)) {
            // An arithmetic / bitwise chain is an integral value: evaluated at the struct's
            // width as an unsigned vector (§11.6.1), as the cast path does.
            ExprValue inContext = buildScalarInContext(
                expr, Type::makeInteger(targetType.width, false), ctx);
            ExprValue coerced = coerceAssignmentExprToWidth(
                ctx, std::move(inContext), Type::makeInteger(targetType.width, false), loc);
            return buildAggregateLeavesFromScalar(coerced, targetType, ctx, loc);
        }
        ExprValue value = buildExprValue(expr, ctx);
        if (!sameAggregateStructTypedefShape(value.type, targetType)) {
            bool rhsStructAggregate = typeContainsStructValue(value.type);
            if (rhsStructAggregate) {
                throw CompilerError("whole-struct assignment requires matching typedef names", loc);
            }
            if (targetType.isPackedStruct() && targetType.unpacked_dims.empty() &&
                (allowAggregateScalarBroadcast || !targetType.packed_dims.empty()) &&
                value.scalar && value.leaves.empty() && !value.type.isAggregate()) {
                // Packed aggregate (packed struct or packed array of structs):
                // an integral value is the whole member value, coerced to its
                // width, never broadcast per leaf. The flag marks an assignment
                // pattern item context; a plain scalar assigned to a packed
                // struct (e.g. a port connection) is still rejected below.
                ExprValue coerced = coerceAssignmentExprToWidth(
                    ctx, std::move(value), Type::makeInteger(targetType.width, false), loc);
                return buildAggregateLeavesFromScalar(coerced, targetType, ctx, loc);
            }
            if (targetType.isUnpackedStruct()) {
                // No bit pattern: only a `default:` item descends (buildStructLiteralExprValue).
                throw CompilerError(
                    "an integral value cannot initialize unpacked struct '" +
                        targetType.structInfo().type_name + "' (IEEE 1800-2023 7.2.1)",
                    loc);
            }
            if (allowAggregateScalarBroadcast && targetType.isStruct() && targetType.unpacked_dims.empty()) {
                return buildBroadcastValueFromScalar(value, targetType, ctx, loc);
            }
            throw CompilerError("struct/vector assignment is not supported", loc);
        }
        if (targetType.isStruct() && value.scalar && value.leaves.empty()) {
            return buildAggregateLeavesFromScalar(value, targetType, ctx, loc);
        }
        return value;
    }

    if (!targetType.packed_dims.empty() && !targetType.isStruct() &&
        targetType.unpacked_dims.empty() &&
        expr->kind == SyntaxKind::AssignmentPatternExpression) {
        return buildAssignmentPatternExprValueForTarget(
            expr->as<AssignmentPatternExpressionSyntax>(), targetType, ctx, loc);
    }

    // The chain is evaluated at the target width (§11.6.1); an enum target takes the self-
    // determined path (its assignment rules are checked by coerce).
    if (targetType.width > 0 && !targetType.isEnum() && isContextChainRoot(expr)) {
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

    const auto& outerDim = targetType.packed_dims.front();
    int numElements = outerDim.size();

    Type elemType = targetType;
    elemType.packed_dims.erase(elemType.packed_dims.begin());
    elemType.width = targetType.width / numElements;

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
    result->type = dfgWidthType(targetType);

    return ExprValue{.type = targetType, .scalar = result, .leaves = {}, .leaf_paths = {}};
}

ExprValue buildAssignmentPatternExprValueForTarget(
    const AssignmentPatternExpressionSyntax& patternExpr,
    const Type& targetType,
    ResolutionContext& ctx,
    const std::optional<SourceLoc>& loc) {
    if (patternExpr.type) {
        Type explicitType = resolveType(*patternExpr.type, ctx.params, ctx.constScope(),
                                        &ctx.pkgRegistry, &ctx.sm);
        if (!sameAggregateStructTypedefShape(explicitType, targetType)) {
            throw CompilerError("whole-struct assignment requires matching typedef names", loc);
        }
    }

    if (targetType.isSingleStruct()) {
        return buildStructLiteralExprValue(patternExpr, targetType, ctx, loc);
    }

    if (!targetType.isStruct() && targetType.unpacked_dims.empty() && !targetType.packed_dims.empty()) {
        return buildPackedArrayPatternExprValue(patternExpr, targetType, ctx, loc);
    }

    if (targetType.hasElementLeaves()) {
        // Unpacked array or packed array of structs: one pattern item per
        // outer element (ordered, first item = first/MSB element), or a single
        // '{default: <expr>} replicated across the dimension. Each element is
        // built recursively so struct and nested-array elements work.
        const Dimension dim = targetType.outerDim();
        const Type elementType = targetType.elementType();
        const size_t count = static_cast<size_t>(std::abs(dim.right - dim.left)) + 1;

        // An item targeting a packed element (packed struct) is that element's
        // whole value; buildValueForTargetType applies that rule.
        auto buildElement = [&](const ExpressionSyntax* item) -> ExprValue {
            return buildValueForTargetType(item, elementType, ctx, loc,
                                           elementType.isPackedStruct());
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
            if (pattern.items.size() != 1 ||
                pattern.items[0]->key->kind != SyntaxKind::DefaultPatternKeyExpression) {
                throw CompilerError(
                    "Only a single default key is supported in unpacked-array "
                    "assignment patterns with struct elements",
                    loc);
            }
            // '{default: <expr>} descends only into unpacked aggregates; a
            // packed element (integral, packed struct, packed array of
            // structs) takes the default expression as its whole value.
            const bool descend = !elementType.unpacked_dims.empty() ||
                (elementType.isStruct() && !elementType.isPackedStruct());
            // An item that is itself a pattern is already the pattern for the
            // next level; a non-pattern default is re-applied one level down.
            const ExpressionSyntax* defaultItem = pattern.items[0]->expr;
            const bool itemIsPattern = defaultItem->kind == SyntaxKind::AssignmentPatternExpression;
            std::optional<ExprValue> whole;
            if (elementType.isUnpackedStruct()) {
                whole = defaultOfStructType(defaultItem, elementType, ctx, loc);
            }
            ExprValue element = whole ? *whole
                : (descend && !itemIsPattern)
                ? buildValueForTargetType(&patternExpr, elementType, ctx, loc, false)
                : buildElement(defaultItem);
            elements.assign(count, element);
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
        return ExprValue{
            .type = targetType,
            .scalar = nullptr,
            .leaves = std::move(leaves),
            .leaf_paths = {},
            .leaf_types = std::move(leafTypes),
        };
    }

    throw CompilerError("Assignment patterns are only supported for whole unpacked arrays or struct literals", loc);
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
            node->type = dfgWidthType(lit.type());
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

        case SyntaxKind::ScopedName: {
            // Struct-like scoped access on declared objects (e.g. s.a)
            auto& scoped = expr->as<ScopedNameSyntax>();
            bool treatAsFieldAccess = !isPackageScopedName(scoped) ||
                                      scoped.left->kind != SyntaxKind::IdentifierName;
            if (!treatAsFieldAccess && scoped.left->kind == SyntaxKind::IdentifierName) {
                std::string baseName = std::string(
                    scoped.left->as<IdentifierNameSyntax>().identifier.valueText());
                treatAsFieldAccess =
                    lookupDeclaredType(baseName, ctx, resolveSourceLoc(*expr, ctx.sm)) != nullptr;
            }
            if (treatAsFieldAccess) {
                return buildScalarExprValue(expr, ctx);
            }
            // Package-qualified reference: pkg::MEMBER
            std::string pkgName  = std::string(scoped.left->as<IdentifierNameSyntax>().identifier.valueText());
            const auto loc = resolveSourceLoc(*expr, ctx.sm);
            const IdentifierSelectNameSyntax* selected = nullptr;
            std::string itemName;
            if (scoped.right->kind == SyntaxKind::IdentifierSelectName) {
                selected = &scoped.right->as<IdentifierSelectNameSyntax>();
                itemName = selected->identifier.valueText();
            } else if (scoped.right->kind == SyntaxKind::IdentifierName) {
                itemName = scoped.right->as<IdentifierNameSyntax>().identifier.valueText();
            } else {
                throw CompilerError("Unsupported package member name", loc);
            }
            auto pkgIt = ctx.pkgRegistry.find(pkgName);
            if (pkgIt == ctx.pkgRegistry.end())
                throw CompilerError("Unknown package: " + pkgName, resolveSourceLoc(*expr, ctx.sm));
            auto mit = pkgIt->second.enumMembers.find(itemName);
            auto cit = pkgIt->second.constants.find(itemName);
            if (mit == pkgIt->second.enumMembers.end() && cit == pkgIt->second.constants.end())
                throw CompilerError("Unknown package member: " + pkgName + "::" + itemName, resolveSourceLoc(*expr, ctx.sm));
            if (selected) {
                const ConstantValue& constant =
                    mit == pkgIt->second.enumMembers.end() ? cit->second : mit->second;
                return applyNameSelectors(exprValueFromConstantParam(itemName, constant, loc, ctx.graph),
                                          *selected, ctx, loc);
            }
            if (mit == pkgIt->second.enumMembers.end()) {
                if (!cit->second.isBits() &&
                    !(cit->second.isAggregate() && cit->second.type().isPackedStruct())) {
                    if (cit->second.type().isStruct() || !cit->second.type().unpacked_dims.empty()) {
                        // An unpacked struct / array constant: one CONST per leaf.
                        return exprValueFromConstantParam(itemName, cit->second,
                                                          resolveSourceLoc(*expr, ctx.sm), ctx.graph);
                    }
                    throw CompilerError("Package constant " + pkgName + "::" + itemName +
                                            " is not a bit-vector constant",
                                        resolveSourceLoc(*expr, ctx.sm));
                }
                auto* n = constantNodeOfValue(ctx, cit->second);
                n->type = dfgWidthType(cit->second.type());
                n->loc  = resolveSourceLoc(*expr, ctx.sm);
                return scalarValue(cit->second.type(), n);
            }
            auto* n = ctx.graph.constant(mit->second.toBitVectorValue());
            n->type = dfgWidthType(mit->second.type());
            n->loc  = resolveSourceLoc(*expr, ctx.sm);
            return scalarValue(mit->second.type(), n);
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
                totalWidth += part.type.width;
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
                operandWidth += part.type.width;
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
            // Constant only: a folded chain leaf at its self type (a non-constant operand is a
            // located error).
            return buildSelfDeterminedChain(expr, ctx);

        case SyntaxKind::ModExpression:
            // Constant only: a folded chain leaf at its self type (a non-constant operand is a
            // located error).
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
                if (sysName == "$bits") {
                    const auto* argument = singleOrderedSystemFunctionArg(invocation, "$bits");
                    int64_t width = 0;
                    if (auto staticWidth = staticBitsWidth(
                            argument, ctx.params, &ctx.pkgRegistry, ctx.constScope(), &ctx.sm)) {
                        width = *staticWidth;
                    } else {
                        // Only the argument's type is used; it is never evaluated, so reading
                        // not-yet-assigned bits of it is legal.
                        const bool saved = ctx.in_unevaluated_operand;
                        ctx.in_unevaluated_operand = true;
                        try {
                            width = bitstreamWidth(buildExprValue(argument, ctx).type);
                        } catch (...) {
                            ctx.in_unevaluated_operand = saved;
                            throw;
                        }
                        ctx.in_unevaluated_operand = saved;
                    }
                    auto* node = ctx.graph.constant(width);
                    node->type = dfgWidthType(32);
                    node->loc = resolveSourceLoc(*expr, ctx.sm);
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
            // Enum and struct returns are used as plain integers by operators.
            const Type callType = (declaredReturn->isEnum() || declaredReturn->isStruct())
                ? ieee::selfFlattened(*declaredReturn, callLoc) : *declaredReturn;
            return sharedScalarValue(callType, result);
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
        if (copy.scalar->hasType()) fresh->type = copy.scalar->type;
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
    if (targetType.isSingleStruct()) {
        std::vector<DFGNode*> leaves;
        const auto& fields = targetType.structInfo().fields;
        for (const auto& field : fields) {
            // A packed member (packed struct / packed array of structs) takes
            // the scalar as its whole value; only unpacked structs are descended.
            ExprValue fieldValue;
            if (field.type->isPackedStruct() && field.type->unpacked_dims.empty() &&
                scalarValue.scalar && scalarValue.leaves.empty()) {
                ExprValue scalarCopy = freshScalarCopy(scalarValue, ctx);
                ExprValue coerced = coerceAssignmentExprToWidth(
                    ctx, std::move(scalarCopy), Type::makeInteger(field.type->width, false), loc);
                fieldValue = buildAggregateLeavesFromScalar(coerced, *field.type, ctx, loc);
            } else {
                fieldValue = buildBroadcastValueFromScalar(scalarValue, *field.type, ctx, loc);
            }
            if (field.type->isStruct() || !field.type->unpacked_dims.empty()) {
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
