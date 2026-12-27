#include "frontends/systemverilog/elaboration/constant_function.h"
#include "mateir/type_rules.h"

#include "frontends/systemverilog/elaboration/constant_eval.h"
#include "frontends/systemverilog/elaboration/generate_elaboration.h"
#include "frontends/systemverilog/elaboration/type_resolve.h"
#include "frontends/systemverilog/syntax_helpers.h"
#include "util/source_loc_resolve.h"

#include "slang/syntax/AllSyntax.h"

#include <algorithm>
#include <span>

namespace mate {
using namespace slang::syntax;

ConstantValue zeroConstant(const Type& type) {
    if (type.usesElementLeaves()) {
        return ConstantValue::array(type, std::vector<ConstantValue>(
            indexRange(type).size(), zeroConstant(type.arrayElementType())));
    }
    if (type.isUnpackedStruct()) {
        std::vector<ConstantValue> fields;
        for (const auto& field : type.structInfo().fields.values()) {
            fields.push_back(zeroConstant(field.type));
        }
        return ConstantValue::orderedStruct(type, std::move(fields));
    }
    return ConstantValue::fill(type, false);
}

void ConstantPathStep::write(ConstantValue& base, ConstantValue value) const {
    if (count) {
        auto elements = base.asAggregate().elements;
        for (size_t i = 0; i < count; ++i) elements.at(first + i) = value.element(i);
        base = ConstantValue::aggregate(base.type(), std::move(elements));
        return;
    }
    if (element) {
        auto elements = base.asAggregate().elements;
        elements.at(*element) = std::move(value);
        base = ConstantValue::aggregate(base.type(), std::move(elements));
        return;
    }
    const auto bits = base.toBitVectorValue();
    const int end = lowBit + type.packedElementWidth();
    std::vector<BitVectorValue> parts;
    if (end < bits.width()) parts.push_back(bits.slice(bits.width() - 1, end));
    parts.push_back(value.toBitVectorValue());
    if (lowBit > 0) parts.push_back(bits.slice(lowBit - 1, 0));
    const auto joined = BitVectorValue::concat(parts);
    base = ConstantValue::bitWords(base.type(), {joined.words().begin(), joined.words().end()});
}

SubroutineInfo::DeclScope declScopeOf(const Symbol& sym, SymbolTable& symbols,
                                     const PackageRegistry& registry,
                                     const SubroutineInfo::DeclScope* moduleScope) {
    const ScopeId scope = sym.scope;
    const Scope& sc = symbols.scope(scope);
    if (sc.kind == ScopeKind::Package) {
        const PackageEntry& entry = registry.at(sc.package);
        return SubroutineInfo::DeclScope{
            .scope = symbols.packageFunctionScope(sym.id), .params = &entry.paramCtx};
    }
    if (sc.kind == ScopeKind::Module && moduleScope &&
        moduleScope->scope == scope) {
        return *moduleScope;
    }
    throw CompilerError("Function declared in an unsupported scope");
}

// Look up a subroutine by name expression (IdentifierName or ScopedName) through the symbol
// table: the scope chain, its explicit imports and its wildcard imports, or `pkg::name`.
const Symbol& lookupSubroutineSymbol(
        const ExpressionSyntax* nameExpr,
        const SourceLoc& loc,
        SymbolTable& symbols, ScopeId scope, const PackageRegistry& registry,
        const ConstantFrame* frame)
{
    const Symbol* sym = nullptr;
    if (nameExpr->kind == SyntaxKind::IdentifierName) {
        std::string name(nameExpr->as<IdentifierNameSyntax>().identifier.valueText());
        sym = symbols.lookup(scope, name, loc, /*subroutineCall=*/true);
        if (sym && frame && frame->result == sym->id) {
            sym = symbols.lookup(symbols.scope(sym->scope).parent, name, loc,
                                 /*subroutineCall=*/true);
        }
        if (!sym) throw CompilerError("Unknown function: " + name, loc);
        if (sym->kind != SymKind::Function) {
            throw CompilerError("'" + name + "' is not a function", loc);
        }
    } else if (nameExpr->kind == SyntaxKind::ScopedName) {
        auto& scoped = nameExpr->as<ScopedNameSyntax>();
        if (!isPackageScopedName(scoped)) {
            throw CompilerError("Hierarchical function calls, including interface method calls, are not supported", loc);
        }
        if (scoped.left->kind != SyntaxKind::IdentifierName ||
            scoped.right->kind != SyntaxKind::IdentifierName) {
            throw CompilerError("Unsupported scoped function name", loc);
        }
        std::string pkgName(scoped.left->as<IdentifierNameSyntax>().identifier.valueText());
        std::string funcName(scoped.right->as<IdentifierNameSyntax>().identifier.valueText());
        const ScopeId pkgScope = ensurePackageScope(symbols, registry, pkgName, loc);
        sym = symbols.findFunctionInScope(pkgScope, funcName);
        if (!sym || sym->kind != SymKind::Function) {
            throw CompilerError("Unknown package function: " + pkgName + "::" + funcName, loc);
        }
    } else if (nameExpr->kind == SyntaxKind::MemberAccessExpression) {
        throw CompilerError("Hierarchical function calls, including interface method calls, are not supported", loc);
    } else {
        throw CompilerError(
            "Unsupported function name kind: " + std::string(toString(nameExpr->kind)), loc);
    }
    return *sym;
}

// A task/function is static unless declared `automatic` or defined inside a module/interface/
// program/package declared `automatic` (IEEE 1800-2023 13.4.2). Static subroutines are accepted
// only because their keyword-less locals can have no storage (checked at declaration and at reads).
bool subroutineIsStatic(const FunctionDeclarationSyntax& decl) {
    using slang::parsing::TokenKind;
    const TokenKind own = decl.prototype->lifetime.kind;
    if (own == TokenKind::AutomaticKeyword) return false;
    if (own == TokenKind::StaticKeyword) return true;
    for (const slang::syntax::SyntaxNode* n = decl.parent; n; n = n->parent) {
        if (n->kind == SyntaxKind::ModuleDeclaration || n->kind == SyntaxKind::InterfaceDeclaration ||
            n->kind == SyntaxKind::ProgramDeclaration || n->kind == SyntaxKind::PackageDeclaration) {
            return n->as<ModuleDeclarationSyntax>().header->lifetime.kind != TokenKind::AutomaticKeyword;
        }
    }
    return true;
}

std::vector<FormalArg> resolveFunctionFormals(const FunctionDeclarationSyntax& decl,
        const ParameterContext& params, const ConstScope& scope, const PackageRegistry& registry,
        const slang::SourceManager& sm, const SourceLoc& callLoc, bool constant) {
    const auto* portList = decl.prototype->portList;
    std::vector<FormalArg> formals;

    if (portList) {
        slang::parsing::TokenKind curDir = slang::parsing::TokenKind::InputKeyword; // default
        std::optional<Type> previousFormalType;
        for (const auto* portBase : portList->ports) {
            if (portBase->kind != SyntaxKind::FunctionPort) continue;
            auto& port = portBase->as<FunctionPortSyntax>();

            // Inherit direction if not specified (token is "missing"/invalid)
            const bool explicitDirection = port.direction.kind != slang::parsing::TokenKind::Unknown;
            if (explicitDirection)
                curDir = port.direction.kind;

            if (constant && curDir != slang::parsing::TokenKind::InputKeyword) {
                throw CompilerError("Constant functions require input formals",
                                    resolveSourceLoc(port, sm));
            }

            // Formal data type (IEEE 1800-2023 §13.3, §13.4): declared, else `logic` for the
            // first formal or one with an explicit direction, else inherited from the previous
            // formal. The formal's value is typed here; the actual is not converted to it
            // (Step T3a).
            const bool implicitType = !port.dataType ||
                (port.dataType->kind == SyntaxKind::ImplicitType &&
                 port.dataType->as<ImplicitTypeSyntax>().signing.valueText().empty() &&
                 port.dataType->as<ImplicitTypeSyntax>().dimensions.empty());
            Type formalType = Type::makeInteger(1, false);
            if (!implicitType) {
                formalType = resolveType(*port.dataType, params, scope,
                                         &registry, &sm);
            } else if (!explicitDirection && previousFormalType) {
                formalType = *previousFormalType;
            }
            auto unpacked = ResolveDimensions(port.declarator->dimensions, params,
                                              &registry, &sm, scope);
            previousFormalType = formalType;
            formalType = composeType(std::move(formalType), {}, unpacked, resolveSourceLoc(*port.declarator, sm));

            std::string formalName(port.declarator->name.valueText());
            if (std::any_of(formals.begin(), formals.end(),
                            [&](const FormalArg& formal) { return formal.name == formalName; })) {
                throw CompilerError("Duplicate function formal: " + formalName,
                                    callLoc);
            }
            formals.push_back({formalName, curDir, std::move(formalType),
                               resolveSourceLoc(*port.declarator, sm),
                               port.declarator->initializer
                                   ? std::optional(resolveSourceLoc(port, sm)) : std::nullopt});
        }
    }

    return formals;
}

std::vector<const ExpressionSyntax*> matchFunctionArguments(const InvocationExpressionSyntax& invoc,
        const FunctionDeclarationSyntax& decl, const std::vector<FormalArg>& formals,
        const std::string& funcName, const slang::SourceManager& sm) {
    const auto* portList = decl.prototype->portList;
    std::vector<const ExpressionSyntax*> actuals(formals.size(), nullptr);
    if (invoc.arguments) {
        if (!portList && !invoc.arguments->parameters.empty()) {
            throw CompilerError("Function '" + funcName + "' does not declare arguments",
                                resolveSourceLoc(invoc, sm));
        }

        size_t orderedIdx = 0;
        bool seenNamed = false;
        std::set<std::string> namedActuals;
        for (const auto* arg : invoc.arguments->parameters) {
            if (arg->kind == SyntaxKind::OrderedArgument) {
                if (seenNamed) {
                    throw CompilerError(
                        "Ordered function arguments cannot appear after named arguments",
                        resolveSourceLoc(*arg, sm));
                }
                if (orderedIdx >= formals.size()) {
                    throw CompilerError("Too many arguments in call to function '" + funcName + "'",
                                        resolveSourceLoc(*arg, sm));
                }
                actuals[orderedIdx++] = extractPortExpr(*arg->as<OrderedArgumentSyntax>().expr);
            } else if (arg->kind == SyntaxKind::NamedArgument) {
                seenNamed = true;
                const auto& named = arg->as<NamedArgumentSyntax>();
                std::string actualName(named.name.valueText());
                if (!named.expr) {
                    throw CompilerError(
                        "Named function argument '." + actualName + "' requires an expression",
                        resolveSourceLoc(*arg, sm));
                }
                if (!namedActuals.insert(actualName).second) {
                    throw CompilerError(
                        "Duplicate named function argument: " + actualName,
                        resolveSourceLoc(*arg, sm));
                }
                auto formalIt = std::find_if(
                    formals.begin(), formals.end(),
                    [&](const FormalArg& formal) { return formal.name == actualName; });
                if (formalIt == formals.end()) {
                    throw CompilerError(
                        "Unknown named function argument '." + actualName +
                        "' in call to function '" + funcName + "'",
                        resolveSourceLoc(*arg, sm));
                }
                const size_t idx = static_cast<size_t>(std::distance(formals.begin(), formalIt));
                if (actuals[idx]) {
                    throw CompilerError(
                        "Function argument '" + actualName + "' was already bound",
                        resolveSourceLoc(*arg, sm));
                }
                actuals[idx] = extractPortExpr(*named.expr);
            } else {
                throw CompilerError(
                    "Unsupported function argument kind: " + std::string(toString(arg->kind)),
                    resolveSourceLoc(*arg, sm));
            }
        }
    }
    return actuals;
}


namespace {

using slang::parsing::TokenKind;

SubroutineInfo constantCall(const InvocationExpressionSyntax& invocation,
                            const PackageRegistry* registry, const ConstScope& scope,
                            const slang::SourceManager* sm) {
    const auto at = sm ? std::optional(resolveSourceLoc(invocation, *sm)) : std::nullopt;
    if (!scope.allowFunctionCalls) {
        if (scope.frame) {
            throw CompilerError("Function call in a constant-only context inside a constant function",
                                at);
        }
        throw NotConstant("Function call requires hardware inlining", at);
    }
    if (!sm || !registry) throw CompilerError("Constant function call requires package scope", at);
    const auto& sym = lookupSubroutineSymbol(invocation.left, *at, *scope.symbols,
                                             scope.scope, *registry, scope.frame);
    const auto& declaring = scope.symbols->scope(sym.scope);
    const auto kind = declaring.kind;
    if (kind == ScopeKind::GenBlock || kind == ScopeKind::GenIter) {
        throw CompilerError("Constant function cannot be declared inside a generate block", at);
    }
    if (kind == ScopeKind::Module) {
        const auto* instanceParams = declaring.instance_params;
        if (!instanceParams) throw CompilerError("Missing declaring instance for constant function", at);
        return {.decl = std::get<FunctionRef>(sym.target).decl,
                .decl_scope = {scope.symbols->moduleFunctionScope(sym.id), instanceParams}};
    }
    return {.decl = std::get<FunctionRef>(sym.target).decl,
            .decl_scope = declScopeOf(sym, *scope.symbols, *registry, nullptr)};
}

Type functionResultType(const SubroutineInfo& info, SymbolTable& symbols,
                        const PackageRegistry& registry, const slang::SourceManager& sm,
                        const SourceLoc* moduleCall) {
    const auto& syntax = *info.decl->prototype->returnType;
    if (syntax.kind == SyntaxKind::VoidType) {
        throw CompilerError("Constant function must return a value", resolveSourceLoc(syntax, sm));
    }
    ConstantFrame signature;
    ConstScope scope{&symbols, info.decl_scope.scope, &signature, nullptr, false, moduleCall};
    return resolveType(syntax, *info.decl_scope.params, scope, &registry, &sm);
}

enum class Flow { Next, Return, Break, Continue };

class ConstantInterpreter {
public:
    ConstantInterpreter(const SubroutineInfo& info, const PackageRegistry& registry,
                        const slang::SourceManager& sm, SymbolTable& symbols, ConstantBudget& budget,
                        std::string name, const SourceLoc* moduleCall)
        : registry_(registry), sm_(sm), params_(*info.decl_scope.params),
          scope_{&symbols, symbols.addScope(info.decl_scope.scope, ScopeKind::Function, ""),
                 &frame_, &budget, true, moduleCall},
          name_(std::move(name)), staticFunction_(subroutineIsStatic(*info.decl)) {}

