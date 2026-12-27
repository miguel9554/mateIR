#pragma once

// Constant-expression evaluation for elaboration (pass 2).
// Extracted verbatim from elaboration.cpp; internal to the elaboration pass.

#include "frontends/systemverilog/elaboration/elaboration_internal.h"
#include "mateir/module.h"
#include "util/bit_vector_value.h"
#include "util/source_loc.h"

#include "slang/syntax/SyntaxNode.h"

#include <cstdint>
#include <optional>
#include <set>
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
//    member, malformed literal), or a constant too wide for an int64_t caller.
//    A hard error; probe sites must not swallow it.
//  - throwUnsupported: the evaluator cannot compute this (unsupported system
//    function or expression kind, ...). Rule: if a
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

// A casez pattern with wildcard bits, an unsigned literal of `width` bits: `value` holds its
// 0/1 bits (0 at wildcards) and `wildcard_mask` its `?`/`z` bits, both `width` bits wide.
struct CasezItemPattern {
    BitVectorValue value;
    BitVectorValue wildcard_mask;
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

int bitstreamWidth(const Type& type, const std::optional<SourceLoc>& loc = std::nullopt);

// Throws unless `lhs` and `rhs`, the types of the operands of == / != (null: an integral
// operand), are the same unpacked struct type.
void requireComparableStructs(const Type* lhs, const Type* rhs,
                              const std::optional<SourceLoc>& loc);

// A bit-stream cast with an unpacked struct on either side needs equal bit counts (IEEE
// 1800-2023 6.24.3); throws otherwise. `from` / `to`: the operand's and the target's type.
void requireBitstreamCastSize(const Type& from, int64_t fromBits, const Type& to, int64_t toBits,
                              const std::optional<SourceLoc>& loc);

const slang::syntax::ExpressionSyntax* singleOrderedSystemFunctionArg(
    const slang::syntax::InvocationExpressionSyntax& invocation,
    std::string_view functionName,
    const std::optional<SourceLoc>& loc = std::nullopt);

std::optional<Type> staticSystemOperandType(
    const slang::syntax::ExpressionSyntax* expr,
    const ParameterContext& ctx,
    const PackageRegistry* pkgRegistry,
    const ConstScope& scope,
    const slang::SourceManager* sm);

std::optional<int> staticBitsWidth(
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

// IEEE 1800-2023 constant evaluation (§11.6 sizing, §11.8 sign; operand roles from
// ieee::operatorForm, types from ieee::self*, op semantics from BitVectorValue). Two phases, as
// the DFG builder's context chains: the expression's self-determined type, then its value at
// the context. Without a context the result has the self type. With one (a flat integral type:
// an assignment-like context such as a typed parameter's declared type), the expression is
// evaluated at max(context width, self width) with its own sign, then truncated to the context
// width and typed as the context. Throws NotConstant / CompilerError as the evaluator's rules
// above say.
ConstantValue evaluateConstant(const slang::syntax::ExpressionSyntax* expr,
                               const std::optional<Type>& context,
                               const ParameterContext& ctx,
                               const PackageRegistry* pkgRegistry,
                               const ConstScope& scope,
                               const slang::SourceManager* sm);

// Evaluate for hardware elaboration. User function calls are left for inlining.
std::optional<ConstantValue> fold(const slang::syntax::ExpressionSyntax* expr,
                                  const std::optional<Type>& target,
                                  const ParameterContext& ctx,
                                  const PackageRegistry& registry,
                                  const ConstScope& scope,
                                  const slang::SourceManager& sm);

std::optional<int64_t> foldIndex(const slang::syntax::ExpressionSyntax& expr,
                                 const ParameterContext& ctx,
                                 const PackageRegistry& registry,
                                 const ConstScope& scope,
                                 const slang::SourceManager& sm);

// The value of a constant expression of unpacked struct (or unpacked array) type, which has no
// bit-vector value: a name, a cast to an unpacked struct, or a `?:` of those. nullopt for any
// other expression.
std::optional<ConstantValue> evaluateUnpackedConstant(const slang::syntax::ExpressionSyntax* expr,
                                                      const ParameterContext& ctx,
                                                      const PackageRegistry* pkgRegistry,
                                                      const ConstScope& scope,
                                                      const slang::SourceManager* sm);

// A constant expression evaluated in a propagated context (width, sign), as one operand of a
// DFG context chain is: the context-determined operands take the sign `isSigned` and are
// evaluated at max(width, self width), each primary converted to it (§11.6.1, §11.8.2), then
// truncated to `width`. Self-determined operands restart at their own type. The result is
// `width` bits typed `isSigned`.
BitVectorValue evaluateConstantAt(const slang::syntax::ExpressionSyntax* expr,
                                  int width,
                                  bool isSigned,
                                  const ParameterContext& ctx,
                                  const PackageRegistry* pkgRegistry,
                                  const ConstScope& scope,
                                  const slang::SourceManager* sm);

// The IEEE self-determined type of a constant expression, as a flat integer (width and sign).
Type constantSelfType(const slang::syntax::ExpressionSyntax* expr,
                      const ParameterContext& ctx,
                      const PackageRegistry* pkgRegistry,
                      const ConstScope& scope,
                      const slang::SourceManager* sm);

// `a op b` at the context's width and sign; `**` takes its exponent self-determined.
BitVectorValue arithmeticValue(slang::syntax::SyntaxKind kind, const BitVectorValue& a,
    const BitVectorValue& b, int width, bool isSigned, const std::optional<SourceLoc>& where);
void requireConstantExpression(const slang::syntax::ExpressionSyntax* expr,
    const ParameterContext& ctx, const PackageRegistry* registry, const ConstScope& scope,
    const slang::SourceManager* sm, const Type* target = nullptr);
int64_t evaluateRequiredConstantExpr(const slang::syntax::ExpressionSyntax* expr,
    const ParameterContext& ctx, const PackageRegistry* registry, const ConstScope& scope,
    const slang::SourceManager* sm);

// evaluateConstant with no context, as an int64_t: a signed value must fit int64_t; an unsigned
// one must have no bits above 63 and is returned as its 64-bit two's-complement pattern. A value
// that does not fit throws a located CompilerError (not NotConstant: the value is constant, only
// too wide for the caller). A bare '0 / '1 returns 0 / -1 (legacy fill).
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

// A constant condition (an if-generate condition, a loop's stop expression): true iff its value,
// of any width, is nonzero. Errors without a location are located at the expression.
bool evaluateConstantCondition(const slang::syntax::ExpressionSyntax* expr,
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

// IEEE 1800-2023 10.7 / 10.8: `value` converted to the declared type `target` (integral: truncate
// or extend by the source's signedness; enum target: the same enum; unpacked
// aggregates: equivalent types). The conversion for constant declarations,
// pattern member, override, and later every constant-function assignment. Throws CompilerError at
// `loc` for an incompatible value.
ConstantValue convertConstantToType(const ConstantValue& value, const Type& target,
                                    const std::optional<SourceLoc>& loc);

// The stored value of a constant name (identifier or scoped name), not converted to any type.
ConstantValue namedConstantValue(const slang::syntax::ExpressionSyntax* expr,
                                 const ParameterContext& ctx,
                                 const PackageRegistry& pkgRegistry,
                                 const ConstScope& scope,
                                 const slang::SourceManager& sm);

ConstantValue evaluateConstantValue(const slang::syntax::ExpressionSyntax* expr,
                                    const Type& expectedType,
                                    const ParameterContext& ctx,
                                    const PackageRegistry& pkgRegistry,
                                    const ConstScope& scope,
                                    const slang::SourceManager& sm);

// Flatten a constant of the given (possibly aggregate) declared type into one
// value per scalar leaf (at the leaf's width and sign), in collectAggregateLeafPlan
// order (unpacked dims outermost-first in declared direction, struct fields in
// declaration order).
std::vector<BitVectorValue> flattenConstantToLeaves(const ConstantValue& value,
                                                    const Type& type,
                                                    const std::optional<SourceLoc>& loc);


// The next value of an unrolled loop's variable (a genvar or a procedural loop variable) of
// type `varType`, a flat integral type, from the loop's step expression: `v = expr` converts
// expr to the type in assignment context; v++, v--, ++v and --v add or subtract 1 at the
// variable's width, wrapping (IEEE 1800-2023 11.4.2). Other step forms are an error.
ConstantValue evaluateStepExpr(
    const slang::syntax::ExpressionSyntax* iterExpr,
    const std::string& loopVar,
    const Type& varType,
    const ParameterContext& ctx,
    const PackageRegistry* pkgRegistry,
    const ConstScope& scope,
    const slang::SourceManager* sm);

// Guards an unrolled loop (generate or procedural) against non-termination. The loop variable
// is the loop's only state, so a value it takes twice means the loop never ends; a hard
// iteration limit bounds a loop that does not repeat. Both are errors located at the loop.
class LoopUnrollGuard {
public:
    static constexpr int kMaxIterations = 1 << 24;

    LoopUnrollGuard(std::string loopVar, std::optional<SourceLoc> loc)
        : loopVar_(std::move(loopVar)), loc_(std::move(loc)) {}

    // Records one iteration, entered with the loop variable at `value`.
    void enter(const ConstantValue& value);

private:
    std::string loopVar_;
    std::optional<SourceLoc> loc_;
    std::set<std::string> seen_;
};

} // namespace mate
