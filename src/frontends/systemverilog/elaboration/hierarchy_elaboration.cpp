#include <sstream>
#include "frontends/systemverilog/elaboration/hierarchy_elaboration.h"

#include "frontends/systemverilog/elaboration/constant_eval.h"
#include "frontends/systemverilog/elaboration/elaboration_internal.h"
#include "frontends/systemverilog/elaboration/expr_build.h"
#include "frontends/systemverilog/passes/type_propagation.h"
#include "frontends/systemverilog/elaboration/type_resolve.h"
#include "frontends/systemverilog/syntax_helpers.h"
#include "util/source_loc_resolve.h"

#include "slang/syntax/AllSyntax.h"
#include "slang/syntax/SyntaxKind.h"

#include <algorithm>
#include <cstdint>
#include <format>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

using namespace slang::syntax;

namespace mate {

ModuleNode resolveModuleNode(const UnresolvedSignal& signal, const ParameterContext& ctx,
                             const ConstScope& scope,
                             const PackageRegistry* pkgRegistry,
                             const slang::SourceManager* sm) {
    ModuleNode resolved;
    resolved.name = signal.name;

    resolved.type = resolveType(
        *signal.type.syntax,
        ctx,
        scope,
        pkgRegistry,
        sm);

    if (signal.dimensions.syntax) {
        auto unpacked = ResolveDimensions(*signal.dimensions.syntax, ctx, pkgRegistry, sm, scope);
        // ResolveDimensions returns [{0,0}] for empty dims; clear it for scalars
        if (unpacked.size() == 1 && unpacked[0].left == 0 && unpacked[0].right == 0) {
            unpacked.clear();
        }
        resolved.type = composeType(std::move(resolved.type), {}, unpacked);
    }

    return resolved;
}

// ============================================================================
// Pre-population helpers for DFG
// ============================================================================

enum class AggregateLeafNodeKind {
    Input,
    Output,
    Signal,
};

static DFGNode* createAggregateLeafNode(DFG& graph,
                                        AggregateLeafNodeKind kind,
                                        const std::string& name,
                                        const Type& type) {
    DFGNode* node = nullptr;
    switch (kind) {
        case AggregateLeafNodeKind::Input:
            node = graph.createGraphInput("", name);
            break;
        case AggregateLeafNodeKind::Output:
            node = graph.createGraphOutput("", name);
            break;
        case AggregateLeafNodeKind::Signal:
            node = graph.signal("", name);
            break;
    }
    node->type = dfgWidthType(type);
    return node;
}

static void prePopulateAggregateModuleNode(DFG& graph,
                                           ModuleNode& sig,
                                           AggregateLeafNodeKind kind) {
    sig.binding.leaves.clear();
    sig.binding.aggregate_leaves.clear();
    collectAggregateLeafPlan(sig.type, sig.name, {}, sig.binding.aggregate_leaves);
    for (auto& leaf : sig.binding.aggregate_leaves) {
        DFGNode* node = createAggregateLeafNode(graph, kind, leaf.name, leaf.leaf_type);
        leaf.leaf = node;
        sig.binding.leaves.push_back(node);
    }
}

// Pre-populate module input (port) with all bit indices
// For vector inputs, creates base node + individual element nodes
void prePopulateInput(DFG& graph, ModuleNode& sig) {
    prePopulateAggregateModuleNode(graph, sig, AggregateLeafNodeKind::Input);
}

// Pre-populate module output (port) with all bit indices
// Creates OUTPUT nodes with no driver
// For vector outputs, creates base node + individual element nodes
void prePopulateOutput(DFG& graph, ModuleNode& sig) {
    prePopulateAggregateModuleNode(graph, sig, AggregateLeafNodeKind::Output);
}

// Pre-populate the ports of an external module. Direction is reversed relative
// to a normal module: mate drives the external module's inputs, so an input
// port leaf is an OUTPUT sink; mate reads its outputs, so an output port leaf
// is a producer-less INPUT source. This is the same shape as a flop's .d/.q,
// which is what lets these nodes survive dfg_inline as boundary nodes.
void prePopulateExternalInput(DFG& graph, ModuleNode& sig) {
    prePopulateAggregateModuleNode(graph, sig, AggregateLeafNodeKind::Output);
}

void prePopulateExternalOutput(DFG& graph, ModuleNode& sig) {
    prePopulateAggregateModuleNode(graph, sig, AggregateLeafNodeKind::Input);
}

// Pre-populate internal signal with all bit indices.
// Only called for plain (non-flop) signals; .d/.q nodes are handled by
// prePopulateFlopNodes below.
void prePopulateModuleNode(DFG& graph, ModuleNode& sig) {
    // A struct member stays undriven until something assigns it; rejectUndrivenStructMembers
    // reports the ones left undriven, read or not.
    prePopulateAggregateModuleNode(graph, sig, AggregateLeafNodeKind::Signal);
}

// Pre-populate the DFG .d/.q nodes for a single flop, derived entirely from
// the FlopInfo (name + type). Called after flops are resolved, before signals.
void prePopulateFlopNodes(DFG& graph, FlopInfo& flop) {
    const std::string& name = flop.name;
    const Type& type = flop.type;
    flop.binding.aggregate_leaves.clear();
    flop.binding.d_leaves.clear();
    flop.binding.q_leaves.clear();

    collectAggregateLeafPlan(type, name, {}, flop.binding.aggregate_leaves);
    for (auto& leaf : flop.binding.aggregate_leaves) {
        auto* dElem = graph.createGraphOutput("", leaf.name + ".d");
        dElem->type = dfgWidthType(leaf.leaf_type);
        flop.binding.d_leaves.push_back(dElem);

        auto* qElem = graph.createGraphInput("", leaf.name + ".q");
        qElem->type = dfgWidthType(leaf.leaf_type);
        flop.binding.q_leaves.push_back(qElem);
    }
}

// A #(...) override value (IEEE 1800-2023 23.10): evaluated in the parent's scope at its own
// self-determined type; resolveParameter converts it to the child's declared type. A name keeps
// the constant's full value (aggregate, enum...). A bare '0 / '1 keeps its legacy 64-bit fill
// (0 / -1) until it takes the declared type as context (T3a.4d).
static ConstantValue evaluateParamOverride(const ExpressionSyntax* expr,
                                           const ParameterContext& evalCtx,
                                           const PackageRegistry& pkgRegistry,
                                           const slang::SourceManager& sm,
                                           const ConstScope& scope) {
    const ExpressionSyntax* stripped = expr;
    while (stripped->kind == SyntaxKind::ParenthesizedExpression) {
        stripped = stripped->as<ParenthesizedExpressionSyntax>().expression;
    }
    if (stripped->kind == SyntaxKind::IdentifierName) {
        std::string name(stripped->as<IdentifierNameSyntax>().identifier.valueText());
        return lookupConstantValue(name, evalCtx, pkgRegistry, scope, sm, *stripped);
    }
    if (stripped->kind == SyntaxKind::ScopedName) {
        const auto& scoped = stripped->as<ScopedNameSyntax>();
        if (isPackageScopedName(scoped) &&
            scoped.left->kind == SyntaxKind::IdentifierName &&
            scoped.right->kind == SyntaxKind::IdentifierName) {
            std::string pkgName(scoped.left->as<IdentifierNameSyntax>().identifier.valueText());
            std::string itemName(scoped.right->as<IdentifierNameSyntax>().identifier.valueText());
            auto pkgIt = pkgRegistry.find(pkgName);
            if (pkgIt == pkgRegistry.end()) {
                throw CompilerError("Unknown package: " + pkgName, resolveSourceLoc(*stripped, sm));
            }
            auto constantIt = pkgIt->second.constants.find(itemName);
            if (constantIt == pkgIt->second.constants.end()) {
                throw CompilerError(
                    "Unknown package constant: " + pkgName + "::" + itemName,
                    resolveSourceLoc(*stripped, sm));
            }
            return constantIt->second;
        }
    }
    if (stripped->kind == SyntaxKind::UnbasedUnsizedLiteralExpression) {
        return integerConstant(evaluateConstantExpr(expr, evalCtx, &pkgRegistry, scope, &sm));
    }
    try {
        switch (stripped->kind) {
            case SyntaxKind::ScopedName:
            case SyntaxKind::MemberAccessExpression:
            case SyntaxKind::IdentifierSelectName:
            case SyntaxKind::ElementSelectExpression:
                return namedConstantValue(stripped, evalCtx, pkgRegistry, scope, sm);
            default:
                break;
        }
        if (auto unpacked = evaluateUnpackedConstant(expr, evalCtx, &pkgRegistry, scope, &sm)) {
            return *unpacked;
        }
        ConstantValue value = evaluateConstant(expr, std::nullopt, evalCtx, &pkgRegistry, scope, &sm);
        // The evaluator takes a cast to an enum type as its base integer; an `E'(x)` override
        // is of that enum type (IEEE 1800-2023 6.19.3).
        if (stripped->kind == SyntaxKind::CastExpression) {
            const auto target = resolveCastTarget(
                *stripped->as<CastExpressionSyntax>().left, evalCtx, &pkgRegistry, scope, &sm);
            if (target.kind == CastTargetResolution::Kind::NamedType && target.type.isEnum()) {
                return ConstantValue::resizedBits(value, target.type);
            }
        }
        return value;
    } catch (const NotConstant& error) {
        if (error.loc) throw;
        throw NotConstant(error.what(), resolveSourceLoc(*expr, sm));
    } catch (const CompilerError& error) {
        if (error.loc) throw;
        throw CompilerError(error.what(), resolveSourceLoc(*expr, sm));
    }
}

// Slang uses the expression slot for an explicit data type or an ambiguous name.
static const DataTypeSyntax* parameterActualDataType(const ExpressionSyntax& expr) {
    switch (expr.kind) {
        case SyntaxKind::BitType:
        case SyntaxKind::LogicType:
        case SyntaxKind::RegType:
        case SyntaxKind::ByteType:
        case SyntaxKind::ShortIntType:
        case SyntaxKind::IntType:
        case SyntaxKind::LongIntType:
        case SyntaxKind::IntegerType:
        case SyntaxKind::TimeType:
        case SyntaxKind::ShortRealType:
        case SyntaxKind::RealType:
        case SyntaxKind::RealTimeType:
        case SyntaxKind::StringType:
        case SyntaxKind::CHandleType:
        case SyntaxKind::EventType:
        case SyntaxKind::VoidType:
        case SyntaxKind::Untyped:
        case SyntaxKind::PropertyType:
        case SyntaxKind::SequenceType:
        case SyntaxKind::NamedType:
        case SyntaxKind::StructType:
        case SyntaxKind::UnionType:
        case SyntaxKind::EnumType:
        case SyntaxKind::TypeReference:
        case SyntaxKind::VirtualInterfaceType:
        case SyntaxKind::ImplicitType:
            return &expr.as<DataTypeSyntax>();
        default:
            return nullptr;
    }
}

static Type resolveTypeParamOverride(const ExpressionSyntax& expr, const std::string& paramName,
                                     const ParameterContext& evalCtx, const PackageRegistry& pkgRegistry,
                                     const slang::SourceManager& sm, const ConstScope& scope) {
    if (const auto* dataType = parameterActualDataType(expr)) {
        return resolveType(*dataType, evalCtx, scope, &pkgRegistry, &sm);
    }
    switch (expr.kind) {
        case SyntaxKind::IdentifierName:
        case SyntaxKind::IdentifierSelectName:
        case SyntaxKind::ScopedName:
            return resolveNamedType(expr.as<NameSyntax>(), evalCtx, scope, &pkgRegistry, &sm);
        default:
            throw CompilerError("Type parameter '" + paramName + "' requires a data type",
                                resolveSourceLoc(expr, sm));
    }
}

InstanceParamOverrides parseParameterValueAssignment(
        const ParameterValueAssignmentSyntax& paramAssign,
        const UnresolvedModule& child,
        const ParameterContext& evalCtx,
        const PackageRegistry& pkgRegistry,
        const slang::SourceManager& sm,
        const ConstScope& scope) {
    InstanceParamOverrides result;
    std::set<std::string> seenTypeActuals;
    for (const auto* param : paramAssign.parameters) {
        if (param->kind == SyntaxKind::OrderedParamAssignment) {
            throw CompilerError(
                "Ordered parameter assignments not yet supported in instantiation",
                resolveSourceLoc(*param, sm));
        } else if (param->kind == SyntaxKind::NamedParamAssignment) {
            const auto& named = param->as<NamedParamAssignmentSyntax>();
            std::string paramName(named.name.valueText());
            const SourceLoc loc = resolveSourceLoc(*param, sm);
            const auto declares = [&](const UnresolvedParam& p) { return p.name == paramName; };
            const auto formal = std::find_if(child.parameters.begin(), child.parameters.end(), declares);
            if (formal == child.parameters.end()) {
                const bool isLocal =
                    std::any_of(child.localparams.begin(), child.localparams.end(), declares);
                throw CompilerError(
                    "Module '" + child.name + "' has no parameter '" + paramName + "'" +
                        (isLocal ? " to override: it is a localparam, which cannot be overridden"
                                 : ""),
                    loc);
            }
            if (formal->kind == UnresolvedParam::Kind::Type) {
                if (!seenTypeActuals.insert(paramName).second) {
                    throw CompilerError("Duplicate override for type parameter '" + paramName + "'", loc);
                }
                if (!named.expr) continue;  // .T() selects the child's default.
                if (child.is_external) {
                    throw CompilerError("Type parameter overrides on external modules are not supported",
                                        loc);
                }
                result.typeParams.emplace(paramName, resolveTypeParamOverride(
                    *named.expr, paramName, evalCtx, pkgRegistry, sm, scope));
                continue;
            }
            if (!named.expr) {
                throw CompilerError(
                    "Named parameter '" + paramName + "' has no value", loc);
            }
            if (parameterActualDataType(*named.expr)) {
                throw CompilerError("Value parameter '" + paramName + "' requires a value",
                                    resolveSourceLoc(*named.expr, sm));
            }
            result.valueParams.values[paramName] =
                evaluateParamOverride(named.expr, evalCtx, pkgRegistry, sm, scope);
            result.valueSites.emplace(paramName, resolveSourceLoc(*named.expr, sm));
        } else {
            throw CompilerError(
                "Unsupported parameter assignment kind: " +
                std::string(toString(param->kind)),
                resolveSourceLoc(*param, sm));
        }
    }
    return result;
}



static DFGNode* getOrCreateOutputPlaceholder(DFG& graph,
                                             ModuleInstanceBinding& binding,
                                             const std::string& portName,
                                             const std::string& leafName,
                                             const AggregatePath& path,
                                             const Type& leafType) {
    for (auto& out : binding.output_bindings) {
        if (out.port_name == portName && out.leaf_name == leafName) {
            return out.placeholder;
        }
    }
    auto* placeholder = graph.placeholderSignal("");
    placeholder->type = dfgWidthType(leafType);
    binding.output_bindings.push_back(ModuleInstanceOutputBinding{
        .port_name = portName,
        .leaf_name = leafName,
        .path = path,
        .placeholder = placeholder,
    });
    return placeholder;
}

static void bindInputPortLeaves(ModuleInstanceBinding& binding,
                                const ModuleNode& inputPort,
                                const ExprValue& value,
                                const std::optional<SourceLoc>& loc) {
    if (inputPort.binding.aggregate_leaves.size() != value.leaves.size()) {
        throw CompilerError("Input port connection leaf count mismatch", loc);
    }
    for (size_t i = 0; i < inputPort.binding.aggregate_leaves.size(); ++i) {
        const auto& leaf = inputPort.binding.aggregate_leaves[i];
        binding.inputs.push_back(ModuleInstanceInputBinding{
            .port_name = inputPort.name,
            .leaf_name = leaf.name,
            .path = leaf.path,
            .driver = DFGOutput(value.leaves[i]),
        });
    }
}

// Collects the selectors of an output-port connection target (`v[7:4]`, `s.f[3:0]`,
// `v3[2:1][1]`) in source order. Members and bases are resolved by the assignment path.
static void collectPortTargetSelectors(const ExpressionSyntax& expr,
                                       std::vector<const SelectorSyntax*>& out,
                                       const SourceLoc& loc) {
    switch (expr.kind) {
        case SyntaxKind::IdentifierName:
            return;
        case SyntaxKind::IdentifierSelectName:
            for (const auto* sel : expr.as<IdentifierSelectNameSyntax>().selectors)
                out.push_back(sel->selector);
            return;
        case SyntaxKind::ElementSelectExpression: {
            const auto& selectExpr = expr.as<ElementSelectExpressionSyntax>();
            collectPortTargetSelectors(*selectExpr.left, out, loc);
            out.push_back(selectExpr.select->selector);
            return;
        }
        case SyntaxKind::MemberAccessExpression:
            collectPortTargetSelectors(*expr.as<MemberAccessExpressionSyntax>().left, out, loc);
            return;
        case SyntaxKind::ScopedName: {
            const auto& scoped = expr.as<ScopedNameSyntax>();
            collectPortTargetSelectors(scoped.left->as<ExpressionSyntax>(), out, loc);
            if (scoped.right->kind == SyntaxKind::IdentifierSelectName)
                for (const auto* sel : scoped.right->as<IdentifierSelectNameSyntax>().selectors)
                    out.push_back(sel->selector);
            return;
        }
        default:
            throw CompilerError(
                "Unsupported output port connection target: " + std::string(toString(expr.kind)),
                loc);
    }
}

static void requireConstantPortSelector(const SelectorSyntax& sel, const std::string& portName,
                                        ResolutionContext& ctx, const SourceLoc& loc) {
    auto requireConst = [&](const ExpressionSyntax* e) {
        try {
            evaluateConstantExpr(e, ctx.params, ctx.sm, sel, &ctx.pkgRegistry, ctx.constScope());
        } catch (const NotConstant& e) {
            throw CompilerError(
                "Output port connection '" + portName +
                "' requires constant select indices: " + e.what(), loc);
        }
    };
    if (sel.kind == SyntaxKind::BitSelect) {
        requireConst(sel.as<BitSelectSyntax>().expr);
    } else if (sel.kind == SyntaxKind::SimpleRangeSelect ||
               sel.kind == SyntaxKind::AscendingRangeSelect ||
               sel.kind == SyntaxKind::DescendingRangeSelect) {
        const auto& range = sel.as<RangeSelectSyntax>();
        requireConst(range.left);
        requireConst(range.right);
    } else {
        throw CompilerError("Unsupported select kind on output port connection: " +
                            std::string(toString(sel.kind)), loc);
    }
}

static void connectOutputPortLeaves(DFG& graph,
                                    ModuleInstanceBinding& binding,
                                    const ModuleNode& outputPort,
                                    const std::string& parentBaseName,
                                    const Type& parentType,
                                    ResolutionContext& ctx,
                                    const std::optional<SourceLoc>& loc) {
    if (!sameAggregateStructTypedefShape(parentType, outputPort.type)) {
        throw CompilerError("whole-struct assignment requires matching typedef names", loc);
    }

    std::vector<AggregateLeafBinding> parentPlan;
    collectAggregateLeafPlan(parentType, parentBaseName, {}, parentPlan);
    if (parentPlan.size() != outputPort.binding.aggregate_leaves.size()) {
        throw CompilerError("Output port connection leaf count mismatch", loc);
    }

    for (size_t i = 0; i < outputPort.binding.aggregate_leaves.size(); ++i) {
        const auto& outLeaf = outputPort.binding.aggregate_leaves[i];
        const auto& parentLeaf = parentPlan[i];
        if (!aggregatePathEqual(outLeaf.path, parentLeaf.path)) {
            throw CompilerError("Output port connection leaf path mismatch", loc);
        }
        auto* placeholder = getOrCreateOutputPlaceholder(
            graph, binding, outputPort.name, outLeaf.name, outLeaf.path, outLeaf.leaf_type);
        placeholder->loc = loc;
        recordFullWrite(
            ctx, parentLeaf.name, loc,
            std::format("module-output:{}:{}", binding.instance_name, outputPort.name));
        if (auto* target = lookupTargetNode(ctx, parentLeaf.name)) {
            graph.connectDriver(target, DFGOutput(placeholder));
        } else {
            throw CompilerError("Cannot assign to undeclared: " + parentLeaf.name, loc);
        }
    }
}

// ============================================================================
// Interface support helpers
// ============================================================================

const UnresolvedModport* findModport(const UnresolvedInterface& iface,
                                            const std::string& modportName) {
    for (const auto& modport : iface.modports) {
        if (modport.name == modportName) return &modport;
    }
    return nullptr;
}

// Resolve an interface's parameters to concrete values: overrides win, then
// defaults (evaluated in the interface's own accumulating parameter scope).
// Parse #(...) parameter overrides at an interface instantiation. Supports
// both ordered (`#(16)`, zipped against declaration order) and named
// (`#(.W(16))`) assignments.
std::map<std::string, ConstantValue> parseInterfaceParamOverrides(
        const ParameterValueAssignmentSyntax* paramAssign,
        const UnresolvedInterface& iface,
        const ParameterContext& evalCtx,
        const PackageRegistry& pkgRegistry,
        const slang::SourceManager& sm,
        const ConstScope& scope) {
    std::map<std::string, ConstantValue> overrides;
    if (!paramAssign) return overrides;
    size_t position = 0;
    bool sawNamed = false;
    auto rejectTypeOverride = [&](const UnresolvedParam& formal, const SyntaxNode& syntax) {
        if (formal.kind == UnresolvedParam::Kind::Type) {
            throw CompilerError("overriding type parameter '" + formal.name + "' of interface '" +
                                iface.name + "' is not supported", resolveSourceLoc(syntax, sm));
        }
    };
    auto rejectLocalOverride = [&](const std::string& name, const SyntaxNode& syntax) {
        throw CompilerError("'" + name + "' is a localparam and cannot be overridden",
                            resolveSourceLoc(syntax, sm));
    };
    for (const auto* param : paramAssign->parameters) {
        if (param->kind == SyntaxKind::OrderedParamAssignment) {
            if (sawNamed) {
                throw CompilerError(
                    "Interface '" + iface.name +
                    "': ordered parameter assignments cannot follow named ones",
                    resolveSourceLoc(*param, sm));
            }
            while (position < iface.parameters.size() && iface.parameters[position].isLocalparam) {
                ++position;
            }
            if (position == iface.parameters.size()) {
                throw CompilerError(
                    "Too many parameter values for interface '" + iface.name + "'",
                    resolveSourceLoc(*param, sm));
            }
            const auto& ordered = param->as<OrderedParamAssignmentSyntax>();
            rejectTypeOverride(iface.parameters[position], ordered);
            overrides[iface.parameters[position].name] =
                evaluateParamOverride(ordered.expr, evalCtx, pkgRegistry, sm, scope);
            ++position;
        } else if (param->kind == SyntaxKind::NamedParamAssignment) {
            sawNamed = true;
            const auto& named = param->as<NamedParamAssignmentSyntax>();
            std::string pname(named.name.valueText());
            const auto formal = std::find_if(iface.parameters.begin(), iface.parameters.end(),
                                             [&](const auto& p) { return p.name == pname; });
            if (formal == iface.parameters.end()) {
                for (const auto* member : iface.body_decls) {
                    if (member->kind != SyntaxKind::ParameterDeclarationStatement) continue;
                    const auto& stmt = member->as<ParameterDeclarationStatementSyntax>();
                    for (const auto& bodyParam : extractParameter(stmt.parameter, {}, sm, true)) {
                        if (bodyParam.name == pname) rejectLocalOverride(pname, named);
                    }
                }
                throw CompilerError(
                    "Interface '" + iface.name + "' has no parameter '" + pname + "'",
                    resolveSourceLoc(*param, sm));
            }
            if (formal->isLocalparam) {
                throw CompilerError(
                    "Interface '" + iface.name + "' has no parameter '" + pname +
                    "' to override: it is a localparam, which cannot be overridden",
                    resolveSourceLoc(named, sm));
            }
            rejectTypeOverride(*formal, named);
            if (!named.expr) {
                throw CompilerError(
                    "Named parameter '" + pname + "' has no value",
                    resolveSourceLoc(*param, sm));
            }
            overrides[pname] = evaluateParamOverride(named.expr, evalCtx, pkgRegistry, sm, scope);
        } else {
            throw CompilerError(
                "Unsupported parameter assignment kind: " +
                std::string(toString(param->kind)),
                resolveSourceLoc(*param, sm));
        }
    }
    return overrides;
}

// A submodule's interface-typed ports, from the parent's perspective.
struct SubIfacePortInfo {
    const UnresolvedInterface* idef = nullptr;
    std::string interface_name;
    std::string modport_name;
    std::vector<Dimension> dimensions;
};
using SubIfacePortMap = std::map<std::string, SubIfacePortInfo>;

// The connection expression for an interface port must be a plain identifier
// naming a parent-scope interface instance or interface port (pass-through).
static std::string parseIfaceConnExpr(const ExpressionSyntax* expr,
                                      const std::string& portName,
                                      const std::optional<SourceLoc>& loc) {
    if (expr->kind == SyntaxKind::IdentifierName) {
        return std::string(expr->as<IdentifierNameSyntax>().identifier.valueText());
    }
    if (expr->kind == SyntaxKind::MemberAccessExpression ||
        expr->kind == SyntaxKind::ScopedName) {
        throw CompilerError(
            "Interface port '" + portName + "': connection-site modport selection "
            "is not supported; specify the modport at the port declaration "
            "(declaration-site modport only)", loc);
    }
    throw CompilerError(
        "Interface port '" + portName + "': connection must be a plain interface "
        "instance name (got " + std::string(toString(expr->kind)) + ")", loc);
}

// Validate the parent-side base of an interface connection and return its
// interface name (instance or pass-through port).
static std::string parentIfaceNameOrThrow(const ResolutionContext& ctx,
                                          const std::string& parentBase,
                                          const std::string& portName,
                                          const std::optional<SourceLoc>& loc) {
    if (const auto* inst = lookupIfaceInstanceView(ctx, parentBase)) {
        return inst->interface_name;
    }
    if (const auto* port = lookupIfacePortView(ctx, parentBase)) {
        return port->interface_name;
    }
    throw CompilerError(
        "Interface port '" + portName + "': connection '" + parentBase +
        "' does not name an interface instance or interface port in this module", loc);
}

// Wire an interface-typed port of a child instance member-by-member:
// child-input members get drivers from the parent-side member nodes; child
// output members drive the parent-side member nodes through placeholders.
static std::string namedInterfaceConnectionBase(const NamedPortConnectionSyntax& named,
                                                const std::string& portName,
                                                const slang::SourceManager& sm) {
    if (named.openParen.kind == slang::parsing::TokenKind::Unknown) return portName;
    if (!named.expr) {
        throw CompilerError("Interface port '" + portName + "' requires a connection expression",
                            resolveSourceLoc(named, sm));
    }
    const auto* expr = extractPortExpr(*named.expr);
    return parseIfaceConnExpr(expr, portName, resolveSourceLoc(*expr, sm));
}

static void resolveInterfacePortConnection(
        const std::string& portName, const std::string& parentBase,
        const std::optional<SourceLoc>& loc,
        DFG& graph, ModuleInstanceBinding& binding,
        Module& resolvedSub,
        const SubIfacePortInfo& info,
        ResolutionContext& ctx) {
    const std::string parentIfaceName = parentIfaceNameOrThrow(ctx, parentBase, portName, loc);
    if (parentIfaceName != info.interface_name) {
        throw CompilerError(
            "Interface port '" + portName + "' expects interface '" +
            info.interface_name + "' but '" + parentBase + "' is of interface '" +
            parentIfaceName + "'", loc);
    }

    const UnresolvedModport* modport = findModport(*info.idef, info.modport_name);
    if (!modport) {
        throw CompilerError(
            "Interface '" + info.interface_name + "' has no modport '" +
            info.modport_name + "'", loc);
    }
    std::map<std::string, bool> childDrives;
    for (const auto& [name, isOutput] : modport->member_is_output) {
        childDrives[name] = isOutput;
    }

    const auto* parentPort = lookupIfacePortView(ctx, parentBase);
    const auto* parentInst = lookupIfaceInstanceView(ctx, parentBase);
    const std::vector<Dimension>& parentDims =
        parentPort ? parentPort->dimensions : parentInst->dimensions;
    if (parentDims != info.dimensions) {
        throw CompilerError(
            "Interface port '" + portName + "' array dimensions do not match "
            "connection '" + parentBase + "'", loc);
    }

    auto wireMember = [&](const std::string& memberName, bool driven_by_child) {
        const std::string childNodeName = portName + "." + memberName;
        const std::string parentName = parentBase + "." + memberName;
        if (!driven_by_child) {
            auto* port = findInputNode(resolvedSub, childNodeName);
            if (!port) {
                throw CompilerError(
                    "Interface member input '" + childNodeName +
                    "' not found in submodule '" + resolvedSub.name + "'", loc);
            }
            ExprValue value = exprValueFromIdentifier(parentName, loc, ctx);
            if (port->type.isStruct() || !port->type.unpacked_dims.empty()) {
                bindInputPortLeaves(binding, *port, value, loc);
            } else {
                binding.inputs.push_back(ModuleInstanceInputBinding{
                    .port_name = childNodeName,
                    .leaf_name = childNodeName,
                    .path = {},
                    .driver = DFGOutput(value.scalar),
                });
            }
            if (ctx.domain_facts) {
                auto& facts = ctx.domain_facts->getOrCreate(ctx.occurrence);
                facts.child_input_connections.push_back(ChildInputConnectionFact{
                    .child_instance_path = appendInstancePath(
                        ctx.occurrence.instance_path, binding.instance_name),
                    .child_module_name = resolvedSub.name,
                    .child_port = childNodeName,
                    .expr_kind = ConnectionExprKind::SimpleIdentifier,
                    .parent_signal_name = parentName,
                    .diagnostic_expr_kind = "InterfaceMemberConnection",
                    .loc = loc,
                });
            }
        } else {
            auto* outputPort = findOutputNode(resolvedSub, childNodeName);
            if (!outputPort) {
                throw CompilerError(
                    "Interface member output '" + childNodeName +
                    "' not found in submodule '" + resolvedSub.name + "'", loc);
            }
            if (parentPort) {
                auto dirIt = parentPort->member_is_output.find(memberName);
                if (dirIt != parentPort->member_is_output.end() && !dirIt->second) {
                    throw CompilerError(
                        "Instance '" + binding.instance_name + "' drives interface "
                        "member '" + parentName + "', but modport '" +
                        parentPort->modport_name + "' of this module's interface "
                        "port '" + parentBase + "' marks it as an input", loc);
                }
            }
            if (outputPort->type.isStruct() || !outputPort->type.unpacked_dims.empty()) {
                const Type* parentType = lookupDeclaredType(parentName, ctx, loc);
                if (!parentType) {
                    throw CompilerError(
                        "Cannot find signal '" + parentName + "' for output port connection", loc);
                }
                connectOutputPortLeaves(graph, binding, *outputPort, parentName, *parentType, ctx, loc);
            } else {
                auto* placeholder = getOrCreateOutputPlaceholder(
                    graph, binding, childNodeName, childNodeName, {}, outputPort->type);
                placeholder->loc = loc;
                recordFullWrite(
                    ctx, parentName, loc,
                    std::format("module-output:{}:{}", binding.instance_name, childNodeName));
                auto* target = lookupTargetNode(ctx, parentName);
                if (!target) {
                    throw CompilerError(
                        "Cannot drive interface member '" + parentName + "'", loc);
                }
                graph.connectDriver(target, DFGOutput(placeholder));
            }
        }
    };

    // Interface's own input ports are read-only for every connected module.
    for (const auto& port : info.idef->input_ports) wireMember(port.name, false);
    for (const auto& sig : info.idef->signal_decls) wireMember(sig.name, childDrives.at(sig.name));
}

// Scalar (non-aggregate) input port connection, shared by `.x(expr)`, `.x` and `.*`.
// IEEE 1800-2023 23.3.3: an explicit actual is assigned to the port, so it is sized in the port's
// type context and converted to it. 23.3.2.3 / 23.3.2.4: an implicit `.x` / `.*` connection
// (expr == nullptr, `implicitDriver` is the same-named signal) requires equivalent types, so a
// width mismatch is an error rather than a conversion.
static DFGNode* buildScalarInputDriver(const ExpressionSyntax* expr, DFGNode* implicitDriver,
                                       const ModuleNode& port, const std::string& portName,
                                       const std::optional<SourceLoc>& loc,
                                       ResolutionContext& ctx) {
    if (!expr) {
        if (!implicitDriver)
            throw CompilerError("[BUG] implicit input connection '" + portName + "' has no driver", loc);
        if (implicitDriver->hasType() && implicitDriver->type->width != port.type.width)
            throw CompilerError(
                "Implicit port connection of input port '" + portName + "' (width " +
                std::to_string(port.type.width) + ") to a signal of width " +
                std::to_string(implicitDriver->type->width) +
                ": implicit .name / .* connections require equivalent types (IEEE 1800-2023 "
                "23.3.2.3); use an explicit connection", loc);
        return implicitDriver;
    }
    ExprValue value;
    if (port.type.isEnum()) {
        // An enum port accepts an integral actual as before (no enum assignment check here);
        // width and sign still follow the port.
        const Type portInt = Type::makeInteger(port.type.width, port.type.integralSigned());
        value = isContextChainRoot(expr) ? buildScalarInContext(expr, portInt, ctx)
                                         : buildScalarExprValue(expr, ctx);
        const bool valueSigned = value.type.isSigned();
        value = convertScalarWidth(std::move(value), port.type.width, valueSigned, ctx, loc);
    } else {
        value = buildValueForTargetType(expr, port.type, ctx, loc);
    }
    if (!value.scalar || value.scalar->type->width != port.type.width)
        throw CompilerError(
            "Input port '" + portName + "' connection could not be converted to the "
            "port width " + std::to_string(port.type.width), loc);
    return value.scalar;
}

// Scalar (non-aggregate) output port driving the parent net `netName`, shared by `.x(net)`, `.x`
// and `.*`. IEEE 1800-2023 23.3.3: the port is the source of an assignment to the net, so the value
// is truncated to the net's width or extended by the PORT's sign; a packed-struct net is driven
// through its field leaves. An implicit connection requires equal widths (23.3.2.3).
static void connectScalarOutputToNet(DFG& graph, ModuleInstanceBinding& binding,
                                     const ModuleNode& outputPort, const std::string& netName,
                                     bool implicit, const std::optional<SourceLoc>& loc,
                                     ResolutionContext& ctx) {
    const std::string& portName = outputPort.name;
    auto* placeholder = getOrCreateOutputPlaceholder(
        graph, binding, portName, portName, {}, outputPort.type);
    placeholder->loc = loc;
    const std::string origin =
        std::format("module-output:{}:{}", binding.instance_name, portName);

    const Type* parentType = lookupDeclaredType(netName, ctx, loc);
    if (parentType && parentType->isStruct() && !parentType->isPackedStruct()) {
        throw CompilerError("output port '" + portName + "' is an integral value and cannot drive unpacked struct '" +
                                parentType->structInfo().type_name + "' '" + netName +
                                "' (IEEE 1800-2023 7.2.1)",
                            loc);
    }
    std::optional<Type> netType;  // the net viewed as one integral vector
    if (parentType && parentType->isPackedStruct())
        netType = Type::makeInteger(parentType->width, false);
    else if (parentType && !parentType->isStruct() && parentType->unpacked_dims.empty() &&
             parentType->width > 0)
        netType = *parentType;

    auto notDrivable = [&]() {
        return CompilerError(
            "Output port '" + portName + "' is connected to '" + netName +
            "', which is not a drivable net or variable in the parent (for example, a parent "
            "input port)", loc);
    };

    DFGNode* driven = placeholder;
    if (netType) {
        if (implicit && netType->width != outputPort.type.width)
            throw CompilerError(
                "Implicit port connection of output port '" + portName + "' (width " +
                std::to_string(outputPort.type.width) + ") to signal '" + netName + "' of width " +
                std::to_string(netType->width) +
                ": implicit .name / .* connections require equivalent types (IEEE 1800-2023 "
                "23.3.2.3); use an explicit connection", loc);
        driven = coerceAssignmentExprToWidth(
            ctx, ExprValue{.type = outputPort.type, .scalar = placeholder,
                           .leaves = {}, .leaf_paths = {}},
            *netType, loc).scalar;
    }

    if (parentType && parentType->isPackedStruct()) {
        // Reinterpret the scalar port output into the struct's field signals via SLICE nodes,
        // mirroring buildAggregateLeavesFromScalar on the input side.
        ExprValue aggrValue = buildAggregateLeavesFromScalar(
            ExprValue{.type = *netType, .scalar = driven, .leaves = {}, .leaf_paths = {}},
            *parentType, ctx, loc);
        std::vector<AggregateLeafBinding> plan;
        collectAggregateLeafPlan(*parentType, netName, {}, plan);
        for (size_t i = 0; i < plan.size(); ++i) {
            recordFullWrite(ctx, plan[i].name, loc, origin);
            auto* target = lookupTargetNode(ctx, plan[i].name);
            if (!target) throw notDrivable();
            graph.connectDriver(target, DFGOutput(aggrValue.leaves[i]));
        }
    } else {
        recordFullWrite(ctx, netName, loc, origin);
        auto* target = lookupTargetNode(ctx, netName);
        if (!target) throw notDrivable();
        graph.connectDriver(target, DFGOutput(driven));
    }
}

void resolveNamedPortConnection(
        const NamedPortConnectionSyntax& named,
        DFG& graph, ModuleInstanceBinding& binding,
        Module& resolvedSub,
        const std::set<std::string>& subInputNames,
        const std::set<std::string>& subOutputNames,
        const SubIfacePortMap& subIfacePorts,
        ResolutionContext& ctx) {

    // Extract port name
    std::string portName(named.name.valueText());

    if (auto ifIt = subIfacePorts.find(portName); ifIt != subIfacePorts.end()) {
        resolveInterfacePortConnection(portName, namedInterfaceConnectionBase(named, portName, ctx.sm),
                                       resolveSourceLoc(named, ctx.sm), graph, binding,
                                       resolvedSub, ifIt->second, ctx);
        return;
    }

    // Check if input
    if (subInputNames.contains(portName)) {
        if (!named.expr) {
            if (named.openParen.kind != slang::parsing::TokenKind::Unknown)
                throw CompilerError(
                    "Input port '" + portName + "' requires a connection expression",
                    resolveSourceLoc(named, ctx.sm));
            // .portName (no parens) = implicit connection to same-named signal
            auto* port = findInputNode(resolvedSub, portName);
            if (!port) throw CompilerError("Input port '" + portName + "' not found");
            if (port->type.isStruct() || !port->type.unpacked_dims.empty())
                throw CompilerError(
                    "Implicit port connection for aggregate input port '" + portName + "' not supported",
                    resolveSourceLoc(named, ctx.sm));
            auto* driver = lookupNamedNodeInModule(ctx, portName);
            if (!driver) throw CompilerError(
                "Cannot find signal '" + portName + "' for implicit port connection",
                resolveSourceLoc(named, ctx.sm));
            binding.inputs.push_back(ModuleInstanceInputBinding{
                .port_name = portName,
                .leaf_name = portName,
                .path = {},
                .driver = DFGOutput(buildScalarInputDriver(
                    nullptr, driver, *port, portName, resolveSourceLoc(named, ctx.sm), ctx)),
            });
            if (ctx.domain_facts) {
                auto& facts = ctx.domain_facts->getOrCreate(ctx.occurrence);
                facts.child_input_connections.push_back(ChildInputConnectionFact{
                    .child_instance_path = appendInstancePath(
                        ctx.occurrence.instance_path, binding.instance_name),
                    .child_module_name = resolvedSub.name,
                    .child_port = portName,
                    .expr_kind = ConnectionExprKind::SimpleIdentifier,
                    .parent_signal_name = portName,
                    .diagnostic_expr_kind = "ImplicitPortConnection",
                    .loc = resolveSourceLoc(named, ctx.sm),
                });
            }
            return;
        }
        auto* expr = extractPortExpr(*named.expr);
        auto* port = findInputNode(resolvedSub, portName);
        if (!port) throw CompilerError("Input port '" + portName + "' not found");

        if (port->type.isStruct() || !port->type.unpacked_dims.empty()) {
            ExprValue value = buildValueForTargetType(
                expr, port->type, ctx, resolveSourceLoc(*expr, ctx.sm));
            bindInputPortLeaves(binding, *port, value, resolveSourceLoc(*expr, ctx.sm));
        } else {
            // The parent driver has exactly the port's width (dfg_inline substitutes it for the
            // child INPUT).
            DFGNode* driver = buildScalarInputDriver(
                expr, nullptr, *port, portName, resolveSourceLoc(*expr, ctx.sm), ctx);
            binding.inputs.push_back(ModuleInstanceInputBinding{
                .port_name = portName,
                .leaf_name = portName,
                .path = {},
                .driver = DFGOutput(driver),
            });
        }
        if (ctx.domain_facts) {
            auto& facts = ctx.domain_facts->getOrCreate(ctx.occurrence);
            ChildInputConnectionFact connFact{
                .child_instance_path = appendInstancePath(ctx.occurrence.instance_path, binding.instance_name),
                .child_module_name = resolvedSub.name,
                .child_port = portName,
                .expr_kind = expr->kind == SyntaxKind::IdentifierName
                    ? ConnectionExprKind::SimpleIdentifier
                    : ConnectionExprKind::UnsupportedExpression,
                .parent_signal_name = std::nullopt,
                .diagnostic_expr_kind = std::string(toString(expr->kind)),
                .loc = resolveSourceLoc(*expr, ctx.sm),
            };
            if (expr->kind == SyntaxKind::IdentifierName) {
                connFact.parent_signal_name =
                    std::string(expr->as<IdentifierNameSyntax>().identifier.valueText());
            }
            facts.child_input_connections.push_back(std::move(connFact));
        }
    } else if (subOutputNames.contains(portName)) {
        if (!named.expr) {
            if (named.openParen.kind != slang::parsing::TokenKind::Unknown) return;  // .portName() = explicitly unconnected
            // .portName (no parens) = implicit connection to same-named signal
            auto* outputPort = findOutputNode(resolvedSub, portName);
            if (!outputPort) throw CompilerError("Output port '" + portName + "' not found");
            auto loc = resolveSourceLoc(named, ctx.sm);
            if (outputPort->type.isStruct() || !outputPort->type.unpacked_dims.empty()) {
                const Type* parentType = lookupDeclaredType(portName, ctx, loc);
                if (!parentType) {
                    throw CompilerError(
                        "Cannot find signal '" + portName + "' for output port connection", loc);
                }
                connectOutputPortLeaves(graph, binding, *outputPort, portName, *parentType, ctx, loc);
                return;
            }
            connectScalarOutputToNet(graph, binding, *outputPort, portName, true, loc, ctx);
            return;
        }
        auto* expr = extractPortExpr(*named.expr);
        auto* outputPort = findOutputNode(resolvedSub, portName);
        if (!outputPort) throw CompilerError("Output port '" + portName + "' not found");
        std::string connectName;
        if ((outputPort->type.isStruct() || !outputPort->type.unpacked_dims.empty()) &&
            expr->kind == SyntaxKind::IdentifierName) {
            connectName = std::string(expr->as<IdentifierNameSyntax>().identifier.valueText());
            auto eloc = resolveSourceLoc(*expr, ctx.sm);
            const Type* parentType = lookupDeclaredType(connectName, ctx, eloc);
            if (!parentType) {
                throw CompilerError(
                    "Cannot find signal '" + connectName + "' for output port connection", eloc);
            }
            connectOutputPortLeaves(graph, binding, *outputPort, connectName, *parentType, ctx, eloc);
            return;
        } else if (expr->kind == SyntaxKind::IdentifierName) {
            connectName = std::string(expr->as<IdentifierNameSyntax>().identifier.valueText());
            auto eloc = resolveSourceLoc(*expr, ctx.sm);
            connectScalarOutputToNet(graph, binding, *outputPort, connectName, false, eloc, ctx);
            return;
        } else if (expr->kind == SyntaxKind::IdentifierSelectName ||
                   expr->kind == SyntaxKind::ElementSelectExpression ||
                   expr->kind == SyntaxKind::MemberAccessExpression ||
                   expr->kind == SyntaxKind::ScopedName) {
            auto eloc = resolveSourceLoc(*expr, ctx.sm);
            // A port connection is a continuous assignment of the port to the target
            // (IEEE 1800-2023 23.3.3): selects must be constant.
            std::vector<const SelectorSyntax*> selectors;
            collectPortTargetSelectors(*expr, selectors, eloc);
            for (const SelectorSyntax* sel : selectors)
                requireConstantPortSelector(*sel, portName, ctx, eloc);

            // Selecting an element of a parent that has element leaves (packed array of
            // structs, unpacked array): if the element is a struct or itself has element
            // leaves, connect all of its leaves.
            if (expr->kind == SyntaxKind::IdentifierSelectName) {
                auto& isel = expr->as<IdentifierSelectNameSyntax>();
                std::string baseName(isel.identifier.valueText());
                bool allBitSelects = true;
                for (const auto* sel : isel.selectors)
                    allBitSelects = allBitSelects && sel->selector &&
                                    sel->selector->kind == SyntaxKind::BitSelect;
                const Type* declared = lookupDeclaredType(baseName, ctx, eloc);
                if (allBitSelects && declared && declared->hasElementLeaves()) {
                    Type elem = *declared;
                    std::string elemBase = baseName;
                    bool ok = true;
                    for (const SelectorSyntax* sel : selectors) {
                        const auto& bitExpr = sel->as<BitSelectSyntax>().expr;
                        const int64_t i = evaluateConstantExpr(
                            bitExpr, ctx.params, ctx.sm, *sel, &ctx.pkgRegistry, ctx.constScope());
                        if (!elem.hasElementLeaves()) { ok = false; break; }
                        const Dimension& dim = elem.outerDim();
                        const int64_t lo = std::min(dim.left, dim.right);
                        const int64_t hi = std::max(dim.left, dim.right);
                        if (i < lo || i > hi)
                            throw CompilerError(
                                "Select index " + std::to_string(i) + " on '" + baseName +
                                "' is out of bounds [" + std::to_string(dim.left) + ":" +
                                std::to_string(dim.right) + "]", eloc);
                        elem = elem.elementType();
                        elemBase += "[" + std::to_string(i) + "]";
                    }
                    if (ok && (elem.isSingleStruct() || elem.hasElementLeaves())) {
                        if (!outputPort->type.isStruct() && outputPort->type.unpacked_dims.empty() &&
                                !elem.isPackedStruct())
                            throw CompilerError(
                                "Output port '" + portName + "' is not an aggregate but '" +
                                elemBase + "' is", eloc);
                        connectOutputPortLeaves(graph, binding, *outputPort, elemBase, elem, ctx, eloc);
                        return;
                    }
                }
            }

            // Any other target is driven exactly like the left side of an assignment: the
            // placeholder is the value, and member / unpacked / packed selects resolve
            // through the assignment path (SelectPath for packed offsets).
            if (ctx.in_procedural_block)
                throw CompilerError(
                    "Output port connection '" + portName +
                    "' elaborated inside a procedural block", eloc);
            ExprValue value{.type = outputPort->type, .scalar = nullptr,
                            .leaves = {}, .leaf_paths = {}};
            if (!outputPort->type.unpacked_dims.empty()) {
                for (const auto& leaf : outputPort->binding.aggregate_leaves) {
                    auto* placeholder = getOrCreateOutputPlaceholder(
                        graph, binding, portName, leaf.name, leaf.path, leaf.leaf_type);
                    placeholder->loc = eloc;
                    value.leaves.push_back(placeholder);
                    value.leaf_types.push_back(leaf.leaf_type);
                }
            } else {
                value.scalar = getOrCreateOutputPlaceholder(
                    graph, binding, portName, portName, {}, outputPort->type);
                value.scalar->loc = eloc;
            }
            const std::string oldOrigin = ctx.current_write_origin;
            ctx.current_write_origin = std::format(
                "module-output:{}:{}", binding.instance_name, portName);
            // A stale is_sequential from an earlier always block must not make this a flop write.
            const bool oldSequential = ctx.is_sequential;
            ctx.is_sequential = false;
            try {
                resolveAssignToTarget(expr, value, eloc, ctx);
            } catch (...) {
                ctx.current_write_origin = oldOrigin;
                ctx.is_sequential = oldSequential;
                throw;
            }
            ctx.current_write_origin = oldOrigin;
            ctx.is_sequential = oldSequential;
            return;
        } else {
            throw CompilerError(
                "Only simple identifier expressions supported for output port connections",
                resolveSourceLoc(*expr, ctx.sm));
        }
    } else {
        throw CompilerError(
            "Port name '" + portName + "' not found in submodule inputs or outputs");
    }
}

void resolveWildcardPortConnection(
        DFG& graph, ModuleInstanceBinding& binding,
        Module& resolvedSub,
        const std::set<std::string>& subInputNames,
        const std::set<std::string>& subOutputNames,
        const std::set<std::string>& explicitPorts,
        ResolutionContext& ctx) {
    // IEEE 1800-2023 23.3.2.4: `.*` connects each port to the same-named signal in
    // the instantiating scope; ports connected explicitly in the same instance
    // keep their explicit connection. Mate has no input port defaults, so an input
    // without a same-named signal is an error.
    forEachInputNode(resolvedSub, [&](const ModuleNode& inp) {
        const std::string& name = inp.name;
        if (!subInputNames.contains(name) || explicitPorts.contains(name)) return;
        if (inp.type.isStruct() || !inp.type.unpacked_dims.empty()) {
            if (!lookupDeclaredType(name, ctx, binding.loc)) {
                throw CompilerError(
                    "Implicit port connection '.*': input port '" + name + "' of '" +
                    resolvedSub.name + "' has no same-named signal in the instantiating scope",
                    binding.loc);
            }
            ExprValue value = exprValueFromIdentifier(name, binding.loc, ctx);
            bindInputPortLeaves(binding, inp, value, binding.loc);
        } else {
            auto* driver = lookupNamedNodeInModule(ctx, name);
            if (!driver) {
                throw CompilerError(
                    "Implicit port connection '.*': input port '" + name + "' of '" +
                    resolvedSub.name + "' has no same-named signal in the instantiating scope",
                    binding.loc);
            }
            binding.inputs.push_back(ModuleInstanceInputBinding{
                .port_name = name,
                .leaf_name = name,
                .path = {},
                .driver = DFGOutput(buildScalarInputDriver(
                    nullptr, driver, inp, name, binding.loc, ctx)),
            });
            if (ctx.domain_facts) {
                auto& facts = ctx.domain_facts->getOrCreate(ctx.occurrence);
                facts.child_input_connections.push_back(ChildInputConnectionFact{
                    .child_instance_path = appendInstancePath(ctx.occurrence.instance_path, binding.instance_name),
                    .child_module_name = resolvedSub.name,
                    .child_port = name,
                    .expr_kind = ConnectionExprKind::SimpleIdentifier,
                    .parent_signal_name = name,
                    .diagnostic_expr_kind = std::string(toString(SyntaxKind::IdentifierName)),
                    .loc = binding.loc,
                });
            }
        }
    });
    forEachOutputNode(resolvedSub, [&](const ModuleNode& out) {
        const std::string& name = out.name;
        if (!subOutputNames.contains(name) || explicitPorts.contains(name)) return;
        if (out.type.isStruct() || !out.type.unpacked_dims.empty()) {
            const Type* parentType = lookupDeclaredType(name, ctx, binding.loc);
            if (!parentType) {
                throw CompilerError(
                    "Cannot find signal '" + name + "' for output port connection", binding.loc);
            }
            connectOutputPortLeaves(graph, binding, out, name, *parentType, ctx, binding.loc);
            return;
        }
        if (!lookupDeclaredType(name, ctx, binding.loc) && !lookupTargetNode(ctx, name)) {
            throw CompilerError(
                "Implicit port connection '.*': output port '" + name + "' of '" +
                resolvedSub.name + "' has no same-named signal in the instantiating scope",
                binding.loc);
        }
        connectScalarOutputToNet(graph, binding, out, name, true, binding.loc, ctx);
    });
}

void resolvePortConnection(
        const PortConnectionSyntax* conn,
        DFG& graph, ModuleInstanceBinding& binding,
        Module& resolvedSub,
        const std::set<std::string>& subInputNames,
        const std::set<std::string>& subOutputNames,
        const SubIfacePortMap& subIfacePorts,
        const std::set<std::string>& explicitPorts,
        ResolutionContext& ctx) {
    switch (conn->kind) {
        case SyntaxKind::NamedPortConnection:
            resolveNamedPortConnection(conn->as<NamedPortConnectionSyntax>(),
                                       graph, binding, resolvedSub,
                                       subInputNames, subOutputNames,
                                       subIfacePorts,
                                       ctx);
            break;
        case SyntaxKind::WildcardPortConnection: {
            const auto loc = resolveSourceLoc(*conn, ctx.sm);
            for (const auto& [name, info] : subIfacePorts) {
                if (!explicitPorts.contains(name)) {
                    resolveInterfacePortConnection(name, name, loc, graph, binding,
                                                   resolvedSub, info, ctx);
                }
            }
            resolveWildcardPortConnection(graph, binding, resolvedSub, subInputNames,
                                          subOutputNames, explicitPorts, ctx);
            break;
        }
        default:
            throw CompilerError(
                "Unsupported port connection kind: " + std::string(toString(conn->kind)));
    }
}

void instantiateSubmoduleInstance(
        const UnresolvedModule& unresolvedSubmodule,
        const std::string& submoduleName,
        const HierarchicalInstanceSyntax& instanceSyntax,
        const std::string& effectiveInstanceName,
        const InstanceParamOverrides& overrides,
        const InstancePath& childOccurrencePath,
        ResolutionContext& ctx) {
    SubIfacePortMap subIfacePorts;
    for (const auto& ip : unresolvedSubmodule.interfacePorts) {
        auto it = ctx.interfaceLookup->find(ip.interface_name);
        if (it == ctx.interfaceLookup->end()) {
            throw CompilerError(
                "Module '" + submoduleName + "': unknown interface '" +
                ip.interface_name + "' for port '" + ip.port_name + "'");
        }
        subIfacePorts.emplace(ip.port_name, SubIfacePortInfo{
            .idef = it->second,
            .interface_name = ip.interface_name,
            .modport_name = ip.modport_name,
            .dimensions = {},
        });
    }

    // Interface ports make the child implicitly generic: its effective
    // parameter signature includes each interface port's parameters, whose
    // values flow in from the connected parent-side interface. Inject them as
    // qualified names ("<port>.<param>") before resolving the child.
    std::set<std::string> explicitPorts;
    const PortConnectionSyntax* wildcard = nullptr;
    for (const auto* conn : instanceSyntax.connections) {
        if (conn->kind == SyntaxKind::NamedPortConnection)
            explicitPorts.emplace(conn->as<NamedPortConnectionSyntax>().name.valueText());
        else if (conn->kind == SyntaxKind::WildcardPortConnection)
            wildcard = conn;
    }
    ParameterContext effectiveCtx = overrides.valueParams;
    auto forwardParams = [&](const std::string& portName, const SubIfacePortInfo& info,
                             const std::string& parentBase, const std::optional<SourceLoc>& loc) {
        const auto parentName = parentIfaceNameOrThrow(ctx, parentBase, portName, loc);
        if (parentName != info.interface_name) {
            throw CompilerError(
                "Interface port '" + portName + "' expects interface '" +
                info.interface_name + "' but '" + parentBase + "' is of interface '" +
                parentName + "'", loc);
        }
        if (const auto* inst = lookupIfaceInstanceView(ctx, parentBase)) {
            for (const auto& [pname, value] : inst->param_values) {
                effectiveCtx.values[portName + "." + pname] = value;
            }
        } else {
            // Pass-through of this module's own interface port: forward its
            // qualified parameter values under the child port's name.
            for (const auto& p : info.idef->parameters) {
                if (p.isLocalparam || p.kind == UnresolvedParam::Kind::Type) continue;
                auto it = ctx.params.values.find(parentBase + "." + p.name);
                if (it == ctx.params.values.end()) {
                    throw CompilerError(
                        "Interface parameter '" + parentBase + "." + p.name +
                        "' not found in parent context", loc);
                }
                effectiveCtx.values[portName + "." + p.name] = it->second;
            }
        }
    };
    for (const auto* conn : instanceSyntax.connections) {
        if (conn->kind != SyntaxKind::NamedPortConnection) continue;
        const auto& named = conn->as<NamedPortConnectionSyntax>();
        const std::string portName(named.name.valueText());
        if (const auto it = subIfacePorts.find(portName); it != subIfacePorts.end()) {
            forwardParams(portName, it->second, namedInterfaceConnectionBase(named, portName, ctx.sm),
                          resolveSourceLoc(named, ctx.sm));
        }
    }
    if (wildcard) {
        const auto loc = resolveSourceLoc(*wildcard, ctx.sm);
        for (const auto& [name, info] : subIfacePorts) {
            if (!explicitPorts.contains(name)) forwardParams(name, info, name, loc);
        }
    }

    // The child evaluates its port dimensions with its resolved header defaults and overrides.
    InterfacePortDimensions interfacePortDimensions;
    auto resolvedSub = resolveModule(unresolvedSubmodule, effectiveCtx,
                                     ctx.moduleLookup, *ctx.interfaceLookup, ctx.sm,
                                     ctx.pkgRegistry,
                                     childOccurrencePath, ctx.top_module_name,
                                     ctx.domain_facts, ctx.lang_meta,
                                     ctx.allow_flop_initial_values, &overrides.valueSites,
                                     overrides.typeParams, &interfacePortDimensions);
    for (auto& [name, info] : subIfacePorts) {
        info.dimensions = std::move(interfacePortDimensions.at(name));
    }

    std::set<std::string> subInputNames, subOutputNames;
    forEachInputNode(resolvedSub, [&](const ModuleNode& inp) { subInputNames.insert(inp.name); });
    forEachOutputNode(resolvedSub, [&](const ModuleNode& out) { subOutputNames.insert(out.name); });
    // Interface member nodes are wired through the interface-port path, not by
    // their individual (dotted) port names.
    for (const auto& [portName, info] : subIfacePorts) {
        std::erase_if(subInputNames, [&](const std::string& n) {
            return n.starts_with(portName + ".");
        });
        std::erase_if(subOutputNames, [&](const std::string& n) {
            return n.starts_with(portName + ".");
        });
    }

    ModuleInstanceBinding binding{
        .instance_name = effectiveInstanceName,
        .module_type = submoduleName,
        .inputs = {},
        .output_bindings = {},
        .loc = resolveSourceLoc(instanceSyntax, ctx.sm),
    };

    for (const auto* conn : instanceSyntax.connections) {
        resolvePortConnection(conn, ctx.graph, binding,
                              resolvedSub, subInputNames, subOutputNames,
                              subIfacePorts, explicitPorts, ctx);
    }

    // An external module's ports are the model boundary, so every one of them
    // must be wired. An unconnected input port would otherwise leave its sink
    // undriven and surface much later as a cryptic validateStrictLiveDFG
    // failure; an unconnected output port would create a boundary source that
    // nothing reads.
    if (resolvedSub.external) {
        std::set<std::string> connectedInputs, connectedOutputs;
        for (const auto& in : binding.inputs) connectedInputs.insert(in.port_name);
        for (const auto& out : binding.output_bindings) connectedOutputs.insert(out.port_name);
        forEachNamedValueNode(resolvedSub, [&](const ModuleNode& port) {
            const bool connected = isInputNode(port) ? connectedInputs.contains(port.name)
                                                     : connectedOutputs.contains(port.name);
            if (!connected) {
                throw CompilerError(std::format(
                    "External module '{}' instance '{}': port '{}' is not connected; "
                    "every port of an external module must be wired",
                    resolvedSub.name, effectiveInstanceName, port.name),
                    binding.loc);
            }
        });
    }

    resolvedSub.instance_name = effectiveInstanceName;
    resolvedSub.instance_loc = binding.loc;
    ctx.thisModule->instance_bindings.push_back(std::move(binding));
    ctx.thisModule->hierarchyInstantiation.push_back(std::move(resolvedSub));
}

} // namespace mate
