#pragma once

#include "frontends/systemverilog/elaboration/elaboration_internal.h"

#include "slang/parsing/Token.h"

namespace mate {

struct ConstantFrame {
    std::unordered_map<SymbolId, ConstantValue> locals;
    std::optional<SymbolId> result;
};

struct ConstantBudget {
    uint32_t steps = 0;
    unsigned depth = 0;
};

ConstantValue zeroConstant(const Type& type);

struct ConstantPathStep {
    Type type;
    std::optional<size_t> element;
    int lowBit = 0;
    // A slice of an unpacked array: `count` elements from position `first` (0 = none).
    size_t first = 0;
    size_t count = 0;

    ConstantValue read(const ConstantValue& base) const;
    void write(ConstantValue& base, ConstantValue value) const;
};

struct ConstantLvalue {
    SymbolId root;
    std::vector<ConstantPathStep> steps;
};

ConstantLvalue resolveConstantLvalue(const slang::syntax::ExpressionSyntax& expr,
    const ParameterContext& params, const PackageRegistry& registry, const ConstScope& scope,
    const slang::SourceManager& sm);

struct FormalArg {
    std::string name;
    slang::parsing::TokenKind direction;
    Type type;
    SourceLoc loc;
    std::optional<SourceLoc> defaultLoc;
};

const Symbol& lookupSubroutineSymbol(const slang::syntax::ExpressionSyntax* nameExpr,
    const SourceLoc& loc, SymbolTable& symbols, ScopeId scope, const PackageRegistry& registry,
    const ConstantFrame* frame = nullptr);
SubroutineInfo::DeclScope declScopeOf(const Symbol& sym, SymbolTable& symbols,
    const PackageRegistry& registry, const SubroutineInfo::DeclScope* moduleScope);
bool subroutineIsStatic(const slang::syntax::FunctionDeclarationSyntax& decl);
std::vector<FormalArg> resolveFunctionFormals(const slang::syntax::FunctionDeclarationSyntax& decl,
    const ParameterContext& params, const ConstScope& scope, const PackageRegistry& registry,
    const slang::SourceManager& sm, const SourceLoc& callLoc, bool constant);
std::vector<const slang::syntax::ExpressionSyntax*> matchFunctionArguments(
    const slang::syntax::InvocationExpressionSyntax& invoc,
    const slang::syntax::FunctionDeclarationSyntax& decl, const std::vector<FormalArg>& formals,
    const std::string& funcName, const slang::SourceManager& sm);

std::optional<slang::syntax::SyntaxKind> constantCompoundOperation(slang::syntax::SyntaxKind kind);
ConstantValue evaluateConstantCompoundAssignment(const slang::syntax::BinaryExpressionSyntax& assign,
    slang::syntax::SyntaxKind operation, const ConstantValue& current, const ParameterContext& params,
    const PackageRegistry& registry, const ConstScope& scope, const slang::SourceManager& sm);
const slang::syntax::SyntaxNode* selectConstantCaseClause(
    const slang::syntax::CaseStatementSyntax& node, const ParameterContext& params,
    const PackageRegistry& registry, const ConstScope& scope, const slang::SourceManager& sm);

Type constantFunctionType(const slang::syntax::InvocationExpressionSyntax& invocation,
    const PackageRegistry* registry, const ConstScope& scope, const slang::SourceManager* sm);
std::vector<FormalArg> functionArgumentTypes(const Symbol& function,
    const PackageRegistry& registry, SymbolTable& symbols, const slang::SourceManager& sm,
    const SourceLoc& callLoc);
bool constantSystemFunction(std::string_view name);
ConstantValue evaluateConstantFunction(const slang::syntax::InvocationExpressionSyntax& invocation,
    const ParameterContext& params, const PackageRegistry* registry, const ConstScope& scope,
    const slang::SourceManager* sm);

} // namespace mate
