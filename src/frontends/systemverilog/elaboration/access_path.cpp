#include "frontends/systemverilog/elaboration/access_path.h"

#include "frontends/systemverilog/elaboration/constant_eval.h"
#include "frontends/systemverilog/elaboration/elaboration_internal.h"
#include "frontends/systemverilog/syntax_helpers.h"
#include "util/source_loc_resolve.h"

#include "slang/syntax/AllSyntax.h"
#include "slang/syntax/SyntaxVisitor.h"

#include <algorithm>
#include <format>

using namespace slang::syntax;

namespace mate {
namespace {

std::optional<SourceLoc> accessLoc(const SyntaxNode& node, const slang::SourceManager* sm) {
    if (sm) return resolveSourceLoc(node, *sm);
    return std::nullopt;
}

void appendSelector(AccessPath& path, const ElementSelectSyntax& select,
                    const ExpressionSyntax& owner, const slang::SourceManager* sm) {
    const auto loc = accessLoc(select, sm);
    if (!select.selector) throw CompilerError("Empty selector not allowed.", loc);
    const auto* selector = select.selector;
    using Kind = AccessStep::Kind;
    Kind kind;
    switch (selector->kind) {
        case SyntaxKind::BitSelect:
            path.steps.push_back({Kind::Index, loc, {}, selector->as<BitSelectSyntax>().expr,
                                  nullptr, selector, &owner});
            return;
        case SyntaxKind::SimpleRangeSelect: kind = Kind::Range; break;
        case SyntaxKind::AscendingRangeSelect: kind = Kind::IndexedUp; break;
        case SyntaxKind::DescendingRangeSelect: kind = Kind::IndexedDown; break;
        default:
            throw CompilerError("Unsupported selector kind: " + std::string(toString(selector->kind)),
                                loc);
    }
    const auto& range = selector->as<RangeSelectSyntax>();
    path.steps.push_back({kind, loc, {}, range.left, range.right, selector, &owner});
}

void appendName(AccessPath& path, const ExpressionSyntax& expr,
                const ExpressionSyntax& owner, const slang::SourceManager* sm, bool member) {
    const auto loc = accessLoc(expr, sm);
    const IdentifierSelectNameSyntax* selected = nullptr;
    std::string name;
    if (expr.kind == SyntaxKind::IdentifierName) {
        name = expr.as<IdentifierNameSyntax>().identifier.valueText();
    } else if (expr.kind == SyntaxKind::IdentifierSelectName) {
        selected = &expr.as<IdentifierSelectNameSyntax>();
        name = selected->identifier.valueText();
    } else {
        throw CompilerError("Unsupported name in access path", loc);
    }
    if (member) {
        path.steps.push_back({AccessStep::Kind::Member, loc, name, nullptr, nullptr, nullptr, &owner});
    } else {
        path.root = {&expr, loc, name, {}, {}, {}};
    }
    if (selected) {
        for (const auto* select : selected->selectors) appendSelector(path, *select, owner, sm);
    }
}

void parse(AccessPath& path, const ExpressionSyntax& expr, const slang::SourceManager* sm) {
    switch (expr.kind) {
        case SyntaxKind::IdentifierName:
        case SyntaxKind::IdentifierSelectName:
            appendName(path, expr, expr, sm, false);
            return;
        case SyntaxKind::ElementSelectExpression: {
            const auto& select = expr.as<ElementSelectExpressionSyntax>();
            parse(path, *select.left, sm);
            appendSelector(path, *select.select, expr, sm);
            return;
        }
        case SyntaxKind::MemberAccessExpression: {
            const auto& member = expr.as<MemberAccessExpressionSyntax>();
            parse(path, *member.left, sm);
            path.steps.push_back({AccessStep::Kind::Member, accessLoc(member, sm),
                                  std::string(member.name.valueText()), nullptr, nullptr,
                                  nullptr, &expr});
            return;
        }
        case SyntaxKind::ScopedName: {
            const auto& scoped = expr.as<ScopedNameSyntax>();
            if (isPackageScopedName(scoped)) {
                if (scoped.left->kind != SyntaxKind::IdentifierName) {
                    throw CompilerError("Unsupported package name in access path",
                                        accessLoc(expr, sm));
                }
                appendName(path, *scoped.right, expr, sm, false);
                path.root.package = scoped.left->as<IdentifierNameSyntax>().identifier.valueText();
                path.root.loc = accessLoc(expr, sm);
            } else {
                parse(path, *scoped.left, sm);
                appendName(path, *scoped.right, expr, sm, true);
            }
            return;
        }
        default:
            path.root = {&expr, accessLoc(expr, sm), {}, {}, {}, {}};
    }
}

class NonblockingTargetScan : public SyntaxVisitor<NonblockingTargetScan> {
public:
    const slang::SourceManager& sm;
    std::set<std::string> roots;

    explicit NonblockingTargetScan(const slang::SourceManager& sm) : sm(sm) {}

    // Generate blocks find their own flops during elaboration.
    void handle(const LoopGenerateSyntax&) {}
    void handle(const IfGenerateSyntax&) {}
    void handle(const CaseGenerateSyntax&) {}
    void handle(const GenerateRegionSyntax&) {}
    void handle(const GenerateBlockSyntax&) {}
    // Also covers tasks. Their assignments are not module-level flops.
    void handle(const FunctionDeclarationSyntax&) {}
    // Skipped assertions are never looked into (see AssertionScanner)
    void handle(const ConcurrentAssertionStatementSyntax&) {}
    void handle(const ImmediateAssertionStatementSyntax&) {}

