#pragma once

// IEEE 1800-2023 self-determined expression types (Table 11-21, §11.8.1, §6.24.1),
// computed bottom-up from operand types. Independent of DFG node widths (dfgResultWidth).
// Results are flat integers (no packed dims); every rule throws a located CompilerError when
// an operand has no width.

#include "mateir/dfg.h"
#include "mateir/types.h"
#include "util/source_loc.h"

#include "slang/syntax/SyntaxKind.h"

#include <optional>
#include <string>
#include <string_view>

namespace mate::ieee {

// The operand roles of each operator (IEEE 1800-2023 Table 11-21, §11.6.1, §11.8.1): which
// operands are context-determined (take the width and sign propagated down from the enclosing
// expression) and which are self-determined (sized and signed on their own). The DFG builder's
// context chains and the constant evaluator both dispatch on this one table.
enum class OperatorForm {
    // Binary `+ - * / % & | ^ ~^`: both operands context-determined. Type: selfArithmetic.
    Arithmetic,
    // Unary `+ - ~`: the operand is context-determined. Type: selfUnary.
    Unary,
    // `<< <<< >> >>>`: the left operand is context-determined, the count self-determined (and
    // always unsigned, §11.4.10). Type: selfShift.
    Shift,
    // `**`: the left operand is context-determined, the exponent self-determined. Type: selfPower.
    Power,
    // `?:`: the condition is self-determined, both arms context-determined. Type: selfArithmetic
    // of the arms.
    Conditional,
    // `== != === !== ==? !=? < <= > >=`: the two operands are one shared context, sized and signed
    // against each other (compareContext); the result is selfOneBit.
    Compare,
    // `&& || -> <->` and unary `! & ~& | ~| ^ ~^`: every operand self-determined; selfOneBit.
    Logical,
    // `{...}` and `{n{...}}`: every operand (and the count) self-determined. Type: selfConcat.
    Concat,
};
// The form of an operator expression kind; nullopt for anything that is not an operator
// (primaries: literals, names, selects, casts, calls, parentheses).
std::optional<OperatorForm> operatorForm(slang::syntax::SyntaxKind kind);

// `+ - * / % & | ^ ~^` and the two arms of `?:`: max width; signed iff both operands are signed.
Type selfArithmetic(std::string_view op, const Type& lhs, const Type& rhs,
                    const std::optional<SourceLoc>& loc);
// Unary `+ - ~`: the operand's width and sign.
Type selfUnary(std::string_view op, const Type& operand, const std::optional<SourceLoc>& loc);
// Shifts: the left operand's width and sign (the shift count is self-determined, unused).
Type selfShift(std::string_view op, const Type& lhs, const std::optional<SourceLoc>& loc);
// `**`: the left operand's width and sign (the exponent is self-determined, unused).
Type selfPower(std::string_view op, const Type& lhs, const std::optional<SourceLoc>& loc);
// The shared operand context of a comparison: max width; signed iff both operands are signed.
Type compareContext(std::string_view op, const Type& lhs, const Type& rhs,
                    const std::optional<SourceLoc>& loc);
// `signed'(x)` / `unsigned'(x)` (§6.24.1): the operand's width, the given sign.
Type selfSignCast(bool makeSigned, const Type& operand, const std::optional<SourceLoc>& loc);
// Comparisons, equality, reductions, `!`, `&&`, `||`, `inside`: one unsigned bit.
Type selfOneBit();
// Concatenation / replication: the given total width, unsigned.
Type selfConcat(int64_t totalWidth, const std::optional<SourceLoc>& loc);
// `N'(x)` (§6.24.1): width N, the operand's sign passes through.
Type selfSizeCast(int width, const Type& operand);
// A packed struct / enum operand used as a value: a flat unsigned integer of the same width.
Type selfFlattened(const Type& type, const std::optional<SourceLoc>& loc);

// Dev check (--check-dfg-types=log). While enabled, buildExprValue records the IEEE type of
// every expression it builds, keyed by (source location, DFG op); compareRecorded() then logs
// to stderr, as "[ieee-type-check] ...", each node of a graph whose width matches
// none of the recorded IEEE widths (node types are width-only). Nothing consumes the result.
void setCheckEnabled(bool enabled);
bool checkEnabled();
void recordExpr(std::string_view syntaxKind, const DFGNode& node, const Type& ieeeType);
void compareRecorded(const DFG& graph, std::string_view passName);

}  // namespace mate::ieee
