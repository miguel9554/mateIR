#include "frontends/systemverilog/elaboration/expr_types.h"
#include "mateir/type_rules.h"

#include "util/source_loc.h"

#include <algorithm>
#include <format>
#include <iostream>
#include <limits>
#include <map>
#include <vector>

namespace mate::ieee {

using slang::syntax::SyntaxKind;

std::optional<OperatorForm> operatorForm(SyntaxKind kind) {
    switch (kind) {
        case SyntaxKind::AddExpression:
        case SyntaxKind::SubtractExpression:
        case SyntaxKind::MultiplyExpression:
        case SyntaxKind::DivideExpression:
        case SyntaxKind::ModExpression:
        case SyntaxKind::BinaryAndExpression:
        case SyntaxKind::BinaryOrExpression:
        case SyntaxKind::BinaryXorExpression:
        case SyntaxKind::BinaryXnorExpression:
            return OperatorForm::Arithmetic;
        case SyntaxKind::UnaryPlusExpression:
        case SyntaxKind::UnaryMinusExpression:
        case SyntaxKind::UnaryBitwiseNotExpression:
            return OperatorForm::Unary;
        case SyntaxKind::LogicalShiftLeftExpression:
        case SyntaxKind::ArithmeticShiftLeftExpression:
        case SyntaxKind::LogicalShiftRightExpression:
        case SyntaxKind::ArithmeticShiftRightExpression:
            return OperatorForm::Shift;
        case SyntaxKind::PowerExpression:
            return OperatorForm::Power;
        case SyntaxKind::ConditionalExpression:
            return OperatorForm::Conditional;
        case SyntaxKind::EqualityExpression:
        case SyntaxKind::InequalityExpression:
        case SyntaxKind::CaseEqualityExpression:
        case SyntaxKind::CaseInequalityExpression:
        case SyntaxKind::WildcardEqualityExpression:
        case SyntaxKind::WildcardInequalityExpression:
        case SyntaxKind::LessThanExpression:
        case SyntaxKind::LessThanEqualExpression:
        case SyntaxKind::GreaterThanExpression:
        case SyntaxKind::GreaterThanEqualExpression:
            return OperatorForm::Compare;
        case SyntaxKind::LogicalAndExpression:
        case SyntaxKind::LogicalOrExpression:
        case SyntaxKind::LogicalImplicationExpression:
        case SyntaxKind::LogicalEquivalenceExpression:
        case SyntaxKind::UnaryLogicalNotExpression:
        case SyntaxKind::UnaryBitwiseAndExpression:
        case SyntaxKind::UnaryBitwiseNandExpression:
        case SyntaxKind::UnaryBitwiseOrExpression:
        case SyntaxKind::UnaryBitwiseNorExpression:
        case SyntaxKind::UnaryBitwiseXorExpression:
        case SyntaxKind::UnaryBitwiseXnorExpression:
            return OperatorForm::Logical;
        case SyntaxKind::ConcatenationExpression:
        case SyntaxKind::MultipleConcatenationExpression:
            return OperatorForm::Concat;
        default:
            return std::nullopt;
    }
}

static void requireWidth(std::string_view op, const Type& operand,
                         const std::optional<SourceLoc>& loc) {
    if (operand.hasUnpackedStructBase() || operand.packedElementWidth() <= 0) {
        throw CompilerError(
            std::format("no IEEE type rule for operand of '{}': operand has no width", op), loc);
    }
}

Type selfArithmetic(std::string_view op, const Type& lhs, const Type& rhs,
                    const std::optional<SourceLoc>& loc) {
    requireWidth(op, lhs, loc);
    requireWidth(op, rhs, loc);
    return Type::makeInteger(std::max(lhs.packedElementWidth(), rhs.packedElementWidth()), isSigned(lhs) && isSigned(rhs));
}

Type selfUnary(std::string_view op, const Type& operand, const std::optional<SourceLoc>& loc) {
    requireWidth(op, operand, loc);
    return Type::makeInteger(operand.packedElementWidth(), isSigned(operand));
}

Type selfShift(std::string_view op, const Type& lhs, const std::optional<SourceLoc>& loc) {
    requireWidth(op, lhs, loc);
    return Type::makeInteger(lhs.packedElementWidth(), isSigned(lhs));
}

Type selfPower(std::string_view op, const Type& lhs, const std::optional<SourceLoc>& loc) {
    requireWidth(op, lhs, loc);
    return Type::makeInteger(lhs.packedElementWidth(), isSigned(lhs));
}

Type compareContext(std::string_view op, const Type& lhs, const Type& rhs,
                    const std::optional<SourceLoc>& loc) {
    requireWidth(op, lhs, loc);
    requireWidth(op, rhs, loc);
    return Type::makeInteger(std::max(lhs.packedElementWidth(), rhs.packedElementWidth()), isSigned(lhs) && isSigned(rhs));
}

Type selfSignCast(bool makeSigned, const Type& operand, const std::optional<SourceLoc>& loc) {
    requireWidth(makeSigned ? "signed'" : "unsigned'", operand, loc);
    return Type::makeInteger(operand.packedElementWidth(), makeSigned);
}

Type selfOneBit() { return Type::makeInteger(1, false); }

Type selfConcat(int64_t totalWidth, const std::optional<SourceLoc>& loc) {
    if (totalWidth <= 0 || totalWidth > std::numeric_limits<int>::max()) {
        throw CompilerError(
            std::format("no IEEE type rule for concatenation of width {}", totalWidth), loc);
    }
    return Type::makeInteger(static_cast<int>(totalWidth), false);
}

Type selfSizeCast(int width, const Type& operand) {
    return Type::makeInteger(width, operand.integralSigned());
}

Type selfFlattened(const Type& type, const std::optional<SourceLoc>& loc) {
    requireWidth("value", type, loc);
    return Type::makeInteger(type.packedElementWidth(), false);
}

static bool g_checkEnabled = false;

struct Recorded {
    std::string syntaxKind;
    Type type;
};
static std::map<std::pair<std::string, std::string>, std::vector<Recorded>> g_recorded;

void setCheckEnabled(bool enabled) { g_checkEnabled = enabled; }
bool checkEnabled() { return g_checkEnabled; }

static std::string describe(const Type& t) {
    return std::format("{}{}", t.packedElementWidth(), isSigned(t) ? "s" : "u");
}

void recordExpr(std::string_view syntaxKind, const DFGNode& node, const Type& ieeeType) {
    if (!node.loc) return;
    g_recorded[{node.loc->str(), to_string(node.kind())}].push_back(
        {std::string(syntaxKind), ieeeType});
}

void compareRecorded(const DFG& graph, std::string_view passName) {
    for (const auto& nodePtr : graph.nodes) {
        const DFGNode& n = *nodePtr;
        if (!n.loc || !n.hasWidth()) continue;
        auto it = g_recorded.find({n.loc->str(), to_string(n.kind())});
        if (it == g_recorded.end()) continue;
        bool matched = false;
        for (const auto& r : it->second) {
            if (r.type.packedElementWidth() == n.width()) {  // node types are width-only
                matched = true;
                break;
            }
        }
        if (matched) continue;
        const Recorded& r = it->second.front();
        std::cerr << "[ieee-type-check] " << passName << " " << r.syntaxKind
                  << " node=" << to_string(n.kind()) << " ieee=" << describe(r.type)
                  << " node_width=" << n.width() << " candidates=" << it->second.size()
                  << " at " << n.loc->str() << "\n";
    }
}

}  // namespace mate::ieee