    void bind(const FormalArg& formal, ConstantValue value) {
        const SymbolId id = scope_.symbols->declare(scope_.scope, formal.name,
            SymKind::SubroutineLocal, formal.type, SymbolTarget{}, formal.loc);
        frame_.locals.insert_or_assign(id, convertConstantToType(value, formal.type, formal.loc));
    }

    ConstantValue run(const FunctionDeclarationSyntax& decl, const Type& resultType) {
        const auto at = loc(decl);
        result_ = scope_.symbols->declare(scope_.scope, name_, SymKind::SubroutineLocal,
                                          resultType, SymbolTarget{}, at);
        frame_.result = result_;
        frame_.locals.emplace(result_, zeroConstant(resultType));
        const auto flow = items(decl.items);
        if (flow == Flow::Break || flow == Flow::Continue) {
            throw CompilerError("break or continue outside a loop", at);
        }
        return convertConstantToType(frame_.locals.at(result_), resultType, at);
    }

private:
    const PackageRegistry& registry_;
    const slang::SourceManager& sm_;
    const ParameterContext& params_;
    ConstantFrame frame_;
    ConstScope scope_;
    std::string name_;
    bool staticFunction_;
    SymbolId result_;
    unsigned loopDepth_ = 0;
    std::map<std::pair<ScopeId, const SyntaxNode*>, ScopeId> scopes_;
    std::set<SymbolId> staticLocals_;

