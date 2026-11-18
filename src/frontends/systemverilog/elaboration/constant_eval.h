#pragma once

// Constant-expression evaluation for elaboration (pass 2).
// Extracted verbatim from elaboration.cpp; internal to the elaboration pass.

#include "frontends/systemverilog/elaboration/elaboration_internal.h"
#include "mateir/module.h"
#include "util/source_loc.h"

#include "slang/syntax/SyntaxNode.h"

#include <cstdint>
#include <optional>
#include <source_location>
#include <string>
#include <string_view>

namespace slang {
class SourceManager;
}
namespace slang::syntax {
struct ExpressionSyntax;
struct IntegerVectorExpressionSyntax;
struct InvocationExpressionSyntax;
}

namespace mate {

// Thrown only where the constant evaluator decides an expression is not a
// compile-time constant in the given context (unknown symbol, user function
// call, ...). Probe sites catch exactly this type; every other CompilerError
// is a real error and must propagate.
class NotConstant : public CompilerError {
public:
    using CompilerError::CompilerError;
};

// Every throw in the constant evaluator is classified by construction:
//  - throwConstantError: the RTL is wrong (divide by zero, unknown package or
//    member, malformed literal). A hard error; probe sites must not swallow it.
//  - throwUnsupported: the evaluator cannot compute this (unsupported system
//    function or expression kind, value wider than int64_t, ...). Rule: if a
//    full SV implementation would accept the expression, it is unsupported,
//    not an error. Throws NotConstant so probe sites take the dynamic path;
//    constant-required contexts report it as an error with its message.
[[noreturn]] inline void throwConstantError(const std::string& message,
                                            const std::optional<SourceLoc>& loc = std::nullopt) {
    throw CompilerError(message, loc);
}
[[noreturn]] inline void throwUnsupported(const std::string& message,
                                          const std::optional<SourceLoc>& loc = std::nullopt) {
    throw NotConstant(message, loc);
}

struct CastTargetResolution {
    enum class Kind {
        NamedType,
        Width,
    };

    Kind kind;
    Type type;
    int width = 0;
};

ConstantValue integerConstant(int64_t value);

// The one integer-literal parser (IEEE 1800-2023 5.7.1): IntegerLiteralExpression and
// IntegerVectorExpression -> a ConstantValue carrying the literal's own type and full value.
ConstantValue parseIntegerLiteral(const slang::syntax::ExpressionSyntax& expr,
                                  const slang::SourceManager* sm);
// Literal size / base-letter decoding shared with the casez x/z pattern parser.
int parseLiteralSize(std::string_view text, const std::optional<SourceLoc>& loc);
int literalBaseRadix(std::string_view baseText, const std::optional<SourceLoc>& loc);

struct CasezItemPattern {
    int64_t value;
    int64_t wildcard_mask;
    int     width;
    // > 0: an unsized literal whose leftmost digit is ?/z; its bits from `fill_from` up to the
    // width of the expression it is in are wildcards too (IEEE 1800-2023 5.7.1).
    int     fill_from = 0;
};

CasezItemPattern parseCasezItemPattern(
    const std::string& valueText, int base,
    const std::optional<int>& explicitWidth,
    const std::optional<SourceLoc>& loc);

int constantExprWidth(const slang::syntax::ExpressionSyntax* expr,
                      const slang::SourceManager* sm,
                      const ParameterContext* paramCtx,
                      const ConstScope& scope,
                      const PackageRegistry* pkgRegistry);

int64_t bitstreamWidth(const Type& type);

const slang::syntax::ExpressionSyntax* singleOrderedSystemFunctionArg(
    const slang::syntax::InvocationExpressionSyntax& invocation,
    std::string_view functionName);

std::optional<int64_t> staticBitsWidth(
    const slang::syntax::ExpressionSyntax* expr,
    const ParameterContext& ctx,
    const PackageRegistry* pkgRegistry,
    const ConstScope& scope,
    const slang::SourceManager* sm = nullptr);

CastTargetResolution resolveCastTarget(
    const slang::syntax::SyntaxNode& castTargetSyntax,
    const ParameterContext& ctx,
    const PackageRegistry* pkgRegistry,
    const ConstScope& scope,
    const slang::SourceManager* sm);

// Evaluate a constant expression given a parameter context
// Throws if a referenced parameter is not in the context
int64_t evaluateConstantExpr(const slang::syntax::ExpressionSyntax* expr,
                             const ParameterContext& ctx,
                             const PackageRegistry* pkgRegistry,
                             const ConstScope& scope,
                             const slang::SourceManager* sm,
                             std::source_location caller = std::source_location::current());

// Overload with source location: reports where the null/bad expression came from.
int64_t evaluateConstantExpr(const slang::syntax::ExpressionSyntax* expr,
                             const ParameterContext& ctx,
                             const slang::SourceManager& sm,
                             const slang::syntax::SyntaxNode& contextNode,
                             const PackageRegistry* pkgRegistry,
                             const ConstScope& scope);

// The value of the constant `name`, resolved through the symbol table from `scope` (a
// parameter, localparam, genvar or enum member, own or imported). Throws, located at `at`:
// CompilerError when no scope declares the name, NotConstant when the name is declared but is
// not a constant (a net, variable, port...).
ConstantValue lookupConstantValue(const std::string& name,
                                  const ParameterContext& ctx,
                                  const PackageRegistry& pkgRegistry,
                                  const ConstScope& scope,
                                  const slang::SourceManager& sm,
                                  const slang::syntax::SyntaxNode& at);

ConstantValue evaluateConstantValue(const slang::syntax::ExpressionSyntax* expr,
                                    const Type& expectedType,
                                    const ParameterContext& ctx,
                                    const PackageRegistry& pkgRegistry,
                                    const ConstScope& scope,
                                    const slang::SourceManager& sm);

// Flatten a constant of the given (possibly aggregate) declared type into one
// int64 per scalar leaf, in collectAggregateLeafPlan order (unpacked dims
// outermost-first in declared direction, struct fields in declaration order).
std::vector<int64_t> flattenConstantToLeaves(const ConstantValue& value,
                                             const Type& type,
                                             const std::optional<SourceLoc>& loc);


// Evaluate the next genvar value from a for-loop iteration expression.
// Supports: i = expr, i++, i--, ++i, --i
int64_t evaluateStepExpr(
    const slang::syntax::ExpressionSyntax* iterExpr,
    const std::string& genvarName,
    const ParameterContext& ctx,
    const PackageRegistry* pkgRegistry,
    const ConstScope& scope,
    const slang::SourceManager* sm);

} // namespace mate
