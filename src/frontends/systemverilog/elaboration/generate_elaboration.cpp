#include "frontends/systemverilog/elaboration/generate_elaboration.h"
#include "mateir/type_rules.h"

#include "frontends/systemverilog/elaboration/access_path.h"
#include "frontends/systemverilog/elaboration/hierarchy_elaboration.h"
#include "frontends/systemverilog/elaboration/constant_eval.h"
#include "frontends/systemverilog/elaboration/elaboration_internal.h"
#include "frontends/systemverilog/elaboration/expr_build.h"
#include "frontends/systemverilog/elaboration/expr_types.h"
#include "frontends/systemverilog/passes/type_propagation.h"
#include "frontends/systemverilog/elaboration/type_resolve.h"
#include "frontends/systemverilog/syntax_helpers.h"
#include "util/source_loc_resolve.h"

#include "slang/syntax/AllSyntax.h"
#include "slang/syntax/SyntaxKind.h"

#include <algorithm>
#include <cstdint>
#include <format>
#include <iostream>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

using namespace slang::syntax;

namespace mate {

// A genvar is a 32-bit signed integer (IEEE 1800-2023 27.4, 6.20.2).
static const Type genvarType = Type::makeInteger(32, true, {{31, 0}});

// A generate loop's initial genvar value: its initializer converted to the genvar type in
// assignment context.
static ConstantValue genvarInitialValue(const LoopGenerateSyntax& loopGen,
                                        const ParameterContext& ctx,
                                        const PackageRegistry& pkgRegistry,
                                        const ConstScope& scope,
                                        const slang::SourceManager& sm) {
    try {
        requireConstantExpression(loopGen.initialExpr, ctx, &pkgRegistry, scope, &sm, &genvarType);
        return ConstantValue::resizedBits(
            evaluateConstant(loopGen.initialExpr, genvarType, ctx, &pkgRegistry, scope, &sm),
            genvarType);
    } catch (const CompilerError& error) {
        if (error.loc) throw;
        throw CompilerError(error.what(), resolveSourceLoc(loopGen, sm));
    }
}

// The block a generate case selects: the first item equal to the selector, else the default
// (null when neither). IEEE 1800-2023 §12.5 / §11.8.1: the selector and every item are one shared
// context (max self width; signed only if all are signed, ieee::compareContext), and each is
// evaluated in it before the bit-vector comparison.
static const MemberSyntax* selectCaseGenerateBlock(const CaseGenerateSyntax& caseGen,
                                                   const ParameterContext& params,
                                                   const slang::SourceManager& sm,
                                                   const PackageRegistry* pkgRegistry,
                                                   const ConstScope& scope) {
    requireConstantExpression(caseGen.condition, params, pkgRegistry, scope, &sm);
    Type context = constantSelfType(caseGen.condition, params, pkgRegistry, scope, &sm);
    for (const auto* item : caseGen.items) {
        if (item->kind != SyntaxKind::StandardCaseItem) continue;
        for (const auto* e : item->as<StandardCaseItemSyntax>().expressions) {
            requireConstantExpression(e, params, pkgRegistry, scope, &sm);
            context = ieee::compareContext(
                "case", context, constantSelfType(e, params, pkgRegistry, scope, &sm),
                resolveSourceLoc(*e, sm));
        }
    }
    const auto valueOf = [&](const ExpressionSyntax* e) {
        return evaluateConstantAt(e, context.packedElementWidth(), isSigned(context), params, pkgRegistry,
                                  scope, &sm);
    };
    const BitVectorValue selector = valueOf(caseGen.condition);
    const MemberSyntax* defaultBlock = nullptr;
    for (const auto* item : caseGen.items) {
        if (item->kind == SyntaxKind::DefaultCaseItem) {
            defaultBlock =
                static_cast<const MemberSyntax*>(item->as<DefaultCaseItemSyntax>().clause.get());
        } else if (item->kind == SyntaxKind::StandardCaseItem) {
            const auto& stdItem = item->as<StandardCaseItemSyntax>();
            for (const auto* e : stdItem.expressions) {
                if (valueOf(e).eq(selector)) {
                    return static_cast<const MemberSyntax*>(stdItem.clause.get());
                }
            }
        }
    }
    return defaultBlock;
}

// ============================================================================
// Generate-scope helpers: NBA scan + declaration pre-population
// ============================================================================

// Recursively collect LHS names of non-blocking assignments from a statement
static void collectNBAFromStatement(const StatementSyntax* stmt, const slang::SourceManager& sm,
                                    std::set<std::string>& out) {
    if (!stmt) return;
    switch (stmt->kind) {
        case SyntaxKind::TimingControlStatement: {
            auto& t = stmt->as<TimingControlStatementSyntax>();
            collectNBAFromStatement(t.statement.get(), sm, out);
            break;
        }
        case SyntaxKind::SequentialBlockStatement: {
            auto& block = stmt->as<BlockStatementSyntax>();
            for (const auto* item : block.items) {
                if (item->kind == SyntaxKind::ExpressionStatement ||
                    item->kind == SyntaxKind::ConditionalStatement ||
                    item->kind == SyntaxKind::SequentialBlockStatement ||
                    item->kind == SyntaxKind::TimingControlStatement) {
                    collectNBAFromStatement(&item->as<StatementSyntax>(), sm, out);
                }
            }
            break;
        }
        case SyntaxKind::ConditionalStatement: {
            auto& cond = stmt->as<ConditionalStatementSyntax>();
            collectNBAFromStatement(cond.statement, sm, out);
            if (cond.elseClause) {
                collectNBAFromStatement(
                    &cond.elseClause->clause->as<StatementSyntax>(), sm, out);
            }
            break;
        }
        case SyntaxKind::ExpressionStatement: {
            auto& exprStmt = stmt->as<ExpressionStatementSyntax>();
            if (exprStmt.expr->kind == SyntaxKind::NonblockingAssignmentExpression) {
                auto& assign = exprStmt.expr->as<BinaryExpressionSyntax>();
                // The flop is the declaration at the root of the target: `s.f <= x` and
                // `a[i].f <= x` register `s` / `a`.
                const auto path = parseAccessPath(*assign.left, sm);
                if (!path.root.name.empty() && path.root.package.empty()) out.insert(path.root.name);
            }
            break;
        }
        default:
            break;
    }
}

// Pre-populate DFG nodes for all DataDeclaration/NetDeclaration members in a
// generate scope.  Must be called before any assignments in the same scope are
// elaborated so that all local nodes exist when expressions reference them.
static void resolveGenerateScopeDecls(
    const SyntaxList<MemberSyntax>& members,
    const std::set<std::string>& nbaTargets,
    ResolutionContext& ctx)
{
    // Helper: process one declarator from a DataDeclaration or NetDeclaration
    auto processDeclarator = [&](const DeclaratorSyntax& decl, bool isFlop) {
        std::string name(decl.name.valueText());
        const auto* symbol = ctx.symbols->findInScope(ctx.current_scope, name);
        if (!symbol || !symbol->type) {
            throw CompilerError("Missing generate declaration for '" + name + "'",
                                resolveSourceLoc(decl, ctx.sm));
        }
        const Type type = *symbol->type;

        if (isFlop) {
            if (type.hasUnpackedDimensions())
                throw CompilerError(
                    "Generate-scope flop arrays not yet supported: " + name);

            std::vector<BitVectorValue> initialValues;
            if (decl.initializer) {
                if (!ctx.allow_flop_initial_values) {
                    throw CompilerError(
                        "Initializers on variable declarations are not "
                        "supported in ASIC-strict mode (flop '" + name + "'). "
                        "Use an explicit reset instead.",
                        resolveSourceLoc(decl, ctx.sm));
                }
                const ConstantValue initValue = evaluateConstantValue(
                    decl.initializer->expr, type, ctx.params, ctx.pkgRegistry,
                    ctx.constScope(), ctx.sm);
                initialValues = flattenConstantToLeaves(
                    initValue, type, resolveSourceLoc(decl, ctx.sm));
            }

            // Qualified name used for FlopInfo and frontend-private trigger facts
            std::string qualifiedName = ctx.instance_path.empty()
                ? name : ctx.instance_path + "." + name;
            FlopInfo flop{
                .name       = qualifiedName,
                .loc        = resolveSourceLoc(decl, ctx.sm),
                .type       = type,
                .flop_type  = FLOP_D,
                .reset_value = std::nullopt,
                .initial_values = std::move(initialValues),
                .clock_domain = InvalidClockId,
                .reset_domains = {},
                .binding    = {},
            };
            prePopulateFlopNodes(ctx.graph, flop);
            std::vector<AggregateLeafBinding> localLeafPlan;
            collectAggregateLeafPlan(type, name, {}, localLeafPlan);
            for (size_t i = 0; i < flop.binding.aggregate_leaves.size(); ++i) {
                const std::string& localLeafName = localLeafPlan[i].name;
                ctx.local_nodes[localLeafName + ".d"] = flop.binding.d_leaves[i];
                ctx.local_nodes[localLeafName + ".q"] = flop.binding.q_leaves[i];
            }
            if (flop.binding.aggregate_leaves.size() == 1) {
                ctx.local_nodes[name] = flop.binding.q_leaves.front();
            }
            ctx.local_aggregate_bindings[name] = ModuleNodeBinding{
                .aggregate_leaves = std::move(localLeafPlan),
                .leaves = flop.binding.q_leaves,
            };
            ctx.symbols->promoteToFlop(ctx.current_scope, name, type, ctx.thisModule->flops.size());
            ctx.thisModule->flops.push_back(std::move(flop));
        } else {
            // Wire / internal signal
            std::vector<AggregateLeafBinding> localLeafPlan;
            collectAggregateLeafPlan(type, name, {}, localLeafPlan);
            for (auto& leaf : localLeafPlan) {
                auto* node = ctx.graph.signal(ctx.instance_path, leaf.name);
                node->value_width = leaf.leaf_type.packedElementWidth();
                leaf.leaf = node;
            }
            ModuleNodeBinding binding;
            binding.aggregate_leaves = localLeafPlan;
            for (const auto& leaf : localLeafPlan) binding.leaves.push_back(leaf.leaf);
            ctx.local_aggregate_bindings[name] = std::move(binding);
            for (const auto& leaf : localLeafPlan) {
                ctx.local_nodes[leaf.name] = leaf.leaf;
            }

            if (!ctx.instance_path.empty()) {
                ctx.symbols->bindVariable(ctx.current_scope, name,
                                          ModuleNodeRef{ctx.instance_path + "." + name});
                std::string qualName = ctx.instance_path + "." + name;
                ModuleNode genSig{{qualName, type}};
                genSig.loc = resolveSourceLoc(decl, ctx.sm);
                collectAggregateLeafPlan(type, qualName, {}, genSig.binding.aggregate_leaves);
                for (size_t i = 0; i < genSig.binding.aggregate_leaves.size(); ++i) {
                    genSig.binding.aggregate_leaves[i].leaf = localLeafPlan[i].leaf;
                    genSig.binding.leaves.push_back(localLeafPlan[i].leaf);
                }
                addInternalNode(*ctx.thisModule, genSig);
            }
        }
    };

    // Pass 1: create all DFG nodes for each declaration
    for (const auto* m : members) {
        if (m->kind == SyntaxKind::DataDeclaration) {
            auto& dataDecl = m->as<DataDeclarationSyntax>();
            for (auto* decl : dataDecl.declarators) {
                std::string name(decl->name.valueText());
                const bool isFlop = nbaTargets.count(name) > 0;
                if (!isFlop && decl->initializer) {
                    throw CompilerError(
                        "Initializer on variable declaration '" + name +
                        "' is not supported: only flops (non-blocking "
                        "assignment targets) may have declaration initializers",
                        resolveSourceLoc(*decl, ctx.sm));
                }
                processDeclarator(*decl, isFlop);
            }
        } else if (m->kind == SyntaxKind::NetDeclaration) {
            auto& netDecl = m->as<NetDeclarationSyntax>();
            for (auto* decl : netDecl.declarators) {
                processDeclarator(*decl, false);
            }
        }
    }

    // Pass 2: connect NetDeclaration initializers (after all nodes exist)
    for (const auto* m : members) {
        if (m->kind != SyntaxKind::NetDeclaration) continue;
        auto& netDecl = m->as<NetDeclarationSyntax>();
        for (auto* decl : netDecl.declarators) {
            if (!decl->initializer) continue;
            std::string name(decl->name.valueText());
            auto it = ctx.local_nodes.find(name);
            if (it == ctx.local_nodes.end())
                throw CompilerError("Net declaration initializer: node not found: " + name);
            auto* sigNode = it->second;
            auto* rhsNode = buildExprDFG(decl->initializer->expr, ctx);
            ctx.graph.connectDriver(sigNode, rhsNode);
        }
    }
}

Type declareBodyTypedef(const UnresolvedTypedef& declaration, const SourceLoc& loc,
    const std::string& identity, ParameterContext& values, const PackageRegistry& packages,
    const slang::SourceManager& sm, SymbolTable& symbols, ScopeId scope) {
    const ConstScope constantScope{&symbols, scope};
    const auto& name = declaration.name;
    const auto& syntax = *declaration.syntax;
    auto base = [&]() {
        switch (syntax.kind) {
            case SyntaxKind::EnumType:
                return resolveEnumType(syntax.as<EnumTypeSyntax>(), name, identity, values,
                                       constantScope, &packages, &sm);
            case SyntaxKind::StructType:
                return resolveStructTypedef(declaration, values, constantScope, identity, &packages, &sm);
            case SyntaxKind::UnionType:
                return resolveUnionTypedef(declaration, values, constantScope, identity, &packages, sm);
            default:
                return resolveType(syntax, values, constantScope, &packages, &sm);
        }
    }();
    const auto dims = declaration.dimensions
        ? ResolveDimensions(*declaration.dimensions, values, &packages, &sm, constantScope)
        : std::vector<Dimension>{};
    auto type = composeType(base, {}, dims, loc);
    symbols.declareTypedef(scope, name, type, loc);
    if (syntax.kind == SyntaxKind::EnumType) {
        for (const auto& member : base.enumInfo().members) {
            values.values[member.name] = enumMemberConstant(base, member);
            symbols.declare(scope, member.name, SymKind::EnumMember, base, ParamRef{member.name}, loc);
        }
    }
    return type;
}

DeclarationPass::DeclarationPass(std::vector<OrderedDeclaration> declarations)
    : declarations_(std::move(declarations)) {
    std::stable_sort(declarations_.begin(), declarations_.end(),
        [](const OrderedDeclaration& a, const OrderedDeclaration& b) {
            return SourceLoc::before(a.loc, b.loc);
        });
}

void DeclarationPass::runBefore(const SourceLoc& boundary) {
    while (next_ < declarations_.size() && SourceLoc::before(declarations_[next_].loc, boundary)) {
        declarations_[next_++].run();
    }
}

void DeclarationPass::finish() {
    while (next_ < declarations_.size()) declarations_[next_++].run();
}

Param declareBodyLocalparam(const UnresolvedParam& param,
    const ParameterContext& outer, ParameterContext& values,
    const PackageRegistry& packages, const slang::SourceManager& sm,
    SymbolTable& symbols, ScopeId scope, const std::string& path) {
    auto declared = resolveParameter(param, outer, values, true,
                                    ConstScope{&symbols, scope}, &packages, &sm);
    if (!path.empty()) declared.name = path + "." + declared.name;
    symbols.declare(scope, param.name, SymKind::Localparam, declared.type,
                    ParamRef{declared.name}, param.valueParamLoc);
    return declared;
}

static ElaboratedGenerate elaborateGenerateMember(const MemberSyntax* member,
    const ParameterContext& params, const slang::SourceManager& sm,
    const PackageRegistry& packages, SymbolTable& symbols, ScopeId scope,
    const std::string& path, const std::string& moduleName,
    const std::string& hierarchy);

static ElaboratedGenerate elaborateGenerateList(
    const SyntaxList<MemberSyntax>& members, const MemberSyntax* syntax,
    const ParameterContext& params, const slang::SourceManager& sm,
    const PackageRegistry& packages, SymbolTable& symbols, ScopeId scope,
    const std::string& path, const std::string& moduleName,
    const std::string& hierarchy) {
    ElaboratedGenerate result;
    result.syntax = syntax;
    result.path = path;
    result.scope = symbols.addScope(scope, ScopeKind::GenBlock, path);
    result.params = params;
    result.memberList = true;
    result.propagateBindings = true;
    auto& values = *result.params;
    const ConstScope constantScope{&symbols, result.scope};
    std::vector<OrderedDeclaration> declarations;
    auto addSignals = [&](const auto& declaration) {
        for (const auto* declarator : declaration.declarators) {
            auto loc = resolveSourceLoc(*declarator, sm);
            declarations.push_back({loc, [&, declarator, loc, syntax = &*declaration.type] {
                UnresolvedSignal signal{.name = std::string(declarator->name.valueText()),
                    .type = extractDataType(*syntax), .dimensions = {&declarator->dimensions},
                    .declarator = declarator};
                auto node = resolveModuleNode(signal, values, constantScope, &packages, &sm);
                symbols.declare(result.scope, node.name, SymKind::Var, std::move(node.type),
                                SymbolTarget{}, loc);
            }});
        }
    };
    for (const auto* member : members) {
        switch (member->kind) {
            case SyntaxKind::TypedefDeclaration:
                declarations.push_back({resolveSourceLoc(*member, sm), [&, member] {
                    const auto& td = member->as<TypedefDeclarationSyntax>();
                    const auto loc = resolveSourceLoc(td, sm);
                    const std::string name(td.name.valueText());
                    if (symbols.findInScope(result.scope, name)) {
                        throw CompilerError("Duplicate typedef in generate scope: " + name, loc);
                    }
                    const auto identity = td.type->kind == SyntaxKind::EnumType
                        ? enumTypeIdentity(constantScope, name)
                        : (path.empty() ? moduleName : path) + "::" + name;
                    declareBodyTypedef({name, td.type, &td.dimensions}, loc, identity,
                                       values, packages, sm, symbols, result.scope);
                }});
                break;
            case SyntaxKind::ParameterDeclarationStatement:
                declarations.push_back({resolveSourceLoc(*member, sm), [&, member] {
                    const auto& statement = member->as<ParameterDeclarationStatementSyntax>();
                    for (const auto& param : extractParameter(statement.parameter, {}, sm)) {
                        if (!param.defaultValue) {
                            throw CompilerError("localparam '" + param.name + "' must have a default value",
                                                resolveSourceLoc(statement, sm));
                        }
                        result.localparams.push_back(declareBodyLocalparam(
                            param, params, values, packages, sm, symbols, result.scope, path));
                    }
                }});
                break;
            case SyntaxKind::DataDeclaration:
                addSignals(member->as<DataDeclarationSyntax>());
                break;
            case SyntaxKind::NetDeclaration:
                addSignals(member->as<NetDeclarationSyntax>());
                break;
            default:
                break;
        }
    }
    DeclarationPass declarationPass(std::move(declarations));
    for (const auto* member : members) {
        declarationPass.runBefore(resolveSourceLoc(*member, sm));
        result.children.push_back(elaborateGenerateMember(member, values, sm, packages,
            symbols, result.scope, path, moduleName, hierarchy));
    }
    declarationPass.finish();
    return result;
}

static std::string childGeneratePath(const std::string& path, std::string name) {
    return path.empty() ? name : path + "." + name;
}

static ElaboratedGenerate elaborateGenerateMember(const MemberSyntax* member,
    const ParameterContext& params, const slang::SourceManager& sm,
    const PackageRegistry& packages, SymbolTable& symbols, ScopeId scope,
    const std::string& path, const std::string& moduleName,
    const std::string& hierarchy) {
    ElaboratedGenerate result;
    result.syntax = member;
    const ConstScope constantScope{&symbols, scope};
    auto elaborateChild = [&](const MemberSyntax* child) {
        if (child) result.children.push_back(elaborateGenerateMember(
            child, params, sm, packages, symbols, scope, path, moduleName, hierarchy));
    };

    switch (member->kind) {
        case SyntaxKind::ElabSystemTask: {
            const auto& task = member->as<ElabSystemTaskSyntax>();
            evaluateElabSystemTask(std::string(task.name.valueText()), task.arguments,
                resolveSourceLoc(task, sm), params, packages, constantScope, sm,
                path.empty() ? hierarchy : hierarchy + "." + path);
            break;
        }
        case SyntaxKind::GenerateRegion:
            return elaborateGenerateList(member->as<GenerateRegionSyntax>().members, member,
                                         params, sm, packages, symbols, scope, path, moduleName, hierarchy);
        case SyntaxKind::GenerateBlock: {
            const auto& block = member->as<GenerateBlockSyntax>();
            if (!block.beginName) {
                return elaborateGenerateList(block.members, member, params, sm, packages,
                                             symbols, scope, path, moduleName, hierarchy);
            }
            auto childPath = childGeneratePath(path, std::string(block.beginName->name.valueText()));
            auto childScope = symbols.addScope(scope, ScopeKind::GenBlock, childPath);
            auto blockResult = elaborateGenerateList(block.members, member, params, sm,
                packages, symbols, childScope, childPath, moduleName, hierarchy);
            blockResult.propagateBindings = false;
            return blockResult;
        }
        case SyntaxKind::IfGenerate: {
            const auto& node = member->as<IfGenerateSyntax>();
            requireConstantExpression(node.condition, params, &packages, constantScope, &sm);
            if (evaluateConstantCondition(node.condition, params, sm, node, &packages, constantScope)) {
                elaborateChild(node.block);
            } else if (node.elseClause) {
                elaborateChild(static_cast<const MemberSyntax*>(node.elseClause->clause.get()));
            }
            break;
        }
        case SyntaxKind::CaseGenerate:
            elaborateChild(selectCaseGenerateBlock(member->as<CaseGenerateSyntax>(),
                                                   params, sm, &packages, constantScope));
            break;
        case SyntaxKind::LoopGenerate: {
            const auto& loop = member->as<LoopGenerateSyntax>();
            std::string name(loop.identifier.valueText());
            const auto loopScope = symbols.addScope(scope, ScopeKind::Block, "");
            symbols.declare(loopScope, name, SymKind::Genvar, genvarType, SymbolTarget{});
            const ConstScope loopConstants{&symbols, loopScope};
            ParameterContext iteration = params;
            iteration.values[name] = genvarInitialValue(loop, params, packages, constantScope, sm);
            const auto* block = loop.block->kind == SyntaxKind::GenerateBlock
                ? &loop.block->as<GenerateBlockSyntax>() : nullptr;
            const std::string blockName = block && block->beginName
                ? std::string(block->beginName->name.valueText()) : "genblk";
            LoopUnrollGuard guard(name, resolveSourceLoc(loop, sm));
            while (evaluateConstantCondition(loop.stopExpr, iteration, sm, loop, &packages, loopConstants)) {
                const auto& value = iteration.values.at(name);
                guard.enter(value);
                auto iterationPath = childGeneratePath(path, blockName + "[" +
                    std::to_string(value.requireInt64("Generate loop variable '" + name + "'")) + "]");
                auto iterationScope = symbols.addScope(scope, ScopeKind::GenIter, iterationPath);
                symbols.declare(iterationScope, name, SymKind::Genvar, genvarType, SymbolTarget{});
                ElaboratedGenerate child;
                if (block) {
                    child = elaborateGenerateList(block->members, block, iteration, sm, packages,
                                                 symbols, iterationScope, iterationPath, moduleName, hierarchy);
                    child.propagateBindings = false;
                } else {
                    child.scope = iterationScope;
                    child.path = iterationPath;
                    child.params = iteration;
                    child.children.push_back(elaborateGenerateMember(loop.block, iteration, sm,
                        packages, symbols, iterationScope, iterationPath, moduleName, hierarchy));
                }
                result.children.push_back(std::move(child));
                iteration.values[name] = evaluateStepExpr(
                    loop.iterationExpr, name, genvarType, iteration, &packages, loopConstants, &sm);
            }
            break;
        }
        default:
            break;
    }
    return result;
}

ElaboratedGenerate elaborateGenerate(const MemberSyntax* member,
    const ParameterContext& params, const slang::SourceManager& sm,
    const PackageRegistry& packages, SymbolTable& symbols, ScopeId scope,
    const std::string& moduleName, const std::string& hierarchy) {
    return elaborateGenerateMember(member, params, sm, packages, symbols, scope, "", moduleName, hierarchy);
}

void collectGenerateNBATargets(const ElaboratedGenerate& generate,
    const slang::SourceManager& sm, const SymbolTable& symbols, ScopeId scope,
    GenerateNBATargets& targets) {
    if (generate.scope != InvalidScope) scope = generate.scope;
    if (generate.syntax && (generate.syntax->kind == SyntaxKind::AlwaysBlock ||
                            generate.syntax->kind == SyntaxKind::AlwaysFFBlock ||
                            generate.syntax->kind == SyntaxKind::AlwaysCombBlock)) {
        std::set<std::string> names;
        collectNBAFromStatement(generate.syntax->as<ProceduralBlockSyntax>().statement.get(), sm, names);
        for (const auto& name : names) {
            for (auto at = scope; at != InvalidScope; at = symbols.scope(at).parent) {
                if (const auto* symbol = symbols.findInScope(at, name)) {
                    if (symbol->kind == SymKind::Var || symbol->kind == SymKind::Port) {
                        targets[at].insert(name);
                    }
                    break;
                }
            }
        }
    }
    for (const auto& child : generate.children) {
        collectGenerateNBATargets(child, sm, symbols, scope, targets);
    }
}

static std::string packedTaskString(const BitVectorValue& bits) {
    std::string text;
    for (int byte = (bits.width() - 1) / 8; byte >= 0; --byte) {
        unsigned char ch = 0;
        for (int bit = 0; bit < 8 && byte * 8 + bit < bits.width(); ++bit) {
            if (bits.getBit(byte * 8 + bit)) ch |= 1u << bit;
        }
        if (ch || !text.empty()) text.push_back(static_cast<char>(ch));
    }
    return text;
}

static std::string formatElabTaskValue(std::string_view spec, const BitVectorValue& bits) {
    if (spec == "s") return packedTaskString(bits);
    if (spec == "b") return bits.toBinaryString();
    if (spec == "0d") return bits.toDecimalString();
    if (spec == "d") {
        auto widest = BitVectorValue::ones(bits.width(), false);
        if (bits.isSigned()) {
            widest = BitVectorValue::zero(bits.width(), true);
            widest.setBit(bits.width() - 1, true);
        }
        return std::format("{:>{}}", bits.toDecimalString(), widest.toDecimalString().size());
    }
    const std::string hex = bits.toHexString();
    if (spec == "0h") return hex;
    return std::format("{:0>{}}", hex, (bits.width() + 3LL) / 4);
}

void evaluateElabSystemTask(const std::string& name, const ArgumentListSyntax* arguments,
        const SourceLoc& loc, const ParameterContext& params, const PackageRegistry& registry,
        const ConstScope& scope, const slang::SourceManager& sm, const std::string& hierarchy) {
    const bool fatal = name == "$fatal";
    const bool error = name == "$error";
    const bool warning = name == "$warning";
    if (!fatal && !error && !warning && name != "$info") {
        throw CompilerError("Unsupported elaboration system task " + name, loc);
    }

    std::vector<const ExpressionSyntax*> args;
    if (arguments) {
        for (const auto* arg : arguments->parameters) {
            if (arg->kind != SyntaxKind::OrderedArgument) {
                throw CompilerError(name + " requires ordered constant arguments", loc);
            }
            try {
                const auto* expr = extractPortExpr(*arg->as<OrderedArgumentSyntax>().expr);
                while (expr->kind == SyntaxKind::ParenthesizedExpression) {
                    expr = expr->as<ParenthesizedExpressionSyntax>().expression;
                }
                args.push_back(expr);
            } catch (const CompilerError& e) {
                if (e.loc) throw;
                throw CompilerError(name + ": " + e.what(), loc, e.notes);
            }
        }
    }
    auto constant = [&](size_t index) {
        try {
            return evaluateConstant(args.at(index), std::nullopt, params, &registry, scope, &sm);
        } catch (const CompilerError& e) {
            if (e.loc) throw;
            throw CompilerError(name + ": " + e.what(), loc, e.notes);
        }
    };

    size_t next = 0;
    if (fatal && !args.empty() && args.front()->kind != SyntaxKind::StringLiteralExpression) {
        const auto finish = constant(next++).asInt64();
        if (!finish || *finish < 0 || *finish > 2) {
            throw CompilerError("$fatal finish number must be 0, 1, or 2", loc);
        }
    }
    std::string message;
    if (next < args.size()) {
        if (args[next]->kind != SyntaxKind::StringLiteralExpression) {
            throw CompilerError(name + " requires a format string", loc);
        }
        const std::string format = packedTaskString(constant(next++).toBitVectorValue());
        for (size_t i = 0; i < format.size();) {
            if (format[i] != '%') {
                message += format[i++];
                continue;
            }
            const size_t start = ++i;
            if (i < format.size() && format[i] == '0') ++i;
            if (i == format.size()) throw CompilerError(name + ": incomplete format specifier", loc);
            const std::string_view spec(format.data() + start, ++i - start);
            if (spec == "%") {
                message += '%';
            } else if (spec == "m") {
                message += hierarchy;
            } else if (spec == "0d" || spec == "d" || spec == "h" || spec == "0h" ||
                       spec == "x" || spec == "b" || spec == "s") {
                if (next == args.size()) {
                    throw CompilerError(name + ": missing argument for %" + std::string(spec), loc);
                }
                const auto value = constant(next++);
                if (!value.isBits()) {
                    throw CompilerError(name + ": format arguments must be integral or strings", loc);
                }
                message += formatElabTaskValue(spec, value.toBitVectorValue());
            } else {
                throw CompilerError(name + ": unsupported format specifier %" + std::string(spec), loc);
            }
        }
    }
    if (next != args.size()) throw CompilerError(name + ": extra format arguments", loc);
    if (fatal || error) throw CompilerError(name + (message.empty() ? "" : ": " + message), loc);
    std::cerr << (warning ? "WARNING: " : "INFO: ") << loc.str() << ": " << message << '\n';
}

static void lowerGenerateMember(const MemberSyntax* member, ResolutionContext& ctx) {
    switch (member->kind) {
        case SyntaxKind::ElabSystemTask:
            // Evaluated while elaborating the selected generate member.
            break;

        case SyntaxKind::ContinuousAssign: {
            resolveAssignInPlace(&member->as<ContinuousAssignSyntax>(), ctx);
            break;
        }

        case SyntaxKind::AlwaysBlock:
        case SyntaxKind::AlwaysFFBlock: {
            auto& block = member->as<ProceduralBlockSyntax>();
            const StatementSyntax* statement = block.statement.get();
            if (statement->kind != SyntaxKind::TimingControlStatement)
                throw CompilerError(
                    "AlwaysBlock inside generate must have timing control",
                    resolveSourceLoc(*member, ctx.sm));
            resolveProceduralTimingInPlace(
                &statement->as<TimingControlStatementSyntax>(), ctx);
            break;
        }

        case SyntaxKind::AlwaysCombBlock: {
            auto& block = member->as<ProceduralBlockSyntax>();
            const StatementSyntax* statement = block.statement.get();
            resolveProceduralComboInPlace(statement, ctx);
            break;
        }

        case SyntaxKind::HierarchyInstantiation: {
            auto& moduleInst = member->as<HierarchyInstantiationSyntax>();
            std::string submoduleName(moduleInst.type.valueText());
            if (ctx.interfaceLookup && ctx.interfaceLookup->contains(submoduleName)) {
                throw CompilerError(
                    "Interface instances inside generate blocks are not supported: " +
                    submoduleName,
                    resolveSourceLoc(*member, ctx.sm));
            }
            auto it = ctx.moduleLookup.find(submoduleName);
            if (it == ctx.moduleLookup.end())
                throw CompilerError(
                    "Submodule '" + submoduleName + "' not found in module lookup",
                    resolveSourceLoc(*member, ctx.sm));

            InstanceParamOverrides overrides;
            if (moduleInst.parameters)
                overrides = parseParameterValueAssignment(
                    *moduleInst.parameters, *it->second, ctx.params, ctx.pkgRegistry, ctx.sm,
                    ctx.constScope());

            for (const auto* inst : moduleInst.instances) {
                std::string baseName;
                if (inst->decl)
                    baseName = std::string(inst->decl->name.valueText());

                std::string qualifiedName = ctx.instance_path.empty()
                    ? baseName
                    : ctx.instance_path + "." + baseName;

                InstancePath childOccurrencePath =
                    appendInstancePath(ctx.occurrence.instance_path, qualifiedName);
                instantiateSubmoduleInstance(*it->second, submoduleName, *inst,
                                             qualifiedName, overrides,
                                             childOccurrencePath, ctx);
            }
            break;
        }

        case SyntaxKind::DataDeclaration:
        case SyntaxKind::NetDeclaration:
            // Pre-populated by resolveGenerateScopeDecls — nothing to do here
            break;

        case SyntaxKind::TypedefDeclaration:
            // Declared during generate elaboration.
            break;

        case SyntaxKind::GenvarDeclaration:
            // Genvars handled by LoopGenerate via params — nothing to do here
            break;

        case SyntaxKind::ConcurrentAssertionMember:
        case SyntaxKind::ImmediateAssertionMember:
            // Skipped: reported and branch-checked once at extraction (AssertionScanner).
            break;

        case SyntaxKind::ParameterDeclarationStatement:
            // Declared during generate elaboration.
            break;

        default:
            throw CompilerError(
                "Unsupported member inside generate block: " +
                std::string(toString(member->kind)),
                resolveSourceLoc(*member, ctx.sm));
    }
}

void lowerGenerate(const ElaboratedGenerate& generate,
                   const GenerateNBATargets& targets, ResolutionContext& ctx) {
    if (generate.params) {
        auto child = ctx.child(*generate.params);
        child.current_scope = generate.scope;
        child.instance_path = generate.path;
        if (generate.memberList) {
            const auto& members = generate.syntax->kind == SyntaxKind::GenerateRegion
                ? generate.syntax->as<GenerateRegionSyntax>().members
                : generate.syntax->as<GenerateBlockSyntax>().members;
            for (const auto& parameter : generate.localparams) child.thisModule->localparams.push_back(parameter);
            const auto it = targets.find(generate.scope);
            const std::set<std::string> emptyTargets;
            resolveGenerateScopeDecls(members, it == targets.end() ? emptyTargets : it->second, child);
        }
        for (const auto& node : generate.children) lowerGenerate(node, targets, child);
        if (generate.propagateBindings) {
            ctx.local_nodes = std::move(child.local_nodes);
            ctx.local_aggregate_bindings = std::move(child.local_aggregate_bindings);
            ctx.current_write_origin = std::move(child.current_write_origin);
            ctx.currently_inlining = std::move(child.currently_inlining);
            ctx.is_subroutine_scope = child.is_subroutine_scope;
            ctx.current_return_var = std::move(child.current_return_var);
        }
        return;
    }
    switch (generate.syntax->kind) {
        case SyntaxKind::IfGenerate:
        case SyntaxKind::CaseGenerate:
        case SyntaxKind::LoopGenerate:
            for (const auto& child : generate.children) lowerGenerate(child, targets, ctx);
            return;
        default:
            lowerGenerateMember(generate.syntax, ctx);
    }
}

} // namespace mate
