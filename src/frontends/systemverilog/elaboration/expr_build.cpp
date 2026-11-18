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

// A scalar ExprValue for a node reused from elsewhere (an operand, a call result): the node
// keeps whatever type it already has.
static ExprValue sharedScalarValue(const Type& type, DFGNode* node) {
    return ExprValue{.type = type, .scalar = node, .leaves = {}, .leaf_paths = {}};
}

// A scalar ExprValue carrying its IEEE self-determined type. A node freshly built by the
// expression and still untyped takes that type here; a typed node (or a CONST, which carries
// its own sign handling) is never retyped.
static ExprValue scalarValue(const Type& type, DFGNode* node) {
    if (node && !node->hasType() && node->kind() != DFGOp::CONST && type.width > 0 &&
        type.unpacked_dims.empty() && !type.isStruct()) {
        node->type = type;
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
static ExprValue selectStaticElement(const ExprValue& value, int64_t idx);
static DFGNode* zeroScalarForType(DFG& graph, const Type& type);
static ExprValue selectDynamicElement(const ExprValue& value,
                                       DFGNode* selectorExprNode,
                                       ResolutionContext& ctx,
                                       const std::optional<SourceLoc>& loc);
static ExprValue selectDynamicPackedElement(const ExprValue& value,
                                              const SelectStep& step,
                                              const ExprValue& selector,
                                              ResolutionContext& ctx,
                                              const std::optional<SourceLoc>& loc);
static ExprValue selectStructField(const ExprValue& value,
                                   const std::string& fieldName,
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
static ExprValue retagConstOrReturnValue(ExprValue value,
                                         const Type& targetType,
                                         ResolutionContext& ctx,
                                         const std::optional<SourceLoc>& loc);
static void rejectFrontendEnum(const ExprValue& value,
                               const char* opName,
                               const std::optional<SourceLoc>& loc);
static ExprValue constantValueToExprValue(const ConstantValue& value,
                                          ResolutionContext& ctx,
                                          const SourceLoc& loc,
                                          std::string_view name);
static ExprValue buildStructLiteralExprValue(const AssignmentPatternExpressionSyntax& patternExpr,
                                             const Type& structType,
                                             ResolutionContext& ctx,
                                             const std::optional<SourceLoc>& loc);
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
                               const ResolutionContext& ctx) {
    if (!ctx.symbols) throw CompilerError("lookupDeclaredType: no symbol table in this context");
    const Type* type = ctx.symbols->lookupType(ctx.current_scope, baseName);
    if (type) return type;
    // A symbol the elaborator leaves untyped (function formal): no declared type to report.
    if (const Symbol* sym = ctx.symbols->lookup(ctx.current_scope, baseName); sym && !sym->typed) {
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
                                         const ResolutionContext& ctx) {
    return lookupDeclaredType(baseName + indexSuffix, ctx);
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
// In a combinational context an earlier write of the same block (combDrivers, keyed by the
// name as written) wins over the storage node.
static std::vector<DFGNode*> readAggregateLeaves(ResolutionContext& ctx, const Symbol& sym,
                                                 const std::string& baseName, const Type& type,
                                                 const std::vector<AggregateLeafBinding>& plan,
                                                 const std::optional<SourceLoc>& loc) {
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
        if (!ctx.is_sequential) {
            if (auto it = ctx.combDrivers.find(plan[i].name); it != ctx.combDrivers.end()) {
                leaves.push_back(it->second);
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
                "Aggregate constant leaf count mismatch for parameter '" + baseName + "'");
        }
        std::vector<DFGNode*> leaves;
        leaves.reserve(plan.size());
        std::vector<AggregatePath> leafPaths;
        leafPaths.reserve(plan.size());
        for (size_t i = 0; i < plan.size(); ++i) {
            auto* n = graph.constant(fieldLeafValues[i]->toBitVectorValue());
            n->type = plan[i].leaf_type;
            if (loc) n->loc = *loc;
            leaves.push_back(n);
            leafPaths.push_back(plan[i].path);
        }
        return ExprValue{
            .type = type,
            .scalar = nullptr,
            .leaves = leaves,
            .leaf_paths = leafPaths,
        };
    }
    auto* n = graph.constant(cv.toBitVectorValue());
    n->type = type;
    if (loc) n->loc = *loc;
    return ExprValue{.type = *n->type, .scalar = n, .leaves = {}, .leaf_paths = {}};
}

// The one identifier resolver: name -> Symbol through the scope chain (innermost declaration
// wins, IEEE 1800-2023 23.9), then the value follows from Symbol.kind:
//   Param / Localparam / Genvar / EnumMember / LoopVar  constant from the scope's ParameterContext
//   Net / Var / Port / Flop / SubroutineLocal  current value (a Flop reads its .q leaf)
ExprValue exprValueFromIdentifier(const std::string& baseName,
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
                    return exprValueFromConstantParam(
                        sym->name, ConstantValue::bits(m->second.second, m->second.first), loc,
                        ctx.graph);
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
    }

    const Type* declaredType = sym->typed ? &sym->type : nullptr;
    if (declaredType && (declaredType->isStruct() || !declaredType->unpacked_dims.empty())) {
        std::vector<AggregateLeafBinding> plan;
        collectAggregateLeafPlan(*declaredType, baseName, {}, plan);
        std::vector<AggregatePath> paths;
        paths.reserve(plan.size());
        for (const auto& leaf : plan) paths.push_back(leaf.path);
        return ExprValue{
            .type = *declaredType,
            .scalar = nullptr,
            .leaves = readAggregateLeaves(ctx, *sym, baseName, *declaredType, plan, loc),
            .leaf_paths = std::move(paths),
        };
    }

    // A function/task local, formal or return variable only has a value once assigned.
    if (sym->kind == SymKind::SubroutineLocal) {
        auto it = ctx.combDrivers.find(baseName);
        if (it == ctx.combDrivers.end()) {
            throw CompilerError("Function local '" + baseName + "' is read before it is assigned", loc);
        }
        if (!declaredType) {
            throw CompilerError("Function local '" + baseName + "' has no declared type", loc);
        }
        return ExprValue{.type = *declaredType, .scalar = it->second, .leaves = {}, .leaf_paths = {}};
    }

    // An earlier write of the same combinational block wins over the storage node.
    if (!ctx.is_sequential && sym->kind != SymKind::Flop) {
        if (auto it = ctx.combDrivers.find(baseName); it != ctx.combDrivers.end()) {
            if (!declaredType) {
                throw CompilerError("Symbol '" + baseName + "' has no declared type", loc);
            }
            return ExprValue{.type = *declaredType, .scalar = it->second, .leaves = {}, .leaf_paths = {}};
        }
    }
    DFGNode* node = scalarStorageNode(ctx, *sym, baseName, loc);
    return ExprValue{.type = declaredType ? *declaredType : *node->type, .scalar = node,
                     .leaves = {}, .leaf_paths = {}};
}

static ExprValue selectStaticElement(const ExprValue& value, int64_t idx) {
    if (!value.type.hasElementLeaves()) {
        throw CompilerError("Static element index on non-array expression");
    }
    const Dimension dim = value.type.outerDim();
    size_t pos = linearUnpackedIndex({dim}, {idx});
    Type childType = value.type.elementType();
    size_t groupSize = aggregateValueLeafCount(childType);
    size_t start = pos * groupSize;
    if (start + groupSize > value.leaves.size()) {
        throw CompilerError("Static unpacked index leaf range out of bounds");
    }
    if (childType.unpacked_dims.empty() && !childType.isStruct()) {
        return ExprValue{.type = childType, .scalar = value.leaves[start], .leaves = {}, .leaf_paths = {}};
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
    };
}

static DFGNode* zeroScalarForType(DFG& graph, const Type& type) {
    auto* zero = graph.constant(0);
    zero->type = type;
    return zero;
}

static ExprValue selectDynamicElement(const ExprValue& value,
                                       DFGNode* selectorExprNode,
                                       ResolutionContext& ctx,
                                       const std::optional<SourceLoc>& loc) {
    if (!value.type.hasElementLeaves()) {
        throw CompilerError("Dynamic element index on non-array expression", loc);
    }

    const Dimension dim = value.type.outerDim();
    int64_t lo = std::min<int64_t>(dim.left, dim.right);
    int64_t hi = std::max<int64_t>(dim.left, dim.right);
    int64_t N = hi - lo + 1;
    Type childType = value.type.elementType();
    size_t groupSize = aggregateValueLeafCount(childType);

    DFGNode* adjustedSel = selectorExprNode;
    if (lo != 0) {
        adjustedSel = ctx.graph.sub(selectorExprNode, ctx.graph.constant(lo));
        if (loc) adjustedSel->loc = *loc;
    }

    int S = 0;
    while ((1LL << S) < N) ++S;
    int64_t totalCodes = 1LL << S;
    DFGNode* truncSel = ctx.graph.slice(
        adjustedSel, ctx.graph.constant(S - 1), ctx.graph.constant(0));
    if (loc) truncSel->loc = *loc;

    std::vector<AggregateLeafBinding> childPlan;
    collectAggregateLeafPlan(childType, "", {}, childPlan);

    std::vector<DFGNode*> resultLeaves;
    resultLeaves.reserve(groupSize);
    for (size_t leafOffset = 0; leafOffset < groupSize; ++leafOffset) {
        std::vector<int64_t> armValues;
        std::vector<DFGNode*> armData;
        armValues.reserve(static_cast<size_t>(totalCodes));
        armData.reserve(static_cast<size_t>(totalCodes));
        Type scalarType = childPlan.at(leafOffset).leaf_type;
        DFGNode* zeroNode = zeroScalarForType(ctx.graph, scalarType);
        for (int64_t v = 0; v < totalCodes; ++v) {
            armValues.push_back(v);
            if (v < N) {
                int64_t idx = lo + v;
                size_t pos = linearUnpackedIndex({dim}, {idx});
                armData.push_back(value.leaves[pos * groupSize + leafOffset]);
            } else {
                armData.push_back(zeroNode);
            }
        }
        auto* mux = ctx.graph.denseMux(truncSel, armValues, armData);
        mux->type = scalarType;
        if (loc) mux->loc = *loc;
        resultLeaves.push_back(mux);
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
    return ExprValue{.type = childType, .scalar = nullptr, .leaves = std::move(resultLeaves), .leaf_paths = std::move(childPaths)};
}

// Dynamic packed element/bit select. Arms exist only for the valid indices
// indexLo..indexHi (count depends on the element count, never on the selector width);
// any other selector value yields X. A selector of selbits = min(ceil(log2 N), width)
// low bits picks among 2^selbits arms; when the selector has more bits than that, an
// explicit in-range compare (same type/signedness as the selector) guards the mux.
static ExprValue selectDynamicPackedElement(const ExprValue& value,
                                              const SelectStep& step,
                                              const ExprValue& selector,
                                              ResolutionContext& ctx,
                                              const std::optional<SourceLoc>& loc) {
    if (!value.scalar) {
        throw CompilerError("Dynamic packed index on non-packed scalar expression", loc);
    }

    // The selector is self-determined (IEEE 1800-2023 §11.6.1): its width and sign are the
    // IEEE type of the index expression.
    DFGNode* selectorExprNode = selector.scalar;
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
    const bool selSigned = selType.isSigned();

    const Type& narrowed = step.after;

    // Representable index range of the selector.
    const __int128 reprMin = selSigned ? -(static_cast<__int128>(1) << (selectorWidth - 1)) : 0;
    const __int128 reprMax = selSigned ? (static_cast<__int128>(1) << (selectorWidth - 1)) - 1
                                       : (static_cast<__int128>(1) << selectorWidth) - 1;

    int codeBits = 0;
    while ((int64_t{1} << codeBits) < step.elems) ++codeBits;
    if (codeBits < 1) codeBits = 1;
    const bool guarded = codeBits < selectorWidth;
    if (!guarded) codeBits = selectorWidth;

    auto* xNode = ctx.graph.x(narrowed);
    if (loc) xNode->loc = *loc;

    const int64_t totalCodes = int64_t{1} << codeBits;
    std::vector<DFGNode*> armData(static_cast<size_t>(totalCodes), xNode);
    int64_t reachLo = step.indexHi + 1;
    int64_t reachHi = step.indexLo - 1;
    for (int64_t idx = step.indexLo; idx <= step.indexHi; ++idx) {
        if (idx < reprMin || idx > reprMax) continue;
        if (reachLo > idx) reachLo = idx;
        if (reachHi < idx) reachHi = idx;
        const int64_t code = idx & (totalCodes - 1);
        const int64_t low = dynamicElementOffset(step, idx) * step.stride;
        auto* bit = ctx.graph.slice(value.scalar, ctx.graph.constant(low + step.stride - 1), ctx.graph.constant(low));
        bit->type = narrowed;
        if (loc) bit->loc = *loc;
        armData[static_cast<size_t>(code)] = bit;
    }
    std::vector<int64_t> armValues;
    armValues.reserve(static_cast<size_t>(totalCodes));
    for (int64_t c = 0; c < totalCodes; ++c) armValues.push_back(c);

    DFGNode* codeSel = selectorExprNode;
    // A signed selector is re-sliced as unsigned so the arm codes match its raw bit pattern.
    if (guarded || selSigned) {
        codeSel = ctx.graph.slice(selectorExprNode, ctx.graph.constant(codeBits - 1), ctx.graph.constant(0));
        codeSel->type = Type::makeInteger(codeBits, false);
        if (loc) codeSel->loc = *loc;
    }
    auto* mux = ctx.graph.denseMux(codeSel, armValues, armData);
    mux->type = narrowed;
    if (loc) mux->loc = *loc;
    if (!guarded) {
        return ExprValue{.type = narrowed, .scalar = mux, .leaves = {}, .leaf_paths = {}};
    }

    if (reachLo > reachHi) {
        throw CompilerError(
            "Dynamic packed select: no valid index is representable by the selector type", loc);
    }
    // inRange = (sel >= lo) & (sel <= hi), constants typed like the selector so the
    // compare has the selector's width and signedness (negative values are out of range).
    auto typedConst = [&](int64_t v) {
        auto* c = ctx.graph.constant(v);
        c->type = Type::makeInteger(selectorWidth, selSigned);
        if (loc) c->loc = *loc;
        return c;
    };
    auto* geLo = ctx.graph.ge(selectorExprNode, typedConst(reachLo));
    auto* leHi = ctx.graph.le(selectorExprNode, typedConst(reachHi));
    auto* inRange = ctx.graph.bitwiseAnd(geLo, leHi);
    for (auto* n : {static_cast<DFGNode*>(geLo), static_cast<DFGNode*>(leHi), static_cast<DFGNode*>(inRange)}) {
        if (loc) n->loc = *loc;
    }
    auto* guardedMux = ctx.graph.mux(inRange, mux, xNode);
    guardedMux->type = narrowed;
    if (loc) guardedMux->loc = *loc;
    return ExprValue{.type = narrowed, .scalar = guardedMux, .leaves = {}, .leaf_paths = {}};
}

static ExprValue selectStructField(const ExprValue& value,
                                   const std::string& fieldName,
                                   const std::optional<SourceLoc>& loc) {
    if (!value.type.isStruct()) {
        throw CompilerError("Member access on non-struct expression", loc);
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
    for (size_t i = 0; i < value.leaves.size(); ++i) {
        if (i >= value.leaf_paths.size() || value.leaf_paths[i].empty()) continue;
        const auto& head = value.leaf_paths[i].front();
        if (head.kind == elem.kind && head.field_name == elem.field_name) {
            leaves.push_back(value.leaves[i]);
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
        return ExprValue{.type = outType, .scalar = nullptr, .leaves = std::move(leaves), .leaf_paths = std::move(paths)};
    }
    return ExprValue{.type = outType, .scalar = leaves.front(), .leaves = {}, .leaf_paths = {}};
}

// Lowers one dynamic indexed part-select ([i +: w] / [i -: w]) over `value`: a mux over the
// element offset (low bits of the adjusted base), out-of-range arms are zero.
static DFGNode* lowerDynamicIndexedPart(const ExprValue& value, const SelectStep& step,
                                        ResolutionContext& ctx,
                                        const std::optional<SourceLoc>& loc) {
    const int64_t count = step.count;
    const int64_t elems = step.elems;
    const bool offsetGrows = step.offsetGrows;
    const int selBits = step.selBits;

    auto* baseNode = buildExprDFG(step.index, ctx);

    // The adjusted base is truncated to selBits below, so out-of-range indices alias onto
    // in-range arms (known, not fixed here).
    DFGNode* adjustedBase = baseNode;
    if (step.indexBase != 0) {
        adjustedBase = step.indexDescending
                           ? ctx.graph.sub(baseNode, ctx.graph.constant(step.indexBase))
                           : ctx.graph.sub(ctx.graph.constant(step.indexBase), baseNode);
        adjustedBase->loc = loc;
    }
    auto* truncSel = ctx.graph.slice(adjustedBase, ctx.graph.constant(selBits - 1), ctx.graph.constant(0));
    truncSel->loc = loc;

    const Type flat = step.after;
    DFGNode* zeroNode = ctx.graph.constant(0);
    zeroNode->type = flat;

    std::vector<int64_t> armValues;
    std::vector<DFGNode*> armData;
    for (int64_t o = 0; o < (1LL << selBits); ++o) {
        armValues.push_back(o);
        const bool inRange = offsetGrows ? (o + count <= elems) : (o >= count - 1 && o < elems);
        if (!inRange) {
            armData.push_back(zeroNode);
            continue;
        }
        const int64_t lowElem = offsetGrows ? o : o - count + 1;
        auto* slice = ctx.graph.slice(value.scalar,
                                      ctx.graph.constant((lowElem + count) * step.stride - 1),
                                      ctx.graph.constant(lowElem * step.stride));
        slice->loc = loc;
        slice->type = flat;
        armData.push_back(slice);
    }
    auto* mux = ctx.graph.denseMux(truncSel, armValues, armData);
    mux->loc = loc;
    return mux;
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
            constIdx = evaluateConstantExpr(bitSelect.expr, ctx.params, ctx.sm, *bitSelect.expr, &ctx.pkgRegistry, ctx.constScope());
        } catch (const NotConstant&) {
            // Not a constant index: dynamic select below.
        }
        if (constIdx) {
            // A constant index that is out of range throws here.
            return selectStaticElement(value, *constIdx);
        }
        auto* selectorExprNode = buildScalarExprValue(bitSelect.expr, ctx).scalar;
        return selectDynamicElement(value, selectorExprNode, ctx, loc);
    }
    if (selector.kind == SyntaxKind::BitSelect) {
        if (!value.scalar) {
            throw CompilerError("Packed bit-select on aggregate-valued expression", loc);
        }
    } else if (selector.kind == SyntaxKind::SimpleRangeSelect ||
               selector.kind == SyntaxKind::AscendingRangeSelect ||
               selector.kind == SyntaxKind::DescendingRangeSelect) {
        if (value.type.isStruct() && !value.type.packed_dims.empty() &&
            value.type.unpacked_dims.empty()) {
            throw CompilerError(
                "Range-select on a packed array of structs is not supported", loc);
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
        auto* sliceNode = ctx.graph.slice(value.scalar,
                                          ctx.graph.constant(step.lowOffset + step.width - 1),
                                          ctx.graph.constant(step.lowOffset));
        sliceNode->loc = loc;
        sliceNode->type = step.after;
        return ExprValue{.type = step.after, .scalar = sliceNode, .leaves = {}, .leaf_paths = {}};
    }
    if (step.op == SelectOp::Element) {
        const ExprValue selector = buildScalarExprValue(step.index, ctx);
        return selectDynamicPackedElement(value, step, selector, ctx, loc);
    }
    DFGNode* node = lowerDynamicIndexedPart(value, step, ctx, loc);
    node->type = step.after;
    return ExprValue{.type = step.after, .scalar = node, .leaves = {}, .leaf_paths = {}};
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
        return Type::makeInteger(std::max(lhs.type.width, rhs.type.width),
                                 lhs.type.isSigned() && rhs.type.isSigned());
    }
    return Type::makeInteger(std::max(lhs.type.width, rhs.type.width),
                             lhs.type.isSigned() && rhs.type.isSigned());
}

bool typeContainsStructValue(const Type& type) {
    if (type.isStruct()) return true;
    if (type.unpacked_dims.empty()) return false;
    Type elem = type;
    elem.unpacked_dims.erase(elem.unpacked_dims.begin());
    return typeContainsStructValue(elem);
}

bool sameAggregateStructTypedefShape(const Type& lhs, const Type& rhs) {
    if (lhs.hasElementLeaves() || rhs.hasElementLeaves()) {
        if (!lhs.hasElementLeaves() || !rhs.hasElementLeaves()) return false;
        if (lhs.outerDim() != rhs.outerDim()) return false;
        return sameAggregateStructTypedefShape(lhs.elementType(), rhs.elementType());
    }
    if (lhs.isStruct() || rhs.isStruct()) {
        if (!lhs.isStruct() || !rhs.isStruct()) return false;
        if (lhs.structInfo().type_identity != rhs.structInfo().type_identity) return false;
        if (lhs.structInfo().fields.size() != rhs.structInfo().fields.size()) return false;
        for (size_t i = 0; i < lhs.structInfo().fields.size(); ++i) {
            if (!sameAggregateStructTypedefShape(*lhs.structInfo().fields[i].type,
                                                 *rhs.structInfo().fields[i].type)) {
                return false;
            }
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
        auto* node = ctx.graph.mux(condNode, trueValue.scalar, falseValue.scalar);
        node->loc = loc;
        node->type = mergedType;
        return ExprValue{.type = mergedType, .scalar = node, .leaves = {}, .leaf_paths = {}};
    }

    if (!sameAggregateStructTypedefShape(trueValue.type, falseValue.type)) {
        throw CompilerError("whole-struct conditional requires matching typedef names", loc);
    }
    if (trueValue.leaves.size() != falseValue.leaves.size() ||
        trueValue.leaf_paths.size() != falseValue.leaf_paths.size()) {
        throw CompilerError("whole-struct conditional leaf shape mismatch", loc);
    }

    std::vector<DFGNode*> leaves;
    leaves.reserve(trueValue.leaves.size());
    for (size_t i = 0; i < trueValue.leaves.size(); ++i) {
        if (!aggregatePathEqual(trueValue.leaf_paths[i], falseValue.leaf_paths[i])) {
            throw CompilerError("whole-struct conditional leaf path mismatch", loc);
        }
        auto* mux = ctx.graph.mux(condNode, trueValue.leaves[i], falseValue.leaves[i]);
        mux->loc = loc;
        if (trueValue.leaves[i] && falseValue.leaves[i] &&
            trueValue.leaves[i]->hasType() && falseValue.leaves[i]->hasType()) {
            ExprValue lhsLeaf{
                .type = *trueValue.leaves[i]->type,
                .scalar = trueValue.leaves[i],
                .leaves = {},
                .leaf_paths = {},
            };
            ExprValue rhsLeaf{
                .type = *falseValue.leaves[i]->type,
                .scalar = falseValue.leaves[i],
                .leaves = {},
                .leaf_paths = {},
            };
            Type mergedType = mergeFrontendDataTypes(lhsLeaf, rhsLeaf, loc);
            mux->type = mergedType;
        }
        leaves.push_back(mux);
    }
    return ExprValue{
        .type = trueValue.type,
        .scalar = nullptr,
        .leaves = std::move(leaves),
        .leaf_paths = trueValue.leaf_paths,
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
    leaves.reserve(trueValue.leaves.size());
    for (size_t i = 0; i < trueValue.leaves.size(); ++i) {
        if (!aggregatePathEqual(trueValue.leaf_paths[i], falseValue.leaf_paths[i])) {
            throw CompilerError("whole-struct conditional leaf path mismatch", loc);
        }
        auto* mux = ctx.graph.mux(condNode, trueValue.leaves[i], falseValue.leaves[i]);
        mux->loc = loc;
        if (trueValue.leaves[i] && falseValue.leaves[i] &&
            trueValue.leaves[i]->hasType() && falseValue.leaves[i]->hasType()) {
            ExprValue lhsLeaf{
                .type = *trueValue.leaves[i]->type,
                .scalar = trueValue.leaves[i],
                .leaves = {},
                .leaf_paths = {},
            };
            ExprValue rhsLeaf{
                .type = *falseValue.leaves[i]->type,
                .scalar = falseValue.leaves[i],
                .leaves = {},
                .leaf_paths = {},
            };
            Type mergedType = mergeFrontendDataTypes(lhsLeaf, rhsLeaf, loc);
            mux->type = mergedType;
        }
        leaves.push_back(mux);
    }

    return ExprValue{
        .type = targetType,
        .scalar = nullptr,
        .leaves = std::move(leaves),
        .leaf_paths = trueValue.leaf_paths,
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
    node->type = Type::makeInteger(width, resultSigned);
    if (loc) node->loc = *loc;
    value.scalar = node;
    value.type = *node->type;
    return value;
}

// True when the operand's width is context-determined (IEEE 1800-2023 §11.6.1): an arithmetic,
// bitwise operator, or a conditional with such an arm. A cast evaluates its operand as
// an assignment to a variable of the casting type would (§6.24.1), so the operands of such an
// expression are widened to the cast width BEFORE the operation; extending the narrower result
// afterwards differs when the operation carries, overflows or inverts.
bool operandWidthIsContextDetermined(const ExpressionSyntax* expr) {
    while (expr->kind == SyntaxKind::ParenthesizedExpression) {
        expr = expr->as<ParenthesizedExpressionSyntax>().expression;
    }
    switch (expr->kind) {
        case SyntaxKind::AddExpression:
        case SyntaxKind::SubtractExpression:
        case SyntaxKind::MultiplyExpression:
        case SyntaxKind::DivideExpression:
        case SyntaxKind::ModExpression:
        case SyntaxKind::PowerExpression:
        case SyntaxKind::BinaryAndExpression:
        case SyntaxKind::BinaryOrExpression:
        case SyntaxKind::BinaryXorExpression:
        case SyntaxKind::BinaryXnorExpression:
        case SyntaxKind::UnaryMinusExpression:
        case SyntaxKind::UnaryBitwiseNotExpression:
            return true;
        case SyntaxKind::ConditionalExpression: {
            const auto& cond = expr->as<ConditionalExpressionSyntax>();
            return operandWidthIsContextDetermined(cond.left) ||
                   operandWidthIsContextDetermined(cond.right);
        }
        default:
            return false;
    }
}

// Identity SLICE of `operand` typed `type` (same width): carries a sign/width override.
static DFGNode* retagFullWidth(ResolutionContext& ctx, DFGNode* operand, const Type& type) {
    auto* retagged = ctx.graph.slice(operand, type.width - 1, 0);
    retagged->type = type;
    if (operand->loc) retagged->loc = operand->loc;
    return retagged;
}

static ExprValue retagConstOrReturnValue(ExprValue value,
                                         const Type& targetType,
                                         ResolutionContext& ctx,
                                         const std::optional<SourceLoc>& loc) {
    if (!value.scalar) {
        throw CompilerError("Named-type cast requires a scalar expression", loc);
    }
    if (value.scalar->kind() == DFGOp::CONST && value.type.width >= targetType.width) {
        // A constant at least as wide as the target is retyped in place (its value is
        // truncated by the target width).
        value.scalar->type = targetType;
    } else {
        value = convertScalarWidth(std::move(value), targetType.width, targetType.isSigned(),
                                   ctx, loc);
        if (value.type.kind != targetType.kind) {
            auto* retagged = ctx.graph.slice(value.scalar, targetType.width - 1, 0);
            retagged->type = targetType;
            if (loc) retagged->loc = *loc;
            value.scalar = retagged;
        }
    }
    value.type = targetType;
    return value;
}

static void rejectFrontendEnum(const ExprValue& value,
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

static bool isContextChainKind(SyntaxKind kind) {
    switch (kind) {
        case SyntaxKind::AddExpression:
        case SyntaxKind::SubtractExpression:
        case SyntaxKind::MultiplyExpression:
        case SyntaxKind::UnaryMinusExpression:
        case SyntaxKind::UnaryBitwiseNotExpression:
        case SyntaxKind::UnaryPlusExpression:
        case SyntaxKind::BinaryAndExpression:
        case SyntaxKind::BinaryOrExpression:
        case SyntaxKind::BinaryXorExpression:
        case SyntaxKind::BinaryXnorExpression:
        case SyntaxKind::LogicalShiftLeftExpression:
        case SyntaxKind::ArithmeticShiftLeftExpression:
        case SyntaxKind::LogicalShiftRightExpression:
        case SyntaxKind::ArithmeticShiftRightExpression:
        case SyntaxKind::ConditionalExpression:
            return true;
        default:
            return false;
    }
}

// A conditional whose arms (through parentheses and nested conditionals) include an arithmetic,
// bitwise or shift operator: its arms share one context width (§11.6.1). A conditional of plain
// leaves keeps the leaf path (also used for enum and whole-struct arms).
bool conditionalHasChainArm(const ConditionalExpressionSyntax& cond) {
    auto armHasChain = [](const ExpressionSyntax* arm) {
        arm = stripParens(arm);
        if (arm->kind == SyntaxKind::ConditionalExpression) {
            return conditionalHasChainArm(arm->as<ConditionalExpressionSyntax>());
        }
        return arm->kind != SyntaxKind::UnaryPlusExpression && isContextChainKind(arm->kind);
    };
    return armHasChain(cond.left) || armHasChain(cond.right);
}

bool isContextChainRoot(const ExpressionSyntax* expr) {
    return isContextChainKind(stripParens(expr)->kind);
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
            ? BitVectorValue::fromI64(own.isZero() ? 0 : -1, width, chainSigned)
            : own.resized(width, chainSigned);
        auto* fresh = ctx.graph.constant(wanted);
        fresh->type = Type::makeInteger(width, chainSigned);
        if (loc) fresh->loc = *loc;
        value.scalar = fresh;
        value.type = *fresh->type;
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
        ExprValue value;                       // literal leaves: type only, no node
        std::optional<BitVectorValue> literal; // literal leaves: the parsed value
    };
    std::unordered_map<const ExpressionSyntax*, Leaf> leaves;
    std::unordered_map<const ExpressionSyntax*, DFGNode*> conditions;
    std::unordered_map<const ExpressionSyntax*, DFGNode*> shiftCounts;  // self-determined
    bool allSigned = true;
    bool chainSigned = false;
    bool hasRightShift = false;
    int maxWidth = 0;  // widest leaf: the chain's self-determined width (§11.6.1)

    void addLeaf(const ExpressionSyntax* expr, Leaf leaf) {
        // A fill literal is 1 bit self-determined and fills the chain width (§5.7.1).
        maxWidth = std::max(maxWidth, leaf.value.fill_literal ? 1 : leaf.value.type.width);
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
    switch (expr->kind) {
        case SyntaxKind::AddExpression:
        case SyntaxKind::SubtractExpression:
        case SyntaxKind::MultiplyExpression:
        case SyntaxKind::BinaryAndExpression:
        case SyntaxKind::BinaryOrExpression:
        case SyntaxKind::BinaryXorExpression:
        case SyntaxKind::BinaryXnorExpression: {
            const auto& binary = expr->as<BinaryExpressionSyntax>();
            const char* op = chainOpName(expr->kind);
            collectContextChain(binary.left, chain, op);
            collectContextChain(binary.right, chain, op);
            return;
        }
        case SyntaxKind::LogicalShiftLeftExpression:
        case SyntaxKind::ArithmeticShiftLeftExpression:
        case SyntaxKind::LogicalShiftRightExpression:
        case SyntaxKind::ArithmeticShiftRightExpression: {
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
        case SyntaxKind::UnaryMinusExpression:
        case SyntaxKind::UnaryBitwiseNotExpression:
            collectContextChain(expr->as<PrefixUnaryExpressionSyntax>().operand, chain,
                                chainOpName(expr->kind));
            return;
        case SyntaxKind::UnaryPlusExpression:
            collectContextChain(expr->as<PrefixUnaryExpressionSyntax>().operand, chain, nullptr);
            return;
        case SyntaxKind::ConditionalExpression: {
            const auto& cond = expr->as<ConditionalExpressionSyntax>();
            const auto loc = resolveSourceLoc(cond, ctx.sm);
            chain.conditions[expr] = buildConditionalPredicate(cond, ctx, loc);
            collectContextChain(cond.left, chain, parentOp);
            collectContextChain(cond.right, chain, parentOp);
            return;
        }
        case SyntaxKind::IntegerLiteralExpression:
        case SyntaxKind::IntegerVectorExpression: {
            // Literals are parsed, not built: the one CONST is created at W in emit.
            const ConstantValue lit = parseIntegerLiteral(*expr, &ctx.sm);
            ExprValue value;
            value.type = lit.type();
            chain.allSigned = chain.allSigned && value.type.isSigned();
            chain.addLeaf(expr, ContextChain::Leaf{std::move(value), lit.toBitVectorValue()});
            return;
        }
        case SyntaxKind::UnbasedUnsizedLiteralExpression: {
            // '0 / '1 fill the context width; like the self-determined build, a 32-bit unsigned.
            const auto text = expr->as<LiteralExpressionSyntax>().literal.rawText();
            const char ch = text.empty() ? '0' : text[1];
            ExprValue value;
            value.type = Type::makeInteger(32, false);
            value.fill_literal = true;
            chain.allSigned = false;
            chain.addLeaf(
                expr, ContextChain::Leaf{std::move(value),
                                         BitVectorValue::fromI64(ch == '1' ? -1 : 0, 32, false)});
            return;
        }
        default: {
            ExprValue leaf = buildScalarExprValue(expr, ctx);
            if (parentOp) rejectFrontendEnum(leaf, parentOp, resolveSourceLoc(*expr, ctx.sm));
            chain.allSigned = chain.allSigned && leaf.type.integralSigned();
            chain.addLeaf(expr, ContextChain::Leaf{std::move(leaf), std::nullopt});
            return;
        }
    }
}

DFGNode* emitContextChain(const ExpressionSyntax* expr, ContextChain& chain) {
    expr = stripParens(expr);
    auto& ctx = chain.ctx;
    const auto loc = resolveSourceLoc(*expr, ctx.sm);
    const Type opType = Type::makeInteger(chain.width, chain.chainSigned);
    auto finish = [&](DFGNode* node) {
        node->type = opType;
        node->loc = loc;
        return node;
    };
    switch (expr->kind) {
        case SyntaxKind::AddExpression:
        case SyntaxKind::SubtractExpression:
        case SyntaxKind::MultiplyExpression:
        case SyntaxKind::BinaryAndExpression:
        case SyntaxKind::BinaryOrExpression:
        case SyntaxKind::BinaryXorExpression:
        case SyntaxKind::BinaryXnorExpression: {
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
                default: return finish(ctx.graph.bitwiseXnor(lhs, rhs));
            }
        }
        case SyntaxKind::LogicalShiftLeftExpression:
        case SyntaxKind::ArithmeticShiftLeftExpression:
        case SyntaxKind::LogicalShiftRightExpression:
        case SyntaxKind::ArithmeticShiftRightExpression: {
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
        case SyntaxKind::UnaryMinusExpression:
            return finish(ctx.graph.unaryNegate(
                emitContextChain(expr->as<PrefixUnaryExpressionSyntax>().operand, chain)));
        case SyntaxKind::UnaryBitwiseNotExpression:
            return finish(ctx.graph.bitwiseNot(
                emitContextChain(expr->as<PrefixUnaryExpressionSyntax>().operand, chain)));
        case SyntaxKind::UnaryPlusExpression:
            return emitContextChain(expr->as<PrefixUnaryExpressionSyntax>().operand, chain);
        case SyntaxKind::ConditionalExpression: {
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
        default: {
            auto it = chain.leaves.find(expr);
            if (it == chain.leaves.end()) {
                throw CompilerError("[BUG] context chain leaf was not built", loc);
            }
            if (it->second.literal) {
                const BitVectorValue& own = *it->second.literal;
                const BitVectorValue wanted = it->second.value.fill_literal
                    ? BitVectorValue::fromI64(own.isZero() ? 0 : -1, chain.width, chain.chainSigned)
                    : own.resized(chain.width, chain.chainSigned);
                auto* node = ctx.graph.constant(wanted);
                node->type = opType;
                node->loc = loc;
                return node;
            }
            return convertOperandToContext(it->second.value, chain.width, chain.chainSigned, ctx,
                                           loc).scalar;
        }
    }
}

// Builds `expr` as one chain. `contextWidth` is the width of the context; without one the chain is
// self-determined: its width is the widest leaf (`selfChainType`: collect phase only, which equals
// the IEEE self type of the root) and its sign is signed iff every leaf is.
static ExprValue buildChain(const ExpressionSyntax* expr, std::optional<int> contextWidth,
                            ResolutionContext& ctx, bool operandsSigned) {
    const auto loc = resolveSourceLoc(*expr, ctx.sm);
    ContextChain chain{.ctx = ctx, .width = 0};
    chain.allSigned = operandsSigned;
    collectContextChain(expr, chain, nullptr);
    chain.chainSigned = chain.allSigned;
    const int resultWidth = contextWidth ? *contextWidth : chain.maxWidth;
    if (resultWidth <= 0) {
        throw CompilerError("context-determined expression has no width", loc);
    }
    // +-*&|^~ and left shifts are exact at the context width (their low bits depend only on low
    // operand bits). A right shift needs the operand bits above it, so a chain with one is
    // evaluated at max(context, widest leaf), as IEEE does, and truncated at the end.
    chain.width = chain.hasRightShift ? std::max(resultWidth, chain.maxWidth) : resultWidth;
    DFGNode* root = emitContextChain(expr, chain);
    const Type result = Type::makeInteger(resultWidth, chain.chainSigned);
    if (!root->hasType() || root->type->kind != result.kind || root->type->width != result.width ||
        root->type->isSigned() != result.isSigned()) {
        // A passthrough leaf (unary plus of a leaf already W wide) keeps its own node type; a
        // right-shift chain is truncated to the context width.
        root = retagFullWidth(ctx, root, result);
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
    };
    std::vector<Root> roots;
    std::optional<Type> type;
};

SharedContext::SharedContext(ResolutionContext& ctx)
    : state_(new SharedContextState{.ctx = ctx, .roots = {}, .type = std::nullopt}) {}
SharedContext::~SharedContext() = default;

size_t SharedContext::add(const ExpressionSyntax* root) {
    auto& st = *state_;
    if (st.type) {
        throw CompilerError("[BUG] SharedContext::add after type()",
                            resolveSourceLoc(*root, st.ctx.sm));
    }
    SharedContextState::Root r;
    r.expr = root;
    r.chain.reset(new ContextChain{.ctx = st.ctx, .width = 0});
    collectContextChain(root, *r.chain, nullptr);
    st.roots.push_back(std::move(r));
    return st.roots.size() - 1;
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
                    return m->second.second;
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
                return m->second.second;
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
    return r.chain ? r.chain->maxWidth : r.typedWidth;
}

bool SharedContext::selfSigned(size_t i) const {
    const auto& r = state_->roots.at(i);
    return r.chain ? r.chain->allSigned : r.typedSigned;
}

const Type& SharedContext::type() {
    auto& st = *state_;
    if (st.type) return *st.type;
    if (st.roots.empty()) throw CompilerError("[BUG] SharedContext has no roots", std::nullopt);
    int width = 0;
    bool isSigned = true;
    for (size_t i = 0; i < st.roots.size(); ++i) {
        width = std::max(width, selfWidth(i));
        isSigned = isSigned && selfSigned(i);
    }
    if (width <= 0) throw CompilerError("context-determined expression has no width", std::nullopt);
    for (auto& r : st.roots) {
        if (!r.chain) continue;
        r.chain->chainSigned = isSigned;
        r.chain->width = r.chain->hasRightShift ? std::max(width, r.chain->maxWidth) : width;
    }
    st.type = Type::makeInteger(width, isSigned);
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
        node->type = Type::makeInteger(width, isSigned);
        if (loc) node->loc = *loc;
        return node;
    };
    auto finish = [&](DFGNode* eqOrRel) -> DFGNode* {
        if (!eqOrRel->hasType() || enumInvolved) eqOrRel->type = one;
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
            case CompareKind::Lt: return finish(ctx.graph.lt(a, b));
            case CompareKind::Le: return finish(ctx.graph.le(a, b));
            case CompareKind::Gt: return finish(ctx.graph.gt(a, b));
            default: return finish(ctx.graph.ge(a, b));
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
            folded->type = one;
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
    if (!equality) {
        // The compare is signed only if both operand nodes are; make that agree with S by
        // retyping (a fresh identity SLICE, never the shared node) only where it does not.
        auto nodeSigned = [](const DFGNode* n) { return n->hasType() && n->type->isSigned(); };  // an enum node is not (retagged below)
        if (W.isSigned()) {
            if (!nodeSigned(a)) a = retagFullWidth(ctx, a, W);
            if (!nodeSigned(b)) b = retagFullWidth(ctx, b, W);
        } else if (nodeSigned(a) && nodeSigned(b)) {
            a = retagFullWidth(ctx, a, Type::makeInteger(a->type->width, false));
        }
    }
    return build(a, b);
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
            if (!expr->hasType() || !expr->type->isEnum() ||
                expr->type->enumInfo().type_name != targetType->enumInfo().type_name) {
                throw CompilerError(std::format(
                    "Type error: cannot assign integer to enum type '{}' without cast",
                    targetType->enumInfo().type_name), loc);
            }
        }
        // The value is resized by the constant's OWN sign (§10.7); retyping in place lets the
        // target's sign decide the extension. When the two agree the node is retyped as
        // before; otherwise a fresh CONST carries the correct value (the original may be
        // shared with other readers, so it is left untouched).
        const Type newType = targetType ? *targetType : Type::makeInteger(targetWidth, targetSigned);
        const bool ownSigned = expr->hasType() ? expr->type->integralSigned() : value.type.integralSigned();
        const BitVectorValue own = expr->constValue();
        const std::optional<Type> savedType = expr->type;
        expr->type = newType;
        const BitVectorValue inPlace = expr->constValue();
        expr->type = savedType;
        // A fill literal ('0/'1) keeps its 32-bit unsigned type but stores all ones; its width
        // is context-determined (T3a), so it keeps filling the target as before. Identified by
        // the syntax-set flag, never by the stored bits (a cast can leave stale high bits).
        const bool storedBeyondWidth = value.fill_literal;
        const BitVectorValue wanted =
            own.resized(targetWidth, ownSigned).resized(targetWidth, newType.isSigned());
        if (storedBeyondWidth || wanted.toHexString() == inPlace.toHexString()) {
            expr->type = newType;
            value.type = newType;
            return value;
        }
        auto* fresh = ctx.graph.constant(wanted);
        fresh->type = newType;
        fresh->loc = expr->loc;
        value.scalar = fresh;
        value.type = newType;
        return value;
    }

    if (!expr->hasType()) {
        throw CompilerError(std::format("[BUG] untyped {} expression reached an assignment",
                                        to_string(expr->kind())), loc);
    }
    if (targetType && expr->type->kind == targetType->kind &&
        expr->type->width == targetWidth && expr->type->isSigned() == targetSigned) {
        value.type = *targetType;
        return value;
    }

    if (expr->type->width > targetWidth) {
        auto* highNode = ctx.graph.constant(targetWidth - 1);
        auto* lowNode = ctx.graph.constant(0);
        if (loc) {
            highNode->loc = *loc;
            lowNode->loc = *loc;
        }
        auto* truncated = ctx.graph.slice(expr, highNode, lowNode);
        truncated->type = Type::makeInteger(targetWidth, targetSigned);
        if (loc) truncated->loc = *loc;
        expr = truncated;
        value.scalar = expr;
        value.type = *expr->type;
    }

    if (targetType && targetType->isEnum()) {
        if (!expr->hasType() || expr->type->width != targetWidth) {
            int sourceWidth = expr->hasType() ? expr->type->width : value.type.width;
            throw CompilerError(std::format(
                "Type error: cast width mismatch: source is {} bits, target '{}' is {} bits",
                sourceWidth, targetType->enumInfo().type_name, targetWidth), loc);
        }
        if (!expr->type->isEnum() ||
            expr->type->enumInfo().type_name != targetType->enumInfo().type_name) {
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
        if (value.type.kind != targetType->kind || value.type.isSigned() != targetSigned) {
            value.scalar = retagFullWidth(ctx, value.scalar, *targetType);
            if (loc) value.scalar->loc = *loc;
        }
        value.type = *targetType;
        return value;
    }

    if (targetType && expr->type->kind != targetType->kind &&
        expr->type->width == targetWidth && expr->type->isSigned() == targetSigned) {
        auto* highNode = ctx.graph.constant(targetWidth - 1);
        auto* lowNode = ctx.graph.constant(0);
        if (loc) {
            highNode->loc = *loc;
            lowNode->loc = *loc;
        }
        auto* retagged = ctx.graph.slice(expr, highNode, lowNode);
        retagged->type = *targetType;
        if (loc) retagged->loc = *loc;
        value.scalar = retagged;
        value.type = *targetType;
        return value;
    }

    if (targetType && expr->type->kind == targetType->kind &&
        expr->type->width == targetWidth && expr->type->isSigned() != targetSigned) {
        // Only the sign differs: the node is retagged so a reader of the target sees its sign.
        value.scalar = retagFullWidth(ctx, expr, *targetType);
        if (loc) value.scalar->loc = *loc;
        value.type = *targetType;
        return value;
    }

    if (expr->type->width == targetWidth && expr->type->isSigned() == targetSigned) {
        value.type = *expr->type;
        return value;
    }

    return value;
}

DFGNode* coerceAssignmentExprToWidth(ResolutionContext& ctx,
                                            DFGNode* expr,
                                            const std::optional<Type>& targetType,
                                            const std::optional<SourceLoc>& loc) {
    Type exprType = expr && expr->hasType() ? *expr->type : Type{};
    ExprValue coerced = coerceAssignmentExprToWidth(
        ctx, ExprValue{.type = exprType, .scalar = expr, .leaves = {}, .leaf_paths = {}}, targetType, loc);
    return coerced.scalar;
}

DFGNode* tryBuildConstantExprNode(const ExpressionSyntax* expr, ResolutionContext& ctx) {
    try {
        auto value = evaluateConstantExpr(expr, ctx.params, ctx.sm, *expr, &ctx.pkgRegistry, ctx.constScope());
        auto* node = ctx.graph.constant(value);
        node->loc = resolveSourceLoc(*expr, ctx.sm);
        return node;
    } catch (const NotConstant&) {
        return nullptr;
    }
}

static ExprValue constantValueToExprValue(const ConstantValue& value,
                                          ResolutionContext& ctx,
                                          const SourceLoc& loc,
                                          std::string_view name) {
    auto scalar = value.asInt64();
    if (!scalar) {
        throw CompilerError(
            "Aggregate constant field is not scalar: " + std::string(name),
            loc);
    }
    auto* node = ctx.graph.constant(*scalar);
    node->type = value.type();
    node->loc = loc;
    return ExprValue{.type = value.type(), .scalar = node, .leaves = {}, .leaf_paths = {}};
}

ExprValue buildExprValue(
        const ExpressionSyntax* expr,
        ResolutionContext& ctx
) {
    if (!expr) {
        throw CompilerError("Cannot build DFG from null expression");
    }

    if (expr->kind == SyntaxKind::ParenthesizedExpression) {
        auto& paren = expr->as<ParenthesizedExpressionSyntax>();
        return buildExprValue(paren.expression, ctx);
    }

    if (expr->kind == SyntaxKind::CastExpression) {
        auto loc = resolveSourceLoc(*expr, ctx.sm);
        auto& castExpr = expr->as<CastExpressionSyntax>();
        CastTargetResolution castTarget = resolveCastTarget(
            *castExpr.left, ctx.params, &ctx.pkgRegistry, ctx.constScope(), &ctx.sm);
        Type castType = castTarget.type;
        // A chain operand is evaluated at the cast width (§6.24.1 casts convert as an assignment
        // would; §11.6.1), so `9'(a8 + b8)` keeps the carry and `9'(~a8)` sets bit 8.
        ExprValue inner =
            (castType.width > 0 && castType.unpacked_dims.empty() &&
             isContextChainRoot(castExpr.right->expression))
                ? buildScalarInContext(
                      castExpr.right->expression,
                      castType.isStruct() ? Type::makeInteger(castType.width, false) : castType,
                      ctx)
                : buildScalarExprValue(castExpr.right->expression, ctx);
        inner.fill_literal = false;
        if (castTarget.kind == CastTargetResolution::Kind::NamedType) {
            // No width-equality rule: the conversion truncates or extends (§6.24.1), for enum
            // and packed struct targets alike; an enum target takes any value (static cast).
            if (castType.isStruct() && castType.unpacked_dims.empty()) {
                if (!inner.scalar) {
                    throw CompilerError("Named-type cast requires a scalar expression", loc);
                }
                if (inner.type.width < castType.width &&
                    operandWidthIsContextDetermined(castExpr.right->expression)) {
                    throw CompilerError(
                        "Cast of a narrower arithmetic expression into a packed struct is not "
                        "supported (its operands must be widened to the struct width first)",
                        loc);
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
            inner.scalar->type = castType;
        } else if (sourceWidth > castType.width) {
            auto* highNode = ctx.graph.constant(castType.width - 1);
            auto* lowNode = ctx.graph.constant(0);
            highNode->loc = loc;
            lowNode->loc = loc;
            auto* truncated = ctx.graph.slice(inner.scalar, highNode, lowNode);
            truncated->type = castType;
            truncated->loc = loc;
            inner.scalar = truncated;
        } else {
            // Equal width: identity retag SLICE. A narrower operand is extended by its own
            // sign (§6.24.1).
            if (sourceWidth == castType.width) {
                inner.scalar = retagFullWidth(ctx, inner.scalar, castType);
            } else {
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
            inner.scalar->type = newType;
        } else {
            inner.scalar = retagFullWidth(ctx, inner.scalar, newType);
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
                    inner.scalar->type = newType;
                } else {
                    inner.scalar = retagFullWidth(ctx, inner.scalar, newType);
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
        Type targetType = resolveType(*patternExpr.type, ctx.params, ctx.constScope(), &ctx.pkgRegistry);
        if (!targetType.isStruct() || !targetType.unpacked_dims.empty()) {
            throw CompilerError("Only struct literals are supported for explicit typed assignment patterns", loc);
        }
        return buildAssignmentPatternExprValueForTarget(patternExpr, targetType, ctx, loc);
    }

    if (expr->kind == SyntaxKind::IdentifierName) {
        auto& name = expr->as<IdentifierNameSyntax>();
        return exprValueFromIdentifier(
            std::string(name.identifier.valueText()),
            resolveSourceLoc(*expr, ctx.sm), ctx);
    }

    if (expr->kind == SyntaxKind::IdentifierSelectName) {
        auto& name = expr->as<IdentifierSelectNameSyntax>();
        std::string baseName(name.identifier.valueText());
        ExprValue value = exprValueFromIdentifier(baseName, resolveSourceLoc(*expr, ctx.sm), ctx);
        for (const auto& elemSelect : name.selectors) {
            if (!elemSelect->selector) {
                throw CompilerError("Empty selector not allowed.", resolveSourceLoc(*expr, ctx.sm));
            }
            value = applySelector(value, *elemSelect->selector, ctx, resolveSourceLoc(*expr, ctx.sm));
        }
        if (value.type.hasElementLeaves() && value.leaves.empty()) {
            throw CompilerError("Array expression has no leaf binding", resolveSourceLoc(*expr, ctx.sm));
        }
        return value;
    }

    if (expr->kind == SyntaxKind::ElementSelectExpression) {
        const auto& selectExpr = expr->as<ElementSelectExpressionSyntax>();
        ExprValue value = buildExprValue(selectExpr.left, ctx);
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
                return exprValueFromIdentifier(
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
                ExprValue value = exprValueFromIdentifier(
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
                    ExprValue value = exprValueFromIdentifier(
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
        ExprValue base = buildExprValue(member.left, ctx);
        return selectStructField(base, std::string(member.name.valueText()), resolveSourceLoc(*expr, ctx.sm));
    }

    if (expr->kind == SyntaxKind::ScopedName) {
        const auto& scoped = expr->as<ScopedNameSyntax>();
        bool treatAsFieldAccess = !isPackageScopedName(scoped) ||
                                  scoped.left->kind != SyntaxKind::IdentifierName;
        if (!treatAsFieldAccess && scoped.left->kind == SyntaxKind::IdentifierName) {
            std::string baseName(scoped.left->as<IdentifierNameSyntax>().identifier.valueText());
            treatAsFieldAccess = lookupDeclaredType(baseName, ctx) != nullptr;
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
                    ExprValue value = exprValueFromIdentifier(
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
                    ExprValue value = exprValueFromIdentifier(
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
                    return constantValueToExprValue(
                        valueIt->second.field(fieldName),
                        ctx,
                        resolveSourceLoc(*expr, ctx.sm),
                        baseName + "." + fieldName);
                }
            }
            ExprValue base = buildExprValue(&scoped.left->as<ExpressionSyntax>(), ctx);
            if (scoped.right->kind == SyntaxKind::IdentifierName) {
                return selectStructField(
                    base,
                    std::string(scoped.right->as<IdentifierNameSyntax>().identifier.valueText()),
                    resolveSourceLoc(*expr, ctx.sm));
            }
            if (scoped.right->kind == SyntaxKind::IdentifierSelectName) {
                const auto& name = scoped.right->as<IdentifierSelectNameSyntax>();
                ExprValue value = selectStructField(
                    base,
                    std::string(name.identifier.valueText()),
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
    if (!value.type.unpacked_dims.empty()) {
        throw CompilerError("Array-valued expression used where scalar expression is required",
                            resolveSourceLoc(*expr, ctx.sm));
    }
    if (value.type.isPackedStruct() && !value.leaves.empty()) {
        // Packed struct in scalar context: flatten leaves MSB-first into a single integer.
        auto* node = value.leaves.size() == 1
            ? value.leaves[0]
            : ctx.graph.concat(value.leaves);
        node->type = Type::makeInteger(value.type.width, false);
        node->loc = resolveSourceLoc(*expr, ctx.sm);
        return ExprValue{.type = *node->type, .scalar = node, .leaves = {}, .leaf_paths = {}};
    }
    if (value.type.isStruct()) {
        throw CompilerError("Array-valued expression used where scalar expression is required",
                            resolveSourceLoc(*expr, ctx.sm));
    }
    if (!value.scalar) {
        throw CompilerError("Expression did not produce a scalar DFG node",
                            resolveSourceLoc(*expr, ctx.sm));
    }
    return value;
}

static ExprValue buildStructLiteralExprValue(const AssignmentPatternExpressionSyntax& patternExpr,
                                             const Type& structType,
                                             ResolutionContext& ctx,
                                             const std::optional<SourceLoc>& loc) {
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

    if (patternExpr.pattern->kind == SyntaxKind::SimpleAssignmentPattern) {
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
                expr = defaultExpr;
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
    for (size_t i = 0; i < plan.size(); ++i) {
        int64_t lo = lsbOffsets[i];
        int64_t hi = lo + plan[i].leaf_type.width - 1;
        auto* loNode = ctx.graph.constant(lo);
        auto* hiNode = ctx.graph.constant(hi);
        auto* sliceNode = ctx.graph.slice(sourceScalar, hiNode, loNode);
        sliceNode->type = plan[i].leaf_type;
        sliceNode->loc = loc;
        leaves.push_back(sliceNode);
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
    };
}

ExprValue buildValueForTargetType(const ExpressionSyntax* expr,
                                         const Type& targetType,
                                         ResolutionContext& ctx,
                                         const std::optional<SourceLoc>& loc,
                                         bool allowAggregateScalarBroadcast) {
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
    result->type = targetType;

    return ExprValue{.type = targetType, .scalar = result, .leaves = {}, .leaf_paths = {}};
}

ExprValue buildAssignmentPatternExprValueForTarget(
    const AssignmentPatternExpressionSyntax& patternExpr,
    const Type& targetType,
    ResolutionContext& ctx,
    const std::optional<SourceLoc>& loc) {
    if (patternExpr.type) {
        Type explicitType = resolveType(*patternExpr.type, ctx.params, ctx.constScope(), &ctx.pkgRegistry);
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
            ExprValue element = (descend && !itemIsPattern)
                ? buildValueForTargetType(&patternExpr, elementType, ctx, loc, false)
                : buildElement(defaultItem);
            elements.assign(count, element);
        } else {
            throw CompilerError("Replicated assignment patterns are not yet supported", loc);
        }

        std::vector<DFGNode*> leaves;
        for (const auto& element : elements) {
            if (!element.leaves.empty()) {
                leaves.insert(leaves.end(), element.leaves.begin(), element.leaves.end());
            } else if (element.scalar) {
                leaves.push_back(element.scalar);
            } else {
                throw CompilerError("Assignment pattern element has no value", loc);
            }
        }
        return ExprValue{
            .type = targetType,
            .scalar = nullptr,
            .leaves = std::move(leaves),
            .leaf_paths = {},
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
            node->type = lit.type();
            node->loc = resolveSourceLoc(*expr, ctx.sm);
            return scalarValue(*node->type, node);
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
            // Context sizing is Step T3a; the fill literal keeps the 32-bit unsigned type
            // DFG::constant() stamps.
            ExprValue fill = scalarValue(*node->type, node);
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
                treatAsFieldAccess = lookupDeclaredType(baseName, ctx) != nullptr;
            }
            if (treatAsFieldAccess) {
                return buildScalarExprValue(expr, ctx);
            }
            // Package-qualified reference: pkg::MEMBER
            std::string pkgName  = std::string(scoped.left->as<IdentifierNameSyntax>().identifier.valueText());
            std::string itemName = std::string(scoped.right->as<IdentifierNameSyntax>().identifier.valueText());
            auto pkgIt = ctx.pkgRegistry.find(pkgName);
            if (pkgIt == ctx.pkgRegistry.end())
                throw CompilerError("Unknown package: " + pkgName, resolveSourceLoc(*expr, ctx.sm));
            auto mit = pkgIt->second.enumMembers.find(itemName);
            auto cit = pkgIt->second.constants.find(itemName);
            if (mit == pkgIt->second.enumMembers.end() && cit == pkgIt->second.constants.end())
                throw CompilerError("Unknown package member: " + pkgName + "::" + itemName, resolveSourceLoc(*expr, ctx.sm));
            if (mit == pkgIt->second.enumMembers.end()) {
                auto* n = ctx.graph.constant(cit->second.requireInt64(
                    "DFG package constant " + pkgName + "::" + itemName));
                n->type = cit->second.type();
                n->loc  = resolveSourceLoc(*expr, ctx.sm);
                return scalarValue(*n->type, n);
            }
            auto* n = ctx.graph.constant(mit->second.first);
            n->type = mit->second.second;
            n->loc  = resolveSourceLoc(*expr, ctx.sm);
            return scalarValue(*n->type, n);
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

        case SyntaxKind::DivideExpression: {
            if (auto* node = tryBuildConstantExprNode(expr, ctx)) {
                // The constant evaluator returns an int64 with no operand types, so the
                // type is the 32-bit unsigned one DFG::constant() stamps (Step T3a).
                return scalarValue(*node->type, node);
            }
            throw CompilerError("DIV operation requires constant operands",
                                resolveSourceLoc(*expr, ctx.sm));
        }

        case SyntaxKind::ModExpression: {
            if (auto* node = tryBuildConstantExprNode(expr, ctx)) {
                // The constant evaluator returns an int64 with no operand types, so the
                // type is the 32-bit unsigned one DFG::constant() stamps (Step T3a).
                return scalarValue(*node->type, node);
            }
            throw CompilerError("MOD operation requires constant operands",
                                resolveSourceLoc(*expr, ctx.sm));
        }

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
            const size_t li = sc.add(binary.left);
            const size_t ri = sc.add(binary.right);
            return scalarValue(ieee::selfOneBit(), emitComparison(sc, kind, li, ri, ctx, loc));
        }

        case SyntaxKind::PowerExpression: {
            if (auto* node = tryBuildConstantExprNode(expr, ctx)) {
                // The constant evaluator returns an int64 with no operand types, so the
                // type is the 32-bit unsigned one DFG::constant() stamps (Step T3a).
                return scalarValue(*node->type, node);
            }
            throw CompilerError("POWER operation requires constant operands",
                                resolveSourceLoc(*expr, ctx.sm));
        }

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
            // The expression and every value / range bound are one shared context (§11.8.1).
            auto& inside = expr->as<InsideExpressionSyntax>();
            auto loc = resolveSourceLoc(*expr, ctx.sm);
            SharedContext sc(ctx);
            const size_t li = sc.add(inside.expr);
            struct InsideItem { bool range; size_t a; size_t b; };
            std::vector<InsideItem> items;
            for (const auto* rangeExpr : inside.ranges->valueRanges) {
                if (rangeExpr->kind == SyntaxKind::ValueRangeExpression) {
                    auto& vr = rangeExpr->as<ValueRangeExpressionSyntax>();
                    if (vr.op.kind != slang::parsing::TokenKind::Colon) {
                        throw CompilerError(
                            "inside: only [lo:hi] ranges are supported, not +/- forms",
                            loc);
                    }
                    const size_t lo = sc.add(vr.left);
                    const size_t hi = sc.add(vr.right);
                    items.push_back({true, lo, hi});
                } else {
                    items.push_back({false, sc.add(rangeExpr), 0});
                }
            }
            sc.type();
            DFGNode* result = nullptr;
            for (const auto& item : items) {
                DFGNode* match;
                if (item.range) {
                    auto* geq = emitComparison(sc, CompareKind::Ge, li, item.a, ctx, loc);
                    auto* leq = emitComparison(sc, CompareKind::Le, li, item.b, ctx, loc);
                    match = ctx.graph.bitwiseAnd(geq, leq);
                } else {
                    match = emitComparison(sc, CompareKind::Eq, li, item.a, ctx, loc);
                }
                match->type = Type::makeInteger(1, false);
                match->loc = loc;
                result = result ? ctx.graph.bitwiseOr(result, match) : match;
                result->type = Type::makeInteger(1, false);
            }

            if (!result) {
                // empty range list — never matches
                result = ctx.graph.constant(0);
            }
            result->type = Type::makeInteger(1, false);
            result->loc = loc;
            return scalarValue(ieee::selfOneBit(), result);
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
                        width = bitstreamWidth(buildExprValue(argument, ctx).type);
                    }
                    auto* node = ctx.graph.constant(width);
                    node->type = Type::makeInteger(32, true);
                    node->loc = resolveSourceLoc(*expr, ctx.sm);
                    return scalarValue(*node->type, node);
                }
                if (sysName == "$signed" || sysName == "$unsigned") {
                    return buildExprValue(expr, ctx);
                }
            }
            const auto callLoc = resolveSourceLoc(*expr, ctx.sm);
            std::optional<Type> declaredReturn;
            DFGNode* result =
                inlineSubroutineCall(expr->as<InvocationExpressionSyntax>(), ctx, &declaredReturn);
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
                ExprValue scalarCopy = scalarValue;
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
        };
    }

    ExprValue scalarCopy = scalarValue;
    return coerceAssignmentExprToWidth(ctx, std::move(scalarCopy), targetType, loc);
}

} // namespace mate
