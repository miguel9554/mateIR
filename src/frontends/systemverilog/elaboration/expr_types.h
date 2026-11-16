#pragma once

// IEEE 1800-2023 self-determined expression types (Table 11-21, §11.8.1, §6.24.1),
// computed bottom-up from operand types. Independent of DFG node types (dfgResultType).
// Results are flat integers (no packed dims); every rule throws a located CompilerError when
// an operand has no width.

#include "mateir/dfg.h"
#include "mateir/types.h"
#include "util/source_loc.h"

#include <optional>
#include <string>
#include <string_view>

namespace mate::ieee {

// `+ - * & | ^ ~^` and the two arms of `?:`: max width; signed iff both operands are signed.
Type selfArithmetic(std::string_view op, const Type& lhs, const Type& rhs,
                    const std::optional<SourceLoc>& loc);
// Unary `+ - ~`: the operand's width and sign.
Type selfUnary(std::string_view op, const Type& operand, const std::optional<SourceLoc>& loc);
// Shifts: the left operand's width and sign (the shift count is self-determined, unused).
Type selfShift(std::string_view op, const Type& lhs, const std::optional<SourceLoc>& loc);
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
// to stderr, as "[ieee-type-check] ...", each node of a graph whose type (width, sign) matches
// none of the recorded IEEE types. Nothing consumes the result.
void setCheckEnabled(bool enabled);
bool checkEnabled();
void recordExpr(std::string_view syntaxKind, const DFGNode& node, const Type& ieeeType);
void compareRecorded(const DFG& graph, std::string_view passName);

}  // namespace mate::ieee