    SourceLoc loc(const SyntaxNode& node) const { return resolveSourceLoc(node, sm_); }

    void tick(const SyntaxNode& node) {
        if (++scope_.budget->steps > (1u << 24)) {
            throw CompilerError("Constant function '" + name_ + "' exceeded the statement limit",
                                loc(node));
        }
    }

    void enter(const SyntaxNode& node) {
        auto [it, inserted] = scopes_.try_emplace({scope_.scope, &node}, InvalidScope);
        if (inserted) {
            it->second = scope_.symbols->addScope(scope_.scope, ScopeKind::Block, "");
        }
        scope_.scope = it->second;
    }

    void leave(ScopeId parent) {
        for (const auto& [name, id] : scope_.symbols->scope(scope_.scope).names) {
            if (!staticLocals_.contains(id)) frame_.locals.erase(id);
        }
        scope_.scope = parent;
    }

    ConstantValue value(const ExpressionSyntax* expr, const Type& type) const {
        return evaluateConstantValue(expr, type, params_, registry_, scope_, sm_);
    }

    BitVectorValue bits(const ExpressionSyntax* expr) const {
        return evaluateConstant(expr, std::nullopt, params_, &registry_, scope_, &sm_)
            .toBitVectorValue();
    }

    bool test(const ExpressionSyntax* expr) const { return !bits(expr).isZero(); }

