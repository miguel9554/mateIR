#include "frontends/systemverilog/elaboration/generate_elaboration.h"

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
            int64_t cond = evaluateConstantExpr(ifGen.condition, ctx, sm, ifGen, &pkgRegistry, ConstScope{&symbols, scope});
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
            symbols.declare(loopScope, genvarName, SymKind::Genvar, Type::makeInteger(32, true),
                            SymbolTarget{});
            const ConstScope loopConst{&symbols, loopScope};
            ParameterContext iterCtx = ctx;
            iterCtx.values[genvarName] =
                integerConstant(evaluateConstantExpr(loopGen.initialExpr, ctx, sm, loopGen, &pkgRegistry, ConstScope{&symbols, scope}));

            while (evaluateConstantExpr(loopGen.stopExpr, iterCtx, sm, loopGen, &pkgRegistry, loopConst)) {
                const ScopeId iterScope = symbols.addScope(loopScope, ScopeKind::Block, "");
                // Inject localparams declared in the loop body before scanning the block.
                if (loopGen.block->kind == SyntaxKind::GenerateBlock) {
                    for (const auto* m : loopGen.block->as<GenerateBlockSyntax>().members) {
                        if (m->kind != SyntaxKind::ParameterDeclarationStatement) continue;
                        for (const auto& param : extractParameter(
                                m->as<ParameterDeclarationStatementSyntax>().parameter, {})) {
                            if (param.defaultValue) {
                                iterCtx.values[param.name] =
                                    integerConstant(evaluateConstantExpr(
                                        param.defaultValue, iterCtx, sm, *m, &pkgRegistry,
                                        ConstScope{&symbols, iterScope}));
                                symbols.declare(iterScope, param.name, SymKind::Localparam,
                                                Type::makeInteger(64, true), SymbolTarget{});
                            }
                        }
                    }
                }
                collectGenerateNBATargetsFromSelectedBlock(loopGen.block, iterCtx, sm, pkgRegistry, symbols, iterScope, out);
                iterCtx.values[genvarName] =
                    integerConstant(evaluateStepExpr(loopGen.iterationExpr, genvarName, iterCtx, &pkgRegistry, loopConst, &sm));
            }
            break;
        }
        case SyntaxKind::CaseGenerate: {
            const auto& caseGen = member->as<CaseGenerateSyntax>();
            int64_t selector = evaluateConstantExpr(caseGen.condition, ctx, sm, caseGen, &pkgRegistry, ConstScope{&symbols, scope});

            const MemberSyntax* selectedBlock = nullptr;
            const MemberSyntax* defaultBlock = nullptr;
            for (const auto* item : caseGen.items) {
                if (item->kind == SyntaxKind::DefaultCaseItem) {
                    const auto& defItem = item->as<DefaultCaseItemSyntax>();
                    defaultBlock = static_cast<const MemberSyntax*>(defItem.clause.get());
                } else if (item->kind == SyntaxKind::StandardCaseItem) {
                    if (selectedBlock) continue;
                    const auto& stdItem = item->as<StandardCaseItemSyntax>();
                    for (size_t ei = 0; ei < stdItem.expressions.size(); ++ei) {
                        int64_t val = evaluateConstantExpr(
                            stdItem.expressions[ei], ctx, sm, stdItem, &pkgRegistry, ConstScope{&symbols, scope});
                        if (val == selector) {
                            selectedBlock = static_cast<const MemberSyntax*>(stdItem.clause.get());
                            break;
                        }
                    }
                }
            }
            collectGenerateNBATargetsFromSelectedBlock(
                selectedBlock ? selectedBlock : defaultBlock, ctx, sm, pkgRegistry, symbols, scope, out);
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

            std::vector<int64_t> initialValues;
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
            ctx.local_declared_types[name] = type;
            ctx.local_aggregate_bindings[name] = ModuleNodeBinding{
                .aggregate_leaves = std::move(localLeafPlan),
                .leaves = flop.binding.q_leaves,
            };
            ctx.declareSymbol(name, SymKind::Flop, type,
                              FlopIndex{ctx.thisModule->flops.size()});
            ctx.thisModule->flops.push_back(std::move(flop));
        } else {
            // Wire / internal signal
            std::vector<AggregateLeafBinding> localLeafPlan;
            collectAggregateLeafPlan(type, name, {}, localLeafPlan);
            for (auto& leaf : localLeafPlan) {
                auto* node = ctx.graph.signal(ctx.instance_path, leaf.name);
                node->type = leaf.leaf_type;
                leaf.leaf = node;
            }
            if (!type.unpacked_dims.empty() || type.isStruct()) {
                ctx.local_declared_types[name] = type;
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
                    : SymbolTarget{ModuleNodeRef{ctx.instance_path + "." + name}});
            if (!ctx.instance_path.empty()) {
                std::string qualName = ctx.instance_path + "." + name;
                ModuleNode genSig;
                genSig.name = qualName;
                genSig.type = type;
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

// Declares the typedefs (and the members of enum typedefs) of a generate scope in `ctx`'s current
// scope, which `ctx.params` is the parameter context of (`scopeParams`).
static void registerGenerateLocalTypedefs(const SyntaxList<MemberSyntax>& members,
                                          const ResolutionContext& ctx,
                                          ParameterContext& scopeParams) {
    for (const auto* member : members) {
        if (member->kind != SyntaxKind::TypedefDeclaration) continue;
        const auto& syntax = member->as<TypedefDeclarationSyntax>();
        std::string typeName(syntax.name.valueText());
        if (ctx.symbols->findInScope(ctx.current_scope, typeName)) {
            throw CompilerError(
                "Duplicate typedef in generate scope: " + typeName,
                resolveSourceLoc(syntax, ctx.sm));
        }

        const auto typedefUnpackedDims = [&]() -> std::vector<Dimension> {
            if (syntax.dimensions.empty()) return {};
            return ResolveDimensions(
                syntax.dimensions, scopeParams, &ctx.pkgRegistry, &ctx.sm, ctx.constScope());
        };
        const auto typedefLoc = std::optional<SourceLoc>(resolveSourceLoc(syntax, ctx.sm));

        if (syntax.type->kind == SyntaxKind::EnumType) {
            const auto& enumSyntax = syntax.type->as<EnumTypeSyntax>();
            int width = 32;
            if (enumSyntax.baseType) {
                Type base = resolveType(
                    *enumSyntax.baseType, scopeParams, ctx.constScope(), &ctx.pkgRegistry, &ctx.sm);
                width = base.width;
            }

            std::vector<EnumMember> members;
            int64_t nextValue = 0;
            for (const auto* decl : enumSyntax.members) {
                int64_t value = nextValue;
                if (decl->initializer) {
                    value = evaluateConstantExpr(decl->initializer->expr, scopeParams, &ctx.pkgRegistry, ctx.constScope(), &ctx.sm);
                }
                members.push_back({std::string(decl->name.valueText()), value});
                nextValue = value + 1;
            }

            Type enumType = Type::makeEnum(typeName, width, members);
            ctx.symbols->declareTypedef(
                ctx.current_scope, typeName,
                composeType(enumType, {}, typedefUnpackedDims(), typedefLoc), typedefLoc);
            for (const auto& enumMember : members) {
                scopeParams.values[enumMember.name] =
                    ConstantValue::bits(enumType, enumMember.value);
                ctx.symbols->declare(ctx.current_scope, enumMember.name, SymKind::EnumMember,
                                     enumType, ParamRef{enumMember.name});
            }
            continue;
        }

        if (syntax.type->kind == SyntaxKind::StructType) {
            const auto& structSyntax = syntax.type->as<StructUnionTypeSyntax>();
            std::vector<StructField> fields;
            std::set<std::string> seenNames;
            for (const auto* fieldMember : structSyntax.members) {
                if (fieldMember->type->kind == SyntaxKind::StructType ||
                    fieldMember->type->kind == SyntaxKind::UnionType) {
                    throw CompilerError("anonymous struct declarations are not supported",
                                        resolveSourceLoc(*fieldMember, ctx.sm));
                }
                Type memberType = resolveType(
                    *fieldMember->type, scopeParams, ctx.constScope(), &ctx.pkgRegistry, &ctx.sm);
                for (const auto* declarator : fieldMember->declarators) {
                    if (declarator->initializer) {
                        throw CompilerError("struct member initializers/defaults are not supported",
                                            resolveSourceLoc(*declarator, ctx.sm));
                    }
                    if (!declarator->dimensions.empty()) {
                        throw CompilerError("struct fields cannot be unpacked arrays",
                                            resolveSourceLoc(*declarator, ctx.sm));
                    }
                    std::string fieldName(declarator->name.valueText());
                    if (!seenNames.insert(fieldName).second) {
                        throw CompilerError(
                            "duplicate field name in struct typedef '" + typeName + "': " + fieldName,
                            resolveSourceLoc(*declarator, ctx.sm));
                    }
                    fields.push_back({.name = fieldName, .type = std::make_shared<Type>(memberType)});
                }
            }

            ctx.symbols->declareTypedef(
                ctx.current_scope, typeName,
                composeType(
                    Type::makeStruct(
                        typeName,
                        std::format("{}::{}", ctx.instance_path.empty() ? ctx.thisModule->name : ctx.instance_path,
                                    typeName),
                        !structSyntax.packed.isMissing(),
                        std::move(fields)),
                    {}, typedefUnpackedDims(), typedefLoc),
                typedefLoc);
            continue;
        }

        throw CompilerError(
            "Only enum and struct typedefs are supported in generate scope",
            resolveSourceLoc(syntax, ctx.sm));
    }
}

// Resolves the localparams of a generate scope and declares them in `ctx`'s current scope under
// their unqualified names; the Module records them qualified by the generate path.
static void registerGenerateLocalParams(
        const SyntaxList<MemberSyntax>& members,
        const ResolutionContext& ctx,
        ParameterContext& scopeParams) {
    for (const auto* member : members) {
        if (member->kind != SyntaxKind::ParameterDeclarationStatement) continue;
        const auto& statement = member->as<ParameterDeclarationStatementSyntax>();
        auto unresolved = extractParameter(statement.parameter, {});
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
                                 resolved.type, ParamRef{resolved.name});
            ctx.thisModule->localparams.push_back(std::move(resolved));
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
    registerGenerateLocalTypedefs(members, scopeCtx, scopeParams);
    registerGenerateLocalParams(members, scopeCtx, scopeParams);
    // Pre-scan NBA targets in this scope, then intersect with local declarations.
    // Only locally-declared signals that have NBA assignments are generate-local flops.
    // Module-level flops assigned inside a generate block must NOT be added here —
    // they already have module-level trigger keys and shadowing them causes missing facts.
    auto nbaTargets = collectNBATargets(members);
    for (const auto* m : members) {
        if (m->kind != SyntaxKind::DataDeclaration) continue;
        for (const auto* decl : m->as<DataDeclarationSyntax>().declarators) {
            std::string name(decl->name.valueText());
            if (nbaTargets.count(name))
                scopeCtx.local_flop_names.insert(name);
        }
    }
    // Pre-populate DFG nodes for all signal/net declarations
    resolveGenerateScopeDecls(members, nbaTargets, scopeCtx);
    // Process all members
    for (auto* m : members)
        resolveGenerateMemberInPlace(m, scopeCtx);
    ctx.combDrivers = std::move(scopeCtx.combDrivers);
    ctx.local_nodes = std::move(scopeCtx.local_nodes);
    ctx.local_declared_types = std::move(scopeCtx.local_declared_types);
    ctx.local_aggregate_bindings = std::move(scopeCtx.local_aggregate_bindings);
    ctx.local_flop_names = std::move(scopeCtx.local_flop_names);
    ctx.current_write_origin = std::move(scopeCtx.current_write_origin);
    retireScopePartialTargets(scopeCtx);
    ctx.partial_drivers = std::move(scopeCtx.partial_drivers);
    ctx.write_states = std::move(scopeCtx.write_states);
    ctx.subroutine_locals = std::move(scopeCtx.subroutine_locals);
    ctx.currently_inlining = std::move(scopeCtx.currently_inlining);
    ctx.is_subroutine_scope = scopeCtx.is_subroutine_scope;
    ctx.current_return_var = std::move(scopeCtx.current_return_var);
}

void resolveGenerateMemberInPlace(
        const MemberSyntax* member,
        ResolutionContext& ctx) {
    switch (member->kind) {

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
                childCtx.combDrivers = {};
                resolveGenerateMembersInPlace(block.members, childCtx);
                ctx.combDrivers = childCtx.combDrivers;
                ctx.partial_drivers = childCtx.partial_drivers;
                ctx.write_states = childCtx.write_states;
            } else {
                resolveGenerateMembersInPlace(block.members, ctx);
            }
            break;
        }

        case SyntaxKind::IfGenerate: {
            auto& ifGen = member->as<IfGenerateSyntax>();
            int64_t cond = evaluateConstantExpr(ifGen.condition, ctx.params, ctx.sm, ifGen, &ctx.pkgRegistry, ctx.constScope());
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
                childCtx.combDrivers = {};

                if (selectedBlock->kind == SyntaxKind::GenerateBlock) {
                    resolveGenerateMembersInPlace(
                        selectedBlock->as<GenerateBlockSyntax>().members, childCtx);
                } else {
                    resolveGenerateMemberInPlace(selectedBlock, childCtx);
                }
                ctx.combDrivers = childCtx.combDrivers;
                ctx.partial_drivers = childCtx.partial_drivers;
                ctx.write_states = childCtx.write_states;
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
            ctx.symbols->declare(loopScope, genvarName, SymKind::Genvar,
                                 Type::makeInteger(32, true), SymbolTarget{});
            const ConstScope loopConst{ctx.symbols, loopScope};

            // Build per-iteration context with the genvar bound
            ParameterContext iterCtx = ctx.params;
            iterCtx.values[genvarName] =
                integerConstant(evaluateConstantExpr(loopGen.initialExpr, ctx.params, ctx.sm, loopGen, &ctx.pkgRegistry, ctx.constScope()));

            while (evaluateConstantExpr(loopGen.stopExpr, iterCtx, ctx.sm, loopGen, &ctx.pkgRegistry, loopConst)) {
                int64_t genval =
                    iterCtx.values.at(genvarName).requireInt64("Generate loop variable '" + genvarName + "'");
                std::string childPath = (ctx.instance_path.empty() ? "" : ctx.instance_path + ".")
                                        + blockName + "[" + std::to_string(genval) + "]";

                // Per-iteration context: inherits parent local_nodes for outer-scope access
                ResolutionContext iterResCtx = ctx.child(iterCtx);
                iterResCtx.instance_path = childPath;
                iterResCtx.enterScope(ScopeKind::GenIter, childPath);
                iterResCtx.declareSymbol(genvarName, SymKind::Genvar,
                                         Type::makeInteger(32, true), SymbolTarget{});
                iterResCtx.is_sequential = false;
                iterResCtx.triggers = {};
                iterResCtx.combDrivers = {};
                iterResCtx.local_flop_names = {};

                if (loopGen.block->kind == SyntaxKind::GenerateBlock) {
                    resolveGenerateMembersInPlace(
                        loopGen.block->as<GenerateBlockSyntax>().members, iterResCtx);
                } else {
                    resolveGenerateMemberInPlace(loopGen.block, iterResCtx);
                }
                ctx.partial_drivers = iterResCtx.partial_drivers;
                ctx.write_states = iterResCtx.write_states;

                iterCtx.values[genvarName] =
                    integerConstant(evaluateStepExpr(loopGen.iterationExpr, genvarName, iterCtx, &ctx.pkgRegistry, loopConst, &ctx.sm));
            }
            break;
        }

        case SyntaxKind::CaseGenerate: {
            auto& caseGen = member->as<CaseGenerateSyntax>();
            int64_t selector = evaluateConstantExpr(caseGen.condition, ctx.params, ctx.sm, caseGen, &ctx.pkgRegistry, ctx.constScope());

            const MemberSyntax* selectedBlock = nullptr;
            const MemberSyntax* defaultBlock  = nullptr;

            for (const auto* item : caseGen.items) {
                if (item->kind == SyntaxKind::DefaultCaseItem) {
                    const auto& defItem = item->as<DefaultCaseItemSyntax>();
                    defaultBlock = static_cast<const MemberSyntax*>(defItem.clause.get());
                } else if (item->kind == SyntaxKind::StandardCaseItem) {
                    if (selectedBlock) continue;  // already matched an earlier arm
                    const auto& stdItem = item->as<StandardCaseItemSyntax>();
                    for (size_t ei = 0; ei < stdItem.expressions.size(); ++ei) {
                        int64_t val = evaluateConstantExpr(
                            stdItem.expressions[ei], ctx.params, ctx.sm, stdItem, &ctx.pkgRegistry, ctx.constScope());
                        if (val == selector) {
                            selectedBlock = static_cast<const MemberSyntax*>(stdItem.clause.get());
                            break;
                        }
                    }
                }
            }

            if (!selectedBlock) selectedBlock = defaultBlock;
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
                childCtx.combDrivers = {};

                if (selectedBlock->kind == SyntaxKind::GenerateBlock) {
                    resolveGenerateMembersInPlace(
                        selectedBlock->as<GenerateBlockSyntax>().members, childCtx);
                } else {
                    resolveGenerateMemberInPlace(selectedBlock, childCtx);
                }
                ctx.combDrivers = childCtx.combDrivers;
                ctx.partial_drivers = childCtx.partial_drivers;
                ctx.write_states = childCtx.write_states;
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

            ParameterContext instCtx;
            if (moduleInst.parameters)
                instCtx = parseParameterValueAssignment(
                    *moduleInst.parameters, ctx.params, ctx.pkgRegistry, ctx.sm, ctx.constScope());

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
                                             qualifiedName, instCtx,
                                             childOccurrencePath, ctx);
            }
            break;
        }

        case SyntaxKind::DataDeclaration:
        case SyntaxKind::NetDeclaration:
            // Pre-populated by resolveGenerateScopeDecls — nothing to do here
            break;

        case SyntaxKind::TypedefDeclaration:
            // Declared in the scope by registerGenerateLocalTypedefs.
            break;

        case SyntaxKind::GenvarDeclaration:
            // Genvars handled by LoopGenerate via params — nothing to do here
            break;

        case SyntaxKind::ParameterDeclarationStatement:
            // Pre-scanned by registerGenerateLocalParams — nothing to do here
            break;

        default:
            throw CompilerError(
                "Unsupported member inside generate block: " +
                std::string(toString(member->kind)),
                resolveSourceLoc(*member, ctx.sm));
    }
}

} // namespace mate
