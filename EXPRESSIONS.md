# Expression Tree Design

This document explains the expression tree design for the Verilog IR compiler.

## Overview

The compiler uses an expression tree datatype (`IRExpression`) to represent Verilog expressions. This design allows us to:

1. **Handle both literals and signals**: Literals can be evaluated at compile time, while signals need to be stored for simulation/evaluation.
2. **Support complex expressions**: Binary operations, unary operations, conditionals, concatenations, and bit/range selects.
3. **Enable constant folding**: Expressions with only literal values can be evaluated immediately.
4. **Preserve structure**: The tree structure preserves the semantics needed for simulation and code generation.

## Expression Types

### Literal Expressions (`IRLiteralExpr`)
Represents constant integer values (e.g., `42`, `8'b1010`).
- Can be evaluated immediately
- Stores the integer value and type information

### Signal Expressions (`IRSignalExpr`)
Represents references to signals (e.g., `count`, `clk`).
- Cannot be evaluated at compile time
- Stores the signal name and type information
- Will be resolved during simulation/code generation

### Binary Expressions (`IRBinaryExpr`)
Represents binary operations (e.g., `a + b`, `count < 10`).
- Supports arithmetic (`+`, `-`, `*`, `/`, `%`, `**`)
- Supports bitwise (`&`, `|`, `^`, `^~`, `<<`, `>>`, `<<<`, `>>>`)
- Supports logical (`&&`, `||`)
- Supports comparison (`==`, `!=`, `<`, `<=`, `>`, `>=`, `===`, `!==`)
- Can be constant if both operands are constant

### Unary Expressions (`IRUnaryExpr`)
Represents unary operations (e.g., `!reset`, `~mask`).
- Supports unary arithmetic (`+`, `-`)
- Supports logical not (`!`)
- Supports bitwise not (`~`)
- Supports reduction operators (`&`, `|`, `^`, `~&`, `~|`, `~^`)
- Can be constant if operand is constant

### Conditional Expressions (`IRConditionalExpr`)
Represents ternary operator (e.g., `condition ? then : else`).
- Can be constant if condition, then, and else are all constant

### Concatenation Expressions (`IRConcatenationExpr`)
Represents bit concatenation (e.g., `{a, b, c}`).
- Can be constant if all elements are constant

### Select Expressions (`IRSelectExpr`)
Represents bit/range selection (e.g., `signal[7:0]`, `signal[5]`).
- Supports single bit select: `signal[index]`
- Supports range select: `signal[left:right]`

## Usage Example

```cpp
// Parse an expression from slang syntax
auto expr = parseExpression(*assignmentSyntax->right, defaultType);

// Check if it's constant
if (expr->isConstant()) {
    int64_t value = expr->evaluateConstant();
    std::cout << "Constant value: " << value << std::endl;
} else {
    std::cout << "Expression contains signals, needs runtime evaluation" << std::endl;
}

// Use in assignment
auto assignment = std::make_unique<IRAssignment>();
assignment->target = "count";
assignment->value = std::move(expr);
assignment->blocking = false;
```

## Constant Evaluation

Expressions that contain only literals can be evaluated at compile time:

```cpp
// This expression can be evaluated: 5 + 3
auto expr1 = std::make_unique<IRBinaryExpr>(
    BinaryOp::Add,
    std::make_unique<IRLiteralExpr>(5, TypeInfo::makeInteger(32, false)),
    std::make_unique<IRLiteralExpr>(3, TypeInfo::makeInteger(32, false)),
    TypeInfo::makeInteger(32, false)
);
int64_t result = expr1->evaluateConstant(); // Returns 8

// This expression cannot be evaluated: count + 1
auto expr2 = std::make_unique<IRBinaryExpr>(
    BinaryOp::Add,
    std::make_unique<IRSignalExpr>("count", TypeInfo::makeInteger(8, false)),
    std::make_unique<IRLiteralExpr>(1, TypeInfo::makeInteger(32, false)),
    TypeInfo::makeInteger(8, false)
);
// expr2->isConstant() returns false
// expr2->evaluateConstant() throws an exception
```

## Integration with IR Nodes

The expression tree is integrated into IR nodes:

- `IRAssignment::value` - now uses `std::unique_ptr<IRExpression>` instead of `std::string`
- `IRIf::condition` - now uses `std::unique_ptr<IRExpression>` instead of `std::string`

This allows the IR to preserve the full structure of expressions for later processing.

## Future Enhancements

1. **Type inference**: Better type inference from context and signal declarations
2. **Width inference**: Automatic width calculation for expressions
3. **Constant propagation**: Propagate constant values through expressions
4. **Expression simplification**: Simplify expressions (e.g., `x + 0` → `x`)
5. **Range analysis**: Better handling of bit/range selects with constant bounds