    void local(const DeclaratorSyntax& decl, Type type, bool isStatic) {
        const auto at = loc(decl);
        const std::string name(decl.name.valueText());
        if (isStatic && decl.initializer) {
            throw CompilerError("Static local '" + name + "' cannot have an initializer in a constant function",
                                at);
        }
        const Symbol* existing = scope_.symbols->findInScope(scope_.scope, name);
        if (existing && existing->loc && existing->loc->str() != at.str()) {
            throw CompilerError("Duplicate symbol declaration '" + name + "'", at);
        }
        if (existing && staticLocals_.contains(existing->id)) return;
        if (!decl.dimensions.empty()) {
            type = composeType(std::move(type), {},
                ResolveDimensions(decl.dimensions, params_, &registry_, &sm_,
                                  scope_.withoutFunctionCalls()), at);
        }
        ConstantValue initial = decl.initializer ? value(decl.initializer->expr, type)
                                                : zeroConstant(type);
        const SymbolId id = existing ? existing->id : scope_.symbols->declare(
            scope_.scope, name, SymKind::SubroutineLocal, type, SymbolTarget{}, at);
        frame_.locals.insert_or_assign(id, convertConstantToType(initial, type, at));
        if (isStatic) staticLocals_.insert(id);
    }

    template <typename Items>
    Flow items(const Items& list) {
        for (const auto* item : list) {
            if (item->kind == SyntaxKind::DataDeclaration) {
                tick(*item);
                const auto& decl = item->template as<DataDeclarationSyntax>();
                bool isStatic = staticFunction_;
                for (const auto& modifier : decl.modifiers) {
                    if (modifier.kind == TokenKind::AutomaticKeyword) isStatic = false;
                    if (modifier.kind == TokenKind::StaticKeyword) isStatic = true;
                }
                const auto type = resolveType(*decl.type, params_, scope_.withoutFunctionCalls(),
                                              &registry_, &sm_);
                for (const auto* variable : decl.declarators) local(*variable, type, isStatic);
            } else {
                const auto flow = statement(*item);
                if (flow != Flow::Next) return flow;
            }
        }
        return Flow::Next;
    }