    void handle(const BinaryExpressionSyntax& node) {
        if (node.kind == SyntaxKind::NonblockingAssignmentExpression) addTarget(*node.left);
        visitDefault(node);
    }

private:
    // A select or member of a variable makes the whole variable a flop.
    void addTarget(const ExpressionSyntax& target) {
        if (target.kind == SyntaxKind::ConcatenationExpression) {
            for (const auto* part : target.as<ConcatenationExpressionSyntax>().expressions) {
                addTarget(*part);
            }
            return;
        }
        const auto root = parseAccessPath(target, &sm).root;
        // Rejected here: an assignment that is never elaborated (dead branch) is still illegal.
        if (!root.package.empty()) {
            throw CompilerError("A package item cannot be the target of a nonblocking assignment "
                                "(mate has no package variables): " + root.package + "::" + root.name,
                                root.loc);
        }
        if (root.name.empty()) {
            throw CompilerError("Not supported in NB assign: " +
                                    std::string(toString(root.expression->kind)),
                                resolveSourceLoc(*root.expression, sm));
        }
        roots.insert(root.name);
    }
};

}  // namespace

std::set<std::string> nonblockingTargetRoots(const SyntaxNode& node, const slang::SourceManager& sm) {
    NonblockingTargetScan scan(sm);
    node.visit(scan);
    return std::move(scan.roots);
}

AccessPath parseAccessPath(const ExpressionSyntax& expr, const slang::SourceManager* sm) {
    AccessPath path;
    parse(path, expr, sm);
    return path;
}

bool joinInterfaceArrayParameter(AccessPath& path, const ParameterContext& params,
                                 const PackageRegistry* packages, const ConstScope& scope,
                                 const slang::SourceManager* sm) {
    auto& root = path.root;
    const auto member = std::ranges::find(path.steps, AccessStep::Kind::Member, &AccessStep::kind);
    if (member == path.steps.begin() || member == path.steps.end()) return false;
    if (std::any_of(path.steps.begin(), member, [](const AccessStep& step) {
            return step.kind != AccessStep::Kind::Index;
        })) return false;
    const std::string qualified = root.name + "." + member->member;
    const Symbol* param = scope.symbols->lookup(scope.scope, qualified, member->loc);
    if (!param || (param->kind != SymKind::Param && param->kind != SymKind::Localparam)) return false;
    if (!param->interfaceDims) {
        throw CompilerError(std::format("'{}' is read before the dimensions of '{}' are resolved",
                                        qualified, root.name), member->loc);
    }
    const auto& dims = *param->interfaceDims;
    const auto indices = static_cast<size_t>(member - path.steps.begin());
    if (indices != dims.size()) {
        throw CompilerError(std::format(
            "'{}' is read with {} indices of '{}', which has {} instance array dimensions",
            qualified, indices, root.name, dims.size()), member->loc);
    }
    for (size_t i = 0; i < indices; ++i) {
        const auto& step = path.steps[i];
        const int64_t index = evaluateConstantExpr(step.first, params, packages, scope, sm);
        if (index < std::min(dims[i].left, dims[i].right) ||
            index > std::max(dims[i].left, dims[i].right)) {
            throw CompilerError(std::format("Interface array index {} out of bounds [{}:{}]",
                                            index, dims[i].left, dims[i].right), step.loc);
        }
    }
    root.name = qualified;
    root.loc = member->loc;
    path.steps.erase(path.steps.begin(), member + 1);
    return true;
}

AccessPath parseAccessPath(const ExpressionSyntax& expr, ResolutionContext& ctx) {
    auto path = parseAccessPath(expr, ctx.sm);
    auto& root = path.root;
    if (root.name.empty() || !root.package.empty() || path.steps.empty()) return path;
    if (!ctx.flattened_struct_array_symbols.empty()) {
        const auto* symbol = ctx.symbols->lookup(ctx.current_scope, root.name, root.loc);
        if (symbol && ctx.flattened_struct_array_symbols.contains(symbol->id)) {
            throw CompilerError("Select on flattened struct-array subroutine variable '" +
                                root.name + "' is not supported", path.steps.front().loc);
        }
    }
    if (!isIfaceBaseName(ctx, root.name)) return path;
    const auto member = std::ranges::find(path.steps, AccessStep::Kind::Member, &AccessStep::kind);
    if (member == path.steps.end()) return path;
    root.interfaceBase = root.name;
    root.interfaceMember = member->member;
    root.loc = resolveSourceLoc(*member->owner, ctx.sm);
    const std::string qualified =
        resolveIfaceMemberName(ctx, root.interfaceBase, root.interfaceMember, root.loc);
    if (joinInterfaceArrayParameter(path, ctx.params, &ctx.pkgRegistry, ctx.constScope(), &ctx.sm)) {
        return path;
    }
    root.name = qualified;
    for (auto it = path.steps.begin(); it != member; ++it) it->owner = member->owner;
    path.steps.erase(member);
    return path;
}

}  // namespace mate
