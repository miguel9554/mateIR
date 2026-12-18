#include "frontends/systemverilog/elaboration/generate_elaboration.h"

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
static const Type genvarType = Type::makeInteger(32, true);

// A generate loop's initial genvar value: its initializer converted to the genvar type in
// assignment context.
static ConstantValue genvarInitialValue(const LoopGenerateSyntax& loopGen,
                                        const ParameterContext& ctx,
                                        const PackageRegistry& pkgRegistry,
                                        const ConstScope& scope,
                                        const slang::SourceManager& sm) {
    try {
        return evaluateConstant(loopGen.initialExpr, genvarType, ctx, &pkgRegistry, scope, &sm);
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
    Type context = constantSelfType(caseGen.condition, params, pkgRegistry, scope, &sm);
    for (const auto* item : caseGen.items) {
        if (item->kind != SyntaxKind::StandardCaseItem) continue;
        for (const auto* e : item->as<StandardCaseItemSyntax>().expressions) {
            context = ieee::compareContext(
                "case", context, constantSelfType(e, params, pkgRegistry, scope, &sm),
                resolveSourceLoc(*e, sm));
        }
    }
    const auto valueOf = [&](const ExpressionSyntax* e) {
        return evaluateConstantAt(e, context.width, context.isSigned(), params, pkgRegistry,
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
static void collectNBAFromStatement(const StatementSyntax* stmt, std::set<std::string>& out) {
    if (!stmt) return;
    switch (stmt->kind) {
        case SyntaxKind::TimingControlStatement: {
            auto& t = stmt->as<TimingControlStatementSyntax>();
            collectNBAFromStatement(t.statement.get(), out);
            break;
        }
        case SyntaxKind::SequentialBlockStatement: {
            auto& block = stmt->as<BlockStatementSyntax>();
            for (const auto* item : block.items) {
                if (item->kind == SyntaxKind::ExpressionStatement ||
                    item->kind == SyntaxKind::ConditionalStatement ||
                    item->kind == SyntaxKind::SequentialBlockStatement ||
                    item->kind == SyntaxKind::TimingControlStatement) {
                    collectNBAFromStatement(&item->as<StatementSyntax>(), out);
                }
            }
            break;
        }
        case SyntaxKind::ConditionalStatement: {
            auto& cond = stmt->as<ConditionalStatementSyntax>();
            collectNBAFromStatement(cond.statement, out);
            if (cond.elseClause) {
                collectNBAFromStatement(
                    &cond.elseClause->clause->as<StatementSyntax>(), out);
            }
            break;
        }
        case SyntaxKind::ExpressionStatement: {
            auto& exprStmt = stmt->as<ExpressionStatementSyntax>();
            if (exprStmt.expr->kind == SyntaxKind::NonblockingAssignmentExpression) {
                auto& assign = exprStmt.expr->as<BinaryExpressionSyntax>();
                // The flop is the declaration at the root of the target: `s.f <= x` and
                // `a[i].f <= x` register `s` / `a`.
                const ExpressionSyntax* root = assign.left;
                while (true) {
                    if (root->kind == SyntaxKind::MemberAccessExpression) {
                        root = root->as<MemberAccessExpressionSyntax>().left;
                    } else if (root->kind == SyntaxKind::ElementSelectExpression) {
                        root = root->as<ElementSelectExpressionSyntax>().left;
                    } else if (root->kind == SyntaxKind::ScopedName) {
                        root = &root->as<ScopedNameSyntax>().left->as<ExpressionSyntax>();
                    } else {
                        break;
                    }
                }
                if (root->kind == SyntaxKind::IdentifierName) {
                    out.insert(std::string(
                        root->as<IdentifierNameSyntax>().identifier.valueText()));
                } else if (root->kind == SyntaxKind::IdentifierSelectName) {
                    out.insert(std::string(
                        root->as<IdentifierSelectNameSyntax>().identifier.valueText()));
                }
            }
            break;
        }
        default:
            break;
    }
}

// Scan a member list for all non-blocking assignment targets (= flop base names)
static std::set<std::string> collectNBATargets(const SyntaxList<MemberSyntax>& members) {
    std::set<std::string> result;
    for (const auto* m : members) {
        if (m->kind == SyntaxKind::AlwaysBlock ||
            m->kind == SyntaxKind::AlwaysFFBlock ||
            m->kind == SyntaxKind::AlwaysCombBlock) {
            auto& block = m->as<ProceduralBlockSyntax>();
            collectNBAFromStatement(block.statement.get(), result);
        }
        // Do NOT recurse into nested generate blocks — they have their own scopes
    }
    return result;
}

void collectGenerateNBATargetsFromMember(const MemberSyntax* member,
                                                const ParameterContext& ctx,
                                                const slang::SourceManager& sm,
                                                const PackageRegistry& pkgRegistry,
                                                SymbolTable& symbols,
                                                ScopeId scope,
                                                std::set<std::string>& out);
static void declareGenerateLocalTypedef(const TypedefDeclarationSyntax& syntax,
                                        SymbolTable& symbols, ScopeId scope,
                                        const slang::SourceManager& sm,
                                        const PackageRegistry& pkgRegistry,
                                        const std::string& structScopeName,
                                        ParameterContext& scopeParams);

static void collectGenerateNBATargetsFromMembers(const SyntaxList<MemberSyntax>& members,
                                                 const ParameterContext& ctx,
                                                 const slang::SourceManager& sm,
                                                 const PackageRegistry& pkgRegistry,
                                                 SymbolTable& symbols,
                                                ScopeId scope,
                                                 std::set<std::string>& out) {
    auto directTargets = collectNBATargets(members);
    out.insert(directTargets.begin(), directTargets.end());
    for (const auto* member : members) {
        collectGenerateNBATargetsFromMember(member, ctx, sm, pkgRegistry, symbols, scope, out);
    }
}

static void collectGenerateNBATargetsFromSelectedBlock(const MemberSyntax* block,
                                                       const ParameterContext& ctx,
                                                       const slang::SourceManager& sm,
                                                       const PackageRegistry& pkgRegistry,
                                                       SymbolTable& symbols,
                                                ScopeId scope,
                                                       std::set<std::string>& out) {
    if (!block) return;
    if (block->kind == SyntaxKind::GenerateBlock) {
        collectGenerateNBATargetsFromMembers(
            block->as<GenerateBlockSyntax>().members, ctx, sm, pkgRegistry, symbols, scope, out);
    } else {
        collectGenerateNBATargetsFromMember(block, ctx, sm, pkgRegistry, symbols, scope, out);
    }
}

void collectGenerateNBATargetsFromMember(const MemberSyntax* member,
                                                const ParameterContext& ctx,
                                                const slang::SourceManager& sm,
                                                const PackageRegistry& pkgRegistry,
                                                SymbolTable& symbols,
                                                ScopeId scope,
                                                std::set<std::string>& out) {
    switch (member->kind) {
        case SyntaxKind::GenerateRegion: {
            collectGenerateNBATargetsFromMembers(
                member->as<GenerateRegionSyntax>().members, ctx, sm, pkgRegistry, symbols, scope, out);
            break;
        }
        case SyntaxKind::GenerateBlock: {
            collectGenerateNBATargetsFromMembers(
                member->as<GenerateBlockSyntax>().members, ctx, sm, pkgRegistry, symbols, scope, out);
            break;
        }
        case SyntaxKind::IfGenerate: {
            const auto& ifGen = member->as<IfGenerateSyntax>();
            const bool cond = evaluateConstantCondition(ifGen.condition, ctx, sm, ifGen, &pkgRegistry, ConstScope{&symbols, scope});
            const MemberSyntax* selectedBlock = cond ? ifGen.block
                : (ifGen.elseClause
                   ? static_cast<const MemberSyntax*>(ifGen.elseClause->clause.get()) : nullptr);
            collectGenerateNBATargetsFromSelectedBlock(selectedBlock, ctx, sm, pkgRegistry, symbols, scope, out);
            break;
        }
        case SyntaxKind::LoopGenerate: {
            const auto& loopGen = member->as<LoopGenerateSyntax>();
            std::string genvarName(loopGen.identifier.valueText());
            // The genvar and the body's localparams are declared in transient scopes of the
            // module's table, where the loop's constant expressions resolve them.
            const ScopeId loopScope = symbols.addScope(scope, ScopeKind::Block, "");
            symbols.declare(loopScope, genvarName, SymKind::Genvar, genvarType, SymbolTarget{});
            const ConstScope loopConst{&symbols, loopScope};
            ParameterContext iterCtx = ctx;
            iterCtx.values[genvarName] = genvarInitialValue(
                loopGen, ctx, pkgRegistry, ConstScope{&symbols, scope}, sm);
            LoopUnrollGuard guard(genvarName, resolveSourceLoc(loopGen, sm));

            while (evaluateConstantCondition(loopGen.stopExpr, iterCtx, sm, loopGen, &pkgRegistry, loopConst)) {
                guard.enter(iterCtx.values.at(genvarName));
                const ScopeId iterScope = symbols.addScope(loopScope, ScopeKind::Block, "");
                // Inject the typedefs and localparams declared in the loop body before scanning
                // the block, in source order and at their declared types, as the elaboration
                // pass declares them (registerGenerateLocalDecls). The scan scope is transient;
                // a struct typedef here is qualified by the genvar name.
                if (loopGen.block->kind == SyntaxKind::GenerateBlock) {
                    for (const auto* m : loopGen.block->as<GenerateBlockSyntax>().members) {
                        if (m->kind == SyntaxKind::TypedefDeclaration) {
                            declareGenerateLocalTypedef(m->as<TypedefDeclarationSyntax>(), symbols,
                                                        iterScope, sm, pkgRegistry, genvarName,
                                                        iterCtx);
                            continue;
                        }
                        if (m->kind != SyntaxKind::ParameterDeclarationStatement) continue;
                        for (const auto& param : extractParameter(
                                m->as<ParameterDeclarationStatementSyntax>().parameter, {}, sm)) {
                            if (param.defaultValue) {
                                const Param resolved = resolveParameter(
                                    param, ParameterContext{}, iterCtx, true,
                                    ConstScope{&symbols, iterScope}, &pkgRegistry, &sm);
                                symbols.declare(iterScope, param.name, SymKind::Localparam,
                                                resolved.type, ParamRef{param.name},
                                                param.valueParamLoc);
                            }
                        }
                    }
                }
                collectGenerateNBATargetsFromSelectedBlock(loopGen.block, iterCtx, sm, pkgRegistry, symbols, iterScope, out);
                iterCtx.values[genvarName] = evaluateStepExpr(
                    loopGen.iterationExpr, genvarName, genvarType, iterCtx, &pkgRegistry, loopConst, &sm);
            }
            break;
        }
        case SyntaxKind::CaseGenerate: {
            const auto& caseGen = member->as<CaseGenerateSyntax>();
            const MemberSyntax* selectedBlock = selectCaseGenerateBlock(
                caseGen, ctx, sm, &pkgRegistry, ConstScope{&symbols, scope});
            collectGenerateNBATargetsFromSelectedBlock(
                selectedBlock, ctx, sm, pkgRegistry, symbols, scope, out);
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
    auto processDeclarator = [&](const DataTypeSyntax& typeSyntax,
                                  const DeclaratorSyntax& decl,
                                  bool isFlop) {
        std::string name(decl.name.valueText());
        Type type = resolveType(
            typeSyntax, ctx.params, ctx.constScope(), &ctx.pkgRegistry, &ctx.sm);

        // Resolve unpacked dimensions from the declarator
        auto unpacked = ResolveDimensions(decl.dimensions, ctx.params, &ctx.pkgRegistry, &ctx.sm, ctx.constScope());
        // ResolveDimensions returns [{0,0}] for empty dims — clear it for scalars
        if (unpacked.size() == 1 && unpacked[0].left == 0 && unpacked[0].right == 0)
            unpacked.clear();
        type = composeType(std::move(type), {}, unpacked);

        if (isFlop) {
            if (!type.unpacked_dims.empty())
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
            ctx.declareSymbol(name, SymKind::Flop, type,
                              FlopIndex{ctx.thisModule->flops.size()}, resolveSourceLoc(decl, ctx.sm));
            ctx.thisModule->flops.push_back(std::move(flop));
        } else {
            // Wire / internal signal
            std::vector<AggregateLeafBinding> localLeafPlan;
            collectAggregateLeafPlan(type, name, {}, localLeafPlan);
            for (auto& leaf : localLeafPlan) {
                auto* node = ctx.graph.signal(ctx.instance_path, leaf.name);
                node->type = dfgWidthType(leaf.leaf_type);
                leaf.leaf = node;
            }
            ModuleNodeBinding binding;
            binding.aggregate_leaves = localLeafPlan;
            for (const auto& leaf : localLeafPlan) binding.leaves.push_back(leaf.leaf);
            ctx.local_aggregate_bindings[name] = std::move(binding);
            for (const auto& leaf : localLeafPlan) {
                ctx.local_nodes[leaf.name] = leaf.leaf;
            }

            ctx.declareSymbol(
                name, SymKind::Var, type,
                ctx.instance_path.empty()
                    ? SymbolTarget{}
                    : SymbolTarget{ModuleNodeRef{ctx.instance_path + "." + name}},
                resolveSourceLoc(decl, ctx.sm));
            if (!ctx.instance_path.empty()) {
                std::string qualName = ctx.instance_path + "." + name;
                ModuleNode genSig;
                genSig.name = qualName;
                genSig.type = type;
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
                processDeclarator(*dataDecl.type, *decl, isFlop);
            }
        } else if (m->kind == SyntaxKind::NetDeclaration) {
            auto& netDecl = m->as<NetDeclarationSyntax>();
            for (auto* decl : netDecl.declarators) {
                processDeclarator(*netDecl.type, *decl, false);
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

// Forward declaration
void resolveGenerateMemberInPlace(
        const MemberSyntax* member,
        ResolutionContext& ctx);

// Forward declaration of helpers defined below
static void collectNBAFromStatement(const StatementSyntax* stmt, std::set<std::string>& out);
static std::set<std::string> collectNBATargets(const SyntaxList<MemberSyntax>& members);
static void resolveGenerateScopeDecls(
    const SyntaxList<MemberSyntax>& members,
    const std::set<std::string>& nbaTargets,
    ResolutionContext& ctx);

// Declares one typedef (and the members of an enum typedef) of a generate scope in `scope` of
// `symbols`, which `scopeParams` is the parameter context of. A struct typedef is qualified by
// `structScopeName`.
static void declareGenerateLocalTypedef(const TypedefDeclarationSyntax& syntax,
                                        SymbolTable& symbols, ScopeId scope,
                                        const slang::SourceManager& sm,
                                        const PackageRegistry& pkgRegistry,
                                        const std::string& structScopeName,
                                        ParameterContext& scopeParams) {
    const ConstScope constScope{&symbols, scope};
    {
        std::string typeName(syntax.name.valueText());
        if (symbols.findInScope(scope, typeName)) {
            throw CompilerError(
                "Duplicate typedef in generate scope: " + typeName,
                resolveSourceLoc(syntax, sm));
        }

        const auto typedefUnpackedDims = [&]() -> std::vector<Dimension> {
            if (syntax.dimensions.empty()) return {};
            return ResolveDimensions(
                syntax.dimensions, scopeParams, &pkgRegistry, &sm, constScope);
        };
        const auto typedefLoc = std::optional<SourceLoc>(resolveSourceLoc(syntax, sm));

        if (syntax.type->kind == SyntaxKind::EnumType) {
            const Type enumType = resolveEnumType(
                syntax.type->as<EnumTypeSyntax>(), typeName, scopeParams, constScope,
                &pkgRegistry, &sm);
            symbols.declareTypedef(
                scope, typeName,
                composeType(enumType, {}, typedefUnpackedDims(), typedefLoc), typedefLoc);
            for (const auto& enumMember : enumType.enumInfo().members) {
                scopeParams.values[enumMember.name] = enumMemberConstant(enumType, enumMember);
                symbols.declare(scope, enumMember.name, SymKind::EnumMember,
                                     enumType, ParamRef{enumMember.name}, typedefLoc);
            }
            return;
        }

        if (syntax.type->kind == SyntaxKind::StructType) {
            const auto& structSyntax = syntax.type->as<StructUnionTypeSyntax>();
            std::vector<StructField> fields;
            std::set<std::string> seenNames;
            for (const auto* fieldMember : structSyntax.members) {
                if (fieldMember->type->kind == SyntaxKind::StructType) {
                    throw CompilerError("anonymous struct declarations are not supported",
                                        resolveSourceLoc(*fieldMember, sm));
                }
                Type memberType = resolveType(
                    *fieldMember->type, scopeParams, constScope, &pkgRegistry, &sm);
                for (const auto* declarator : fieldMember->declarators) {
                    if (declarator->initializer) {
                        throw CompilerError("struct member initializers/defaults are not supported",
                                            resolveSourceLoc(*declarator, sm));
                    }
                    if (!declarator->dimensions.empty()) {
                        throw CompilerError("struct fields cannot be unpacked arrays",
                                            resolveSourceLoc(*declarator, sm));
                    }
                    std::string fieldName(declarator->name.valueText());
                    if (!seenNames.insert(fieldName).second) {
                        throw CompilerError(
                            "duplicate field name in struct typedef '" + typeName + "': " + fieldName,
                            resolveSourceLoc(*declarator, sm));
                    }
                    fields.push_back({.name = fieldName, .type = std::make_shared<Type>(memberType)});
                }
            }

            symbols.declareTypedef(
                scope, typeName,
                composeType(
                    buildStructType(
                        typeName,
                        std::format("{}::{}", structScopeName, typeName),
                        structSyntax,
                        std::move(fields),
                        typedefLoc),
                    {}, typedefUnpackedDims(), typedefLoc),
                typedefLoc);
            return;
        }

        if (syntax.type->kind == SyntaxKind::UnionType) {
            const UnresolvedTypedef td{.name = typeName, .syntax = syntax.type};
            const Type type = resolveUnionTypedef(td, scopeParams, constScope,
                std::format("{}::{}", structScopeName, typeName), &pkgRegistry, sm);
            symbols.declareTypedef(scope, typeName,
                composeType(type, {}, typedefUnpackedDims(), typedefLoc), typedefLoc);
            return;
        }
        throw CompilerError(
            "Only enum and struct typedefs are supported in generate scope",
            resolveSourceLoc(syntax, sm));
    }
}

// Declares one typedef of a generate scope in `ctx`'s current scope, which `ctx.params` is the
// parameter context of (`scopeParams`).
static void registerGenerateLocalTypedef(const TypedefDeclarationSyntax& syntax,
                                         const ResolutionContext& ctx,
                                         ParameterContext& scopeParams) {
    declareGenerateLocalTypedef(
        syntax, *ctx.symbols, ctx.current_scope, ctx.sm, ctx.pkgRegistry,
        ctx.instance_path.empty() ? ctx.thisModule->name : ctx.instance_path, scopeParams);
}

// Resolves one localparam declaration of a generate scope and declares its names in `ctx`'s
// current scope under their unqualified names; the Module records them qualified by the
// generate path.
static void registerGenerateLocalParam(
        const ParameterDeclarationStatementSyntax& statement,
        const ResolutionContext& ctx,
        ParameterContext& scopeParams) {
    {
        auto unresolved = extractParameter(statement.parameter, {}, ctx.sm);
        for (const auto& param : unresolved) {
            if (!param.defaultValue)
                throw CompilerError("localparam '" + param.name + "' must have a default value",
                                    resolveSourceLoc(statement, ctx.sm));
            Param resolved = resolveParameter(
                param, ctx.params, scopeParams, true,
                ctx.constScope(), &ctx.pkgRegistry, &ctx.sm);
            const std::string localName = resolved.name;
            if (!ctx.instance_path.empty())
                resolved.name = ctx.instance_path + "." + resolved.name;
            ctx.symbols->declare(ctx.current_scope, localName, SymKind::Localparam,
                                 resolved.type, ParamRef{resolved.name},
                                 param.valueParamLoc);
            ctx.thisModule->localparams.push_back(std::move(resolved));
        }
    }
}

// Declares the typedefs and localparams of a generate scope in member (source) order, so a
// declaration only sees the names declared before it in the scope (IEEE 1800-2023 6.20, 23.9);
// a use of a name declared later in the scope is rejected by SymbolTable::declare.
static void registerGenerateLocalDecls(const SyntaxList<MemberSyntax>& members,
                                       const ResolutionContext& ctx,
                                       ParameterContext& scopeParams) {
    for (const auto* member : members) {
        if (member->kind == SyntaxKind::TypedefDeclaration) {
            registerGenerateLocalTypedef(member->as<TypedefDeclarationSyntax>(), ctx, scopeParams);
        } else if (member->kind == SyntaxKind::ParameterDeclarationStatement) {
            registerGenerateLocalParam(
                member->as<ParameterDeclarationStatementSyntax>(), ctx, scopeParams);
        }
    }
}

// Resolve a list of generate-block members into the current ResolutionContext
void resolveGenerateMembersInPlace(
        const SyntaxList<MemberSyntax>& members,
        ResolutionContext& ctx) {
    ParameterContext scopeParams = ctx.params;
    ResolutionContext scopeCtx = ctx.child(scopeParams);
    scopeCtx.enterScope(ScopeKind::GenBlock, scopeCtx.instance_path);
    registerGenerateLocalDecls(members, scopeCtx, scopeParams);
    // Only locally-declared signals with NBA assignments are generate-local flops; the
    // declarations below record them in the symbol table.
    auto nbaTargets = collectNBATargets(members);
    // Pre-populate DFG nodes for all signal/net declarations
    resolveGenerateScopeDecls(members, nbaTargets, scopeCtx);
    // Process all members
    for (auto* m : members)
        resolveGenerateMemberInPlace(m, scopeCtx);
    ctx.local_nodes = std::move(scopeCtx.local_nodes);
    ctx.local_aggregate_bindings = std::move(scopeCtx.local_aggregate_bindings);
    ctx.current_write_origin = std::move(scopeCtx.current_write_origin);
    ctx.currently_inlining = std::move(scopeCtx.currently_inlining);
    ctx.is_subroutine_scope = scopeCtx.is_subroutine_scope;
    ctx.current_return_var = std::move(scopeCtx.current_return_var);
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

static void resolveElabSystemTask(const ElabSystemTaskSyntax& task, ResolutionContext& ctx) {
    std::string hierarchy(ctx.top_module_name);
    for (const auto& elem : ctx.occurrence.instance_path.elems) hierarchy += "." + elem;
    if (!ctx.instance_path.empty()) hierarchy += "." + ctx.instance_path;
    evaluateElabSystemTask(std::string(task.name.valueText()), task.arguments,
                           resolveSourceLoc(task, ctx.sm), ctx.params, ctx.pkgRegistry,
                           ctx.constScope(), ctx.sm, hierarchy);
}

void resolveGenerateMemberInPlace(
        const MemberSyntax* member,
        ResolutionContext& ctx) {
    switch (member->kind) {
        case SyntaxKind::ElabSystemTask:
            resolveElabSystemTask(member->as<ElabSystemTaskSyntax>(), ctx);
            break;

        case SyntaxKind::GenerateRegion: {
            auto& region = member->as<GenerateRegionSyntax>();
            resolveGenerateMembersInPlace(region.members, ctx);
            break;
        }

        case SyntaxKind::GenerateBlock: {
            auto& block = member->as<GenerateBlockSyntax>();
            if (block.beginName) {
                std::string blockName = std::string(block.beginName->name.valueText());
                std::string childPath = (ctx.instance_path.empty() ? "" : ctx.instance_path + ".")
                                        + blockName;
                ResolutionContext childCtx = ctx;
                childCtx.instance_path = childPath;
                childCtx.enterScope(ScopeKind::GenBlock, childPath);
                resolveGenerateMembersInPlace(block.members, childCtx);
            } else {
                resolveGenerateMembersInPlace(block.members, ctx);
            }
            break;
        }

        case SyntaxKind::IfGenerate: {
            auto& ifGen = member->as<IfGenerateSyntax>();
            const bool cond = evaluateConstantCondition(ifGen.condition, ctx.params, ctx.sm, ifGen, &ctx.pkgRegistry, ctx.constScope());
            const MemberSyntax* selectedBlock = cond ? ifGen.block
                : (ifGen.elseClause
                   ? static_cast<const MemberSyntax*>(ifGen.elseClause->clause.get()) : nullptr);
            if (!selectedBlock) break;

            // Extract block name for instance path
            std::string blockName;
            if (selectedBlock->kind == SyntaxKind::GenerateBlock) {
                auto& blk = selectedBlock->as<GenerateBlockSyntax>();
                if (blk.beginName)
                    blockName = std::string(blk.beginName->name.valueText());
            }

            if (!blockName.empty()) {
                // Named block: create child context with updated instance_path
                std::string childPath = (ctx.instance_path.empty() ? "" : ctx.instance_path + ".")
                                        + blockName;
                ResolutionContext childCtx = ctx;
                childCtx.instance_path = childPath;
                childCtx.enterScope(ScopeKind::GenBlock, childPath);

                if (selectedBlock->kind == SyntaxKind::GenerateBlock) {
                    resolveGenerateMembersInPlace(
                        selectedBlock->as<GenerateBlockSyntax>().members, childCtx);
                } else {
                    resolveGenerateMemberInPlace(selectedBlock, childCtx);
                }
            } else {
                // Unnamed block: process without new scope
                resolveGenerateMemberInPlace(selectedBlock, ctx);
            }
            break;
        }

        case SyntaxKind::LoopGenerate: {
            auto& loopGen = member->as<LoopGenerateSyntax>();
            std::string genvarName(loopGen.identifier.valueText());

            // Extract block name for instance path
            std::string blockName;
            if (loopGen.block->kind == SyntaxKind::GenerateBlock) {
                auto& blk = loopGen.block->as<GenerateBlockSyntax>();
                if (blk.beginName)
                    blockName = std::string(blk.beginName->name.valueText());
            }
            if (blockName.empty()) blockName = "genblk";

            // The loop's own scope declares the genvar, where the init / stop / step
            // expressions resolve it.
            const ScopeId loopScope =
                ctx.symbols->addScope(ctx.current_scope, ScopeKind::Block, "");
            ctx.symbols->declare(loopScope, genvarName, SymKind::Genvar, genvarType,
                                 SymbolTarget{});
            const ConstScope loopConst{ctx.symbols, loopScope};

            // Build per-iteration context with the genvar bound
            ParameterContext iterCtx = ctx.params;
            iterCtx.values[genvarName] = genvarInitialValue(
                loopGen, ctx.params, ctx.pkgRegistry, ctx.constScope(), ctx.sm);
            LoopUnrollGuard guard(genvarName, resolveSourceLoc(loopGen, ctx.sm));

            while (evaluateConstantCondition(loopGen.stopExpr, iterCtx, ctx.sm, loopGen, &ctx.pkgRegistry, loopConst)) {
                guard.enter(iterCtx.values.at(genvarName));
                int64_t genval =
                    iterCtx.values.at(genvarName).requireInt64("Generate loop variable '" + genvarName + "'");
                std::string childPath = (ctx.instance_path.empty() ? "" : ctx.instance_path + ".")
                                        + blockName + "[" + std::to_string(genval) + "]";

                // Per-iteration context: inherits parent local_nodes for outer-scope access
                ResolutionContext iterResCtx = ctx.child(iterCtx);
                iterResCtx.instance_path = childPath;
                iterResCtx.enterScope(ScopeKind::GenIter, childPath);
                iterResCtx.declareSymbol(genvarName, SymKind::Genvar, genvarType, SymbolTarget{});
                iterResCtx.is_sequential = false;
                iterResCtx.triggers = {};

                if (loopGen.block->kind == SyntaxKind::GenerateBlock) {
                    resolveGenerateMembersInPlace(
                        loopGen.block->as<GenerateBlockSyntax>().members, iterResCtx);
                } else {
                    resolveGenerateMemberInPlace(loopGen.block, iterResCtx);
                }

                iterCtx.values[genvarName] = evaluateStepExpr(
                    loopGen.iterationExpr, genvarName, genvarType, iterCtx, &ctx.pkgRegistry,
                    loopConst, &ctx.sm);
            }
            break;
        }

        case SyntaxKind::CaseGenerate: {
            auto& caseGen = member->as<CaseGenerateSyntax>();
            const MemberSyntax* selectedBlock = selectCaseGenerateBlock(
                caseGen, ctx.params, ctx.sm, &ctx.pkgRegistry, ctx.constScope());
            if (!selectedBlock) break;  // no match, no default: zero blocks instantiated

            std::string blockName;
            if (selectedBlock->kind == SyntaxKind::GenerateBlock) {
                auto& blk = selectedBlock->as<GenerateBlockSyntax>();
                if (blk.beginName)
                    blockName = std::string(blk.beginName->name.valueText());
            }

            if (!blockName.empty()) {
                std::string childPath = (ctx.instance_path.empty() ? "" : ctx.instance_path + ".")
                                        + blockName;
                ResolutionContext childCtx = ctx;
                childCtx.instance_path = childPath;
                childCtx.enterScope(ScopeKind::GenBlock, childPath);

                if (selectedBlock->kind == SyntaxKind::GenerateBlock) {
                    resolveGenerateMembersInPlace(
                        selectedBlock->as<GenerateBlockSyntax>().members, childCtx);
                } else {
                    resolveGenerateMemberInPlace(selectedBlock, childCtx);
                }
            } else {
                resolveGenerateMemberInPlace(selectedBlock, ctx);
            }
            break;
        }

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
            // Declared in the scope by registerGenerateLocalDecls.
            break;

        case SyntaxKind::GenvarDeclaration:
            // Genvars handled by LoopGenerate via params — nothing to do here
            break;

        case SyntaxKind::ConcurrentAssertionMember:
        case SyntaxKind::ImmediateAssertionMember:
            // Skipped: reported and branch-checked once at extraction (AssertionScanner).
            break;

        case SyntaxKind::ParameterDeclarationStatement:
            // Pre-scanned by registerGenerateLocalDecls — nothing to do here
            break;

        default:
            throw CompilerError(
                "Unsupported member inside generate block: " +
                std::string(toString(member->kind)),
                resolveSourceLoc(*member, ctx.sm));
    }
}

} // namespace mate
