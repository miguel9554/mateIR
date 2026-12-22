#pragma once

// Expression -> DFG building for elaboration (pass 2).
// Extracted verbatim from elaboration.cpp; internal to the elaboration pass.

#include "frontends/systemverilog/elaboration/elaboration_internal.h"
#include "util/bit_vector_value.h"

#include <memory>

namespace mate {

// Truth value (IEEE 1800-2023 §12.4: nonzero is true) of a scalar value, as one bit. A value
// whose IEEE type is already one bit is returned as is.
DFGNode* lowerTruth(const ExprValue& value,
                           ResolutionContext& ctx,
                           const std::optional<SourceLoc>& loc);

DFGNode* lowerLogicalNot(const ExprValue& value,
                                ResolutionContext& ctx,
                                const std::optional<SourceLoc>& loc);

DFGNode* lowerLogicalBinary(DFGOp op,
                                   const ExprValue& lhs,
                                   const ExprValue& rhs,
                                   ResolutionContext& ctx,
                                   const std::optional<SourceLoc>& loc);

const Type* lookupDeclaredType(const std::string& baseName,
                              const ResolutionContext& ctx,
                              const std::optional<SourceLoc>& loc);

const Type* lookupDeclaredTypeWithSuffix(const std::string& baseName,
                                                 const std::string& indexSuffix,
                                         const ResolutionContext& ctx,
                                         const std::optional<SourceLoc>& loc);

int64_t packedSuffixWidth(const Type& type, size_t fromDim);

ExprValue exprValueFromIdentifier(const std::string& baseName,
                                         const std::optional<SourceLoc>& loc,
                                         ResolutionContext& ctx);

bool typeContainsStructValue(const Type& type);

// Throws the located "enum type ... cannot be used with operator <opName>" error when `value` is
// an enum (arithmetic/bitwise/shift operands are integral; DFG node types no longer carry enums).
void rejectFrontendEnum(const ExprValue& value, const char* opName,
                        const std::optional<SourceLoc>& loc);

bool sameUnpackedShape(const std::vector<Dimension>& lhs, const std::vector<Dimension>& rhs,
                       bool outerSizeOnly);
bool sameAggregateStructTypedefShape(const Type& lhs, const Type& rhs,
                                     bool outerPackedSizeOnly = false);

// Member views share their parent's packed storage.
std::pair<Type, int64_t> packedMemberView(const Type& type, const std::string& name,
                                         const std::optional<SourceLoc>& loc);

bool aggregatePathEqual(const AggregatePath& lhs, const AggregatePath& rhs);

DFGNode* buildBooleanConditionNode(const slang::syntax::ExpressionSyntax* expr,
                                          ResolutionContext& ctx,
                                          const std::optional<SourceLoc>& loc);

ExprValue buildConditionalExprValueForTarget(
    const slang::syntax::ConditionalExpressionSyntax& cond,
    const Type& targetType,
    ResolutionContext& ctx,
    const std::optional<SourceLoc>& loc,
    bool allowAggregateScalarBroadcast);

ExprValue coerceAssignmentExprToWidth(ResolutionContext& ctx,
                                             ExprValue value,
                                             const std::optional<Type>& targetType,
                                             const std::optional<SourceLoc>& loc);

ExprValue buildExprValue(
        const slang::syntax::ExpressionSyntax* expr,
        ResolutionContext& ctx
);

DFGNode* buildExprDFG(
        const slang::syntax::ExpressionSyntax* expr,
        ResolutionContext& ctx
);

ExprValue buildScalarExprValue(
        const slang::syntax::ExpressionSyntax* expr,
        ResolutionContext& ctx
);

// IEEE 1800-2023 §6.24.1 / assignment conversion of a scalar integral value: truncate to `width`,
// or extend by the value's own sign. Result typed Integer(width, resultSigned).
// `extendSigned` overrides the extension sign (default: the value's own sign).
ExprValue convertScalarWidth(ExprValue value,
                             int width,
                             bool resultSigned,
                             ResolutionContext& ctx,
                             const std::optional<SourceLoc>& loc,
                             std::optional<bool> extendSigned = std::nullopt);

// True when the expression (parens stripped) is a context-determined chain root that
// buildScalarInContext handles: + - * unary - ~ +, & | ^ ~^, << >> <<< >>>, ?:, or a constant
// / % ** (a folded leaf, evaluated at the context).
bool isContextChainRoot(const slang::syntax::ExpressionSyntax* expr);

// An operand of a context-determined chain of sign `chainSigned`, converted to `width` bits
// (§11.8.2): truncated, or extended by the CHAIN sign. A CONST becomes a fresh CONST (a fill
// literal fills `width`). Result typed Integer(width, chainSigned) when a node is built.
ExprValue convertOperandToContext(ExprValue value,
                                  int width,
                                  bool chainSigned,
                                  ResolutionContext& ctx,
                                  const std::optional<SourceLoc>& loc);

// True for a conditional whose arms (through parentheses and nested conditionals) include an
// arithmetic, bitwise or shift operator: its arms share one context width.
bool conditionalHasChainArm(const slang::syntax::ConditionalExpressionSyntax& cond);

// A chain root with no context: built at its own self-determined chain type (width = widest
// leaf, signed iff every leaf is), so nested chains size as one expression (§11.6.1).
ExprValue buildSelfDeterminedChain(const slang::syntax::ExpressionSyntax* expr,
                                   ResolutionContext& ctx);

// Evaluates a context-determined chain (isContextChainRoot) at width W.width (IEEE 1800-2023
// §11.6.1, §11.8.2). Leaves are built once at their self width and converted by the chain sign
// (signed only if every leaf is signed); the chain's ops are emitted at W.width. The result is
// typed Integer(W.width, chain sign).
// `operandsSigned` seeds the chain sign: false when an operand outside the expression (the
// target of `x op= expr`, §11.8.1) is unsigned.
ExprValue buildScalarInContext(const slang::syntax::ExpressionSyntax* expr,
                               const Type& W,
                               ResolutionContext& ctx,
                               bool operandsSigned = true);

// One shared context over several roots (IEEE 1800-2023 §11.6.1, §11.8.1): the operands of a
// relational/equality operator, the expression and values of `inside`, a case selector and its
// items. W = the widest self width among the roots; the context is signed only if every root is.
// Roots are collected first (leaves built once at their self width, source order); after the last
// add, type() fixes (W, S) and each root is emitted in it (a chain at W, a leaf converted by S).
struct SharedContextState;
class SharedContext {
public:
    explicit SharedContext(ResolutionContext& ctx);
    ~SharedContext();
    SharedContext(const SharedContext&) = delete;
    SharedContext& operator=(const SharedContext&) = delete;

