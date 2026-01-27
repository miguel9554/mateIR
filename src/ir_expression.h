#pragma once

#include "types.h"
#include <memory>
#include <string>
#include <variant>
#include <vector>
#include <cstdint>

// Forward declarations
namespace slang::parsing {
enum class TokenKind : uint16_t;
}

namespace custom_hdl {

// Forward declaration
struct IRExpression;

// Expression value types
// For literals, we store the actual value
// For signals, we store the signal name
struct ExpressionValue {
    // For literals: stores the integer value
    // For signals: stores the signal name
    std::variant<std::monostate, int64_t, std::string> value;

    bool isLiteral() const { return std::holds_alternative<int64_t>(value); }
    bool isSignal() const { return std::holds_alternative<std::string>(value); }

    int64_t getLiteral() const {
        if (auto* val = std::get_if<int64_t>(&value)) return *val;
        throw std::runtime_error("ExpressionValue is not a literal");
    }

    std::string getSignal() const {
        if (auto* val = std::get_if<std::string>(&value)) return *val;
        throw std::runtime_error("ExpressionValue is not a signal");
    }
};

// Binary operators
enum class BinaryOp {
    Add,        // +
    Subtract,   // -
    Multiply,   // *
    Divide,     // /
    Modulo,     // %
    Power,      // **
    LeftShift,  // <<
    RightShift, // >>
    ArithmeticLeftShift,  // <<<
    ArithmeticRightShift, // >>>
    And,        // &
    Or,         // |
    Xor,        // ^
    Xnor,       // ^~ or ~^
    LogicalAnd, // &&
    LogicalOr,  // ||
    Equals,     // ==
    NotEquals,  // !=
    CaseEquals, // ===
    CaseNotEquals, // !==
    LessThan,   // <
    LessEqual,  // <=
    GreaterThan, // >
    GreaterEqual, // >=
    WildcardEquals, // ==?
    WildcardNotEquals, // !=?
};

// Unary operators
enum class UnaryOp {
    Plus,       // + (unary)
    Minus,      // - (unary)
    LogicalNot, // !
    BitwiseNot, // ~
    And,        // & (reduction)
    Nand,       // ~&
    Or,         // | (reduction)
    Nor,        // ~|
    Xor,        // ^ (reduction)
    Xnor,       // ~^ or ^~
};

// Expression node types
struct IRExpression {
    TypeInfo type;  // Result type of this expression

    virtual ~IRExpression() = default;
    virtual void print(int indent = 0) const = 0;

    // Check if expression can be evaluated at compile time
    virtual bool isConstant() const = 0;

    // Evaluate constant expression (throws if not constant)
    virtual int64_t evaluateConstant() const = 0;
};

// Literal expression (e.g., 42, 8'b1010)
struct IRLiteralExpr : IRExpression {
    int64_t value;

    IRLiteralExpr(int64_t val, const TypeInfo& t) : value(val) {
        type = t;
    }

    void print(int indent = 0) const override;
    bool isConstant() const override { return true; }
    int64_t evaluateConstant() const override { return value; }
};

// Signal reference (e.g., count, clk)
struct IRSignalExpr : IRExpression {
    std::string signalName;

    IRSignalExpr(const std::string& name, const TypeInfo& t) : signalName(name) {
        type = t;
    }

    void print(int indent = 0) const override;
    bool isConstant() const override { return false; }
    int64_t evaluateConstant() const override {
        throw std::runtime_error("Cannot evaluate signal expression at compile time");
    }
};

// Binary operation (e.g., a + b, count < 10)
struct IRBinaryExpr : IRExpression {
    BinaryOp op;
    std::unique_ptr<IRExpression> left;
    std::unique_ptr<IRExpression> right;

    IRBinaryExpr(BinaryOp op, std::unique_ptr<IRExpression> l, std::unique_ptr<IRExpression> r, const TypeInfo& t)
        : op(op), left(std::move(l)), right(std::move(r)) {
        type = t;
    }

