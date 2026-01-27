#include "ir_expression.h"
#include <iostream>
#include <stdexcept>
#include <cmath>
#include <string>
#include "slang/parsing/TokenKind.h"
#include "slang/util/String.h"

namespace {
std::string indent_str(int indent) {
    return std::string(indent * 2, ' ');
}
} // anonymous namespace

namespace custom_hdl {

void IRLiteralExpr::print(int indent) const {
    std::cout << indent_str(indent) << "Literal: " << value;
    if (type.width > 0) {
        std::cout << " [" << type.width << " bits";
        if (std::holds_alternative<IntegerInfo>(type.metadata)) {
            auto& info = std::get<IntegerInfo>(type.metadata);
            if (info.is_signed) std::cout << ", signed";
        }
        std::cout << "]";
    }
    std::cout << std::endl;
}

void IRSignalExpr::print(int indent) const {
    std::cout << indent_str(indent) << "Signal: " << signalName;
    if (type.width > 0) {
        std::cout << " [" << type.width << " bits";
        if (std::holds_alternative<IntegerInfo>(type.metadata)) {
            auto& info = std::get<IntegerInfo>(type.metadata);
            if (info.is_signed) std::cout << ", signed";
        }
        std::cout << "]";
    }
    std::cout << std::endl;
}

void IRBinaryExpr::print(int indent) const {
    std::cout << indent_str(indent) << "BinaryOp: " << toString(op) << std::endl;
    std::cout << indent_str(indent) << "  Left:" << std::endl;
    left->print(indent + 2);
    std::cout << indent_str(indent) << "  Right:" << std::endl;
    right->print(indent + 2);
}

void IRUnaryExpr::print(int indent) const {
    std::cout << indent_str(indent) << "UnaryOp: " << toString(op) << std::endl;
    std::cout << indent_str(indent) << "  Operand:" << std::endl;
    operand->print(indent + 2);
}

void IRConditionalExpr::print(int indent) const {
    std::cout << indent_str(indent) << "Conditional (?:)" << std::endl;
    std::cout << indent_str(indent) << "  Condition:" << std::endl;
    condition->print(indent + 2);
    std::cout << indent_str(indent) << "  Then:" << std::endl;
    thenExpr->print(indent + 2);
    std::cout << indent_str(indent) << "  Else:" << std::endl;
    elseExpr->print(indent + 2);
}

void IRConcatenationExpr::print(int indent) const {
    std::cout << indent_str(indent) << "Concatenation {" << std::endl;
    for (size_t i = 0; i < elements.size(); ++i) {
        std::cout << indent_str(indent + 1) << "Element " << i << ":" << std::endl;
        elements[i]->print(indent + 2);
    }
    std::cout << indent_str(indent) << "}" << std::endl;
}

void IRSelectExpr::print(int indent) const {
    std::cout << indent_str(indent) << "Select [" << (isRangeSelect ? "range" : "bit") << "]" << std::endl;
    std::cout << indent_str(indent) << "  Base:" << std::endl;
    base->print(indent + 2);
    if (isRangeSelect) {
        std::cout << indent_str(indent) << "  Left:" << std::endl;
        left->print(indent + 2);
        std::cout << indent_str(indent) << "  Right:" << std::endl;
        right->print(indent + 2);
    } else {
        std::cout << indent_str(indent) << "  Index:" << std::endl;
        index->print(indent + 2);
    }
}

int64_t IRBinaryExpr::evaluateConstant() const {
    if (!isConstant()) {
        throw std::runtime_error("Cannot evaluate non-constant binary expression");
    }

    int64_t leftVal = left->evaluateConstant();
    int64_t rightVal = right->evaluateConstant();

    switch (op) {
        case BinaryOp::Add: return leftVal + rightVal;
        case BinaryOp::Subtract: return leftVal - rightVal;
        case BinaryOp::Multiply: return leftVal * rightVal;
        case BinaryOp::Divide:
            if (rightVal == 0) throw std::runtime_error("Division by zero");
            return leftVal / rightVal;
        case BinaryOp::Modulo:
            if (rightVal == 0) throw std::runtime_error("Modulo by zero");
            return leftVal % rightVal;
        case BinaryOp::Power: return static_cast<int64_t>(std::pow(leftVal, rightVal));
        case BinaryOp::LeftShift: return leftVal << rightVal;
        case BinaryOp::RightShift: return leftVal >> rightVal;
        case BinaryOp::ArithmeticLeftShift: return leftVal << rightVal;
        case BinaryOp::ArithmeticRightShift: {
            // Arithmetic right shift preserves sign bit
            if (leftVal < 0) {
                // For negative numbers, fill with 1s
                return static_cast<int64_t>(static_cast<uint64_t>(leftVal) >> rightVal);
            }
            return leftVal >> rightVal;
        }
        case BinaryOp::And: return leftVal & rightVal;
        case BinaryOp::Or: return leftVal | rightVal;
        case BinaryOp::Xor: return leftVal ^ rightVal;
        case BinaryOp::Xnor: return ~(leftVal ^ rightVal);
        case BinaryOp::LogicalAnd: return (leftVal != 0 && rightVal != 0) ? 1 : 0;
        case BinaryOp::LogicalOr: return (leftVal != 0 || rightVal != 0) ? 1 : 0;
        case BinaryOp::Equals: return (leftVal == rightVal) ? 1 : 0;
        case BinaryOp::NotEquals: return (leftVal != rightVal) ? 1 : 0;
        case BinaryOp::CaseEquals: return (leftVal == rightVal) ? 1 : 0;
        case BinaryOp::CaseNotEquals: return (leftVal != rightVal) ? 1 : 0;
        case BinaryOp::LessThan: return (leftVal < rightVal) ? 1 : 0;
        case BinaryOp::LessEqual: return (leftVal <= rightVal) ? 1 : 0;
        case BinaryOp::GreaterThan: return (leftVal > rightVal) ? 1 : 0;
        case BinaryOp::GreaterEqual: return (leftVal >= rightVal) ? 1 : 0;
        case BinaryOp::WildcardEquals:
        case BinaryOp::WildcardNotEquals:
            throw std::runtime_error("Wildcard equality operators not supported in constant evaluation");
    }
    throw std::runtime_error("Unknown binary operator");
}

int64_t IRUnaryExpr::evaluateConstant() const {
    if (!isConstant()) {
        throw std::runtime_error("Cannot evaluate non-constant unary expression");
    }

    int64_t val = operand->evaluateConstant();

    switch (op) {
        case UnaryOp::Plus: return val;
        case UnaryOp::Minus: return -val;
        case UnaryOp::LogicalNot: return (val == 0) ? 1 : 0;
        case UnaryOp::BitwiseNot: return ~val;
        case UnaryOp::And:  // Reduction AND: all bits must be 1
            return (val == -1 || (val != 0 && (val & (val + 1)) == 0)) ? 1 : 0;
        case UnaryOp::Nand: return (val == -1 || (val != 0 && (val & (val + 1)) == 0)) ? 0 : 1;
        case UnaryOp::Or:   // Reduction OR: at least one bit is 1
            return (val != 0) ? 1 : 0;
        case UnaryOp::Nor: return (val == 0) ? 1 : 0;
        case UnaryOp::Xor: {
            // Reduction XOR: odd number of 1s
            int count = 0;
            uint64_t uval = static_cast<uint64_t>(val);
            while (uval) {
                count += (uval & 1);
                uval >>= 1;
            }
            return (count % 2) ? 1 : 0;
        }
        case UnaryOp::Xnor: {
            // Reduction XNOR: even number of 1s
            int count = 0;
            uint64_t uval = static_cast<uint64_t>(val);
            while (uval) {
                count += (uval & 1);
                uval >>= 1;
            }
            return (count % 2) ? 0 : 1;
        }
    }
    throw std::runtime_error("Unknown unary operator");
}

int64_t IRConditionalExpr::evaluateConstant() const {
    if (!isConstant()) {
        throw std::runtime_error("Cannot evaluate non-constant conditional expression");
    }

    int64_t condVal = condition->evaluateConstant();
    if (condVal != 0) {
        return thenExpr->evaluateConstant();
    } else {
        return elseExpr->evaluateConstant();
    }
}

int64_t IRConcatenationExpr::evaluateConstant() const {
    if (!isConstant()) {
        throw std::runtime_error("Cannot evaluate non-constant concatenation expression");
    }

    int64_t result = 0;
    int shift = 0;

    // Concatenate from right to left (rightmost element is LSB)
    for (auto it = elements.rbegin(); it != elements.rend(); ++it) {
        int64_t val = (*it)->evaluateConstant();
        // Get the width of this element
        int width = (*it)->type.width;
        if (width <= 0) width = 64; // Default to 64 bits if width unknown

        // Mask to get only the relevant bits
        uint64_t mask = (width >= 64) ? ~0ULL : ((1ULL << width) - 1);
        val &= static_cast<int64_t>(mask);

        result |= (val << shift);
        shift += width;
    }

    return result;
}

BinaryOp tokenToBinaryOp(slang::parsing::TokenKind kind) {
    using namespace slang::parsing;
    switch (kind) {
        case TokenKind::Plus: return BinaryOp::Add;
        case TokenKind::Minus: return BinaryOp::Subtract;
        case TokenKind::Star: return BinaryOp::Multiply;
        case TokenKind::Slash: return BinaryOp::Divide;
        case TokenKind::Percent: return BinaryOp::Modulo;
        case TokenKind::DoubleStar: return BinaryOp::Power;
        case TokenKind::LeftShift: return BinaryOp::LeftShift;
        case TokenKind::RightShift: return BinaryOp::RightShift;
        case TokenKind::TripleLeftShift: return BinaryOp::ArithmeticLeftShift;
        case TokenKind::TripleRightShift: return BinaryOp::ArithmeticRightShift;
        case TokenKind::And: return BinaryOp::And;
        case TokenKind::Or: return BinaryOp::Or;
        case TokenKind::Xor: return BinaryOp::Xor;
        case TokenKind::XorTilde: return BinaryOp::Xnor;
        case TokenKind::DoubleAnd: return BinaryOp::LogicalAnd;
        case TokenKind::DoubleOr: return BinaryOp::LogicalOr;
        case TokenKind::DoubleEquals: return BinaryOp::Equals;
        case TokenKind::ExclamationEquals: return BinaryOp::NotEquals;
        case TokenKind::TripleEquals: return BinaryOp::CaseEquals;
        case TokenKind::ExclamationDoubleEquals: return BinaryOp::CaseNotEquals;
        case TokenKind::LessThan: return BinaryOp::LessThan;
        case TokenKind::LessThanEquals: return BinaryOp::LessEqual;
        case TokenKind::GreaterThan: return BinaryOp::GreaterThan;
        case TokenKind::GreaterThanEquals: return BinaryOp::GreaterEqual;
        case TokenKind::DoubleEqualsQuestion: return BinaryOp::WildcardEquals;
        case TokenKind::ExclamationEqualsQuestion: return BinaryOp::WildcardNotEquals;
        default:
            throw std::runtime_error("Unknown binary operator token");
    }
}

UnaryOp tokenToUnaryOp(slang::parsing::TokenKind kind) {
    using namespace slang::parsing;
    switch (kind) {
        case TokenKind::Plus: return UnaryOp::Plus;
        case TokenKind::Minus: return UnaryOp::Minus;
        case TokenKind::Exclamation: return UnaryOp::LogicalNot;
        case TokenKind::Tilde: return UnaryOp::BitwiseNot;
        case TokenKind::And: return UnaryOp::And;
        case TokenKind::TildeAnd: return UnaryOp::Nand;
        case TokenKind::Or: return UnaryOp::Or;
        case TokenKind::TildeOr: return UnaryOp::Nor;
        case TokenKind::Xor: return UnaryOp::Xor;
        case TokenKind::TildeXor:
        case TokenKind::XorTilde: return UnaryOp::Xnor;
        default:
            throw std::runtime_error("Unknown unary operator token");
    }
}

std::string toString(BinaryOp op) {
    switch (op) {
        case BinaryOp::Add: return "+";
        case BinaryOp::Subtract: return "-";
        case BinaryOp::Multiply: return "*";
        case BinaryOp::Divide: return "/";
        case BinaryOp::Modulo: return "%";
        case BinaryOp::Power: return "**";
        case BinaryOp::LeftShift: return "<<";
        case BinaryOp::RightShift: return ">>";
        case BinaryOp::ArithmeticLeftShift: return "<<<";
        case BinaryOp::ArithmeticRightShift: return ">>>";
        case BinaryOp::And: return "&";
        case BinaryOp::Or: return "|";
        case BinaryOp::Xor: return "^";
        case BinaryOp::Xnor: return "^~";
        case BinaryOp::LogicalAnd: return "&&";
        case BinaryOp::LogicalOr: return "||";
        case BinaryOp::Equals: return "==";
        case BinaryOp::NotEquals: return "!=";
        case BinaryOp::CaseEquals: return "===";
        case BinaryOp::CaseNotEquals: return "!==";
        case BinaryOp::LessThan: return "<";
        case BinaryOp::LessEqual: return "<=";
        case BinaryOp::GreaterThan: return ">";
        case BinaryOp::GreaterEqual: return ">=";
        case BinaryOp::WildcardEquals: return "==?";
        case BinaryOp::WildcardNotEquals: return "!=?";
    }
    return "<?>";
}

std::string toString(UnaryOp op) {
    switch (op) {
        case UnaryOp::Plus: return "+";
        case UnaryOp::Minus: return "-";
        case UnaryOp::LogicalNot: return "!";
        case UnaryOp::BitwiseNot: return "~";
        case UnaryOp::And: return "&";
        case UnaryOp::Nand: return "~&";
        case UnaryOp::Or: return "|";
        case UnaryOp::Nor: return "~|";
        case UnaryOp::Xor: return "^";
        case UnaryOp::Xnor: return "~^";
    }
    return "<?>";
}

} // namespace custom_hdl