    size_t add(const slang::syntax::ExpressionSyntax* root);
    // A constant expression that is only an item value: a literal is parsed like add(); a
    // constant name or concatenation gets its self type with no DFG node built; anything else
    // falls back to add().
    size_t addConstant(const slang::syntax::ExpressionSyntax* root);
    // An operand of == / !=: like add(), except that an unpacked struct (or unpacked array) value
    // is kept whole as an aggregate root (aggregateOperand) instead of failing as a non-integral
    // chain leaf. A plain operand is built once either way.
    size_t addComparable(const slang::syntax::ExpressionSyntax* root);
    // The aggregate value of a root added by addComparable, else null. Such a root has no width:
    // only aggregateOperand may be called on it.
    const ExprValue* aggregateOperand(size_t i) const;
    // A root that has no expression: only a self type (a casez pattern, a constant item).
    size_t addTyped(int width, bool isSigned);

    // Fixes the context; no root can be added afterwards.
    const Type& type();

    int selfWidth(size_t i) const;
    bool selfSigned(size_t i) const;
    bool isFill(size_t i) const;  // '0 / '1: fills W, 1 bit self-determined
    // The built leaf of a root that is a plain operand (no chain operator, not a literal) at its
    // own width, else null.
    const ExprValue* bareLeaf(size_t i) const;
    // The root's value converted to (W, S) when it is a literal or a CONST leaf.
    std::optional<BitVectorValue> constantValue(size_t i);
    // The root built in (W, S): a chain at W, a leaf converted by S (a leaf already W wide is the
    // node itself, never retyped). Memoized.
    DFGNode* emit(size_t i);

private:
    std::unique_ptr<SharedContextState> state_;
};

// One match bit per item list, with one comparison context for the selector and all items.
std::vector<DFGNode*> buildInsideMatches(
    const slang::syntax::ExpressionSyntax* selector,
    const std::vector<std::vector<const slang::syntax::ExpressionSyntax*>>& itemLists,
    ResolutionContext& ctx, const std::optional<SourceLoc>& loc);

ExprValue buildAggregateLeavesFromScalar(const ExprValue& scalarValue,
                                                const Type& targetType,
                                                ResolutionContext& ctx,
                                                const std::optional<SourceLoc>& loc);

ExprValue buildValueForTargetType(const slang::syntax::ExpressionSyntax* expr,
                                         const Type& targetType,
                                         ResolutionContext& ctx,
                                         const std::optional<SourceLoc>& loc,
                                         bool allowAggregateScalarBroadcast = false);

ExprValue buildAssignmentPatternExprValueForTarget(
    const slang::syntax::AssignmentPatternExpressionSyntax& patternExpr,
    const Type& targetType,
    ResolutionContext& ctx,
    const std::optional<SourceLoc>& loc);

bool expressionNeedsAssignmentPatternContext(const slang::syntax::ExpressionSyntax* expr);

ExprValue buildExprScalarImpl(
        const slang::syntax::ExpressionSyntax* expr,
        ResolutionContext& ctx
);

ExprValue buildBroadcastValueFromScalar(
    const ExprValue& scalarValue,
    const Type& targetType,
    ResolutionContext& ctx,
    const std::optional<SourceLoc>& loc);

} // namespace mate