    void print(int indent = 0) const override;
    bool isConstant() const override {
        return left->isConstant() && right->isConstant();
    }
    int64_t evaluateConstant() const override;
};

// Unary operation (e.g., !reset, ~mask)
struct IRUnaryExpr : IRExpression {
    UnaryOp op;
    std::unique_ptr<IRExpression> operand;

    IRUnaryExpr(UnaryOp op, std::unique_ptr<IRExpression> expr, const TypeInfo& t)
        : op(op), operand(std::move(expr)) {
        type = t;
    }

    void print(int indent = 0) const override;
    bool isConstant() const override {
        return operand->isConstant();
    }
    int64_t evaluateConstant() const override;
};

// Conditional expression (ternary: condition ? then : else)
struct IRConditionalExpr : IRExpression {
    std::unique_ptr<IRExpression> condition;
    std::unique_ptr<IRExpression> thenExpr;
    std::unique_ptr<IRExpression> elseExpr;

    IRConditionalExpr(std::unique_ptr<IRExpression> cond,
                      std::unique_ptr<IRExpression> then,
                      std::unique_ptr<IRExpression> els,
                      const TypeInfo& t)
        : condition(std::move(cond)), thenExpr(std::move(then)), elseExpr(std::move(els)) {
        type = t;
    }

    void print(int indent = 0) const override;
    bool isConstant() const override {
        return condition->isConstant() && thenExpr->isConstant() && elseExpr->isConstant();
    }
    int64_t evaluateConstant() const override;
};

// Concatenation expression (e.g., {a, b, c})
struct IRConcatenationExpr : IRExpression {
    std::vector<std::unique_ptr<IRExpression>> elements;

    IRConcatenationExpr(std::vector<std::unique_ptr<IRExpression>> elems, const TypeInfo& t)
        : elements(std::move(elems)) {
        type = t;
    }

    void print(int indent = 0) const override;
    bool isConstant() const override {
        for (const auto& elem : elements) {
            if (!elem->isConstant()) return false;
        }
        return true;
    }
    int64_t evaluateConstant() const override;
};

// Bit/part select expression (e.g., signal[7:0], signal[5])
struct IRSelectExpr : IRExpression {
    std::unique_ptr<IRExpression> base;
    std::unique_ptr<IRExpression> index;  // For single bit select
    std::unique_ptr<IRExpression> left;   // For range select (left bound)
    std::unique_ptr<IRExpression> right;  // For range select (right bound)
    bool isRangeSelect;  // true for [left:right], false for [index]

    IRSelectExpr(std::unique_ptr<IRExpression> b,
                 std::unique_ptr<IRExpression> idx,
                 const TypeInfo& t)
        : base(std::move(b)), index(std::move(idx)), isRangeSelect(false) {
        type = t;
    }

    IRSelectExpr(std::unique_ptr<IRExpression> b,
                 std::unique_ptr<IRExpression> l,
                 std::unique_ptr<IRExpression> r,
                 const TypeInfo& t)
        : base(std::move(b)), left(std::move(l)), right(std::move(r)), isRangeSelect(true) {
        type = t;
    }

    void print(int indent = 0) const override;
    bool isConstant() const override {
        if (!base->isConstant()) return false;
        if (isRangeSelect) {
            return left->isConstant() && right->isConstant();
        } else {
            return index->isConstant();
        }
    }
    int64_t evaluateConstant() const override {
        throw std::runtime_error("Bit/range select constant evaluation not yet implemented");
    }
};

// Helper function to convert binary operator token to BinaryOp
BinaryOp tokenToBinaryOp(slang::parsing::TokenKind kind);

// Helper function to convert unary operator token to UnaryOp
UnaryOp tokenToUnaryOp(slang::parsing::TokenKind kind);

// Helper function to get string representation of operators
std::string toString(BinaryOp op);
std::string toString(UnaryOp op);

} // namespace custom_hdl