    ConstantLvalue target(const ExpressionSyntax& lhs) const {
        return resolveConstantLvalue(lhs, params_, registry_, scope_, sm_);
    }

    const Type& targetType(const ConstantLvalue& path) const {
        return path.steps.empty() ? frame_.locals.at(path.root).type() : path.steps.back().type;
    }

    ConstantValue readTarget(const ConstantLvalue& path) const {
        auto current = frame_.locals.at(path.root);
        for (const auto& step : path.steps) current = step.read(current);
        return current;
    }

    static void writePath(ConstantValue& base, std::span<const ConstantPathStep> steps,
                          ConstantValue value) {
        if (steps.empty()) {
            base = std::move(value);
            return;
        }
        const auto& step = steps.front();
        if (steps.size() == 1) {
            step.write(base, std::move(value));
            return;
        }
        auto child = step.read(base);
        writePath(child, steps.subspan(1), std::move(value));
        step.write(base, std::move(child));
    }

    void expressionStatement(const ExpressionSyntax& expr) {
        const auto at = loc(expr);
        if (expr.kind == SyntaxKind::InvocationExpression) {
            const auto& call = expr.as<InvocationExpressionSyntax>();
            if (call.left->kind == SyntaxKind::SystemName) {
                const std::string name(call.left->as<SystemNameSyntax>().systemIdentifier.valueText());
                if (name == "$fatal" || name == "$error" || name == "$warning" || name == "$info") {
                    evaluateElabSystemTask(name, call.arguments, at, params_, registry_, scope_, sm_,
                                           name_);
                }
            } else {
                (void)evaluateConstantFunction(call, params_, &registry_, scope_, &sm_);
            }
            return;
        }
        const bool pre = expr.kind == SyntaxKind::UnaryPreincrementExpression ||
                         expr.kind == SyntaxKind::UnaryPredecrementExpression;
        const bool post = expr.kind == SyntaxKind::PostincrementExpression ||
                          expr.kind == SyntaxKind::PostdecrementExpression;
        if (pre || post) {
            const auto* operand = pre ? expr.as<PrefixUnaryExpressionSyntax>().operand.get()
                                      : expr.as<PostfixUnaryExpressionSyntax>().operand.get();
            const auto path = target(*operand);
            const auto& type = targetType(path);
            if (type.hasUnpackedDimensions() || type.isUnpackedStruct()) {
                throw CompilerError("Increment or decrement requires an integral target", at);
            }
            const auto current = readTarget(path).toBitVectorValue();
            const auto one = BitVectorValue::fromU64(1, current.width(), current.isSigned());
            const bool increment = expr.kind == SyntaxKind::UnaryPreincrementExpression ||
                                   expr.kind == SyntaxKind::PostincrementExpression;
            const auto next = increment ? current.add(one) : current.sub(one);
            writePath(frame_.locals.at(path.root), path.steps, convertConstantToType(
                ConstantValue::bitWords(Type::makeInteger(next.width(), next.isSigned()),
                                        {next.words().begin(), next.words().end()}), type, at));
            return;
        }
        if (expr.kind == SyntaxKind::AssignmentExpression) {
            const auto& assign = expr.as<BinaryExpressionSyntax>();
            const auto path = target(*assign.left);
            const auto& type = targetType(path);
            writePath(frame_.locals.at(path.root), path.steps,
                      convertConstantToType(value(assign.right, type), type, at));
            return;
        }
        if (const auto operation = constantCompoundOperation(expr.kind)) {
            const auto& assign = expr.as<BinaryExpressionSyntax>();
            const auto path = target(*assign.left);
            writePath(frame_.locals.at(path.root), path.steps, evaluateConstantCompoundAssignment(
                assign, *operation, readTarget(path), params_, registry_, scope_, sm_));
            return;
        }
        throw CompilerError("Unsupported constant function statement expression: " +
                            std::string(toString(expr.kind)), at);
    }

