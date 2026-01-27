#pragma once

#include "ir_expression.h"
#include "types.h"

// Forward declarations
namespace slang::syntax {
struct ExpressionSyntax;
}

namespace custom_hdl {

// Parse an expression from slang ExpressionSyntax
// Returns a unique_ptr to the root of the expression tree
// The type parameter is used to infer the result type when not determinable from syntax
std::unique_ptr<IRExpression> parseExpression(
    const slang::syntax::ExpressionSyntax& syntax,
    const TypeInfo& defaultType = TypeInfo::makeInteger(32, false));

} // namespace custom_hdl
