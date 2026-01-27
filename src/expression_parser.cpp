#include "expression_parser.h"
#include "syntax_extract.h"

#include <stdexcept>
#include <memory>
#include <string>

#include "slang/syntax/AllSyntax.h"
#include "slang/syntax/SyntaxKind.h"
#include "slang/parsing/TokenKind.h"
#include "slang/util/String.h"

using namespace slang::syntax;
using namespace slang::parsing;
using namespace custom_hdl;

namespace custom_hdl {

namespace {

// Helper to extract integer value from literal
int64_t extractLiteralValue(const LiteralExpressionSyntax& lit) {
    auto intVal = lit.literal.intValue();
    auto val = intVal.template as<int64_t>();
    if (val) {
        return *val;
    }
    throw std::runtime_error("Cannot extract integer value from literal");
}

// Helper to infer type from literal
TypeInfo inferTypeFromLiteral(const LiteralExpressionSyntax& /* lit */) {
    // Try to extract width from the literal if it's a sized literal
    // For now, default to 32 bits
    int width = 32;
    bool is_signed = false;

    // TODO: Extract actual width from literal syntax if available
    // This would require parsing the literal format (e.g., 8'b1010)

    return TypeInfo::makeInteger(width, is_signed);
}

// Helper to get type info for a signal (looks up in current module context)
// For now, returns default type - this should be enhanced to look up signal info
TypeInfo getSignalType(const std::string& /* signalName */, const TypeInfo& defaultType) {
    // TODO: Look up signal in current module context to get actual type
    return defaultType;
}

} // anonymous namespace

std::unique_ptr<IRExpression> parseExpression(
    const ExpressionSyntax& syntax,
    const TypeInfo& defaultType) {

    switch (syntax.kind) {
        // Literal expressions
        case SyntaxKind::IntegerLiteralExpression: {
            auto& lit = syntax.as<LiteralExpressionSyntax>();
            int64_t value = extractLiteralValue(lit);
            TypeInfo type = inferTypeFromLiteral(lit);
            return std::make_unique<IRLiteralExpr>(value, type);
        }

        // Name expressions (signal references)
        case SyntaxKind::IdentifierName: {
            auto& nameExpr = syntax.as<IdentifierNameSyntax>();
            std::string name = std::string(nameExpr.identifier.valueText());
            TypeInfo type = getSignalType(name, defaultType);
            return std::make_unique<IRSignalExpr>(name, type);
        }

        // Binary expressions
        case SyntaxKind::AddExpression:
        case SyntaxKind::SubtractExpression:
        case SyntaxKind::MultiplyExpression:
        case SyntaxKind::DivideExpression:
        case SyntaxKind::ModExpression:
        case SyntaxKind::PowerExpression:
        case SyntaxKind::LogicalShiftLeftExpression:
        case SyntaxKind::LogicalShiftRightExpression:
        case SyntaxKind::ArithmeticShiftLeftExpression:
        case SyntaxKind::ArithmeticShiftRightExpression:
        case SyntaxKind::BinaryAndExpression:
        case SyntaxKind::BinaryOrExpression:
        case SyntaxKind::BinaryXorExpression:
        case SyntaxKind::BinaryXnorExpression:
        case SyntaxKind::LogicalAndExpression:
        case SyntaxKind::LogicalOrExpression:
        case SyntaxKind::EqualityExpression:
        case SyntaxKind::InequalityExpression:
        case SyntaxKind::CaseEqualityExpression:
        case SyntaxKind::CaseInequalityExpression:
        case SyntaxKind::LessThanExpression:
        case SyntaxKind::LessThanEqualExpression:
        case SyntaxKind::GreaterThanExpression:
        case SyntaxKind::GreaterThanEqualExpression:
        case SyntaxKind::WildcardEqualityExpression:
        case SyntaxKind::WildcardInequalityExpression: {
            auto& binExpr = syntax.as<BinaryExpressionSyntax>();

            // Parse left and right operands
            auto left = parseExpression(*binExpr.left, defaultType);
            auto right = parseExpression(*binExpr.right, defaultType);

            // Determine operator from syntax kind
            BinaryOp op;
            switch (syntax.kind) {
                case SyntaxKind::AddExpression: op = BinaryOp::Add; break;
                case SyntaxKind::SubtractExpression: op = BinaryOp::Subtract; break;
                case SyntaxKind::MultiplyExpression: op = BinaryOp::Multiply; break;
                case SyntaxKind::DivideExpression: op = BinaryOp::Divide; break;
                case SyntaxKind::ModExpression: op = BinaryOp::Modulo; break;
                case SyntaxKind::PowerExpression: op = BinaryOp::Power; break;
                case SyntaxKind::LogicalShiftLeftExpression: op = BinaryOp::LeftShift; break;
                case SyntaxKind::LogicalShiftRightExpression: op = BinaryOp::RightShift; break;
                case SyntaxKind::ArithmeticShiftLeftExpression: op = BinaryOp::ArithmeticLeftShift; break;
                case SyntaxKind::ArithmeticShiftRightExpression: op = BinaryOp::ArithmeticRightShift; break;
                case SyntaxKind::BinaryAndExpression: op = BinaryOp::And; break;
                case SyntaxKind::BinaryOrExpression: op = BinaryOp::Or; break;
                case SyntaxKind::BinaryXorExpression: op = BinaryOp::Xor; break;
                case SyntaxKind::BinaryXnorExpression: op = BinaryOp::Xnor; break;
                case SyntaxKind::LogicalAndExpression: op = BinaryOp::LogicalAnd; break;
                case SyntaxKind::LogicalOrExpression: op = BinaryOp::LogicalOr; break;
                case SyntaxKind::EqualityExpression: op = BinaryOp::Equals; break;
                case SyntaxKind::InequalityExpression: op = BinaryOp::NotEquals; break;
                case SyntaxKind::CaseEqualityExpression: op = BinaryOp::CaseEquals; break;
                case SyntaxKind::CaseInequalityExpression: op = BinaryOp::CaseNotEquals; break;
                case SyntaxKind::LessThanExpression: op = BinaryOp::LessThan; break;
                case SyntaxKind::LessThanEqualExpression: op = BinaryOp::LessEqual; break;
                case SyntaxKind::GreaterThanExpression: op = BinaryOp::GreaterThan; break;
                case SyntaxKind::GreaterThanEqualExpression: op = BinaryOp::GreaterEqual; break;
                case SyntaxKind::WildcardEqualityExpression: op = BinaryOp::WildcardEquals; break;
                case SyntaxKind::WildcardInequalityExpression: op = BinaryOp::WildcardNotEquals; break;
                default: throw std::runtime_error("Unknown binary expression kind");
            }

            // Infer result type (simplified - should do proper type inference)
            TypeInfo resultType = defaultType;
            // For comparison operators, result is 1 bit
            if (op >= BinaryOp::Equals && op <= BinaryOp::WildcardNotEquals) {
                resultType = TypeInfo::makeInteger(1, false);
            } else {
                // For arithmetic/bitwise, use wider of the two types
                resultType.width = std::max(left->type.width, right->type.width);
            }

            return std::make_unique<IRBinaryExpr>(op, std::move(left), std::move(right), resultType);
        }

        // Unary expressions
        case SyntaxKind::UnaryPlusExpression:
        case SyntaxKind::UnaryMinusExpression:
        case SyntaxKind::UnaryLogicalNotExpression:
        case SyntaxKind::UnaryBitwiseNotExpression:
        case SyntaxKind::UnaryBitwiseAndExpression:
        case SyntaxKind::UnaryBitwiseNandExpression:
        case SyntaxKind::UnaryBitwiseOrExpression:
        case SyntaxKind::UnaryBitwiseNorExpression:
        case SyntaxKind::UnaryBitwiseXorExpression:
        case SyntaxKind::UnaryBitwiseXnorExpression: {
            auto& unaryExpr = syntax.as<PrefixUnaryExpressionSyntax>();
            auto operand = parseExpression(*unaryExpr.operand, defaultType);

            UnaryOp op;
            switch (syntax.kind) {
                case SyntaxKind::UnaryPlusExpression: op = UnaryOp::Plus; break;
                case SyntaxKind::UnaryMinusExpression: op = UnaryOp::Minus; break;
                case SyntaxKind::UnaryLogicalNotExpression: op = UnaryOp::LogicalNot; break;
                case SyntaxKind::UnaryBitwiseNotExpression: op = UnaryOp::BitwiseNot; break;
                case SyntaxKind::UnaryBitwiseAndExpression: op = UnaryOp::And; break;
                case SyntaxKind::UnaryBitwiseNandExpression: op = UnaryOp::Nand; break;
                case SyntaxKind::UnaryBitwiseOrExpression: op = UnaryOp::Or; break;
                case SyntaxKind::UnaryBitwiseNorExpression: op = UnaryOp::Nor; break;
                case SyntaxKind::UnaryBitwiseXorExpression: op = UnaryOp::Xor; break;
                case SyntaxKind::UnaryBitwiseXnorExpression: op = UnaryOp::Xnor; break;
                default: throw std::runtime_error("Unknown unary expression kind");
            }

            // Reduction operators produce 1-bit result
            TypeInfo resultType = defaultType;
            if (op >= UnaryOp::And && op <= UnaryOp::Xnor) {
                resultType = TypeInfo::makeInteger(1, false);
            } else {
                resultType = operand->type;
            }

            return std::make_unique<IRUnaryExpr>(op, std::move(operand), resultType);
        }

        // Conditional expression (ternary operator)
        case SyntaxKind::ConditionalExpression: {
            auto& condExpr = syntax.as<ConditionalExpressionSyntax>();
            // For now, we'll parse the first condition in the predicate
            // TODO: Handle full conditional predicate syntax
            if (condExpr.predicate->conditions.empty()) {
                throw std::runtime_error("Conditional expression missing predicate");
            }
            auto* firstCond = condExpr.predicate->conditions[0];
            auto condition = parseExpression(*firstCond->expr, TypeInfo::makeInteger(1, false));
            auto thenExpr = parseExpression(*condExpr.left, defaultType);
            auto elseExpr = parseExpression(*condExpr.right, defaultType);

            // Result type is the type of the then/else expressions (should be same)
            TypeInfo resultType = thenExpr->type;

            return std::make_unique<IRConditionalExpr>(
                std::move(condition), std::move(thenExpr), std::move(elseExpr), resultType);
        }

        // Concatenation
        case SyntaxKind::ConcatenationExpression: {
            auto& concatExpr = syntax.as<ConcatenationExpressionSyntax>();
            std::vector<std::unique_ptr<IRExpression>> elements;

            int totalWidth = 0;
            for (auto* expr : concatExpr.expressions) {
                auto elem = parseExpression(*expr, defaultType);
                totalWidth += elem->type.width;
                elements.push_back(std::move(elem));
            }

            TypeInfo resultType = TypeInfo::makeInteger(totalWidth, false);
            return std::make_unique<IRConcatenationExpr>(std::move(elements), resultType);
        }

        // Element select (single bit or range)
        case SyntaxKind::ElementSelectExpression: {
            auto& selectExpr = syntax.as<ElementSelectExpressionSyntax>();
            auto base = parseExpression(*selectExpr.left, defaultType);

            if (!selectExpr.select) {
                throw std::runtime_error("Element select missing selector");
            }

            auto& selector = *selectExpr.select;

            if (selector.kind == SyntaxKind::BitSelect) {
                // Single bit select: signal[index]
                auto& bitSelect = selector.as<BitSelectSyntax>();
                if (!bitSelect.expr) {
                    throw std::runtime_error("Bit select missing index expression");
                }
                auto index = parseExpression(*bitSelect.expr, TypeInfo::makeInteger(32, false));

                TypeInfo resultType = TypeInfo::makeInteger(1, false);
                return std::make_unique<IRSelectExpr>(std::move(base), std::move(index), resultType);
            }
            else if (selector.kind == SyntaxKind::AscendingRangeSelect ||
                     selector.kind == SyntaxKind::DescendingRangeSelect) {
                // Range select: signal[left:right]
                auto& rangeSelect = selector.as<RangeSelectSyntax>();
                if (!rangeSelect.left || !rangeSelect.right) {
                    throw std::runtime_error("Range select missing bounds");
                }
                auto left = parseExpression(*rangeSelect.left, TypeInfo::makeInteger(32, false));
                auto right = parseExpression(*rangeSelect.right, TypeInfo::makeInteger(32, false));

                // Calculate width from range
                // TODO: Evaluate constant bounds to determine width
                int width = std::abs(base->type.width); // Simplified
                TypeInfo resultType = TypeInfo::makeInteger(width, false);

                return std::make_unique<IRSelectExpr>(std::move(base), std::move(left), std::move(right), resultType);
            }
            else {
                throw std::runtime_error("Unsupported selector kind in element select");
            }
        }

        // Parenthesized expression
        case SyntaxKind::ParenthesizedExpression: {
            auto& parenExpr = syntax.as<ParenthesizedExpressionSyntax>();
            return parseExpression(*parenExpr.expression, defaultType);
        }

        default:
            throw std::runtime_error("Unsupported expression kind");
    }
}

} // namespace custom_hdl