    Flow caseStatement(const CaseStatementSyntax& node) {
        const auto* clause = selectConstantCaseClause(node, params_, registry_, scope_, sm_);
        return clause ? statement(*clause) : Flow::Next;
    }

    template <typename Condition, typename Step>
    Flow loop(const StatementSyntax& body, Condition condition, Step step) {
        ++loopDepth_;
        while (condition()) {
            const auto flow = statement(body);
            if (flow == Flow::Return || flow == Flow::Break) {
                --loopDepth_;
                return flow == Flow::Return ? flow : Flow::Next;
            }
            step();
        }
        --loopDepth_;
        return Flow::Next;
    }

    Flow statement(const SyntaxNode& node) {
        tick(node);
        switch (node.kind) {
            case SyntaxKind::EmptyStatement:
            // Assertions are skipped, as the inliner skips them.
            case SyntaxKind::AssertPropertyStatement:
            case SyntaxKind::AssumePropertyStatement:
            case SyntaxKind::CoverPropertyStatement:
            case SyntaxKind::CoverSequenceStatement:
            case SyntaxKind::RestrictPropertyStatement:
            case SyntaxKind::ImmediateAssertStatement:
            case SyntaxKind::ImmediateAssumeStatement:
            case SyntaxKind::ImmediateCoverStatement:
                return Flow::Next;
            case SyntaxKind::SequentialBlockStatement: {
                const ScopeId saved = scope_.scope;
                enter(node);
                const auto& block = node.as<BlockStatementSyntax>();
                const auto flow = items(block.items);
                leave(saved);
                return flow;
            }
            case SyntaxKind::ExpressionStatement:
                expressionStatement(*node.as<ExpressionStatementSyntax>().expr);
                return Flow::Next;
            case SyntaxKind::VoidCastedCallStatement:
                expressionStatement(*node.as<VoidCastedCallStatementSyntax>().expr);
                return Flow::Next;
            case SyntaxKind::ConditionalStatement: {
                const auto& branch = node.as<ConditionalStatementSyntax>();
                if (branch.predicate->conditions.size() != 1 ||
                    branch.predicate->conditions[0]->matchesClause) {
                    throw CompilerError("Unsupported constant function if predicate", loc(node));
                }
                if (test(branch.predicate->conditions[0]->expr)) return statement(*branch.statement);
                return branch.elseClause ? statement(*branch.elseClause->clause) : Flow::Next;
            }
            case SyntaxKind::CaseStatement:
                return caseStatement(node.as<CaseStatementSyntax>());
            case SyntaxKind::ReturnStatement: {
                const auto& ret = node.as<ReturnStatementSyntax>();
                if (!ret.returnValue) {
                    throw CompilerError("Constant function return requires a value", loc(node));
                }
                const Type& type = scope_.symbols->symbol(result_).type.value();
                frame_.locals.at(result_) = convertConstantToType(value(ret.returnValue, type),
                                                                    type, loc(node));
                return Flow::Return;
            }
            case SyntaxKind::JumpStatement:
                if (!loopDepth_) throw CompilerError("break or continue outside a loop", loc(node));
                return node.as<JumpStatementSyntax>().breakOrContinue.kind == TokenKind::BreakKeyword
                    ? Flow::Break : Flow::Continue;
            case SyntaxKind::ForLoopStatement: {
                const auto& stmt = node.as<ForLoopStatementSyntax>();
                const ScopeId saved = scope_.scope;
                enter(node);
                std::optional<Type> type;
                for (const auto* init : stmt.initializers) {
                    tick(*init);
                    if (init->kind == SyntaxKind::ForVariableDeclaration) {
                        const auto& decl = init->as<ForVariableDeclarationSyntax>();
                        if (decl.type) {
                            type = resolveType(*decl.type, params_, scope_.withoutFunctionCalls(),
                                               &registry_, &sm_);
                        }
                        if (!type || !decl.declarator->initializer) {
                            throw CompilerError("For variable requires a type and initializer", loc(*init));
                        }
                        local(*decl.declarator, *type, false);
                    } else {
                        expressionStatement(init->as<ExpressionSyntax>());
                    }
                }
                const auto flow = loop(*stmt.statement,
                    [&] { return !stmt.stopExpr || test(stmt.stopExpr); },
                    [&] {
                        for (const auto* step : stmt.steps) {
                            tick(*step);
                            expressionStatement(*step);
                        }
                    });
                leave(saved);
                return flow;
            }
            case SyntaxKind::LoopStatement: {
                const auto& stmt = node.as<LoopStatementSyntax>();
                if (stmt.repeatOrWhile.kind == TokenKind::WhileKeyword) {
                    return loop(*stmt.statement, [&] { return test(stmt.expr); }, [] {});
                }
                auto count = bits(stmt.expr);
                const auto one = BitVectorValue::fromU64(1, count.width(), count.isSigned());
                return loop(*stmt.statement,
                    [&] { return !count.isZero() && !(count.isSigned() && count.getBit(count.width() - 1)); },
                    [&] { count = count.sub(one); });
            }
            case SyntaxKind::DoWhileStatement: {
                const auto& stmt = node.as<DoWhileStatementSyntax>();
                bool first = true;
                return loop(*stmt.statement, [&] { return std::exchange(first, false) || test(stmt.expr); },
                            [] {});
            }
            default:
                throw CompilerError("Unsupported constant function statement: " +
                                    std::string(toString(node.kind)), loc(node));
        }
    }
};

} // namespace

static CompilerError withCallNote(const CompilerError& error, const std::string& name,
                                  const SourceLoc& at) {
    auto notes = error.notes;
    notes.push_back("in call to " + name + " at " + at.str());
    if (!error.loc) return CompilerError(error.what(), at, std::move(notes));
    CompilerError located = error;
    located.notes = std::move(notes);
    return located;
}

static const SourceLoc* moduleCallPosition(const SubroutineInfo& info, const ConstScope& scope,
                                           const SourceLoc& at) {
    if (scope.symbols->scope(info.decl_scope.scope).kind != ScopeKind::Module) return nullptr;
    return scope.moduleConstantCall ? scope.moduleConstantCall : &at;
}

bool constantSystemFunction(std::string_view name) {
    // IEEE 1800-2023 11.2.1 and 20.4–20.9. The evaluator supports a subset.
    static constexpr std::string_view names[] = {
        "$timescale", "$timeprecision", "$rtoi", "$itor", "$realtobits", "$bitstoreal",
        "$shortrealtobits", "$bitstoshortreal", "$signed", "$unsigned", "$cast",
        "$bits", "$typename", "$isunbounded", "$dimensions", "$unpacked_dimensions",
        "$left", "$right", "$low", "$high", "$increment", "$size", "$clog2",
        "$ln", "$log10", "$exp", "$sqrt", "$pow", "$floor", "$ceil", "$sin", "$cos",
        "$tan", "$asin", "$acos", "$atan", "$atan2", "$hypot", "$sinh", "$cosh",
        "$tanh", "$asinh", "$acosh", "$atanh", "$countbits", "$countones", "$onehot",
        "$onehot0", "$isunknown", "$sformatf",
    };
    return std::ranges::find(names, name) != std::end(names);
}

std::vector<FormalArg> functionArgumentTypes(const Symbol& function,
        const PackageRegistry& registry, SymbolTable& symbols, const slang::SourceManager& sm,
        const SourceLoc& callLoc) {
    const auto& binding = symbols.scope(function.scope);
    const auto* params = binding.kind == ScopeKind::Package ? &registry.at(binding.package).paramCtx
                                                            : binding.instance_params;
    if (!params) return {};
    const auto lexical = binding.kind == ScopeKind::Package ? symbols.packageFunctionScope(function.id)
        : binding.kind == ScopeKind::Module ? symbols.moduleFunctionScope(function.id) : function.scope;
    const ConstScope scope{&symbols, lexical};
    return resolveFunctionFormals(*std::get<FunctionRef>(function.target).decl, *params, scope,
                                  registry, sm, callLoc, false);
}

Type constantFunctionType(const InvocationExpressionSyntax& invocation,
                          const PackageRegistry* registry, const ConstScope& scope,
                          const slang::SourceManager* sm) {
    const auto info = constantCall(invocation, registry, scope, sm);
    const auto at = resolveSourceLoc(invocation, *sm);
    try {
        return functionResultType(info, *scope.symbols, *registry, *sm, moduleCallPosition(info, scope, at));
    } catch (const CompilerError& error) {
        throw withCallNote(error, getFuncName(*info.decl), at);
    }
}

ConstantValue evaluateConstantFunction(const InvocationExpressionSyntax& invocation,
        const ParameterContext& params, const PackageRegistry* registry, const ConstScope& scope,
        const slang::SourceManager* sm) {
    const auto info = constantCall(invocation, registry, scope, sm);
    const auto at = resolveSourceLoc(invocation, *sm);
    const std::string name = getFuncName(*info.decl);
    ConstantBudget localBudget;
    auto& budget = scope.budget ? *scope.budget : localBudget;
    struct Depth {
        ConstantBudget& budget;
        ~Depth() { --budget.depth; }
    } depth{budget};
    ++budget.depth;
    try {
        if (budget.depth > 256) {
            throw CompilerError("Constant function '" + name + "' exceeded the call depth limit", at);
        }
        const auto* moduleCall = moduleCallPosition(info, scope, at);
        const Type type = functionResultType(info, *scope.symbols, *registry, *sm, moduleCall);
        ConstantFrame signatureFrame;
        ConstScope signature{scope.symbols, info.decl_scope.scope, &signatureFrame, &budget, false, moduleCall};
        const auto formals = resolveFunctionFormals(*info.decl, *info.decl_scope.params,
                                                     signature, *registry, *sm, at, true);
        const auto actuals = matchFunctionArguments(invocation, *info.decl, formals, name, *sm);
        ConstScope actualScope = scope;
        actualScope.budget = &budget;
        ConstantInterpreter body(info, *registry, *sm, *scope.symbols, budget, name, moduleCall);
        for (size_t i = 0; i < formals.size(); ++i) {
            if (!actuals[i]) {
                if (formals[i].defaultLoc) {
                    throw CompilerError("Default arguments in constant functions are not supported",
                                        formals[i].defaultLoc);
                }
                throw CompilerError("Missing argument '" + formals[i].name + "' in call to " + name, at);
            }
            body.bind(formals[i], evaluateConstantValue(actuals[i], formals[i].type, params,
                                                        *registry, actualScope, *sm));
        }
        return body.run(*info.decl, type);
    } catch (const CompilerError& error) {
        throw withCallNote(error, name, at);
    }
}

} // namespace mate
