#include "frontends/systemverilog/elaboration/constant_eval.h"

#include "frontends/systemverilog/syntax_helpers.h"
#include "util/source_loc_resolve.h"

#include "slang/syntax/AllSyntax.h"
#include "slang/syntax/SyntaxKind.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <format>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

using namespace slang::syntax;

namespace mate {

ConstantValue integerConstant(int64_t value) {
    return ConstantValue::bits(Type::makeInteger(64, true), value);
}

namespace {

static int64_t intPowConst(int64_t base, int64_t exp) {
    if (exp < 0)
        throwUnsupported("Constant power with a negative exponent is not supported");
    if (base == 0 && exp == 0)
        throwUnsupported("Constant 0**0 is not supported");
    int64_t result = 1;
    for (int64_t i = 0; i < exp; i++) {
        result *= base;
    }
    return result;
}

size_t constantWordCount(int width) {
    if (width <= 0) {
        throwConstantError("Constant bit vector must have a positive width");
    }
    return (static_cast<size_t>(width) + 63) / 64;
}

void maskConstantHighBits(std::vector<uint64_t>& words, int width) {
    const int highBits = width % 64;
    if (highBits != 0) words.back() &= (uint64_t(1) << highBits) - 1;
}

uint8_t hexDigitValue(char ch) {
    if (ch >= '0' && ch <= '9') return static_cast<uint8_t>(ch - '0');
    if (ch >= 'a' && ch <= 'f') return static_cast<uint8_t>(10 + ch - 'a');
    if (ch >= 'A' && ch <= 'F') return static_cast<uint8_t>(10 + ch - 'A');
    throwConstantError("Unsupported hex digit in string literal escape");
}

void appendDecodedEscape(std::string_view text, size_t& index, std::vector<uint8_t>& bytes) {
    if (index >= text.size()) {
        throwConstantError("Unterminated escape sequence in string literal");
    }

    const char ch = text[index++];
    switch (ch) {
        case 'n': bytes.push_back('\n'); return;
        case 't': bytes.push_back('\t'); return;
        case 'r': bytes.push_back('\r'); return;
        case 'f': bytes.push_back('\f'); return;
        case 'v': bytes.push_back('\v'); return;
        case 'a': bytes.push_back('\a'); return;
        case 'b': bytes.push_back('\b'); return;
        case '\\': bytes.push_back('\\'); return;
        case '"': bytes.push_back('"'); return;
        case '\'': bytes.push_back('\''); return;
        case 'x': {
            if (index >= text.size() || !std::isxdigit(static_cast<unsigned char>(text[index]))) {
                throwConstantError("Hex string literal escape requires at least one digit");
            }
            uint8_t value = 0;
            int digits = 0;
            while (index < text.size() &&
                   std::isxdigit(static_cast<unsigned char>(text[index])) &&
                   digits < 2) {
                value = static_cast<uint8_t>((value << 4) | hexDigitValue(text[index]));
                ++index;
                ++digits;
            }
            bytes.push_back(value);
            return;
        }
        default:
            break;
    }

    if (ch >= '0' && ch <= '7') {
        uint8_t value = static_cast<uint8_t>(ch - '0');
        int digits = 1;
        while (index < text.size() &&
               text[index] >= '0' && text[index] <= '7' &&
               digits < 3) {
            value = static_cast<uint8_t>((value << 3) | static_cast<uint8_t>(text[index] - '0'));
            ++index;
            ++digits;
        }
        bytes.push_back(value);
        return;
    }

    throwConstantError("Unsupported escape sequence in string literal");
}

std::vector<uint8_t> decodeFrontendStringLiteral(std::string_view text) {
    if (text.size() >= 6 && text.starts_with("\"\"\"") && text.ends_with("\"\"\"")) {
        std::vector<uint8_t> bytes;
        bytes.reserve(text.size() - 6);
        for (size_t i = 3; i + 3 < text.size(); ++i) {
            bytes.push_back(static_cast<uint8_t>(text[i]));
        }
        return bytes;
    }

    if (text.size() < 2 || text.front() != '"' || text.back() != '"') {
        throwConstantError("Malformed string literal");
    }

    std::vector<uint8_t> bytes;
    bytes.reserve(text.size() - 2);
    for (size_t i = 1; i + 1 < text.size();) {
        if (text[i] == '\\') {
            ++i;
            appendDecodedEscape(text, i, bytes);
            continue;
        }
        bytes.push_back(static_cast<uint8_t>(text[i]));
        ++i;
    }
    return bytes;
}

std::vector<uint64_t> lowerFrontendStringLiteralToWords(std::string_view text, int width) {
    std::vector<uint64_t> words(constantWordCount(width), 0);
    const auto bytes = decodeFrontendStringLiteral(text);
    const int maxBytes = width / 8;
    const int copyBytes = std::min<int>(static_cast<int>(bytes.size()), maxBytes);
    const int start = static_cast<int>(bytes.size()) - copyBytes;
    for (int i = 0; i < copyBytes; ++i) {
        const uint8_t value = bytes[static_cast<size_t>(start + i)];
        const int byteIndex = copyBytes - 1 - i;
        const int bitOffset = byteIndex * 8;
        words[bitOffset / 64] |= uint64_t(value) << (bitOffset % 64);
        if ((bitOffset % 64) > 56) {
            words[bitOffset / 64 + 1] |= uint64_t(value) >> (64 - (bitOffset % 64));
        }
    }
    maskConstantHighBits(words, width);
    return words;
}

ConstantValue lowerStringLiteralConstant(std::string_view text, const Type& expectedType) {
    if (expectedType.isStruct() || !expectedType.unpacked_dims.empty()) {
        throwConstantError("String literal constant requires an integral destination type");
    }
    if (expectedType.packed_dims.size() > 1) {
        throwConstantError(
            "String literal constants are not supported for multidimensional packed arrays");
    }
    if (expectedType.width <= 0) {
        throwConstantError("Integral constant type must have a positive width");
    }
    return ConstantValue::bitWords(
        expectedType, lowerFrontendStringLiteralToWords(text, expectedType.width));
}

std::optional<SourceLoc> constantExprLoc(const SyntaxNode* expr,
                                         const slang::SourceManager* sm) {
    if (!expr || !sm) return std::nullopt;
    return resolveSourceLoc(*expr, *sm);
}

// What a name denotes in a constant context. The name is resolved through the symbol table from
// the evaluation scope (own declarations, explicit imports, wildcard imports, parents); the symbol
// kind then decides:
//   Param / Localparam / Genvar / EnumMember / LoopVar  -> value (in the package for a package
//                                                            symbol, else in `ctx`)
//   Typedef                                             -> type
//   anything else (net, variable, port, flop, function) -> not a constant
// A name no scope declares resolves to nothing (sym == nullptr).
struct ConstName {
    const Symbol* sym = nullptr;
    const ConstantValue* stored = nullptr;
    const Type* type = nullptr;
    std::optional<ConstantValue> ownedValue;  // value of a package enum member
    // The constant's value, or nullptr when the name has none (not a constant / undeclared).
    const ConstantValue* value() const { return ownedValue ? &*ownedValue : stored; }
};

// requireConstant: a symbol that is not a constant throws NotConstant "'x' is not a constant"
// (probe sites take their dynamic path; constant-required sites report it). Otherwise it
// resolves to nothing, like an undeclared name, for sites that only ask "is it a constant?".
ConstName resolveConstName(const ConstScope& scope, const ParameterContext* ctx,
                           const PackageRegistry* pkgRegistry, const std::string& name,
                           const std::optional<SourceLoc>& loc, bool requireConstant) {
    ConstName out;
    out.sym = scope.symbols->lookup(scope.scope, name, loc);
    if (!out.sym) return out;
    switch (out.sym->kind) {
        case SymKind::Typedef:
            out.type = &out.sym->type;
            return out;
        case SymKind::Param:
        case SymKind::Localparam:
        case SymKind::Genvar:
        case SymKind::EnumMember:
        case SymKind::LoopVar: {
            const Scope& declaring = scope.symbols->scope(out.sym->scope);
            if (declaring.kind == ScopeKind::Package) {
                if (!pkgRegistry) {
                    throwUnsupported("Package constant '" + name + "' requires a package registry", loc);
                }
                const PackageEntry& entry = pkgRegistry->at(declaring.package);
                if (auto c = entry.constants.find(name); c != entry.constants.end()) {
                    out.stored = &c->second;
                } else if (auto m = entry.enumMembers.find(name); m != entry.enumMembers.end()) {
                    out.ownedValue = ConstantValue::bits(m->second.second, m->second.first);
                }
            } else if (ctx) {
                if (auto it = ctx->values.find(name); it != ctx->values.end()) out.stored = &it->second;
            }
            return out;
        }
        case SymKind::Net:
        case SymKind::Var:
        case SymKind::Port:
        case SymKind::Flop:
        case SymKind::SubroutineLocal:
        case SymKind::Function:
            if (requireConstant) throwUnsupported("'" + name + "' is not a constant", loc);
            out.sym = nullptr;
            return out;
    }
    throwConstantError("resolveConstName: unhandled symbol kind", loc);
}

uint64_t maskToWidth(uint64_t value, int width) {
    if (width <= 0 || width > 64) {
        throwConstantError("Constant concatenation item width is out of range");
    }
    if (width == 64) return value;
    return value & ((uint64_t(1) << width) - 1);
}

int64_t multipleConcatenationRepeatCount(const MultipleConcatenationExpressionSyntax& multiConcat,
                                         const ParameterContext& ctx,
                                         const PackageRegistry* pkgRegistry,
                                         const ConstScope& scope,
                                         const slang::SourceManager* sm) {
    const int64_t repeatCount = evaluateConstantExpr(
        multiConcat.expression, ctx, pkgRegistry, scope, sm);
    if (repeatCount < 0) {
        throwConstantError(
            "Constant multiple concatenation repeat count cannot be negative",
            constantExprLoc(&multiConcat, sm));
    }
    return repeatCount;
}

// IEEE 1800-2023 11.4.12.1: a zero-multiplier replication has size zero and is ignored inside a
// concatenation (mirrors expr_build's isZeroReplication). Evaluates only the multiplier.
bool isZeroReplicationItem(const ExpressionSyntax* item,
                           const ParameterContext* ctx,
                           const PackageRegistry* pkgRegistry,
                           const ConstScope& scope,
                           const slang::SourceManager* sm) {
    // Without a parameter context the multiplier cannot be evaluated; the item's own width /
    // value evaluation reports that limitation.
    if (!item || !ctx || item->kind != SyntaxKind::MultipleConcatenationExpression) return false;
    return multipleConcatenationRepeatCount(
               item->as<MultipleConcatenationExpressionSyntax>(), *ctx, pkgRegistry,
               scope, sm) == 0;
}

// A zero replication that stands alone (not inside a concatenation) has no legal size.
void requirePositiveStandaloneRepeat(int64_t repeatCount,
                                     const MultipleConcatenationExpressionSyntax& multiConcat,
                                     const slang::SourceManager* sm) {
    if (repeatCount == 0) {
        throwConstantError(
            "Zero replication is only legal inside a concatenation with a positive-size operand",
            constantExprLoc(&multiConcat, sm));
    }
}

template <typename ExpressionListT>
int concatenationItemListWidth(const ExpressionListT& expressions,
                               const slang::SourceManager* sm,
                               const ParameterContext* paramCtx,
                               const ConstScope& scope,
                               const PackageRegistry* pkgRegistry,
                               const SyntaxNode* syntaxForLoc,
                               const char* emptyMessage) {
    int width = 0;
    bool sawPositiveItem = false;
    for (const auto* item : expressions) {
        if (isZeroReplicationItem(item, paramCtx, pkgRegistry, scope, sm)) continue;
        sawPositiveItem = true;
        const int itemWidth = constantExprWidth(
            item, sm, paramCtx, scope, pkgRegistry);
        if (itemWidth <= 0) {
            throwConstantError("Constant concatenation item must have a positive width");
        }
        if (itemWidth > std::numeric_limits<int>::max() - width) {
            throwUnsupported("Constant concatenation width exceeds supported range");
        }
        width += itemWidth;
    }
    if (!sawPositiveItem) {
        throwConstantError(emptyMessage, constantExprLoc(syntaxForLoc, sm));
    }
    return width;
}

template <typename ExpressionListT>
uint64_t evaluateConcatenationToUint64(const ExpressionListT& expressions,
                                       const SyntaxNode* syntaxForLoc,
                                       const ParameterContext& ctx,
                                       const PackageRegistry* pkgRegistry,
                                       const ConstScope& scope,
                                       const slang::SourceManager* sm) {
    uint64_t result = 0;
    int resultWidth = 0;
    bool sawPositiveItem = false;
    for (const auto* item : expressions) {
        if (isZeroReplicationItem(item, &ctx, pkgRegistry, scope, sm)) continue;
        sawPositiveItem = true;
        const int itemWidth = constantExprWidth(item, sm, &ctx, scope, pkgRegistry);
        if (itemWidth > 64 || resultWidth > 64 - itemWidth) {
            throwUnsupported("Constant concatenation does not fit in int64_t",
                                constantExprLoc(item, sm));
        }
        const uint64_t itemValue = static_cast<uint64_t>(
            evaluateConstantExpr(item, ctx, pkgRegistry, scope, sm));
        result = itemWidth == 64
            ? itemValue
            : (result << itemWidth) | maskToWidth(itemValue, itemWidth);
        resultWidth += itemWidth;
    }
    if (!sawPositiveItem) {
        throwConstantError(
            "Concatenation has no positive-size operands (all operands are zero replications)",
            constantExprLoc(syntaxForLoc, sm));
    }
    return result;
}

// Parse the digits of a literal token explicitly (never a prefix parse). Underscores are
// allowed. x/z/? digits are 4-state values, which constants do not model (unsupported);
// any other non-digit is malformed. Values above 64 bits are unsupported.
uint64_t parseLiteralDigits(std::string_view text, int base, const std::string& literal,
                            const std::optional<SourceLoc>& loc) {
    uint64_t value = 0;
    bool sawDigit = false;
    for (const char ch : text) {
        if (ch == '_') continue;
        if (ch == 'x' || ch == 'X' || ch == 'z' || ch == 'Z' || ch == '?') {
            throwUnsupported("4-state constant '" + literal +
                                 "': x/z digits are not supported in constant expressions "
                                 "(constants are 2-state)",
                             loc);
        }
        int digit = -1;
        if (ch >= '0' && ch <= '9') digit = ch - '0';
        else if (ch >= 'a' && ch <= 'f') digit = 10 + ch - 'a';
        else if (ch >= 'A' && ch <= 'F') digit = 10 + ch - 'A';
        if (digit < 0 || digit >= base) {
            throwConstantError(std::format("Invalid digit '{}' in literal '{}'", ch, literal), loc);
        }
        sawDigit = true;
        const uint64_t ubase = static_cast<uint64_t>(base);
        if (value > (std::numeric_limits<uint64_t>::max() - static_cast<uint64_t>(digit)) / ubase) {
            throwUnsupported("Integer vector literal '" + literal + "' exceeds 64 bits", loc);
        }
        value = value * ubase + static_cast<uint64_t>(digit);
    }
    if (!sawDigit) throwConstantError("Literal '" + literal + "' has no digits", loc);
    return value;
}

// Decimal size / width / integer literal text -> int64_t (underscores allowed).
int64_t parseDecimalLiteral(std::string_view text, const std::optional<SourceLoc>& loc) {
    const uint64_t value = parseLiteralDigits(text, 10, std::string(text), loc);
    if (value > static_cast<uint64_t>(std::numeric_limits<int64_t>::max())) {
        throwUnsupported("Integer literal '" + std::string(text) + "' exceeds 64 bits", loc);
    }
    return static_cast<int64_t>(value);
}

int parseLiteralSize(std::string_view text, const std::optional<SourceLoc>& loc) {
    const int64_t size = parseDecimalLiteral(text, loc);
    if (size > std::numeric_limits<int>::max()) {
        throwUnsupported("Literal size '" + std::string(text) + "' exceeds supported width", loc);
    }
    return static_cast<int>(size);
}

}  // namespace

IntegerVectorLiteral parseIntegerVectorExpression(const IntegerVectorExpressionSyntax& vecExpr,
                                                  const slang::SourceManager* sm){
    const auto loc = constantExprLoc(&vecExpr, sm);
    std::string sizeText(vecExpr.size.rawText());
    std::string baseText(vecExpr.base.rawText());
    std::string valueText(vecExpr.value.rawText());
    std::string literal = sizeText + baseText + valueText;

    int base = 10;
    if (baseText.find('h') != std::string::npos || baseText.find('H') != std::string::npos) {
        base = 16;
    } else if (baseText.find('b') != std::string::npos || baseText.find('B') != std::string::npos) {
        base = 2;
    } else if (baseText.find('o') != std::string::npos || baseText.find('O') != std::string::npos) {
        base = 8;
    } else if (baseText.find('d') != std::string::npos || baseText.find('D') != std::string::npos) {
        base = 10;
    }

    // Parse as unsigned and reinterpret: sized literals like
    // 64'hFFFF_FFFF_0000_0000 are bit patterns that exceed int64 range but
    // fit in 64 bits.
    const int64_t value = static_cast<int64_t>(parseLiteralDigits(valueText, base, literal, loc));

    int width;
    if (!sizeText.empty()) {
        width = parseLiteralSize(sizeText, loc);
    } else {
        // Unsized literal: compute the minimum bits needed to represent the value.
        bool is_signed_for_width = baseText.find('s') != std::string::npos ||
                                   baseText.find('S') != std::string::npos;
        if (is_signed_for_width) {
            if (value == 0 || value == -1) {
                width = 1;
            } else if (value > 0) {
                // Positive signed: need sign bit → floor(log2(value)) + 2
                width = (64 - __builtin_clzll(static_cast<uint64_t>(value))) + 1;
            } else {
                // Negative (< -1): floor(log2(|value| - 1)) + 2
                uint64_t abs_minus_1 = static_cast<uint64_t>(-(value + 1));
                width = (64 - __builtin_clzll(abs_minus_1)) + 1;
            }
        } else {
            if (value == 0) {
                width = 1;
            } else {
                // Unsigned: floor(log2(value)) + 1
                width = 64 - __builtin_clzll(static_cast<uint64_t>(value));
            }
        }
    }
    bool is_signed = baseText.find('s') != std::string::npos ||
                     baseText.find('S') != std::string::npos;
    return {value, width, is_signed};
}

CasezItemPattern parseCasezItemPattern(
    const std::string& valueText, int base,
    const std::optional<int>& explicitWidth,
    const std::optional<SourceLoc>& loc)
{
    int64_t value = 0;
    int64_t wildcard_mask = 0;

    if (base == 2) {
        int bit = 0;
        for (int i = static_cast<int>(valueText.size()) - 1; i >= 0; --i) {
            char c = valueText[i];
            if (bit >= 64)
                throwUnsupported("casez binary pattern exceeds 63 bits", loc);
            if (c == '1') {
                value |= (1LL << bit);
            } else if (c == '0') {
                // nothing
            } else if (c == '?' || c == 'z' || c == 'Z') {
                wildcard_mask |= (1LL << bit);
            } else if (c == 'x' || c == 'X') {
                throwConstantError(
                    "'x' bits are not supported in casez items; use '?' for don't-care", loc);
            } else {
                throwConstantError(
                    std::format("Invalid character '{}' in casez binary literal", c), loc);
            }
            ++bit;
        }
    } else if (base == 16) {
        int bit = 0;
        for (int i = static_cast<int>(valueText.size()) - 1; i >= 0; --i) {
            char c = valueText[i];
            if (bit >= 64)
                throwUnsupported("casez hex pattern exceeds 63 bits", loc);
            if (c == '?' || c == 'z' || c == 'Z') {
                wildcard_mask |= (0xFLL << bit);
            } else if (c == 'x' || c == 'X') {
                throwConstantError(
                    "'x' bits are not supported in casez items; use '?' for don't-care", loc);
            } else {
                int digit = 0;
                if (c >= '0' && c <= '9') digit = c - '0';
                else if (c >= 'a' && c <= 'f') digit = c - 'a' + 10;
                else if (c >= 'A' && c <= 'F') digit = c - 'A' + 10;
                else throwConstantError(
                    std::format("Invalid character '{}' in casez hex literal", c), loc);
                value |= (static_cast<int64_t>(digit) << bit);
            }
            bit += 4;
        }
    } else {
        throwConstantError(
            "casez wildcard patterns are only supported in binary or hex literals", loc);
    }

    int width = explicitWidth.value_or(0);
    if (width > 0 && width < 64) {
        int64_t mask = (1LL << width) - 1;
        value &= mask;
        wildcard_mask &= mask;
    }
    return {value, wildcard_mask, width};
}

int constantExprWidth(const ExpressionSyntax* expr,
                             const slang::SourceManager* sm,
                             const ParameterContext* paramCtx,
                             const ConstScope& scope,
                             const PackageRegistry* pkgRegistry) {
    if (!expr) throwConstantError("Cannot determine width of null constant expression");
    auto loc = sm ? std::optional<SourceLoc>(resolveSourceLoc(*expr, *sm)) : std::nullopt;
    switch (expr->kind) {
        case SyntaxKind::IntegerLiteralExpression:
            return 32;
        case SyntaxKind::IntegerVectorExpression: {
            const auto& literal = expr->as<IntegerVectorExpressionSyntax>();
            if (!literal.size.rawText().empty()) {
                return parseLiteralSize(literal.size.rawText(), loc);
            }
            return parseIntegerVectorExpression(literal, sm).width;
        }
        case SyntaxKind::StringLiteralExpression: {
            const auto& literal = expr->as<LiteralExpressionSyntax>();
            const auto bytes = decodeFrontendStringLiteral(literal.literal.rawText());
            if (bytes.empty()) return 0;
            if (bytes.size() > static_cast<size_t>(std::numeric_limits<int>::max() / 8)) {
                throwUnsupported("String literal width exceeds supported range", loc);
            }
            return static_cast<int>(bytes.size() * 8);
        }
        case SyntaxKind::ParenthesizedExpression:
            return constantExprWidth(expr->as<ParenthesizedExpressionSyntax>().expression,
                                     sm, paramCtx, scope, pkgRegistry);
        case SyntaxKind::ConcatenationExpression: {
            return concatenationItemListWidth(
                expr->as<ConcatenationExpressionSyntax>().expressions,
                sm, paramCtx, scope, pkgRegistry, expr,
                "Concatenation has no positive-size operands (all operands are zero replications)");
        }
        case SyntaxKind::MultipleConcatenationExpression: {
            if (!paramCtx) {
                throwUnsupported("Cannot evaluate constant multiple concatenation width without parameter context",
                                    loc);
            }
            const auto& multiConcat = expr->as<MultipleConcatenationExpressionSyntax>();
            const int64_t repeatCount = multipleConcatenationRepeatCount(
                multiConcat, *paramCtx, pkgRegistry, scope, sm);
            requirePositiveStandaloneRepeat(repeatCount, multiConcat, sm);
            const int itemWidth = concatenationItemListWidth(
                multiConcat.concatenation->expressions,
                sm, paramCtx, scope, pkgRegistry, expr,
                "Replicated concatenation has no positive-size operands");
            if (repeatCount > std::numeric_limits<int>::max() / itemWidth) {
                throwUnsupported("Constant multiple concatenation width exceeds supported range", loc);
            }
            return static_cast<int>(repeatCount) * itemWidth;
        }
        case SyntaxKind::IdentifierName: {
            std::string name(expr->as<IdentifierNameSyntax>().identifier.valueText());
            const ConstName resolved =
                resolveConstName(scope, paramCtx, pkgRegistry, name, loc, false);
            if (resolved.type) return bitstreamWidth(*resolved.type);
            if (resolved.value()) return bitstreamWidth(resolved.value()->type());
            throwUnsupported(
                "Cannot determine width of constant expression: " + name, loc);
        }
        case SyntaxKind::IdentifierSelectName: {
            // Width of a bit- or range-select on a constant identifier.
            const auto& sel = expr->as<IdentifierSelectNameSyntax>();
            if (sel.selectors.size() != 1 || !sel.selectors[0]->selector) break;
            const auto* selector = sel.selectors[0]->selector;
            if (selector->kind == SyntaxKind::BitSelect) {
                if (paramCtx) {
                    const ConstName resolved = resolveConstName(
                        scope, paramCtx, pkgRegistry, std::string(sel.identifier.valueText()),
                        loc, false);
                    if (resolved.value() && resolved.value()->type().isStruct() &&
                        !resolved.value()->type().packed_dims.empty() &&
                        resolved.value()->type().unpacked_dims.empty()) {
                        // Element select on a packed array of structs.
                        return resolved.value()->type().elementType().width;
                    }
                }
                return 1;
            }
            if (selector->kind == SyntaxKind::SimpleRangeSelect && paramCtx) {
                const auto& range = selector->as<RangeSelectSyntax>();
                const int64_t left =
                    evaluateConstantExpr(range.left, *paramCtx, pkgRegistry, scope, sm);
                const int64_t right =
                    evaluateConstantExpr(range.right, *paramCtx, pkgRegistry, scope, sm);
                return static_cast<int>(std::abs(left - right)) + 1;
            }
            break;
        }
        case SyntaxKind::ScopedName: {
            if (!pkgRegistry) break;
            const auto& scoped = expr->as<ScopedNameSyntax>();
            if (scoped.separator.rawText() != "::") break;
            std::string pkgName(scoped.left->as<IdentifierNameSyntax>().identifier.valueText());
            std::string itemName(scoped.right->as<IdentifierNameSyntax>().identifier.valueText());
            auto pkgIt = pkgRegistry->find(pkgName);
            if (pkgIt == pkgRegistry->end()) break;
            auto typeIt = pkgIt->second.namedTypes.find(itemName);
            if (typeIt != pkgIt->second.namedTypes.end()) return bitstreamWidth(typeIt->second);
            auto constIt = pkgIt->second.constants.find(itemName);
            if (constIt != pkgIt->second.constants.end()) return bitstreamWidth(constIt->second.type());
            break;
        }
        case SyntaxKind::CastExpression: {
            if (!paramCtx) {
                throwUnsupported("Cannot determine width of constant cast without parameter context", loc);
            }
            const auto& castExpr = expr->as<CastExpressionSyntax>();
            const auto target = resolveCastTarget(
                *castExpr.left, *paramCtx, pkgRegistry, scope, sm);
            return target.kind == CastTargetResolution::Kind::NamedType
                ? bitstreamWidth(target.type)
                : target.width;
        }
        default:
            break;
    }
    throwUnsupported(
        "Cannot determine width of constant expression: " +
        std::string(toString(expr->kind)), loc);
}

int64_t bitstreamWidth(const Type& type) {
    int64_t width = 0;
    if (type.isStruct()) {
        for (const auto& field : type.structInfo().fields) {
            width += bitstreamWidth(*field.type);
        }
        for (const auto& dim : type.packed_dims) {
            width *= static_cast<int64_t>(dim.size());
        }
    } else {
        width = type.width;
    }
    if (width <= 0) {
        throwUnsupported("Cannot determine bit-stream width for type");
    }
    for (const auto& dim : type.unpacked_dims) {
        width *= static_cast<int64_t>(dim.size());
    }
    return width;
}

const ExpressionSyntax* singleOrderedSystemFunctionArg(
    const InvocationExpressionSyntax& invocation,
    std::string_view functionName) {
    if (!invocation.arguments || invocation.arguments->parameters.size() != 1 ||
        invocation.arguments->parameters[0]->kind != SyntaxKind::OrderedArgument) {
        throwConstantError(std::string(functionName) + " requires exactly one ordered argument");
    }
    return extractPortExpr(
        *invocation.arguments->parameters[0]->as<OrderedArgumentSyntax>().expr);
}

std::optional<int64_t> staticBitsWidth(
    const ExpressionSyntax* expr,
    const ParameterContext& ctx,
    const PackageRegistry* pkgRegistry,
    const ConstScope& scope,
    const slang::SourceManager* sm) {
    if (!expr) throwConstantError("$bits argument cannot be null");
    if (expr->kind == SyntaxKind::IdentifierName) {
        std::string name(expr->as<IdentifierNameSyntax>().identifier.valueText());
        const ConstName resolved =
            resolveConstName(scope, &ctx, pkgRegistry, name, constantExprLoc(expr, sm), false);
        if (resolved.type) return bitstreamWidth(*resolved.type);
        if (resolved.value()) return bitstreamWidth(resolved.value()->type());
        return std::nullopt;
    }
    if (expr->kind == SyntaxKind::ScopedName) {
        const auto& scoped = expr->as<ScopedNameSyntax>();
        if (scoped.separator.rawText() != "::") return std::nullopt;
        if (!pkgRegistry) return std::nullopt;
        std::string pkgName(scoped.left->as<IdentifierNameSyntax>().identifier.valueText());
        std::string itemName(scoped.right->as<IdentifierNameSyntax>().identifier.valueText());
        auto pkgIt = pkgRegistry->find(pkgName);
        if (pkgIt == pkgRegistry->end()) return std::nullopt;
        auto typeIt = pkgIt->second.namedTypes.find(itemName);
        if (typeIt != pkgIt->second.namedTypes.end()) return bitstreamWidth(typeIt->second);
        auto constantIt = pkgIt->second.constants.find(itemName);
        if (constantIt != pkgIt->second.constants.end()) return bitstreamWidth(constantIt->second.type());
        auto enumIt = pkgIt->second.enumMembers.find(itemName);
        if (enumIt != pkgIt->second.enumMembers.end()) return bitstreamWidth(enumIt->second.second);
    }
    return std::nullopt;
}

CastTargetResolution resolveCastTarget(const SyntaxNode& castTargetSyntax,
                                       const ParameterContext& ctx,
                                       const PackageRegistry* pkgRegistry,
                                       const ConstScope& scope,
                                       const slang::SourceManager* sm) {
    auto loc = sm ? std::optional<SourceLoc>(resolveSourceLoc(castTargetSyntax, *sm)) : std::nullopt;

    const auto resolveWidth = [&](const ExpressionSyntax& widthExpr,
                                  const std::string& debugName) -> CastTargetResolution {
        int64_t widthValue = evaluateConstantExpr(&widthExpr, ctx, pkgRegistry, scope, sm);
        if (widthValue <= 0) {
            throwConstantError(
                std::format("Width cast '{}' must have positive width, got {}", debugName, widthValue),
                loc);
        }
        if (widthValue > std::numeric_limits<int>::max()) {
            throwUnsupported(
                std::format("Width cast '{}' exceeds supported width {}", debugName, widthValue),
                loc);
        }
        return CastTargetResolution{
            .kind = CastTargetResolution::Kind::Width,
            .type = Type::makeInteger(static_cast<int>(widthValue), false),
            .width = static_cast<int>(widthValue),
        };
    };

    const auto tryResolvePackageNamedType = [&](const ScopedNameSyntax& scoped)
        -> std::optional<CastTargetResolution> {
        if (!pkgRegistry || scoped.separator.rawText() != "::") return std::nullopt;
        std::string pkgName(scoped.left->as<IdentifierNameSyntax>().identifier.valueText());
        std::string typeName(scoped.right->as<IdentifierNameSyntax>().identifier.valueText());
        auto pkgIt = pkgRegistry->find(pkgName);
        if (pkgIt == pkgRegistry->end()) {
            throwConstantError("Unknown package in cast: " + pkgName, loc);
        }
        auto it = pkgIt->second.namedTypes.find(typeName);
        if (it == pkgIt->second.namedTypes.end()) return std::nullopt;
        return CastTargetResolution{
            .kind = CastTargetResolution::Kind::NamedType,
            .type = it->second,
            .width = it->second.width,
        };
    };

    switch (castTargetSyntax.kind) {
        case SyntaxKind::NamedType: {
            const auto& namedType = castTargetSyntax.as<NamedTypeSyntax>();
            if (namedType.name->kind == SyntaxKind::ScopedName) {
                const auto& scoped = namedType.name->as<ScopedNameSyntax>();
                if (auto resolved = tryResolvePackageNamedType(scoped)) {
                    return *resolved;
                }
                throwConstantError(
                    "Unknown type in cast: " +
                        std::string(scoped.left->as<IdentifierNameSyntax>().identifier.valueText()) +
                        "::" +
                        std::string(scoped.right->as<IdentifierNameSyntax>().identifier.valueText()),
                    loc);
            }

            std::string name(namedType.name->as<IdentifierNameSyntax>().identifier.valueText());
            if (const ConstName resolved =
                    resolveConstName(scope, &ctx, pkgRegistry, name, loc, false);
                resolved.type) {
                return CastTargetResolution{
                    .kind = CastTargetResolution::Kind::NamedType,
                    .type = *resolved.type,
                    .width = resolved.type->width,
                };
            }
            return resolveWidth(namedType.name->as<IdentifierNameSyntax>(), name);
        }

        case SyntaxKind::IdentifierName: {
            const auto& ident = castTargetSyntax.as<IdentifierNameSyntax>();
            std::string name(ident.identifier.valueText());
            if (const ConstName resolved =
                    resolveConstName(scope, &ctx, pkgRegistry, name, loc, false);
                resolved.type) {
                return CastTargetResolution{
                    .kind = CastTargetResolution::Kind::NamedType,
                    .type = *resolved.type,
                    .width = resolved.type->width,
                };
            }
            return resolveWidth(ident, name);
        }

        case SyntaxKind::ScopedName: {
            const auto& scoped = castTargetSyntax.as<ScopedNameSyntax>();
            if (auto resolved = tryResolvePackageNamedType(scoped)) {
                return *resolved;
            }
            throwConstantError(
                "Unknown type in cast: " +
                    std::string(scoped.left->as<IdentifierNameSyntax>().identifier.valueText()) +
                    "::" +
                    std::string(scoped.right->as<IdentifierNameSyntax>().identifier.valueText()),
                loc);
        }

        case SyntaxKind::MemberAccessExpression: {
            const auto& member = castTargetSyntax.as<MemberAccessExpressionSyntax>();
            if (member.left->kind != SyntaxKind::IdentifierName) {
                throwUnsupported("Unsupported width-cast target expression", loc);
            }
            const std::string qualified =
                std::string(member.left->as<IdentifierNameSyntax>().identifier.valueText()) +
                "." + std::string(member.name.valueText());
            return resolveWidth(member, qualified);
        }

        case SyntaxKind::IntegerLiteralExpression: {
            const auto& literal = castTargetSyntax.as<LiteralExpressionSyntax>();
            int64_t widthValue = parseDecimalLiteral(literal.literal.rawText(), loc);
            if (widthValue <= 0) {
                throwConstantError(
                    std::format("Width cast '{}' must have positive width, got {}", literal.literal.rawText(), widthValue),
                    loc);
            }
            if (widthValue > std::numeric_limits<int>::max()) {
                throwUnsupported(
                    std::format("Width cast '{}' exceeds supported width {}", literal.literal.rawText(), widthValue),
                    loc);
            }
            return CastTargetResolution{
                .kind = CastTargetResolution::Kind::Width,
                .type = Type::makeInteger(static_cast<int>(widthValue), false),
                .width = static_cast<int>(widthValue),
            };
        }

        default:
            throwUnsupported("Only named-type and width casts are supported", loc);
    }
}

// The int64 evaluator cannot represent wider values. Report that as
// NotConstant (not a hard error) so probe sites take the dynamic path; callers
// that require a constant let it propagate as an error. Real wide evaluation
// is a later plan step.
int64_t int64OrNotConstant(const ConstantValue& value, const std::string& what,
                           const slang::SourceManager* sm, const ExpressionSyntax* expr) {
    if (auto v = value.asInt64()) return *v;
    throwUnsupported(what + " exceeds 64 bits; the constant evaluator is limited to int64_t here",
                      constantExprLoc(expr, sm));
}

// Evaluate a constant expression given a parameter context
// Throws if a referenced parameter is not in the context
int64_t evaluateConstantExpr(const ExpressionSyntax* expr, const ParameterContext& ctx,
                              const PackageRegistry* pkgRegistry,
                              const ConstScope& scope,
                              const slang::SourceManager* sm,
                              std::source_location caller) {
    if (!expr) {
        throwConstantError(
            std::string("Cannot evaluate null expression (called from ") +
            caller.file_name() + ":" + std::to_string(caller.line()) + ")");
    }

    switch (expr->kind) {
        case SyntaxKind::IntegerLiteralExpression: {
            auto& literal = expr->as<LiteralExpressionSyntax>();
            // Parse the integer literal token
            auto text = literal.literal.rawText();
            // Handle simple decimal integers for now
            // TODO: handle other bases (hex, octal, binary) and sized literals
            return parseDecimalLiteral(text, constantExprLoc(expr, sm));
        }
        case SyntaxKind::StringLiteralExpression: {
            auto& literal = expr->as<LiteralExpressionSyntax>();
            const auto text = literal.literal.rawText();
            const auto bytes = decodeFrontendStringLiteral(text);
            if (bytes.empty()) return 0;
            if (bytes.size() > 8) {
                throwUnsupported(
                    "String literal constant does not fit in int64_t",
                    sm ? std::optional<SourceLoc>(resolveSourceLoc(*expr, *sm)) : std::nullopt);
            }
            Type stringType = Type::makeInteger(static_cast<int>(bytes.size() * 8), false);
            return lowerStringLiteralConstant(text, stringType).requireInt64(
                "String literal constant",
                sm ? std::optional<SourceLoc>(resolveSourceLoc(*expr, *sm)) : std::nullopt);
        }

        case SyntaxKind::IdentifierName: {
            auto& name = expr->as<IdentifierNameSyntax>();
            std::string paramName(name.identifier.valueText());
            const ConstName resolved = resolveConstName(
                scope, &ctx, pkgRegistry, paramName, constantExprLoc(expr, sm), true);
            if (resolved.type) {
                throwConstantError("Type name '" + paramName + "' cannot be used as an integer constant");
            }
            if (!resolved.value()) {
                throwUnsupported(
                    "Parameter '" + paramName + "' not found in context",
                    constantExprLoc(expr, sm));
            }
            return int64OrNotConstant(*resolved.value(), "Parameter '" + paramName + "'", sm, expr);
        }

        case SyntaxKind::IdentifierSelectName: {
            // Bit- or range-select on a constant identifier, e.g. gi[7:0] or
            // BYTE_INIT_LP[3:0].
            auto& sel = expr->as<IdentifierSelectNameSyntax>();
            std::string paramName(sel.identifier.valueText());
            const ConstName resolved = resolveConstName(
                scope, &ctx, pkgRegistry, paramName, constantExprLoc(expr, sm), true);
            if (!resolved.value()) {
                throwUnsupported(
                    "Parameter '" + paramName + "' not found in context",
                    sm ? std::optional<SourceLoc>(resolveSourceLoc(*expr, *sm)) : std::nullopt);
            }
            int64_t value = int64OrNotConstant(*resolved.value(), "Parameter '" + paramName + "'", sm, expr);
            Type selectedType = resolved.value()->type();
            for (const auto* elementSelect : sel.selectors) {
                if (!elementSelect->selector) {
                    throwConstantError(
                        "Empty selector in constant expression",
                        sm ? std::optional<SourceLoc>(resolveSourceLoc(*expr, *sm)) : std::nullopt);
                }
                if (elementSelect->selector->kind == SyntaxKind::BitSelect) {
                    const auto& bit = elementSelect->selector->as<BitSelectSyntax>();
                    const int64_t index =
                        evaluateConstantExpr(bit.expr, ctx, pkgRegistry, scope, sm);
                    if (selectedType.isStruct() && !selectedType.packed_dims.empty() &&
                        selectedType.unpacked_dims.empty()) {
                        // Element select on a packed array of structs.
                        const Dimension dim = selectedType.packed_dims.front();
                        const int64_t lo = std::min(dim.left, dim.right);
                        const int64_t hi = std::max(dim.left, dim.right);
                        const std::optional<SourceLoc> eloc =
                            sm ? std::optional<SourceLoc>(resolveSourceLoc(*expr, *sm))
                               : std::nullopt;
                        if (index < lo || index > hi) {
                            throwConstantError(
                                std::format("Constant element index {} out of bounds [{}:{}]",
                                            index, dim.left, dim.right),
                                eloc);
                        }
                        const Type elemType = selectedType.elementType();
                        if (selectedType.width > 64) {
                            throwUnsupported(
                                "Constant element select on a packed struct array wider than "
                                "64 bits is not supported", eloc);
                        }
                        const int64_t offset =
                            std::llabs(index - dim.right) * elemType.width;
                        const uint64_t emask = elemType.width >= 64
                            ? ~uint64_t{0}
                            : ((uint64_t{1} << elemType.width) - 1);
                        value = static_cast<int64_t>(
                            (static_cast<uint64_t>(value) >> offset) & emask);
                        selectedType = elemType;
                        continue;
                    }
                    if (index < 0 || index > 63) {
                        throwUnsupported(
                            "Constant bit-select index out of supported range",
                            sm ? std::optional<SourceLoc>(resolveSourceLoc(*expr, *sm)) : std::nullopt);
                    }
                    value = (static_cast<uint64_t>(value) >> index) & 1;
                    continue;
                }
                if (elementSelect->selector->kind == SyntaxKind::SimpleRangeSelect) {
                    const auto& range = elementSelect->selector->as<RangeSelectSyntax>();
                    const int64_t left =
                        evaluateConstantExpr(range.left, ctx, pkgRegistry, scope, sm);
                    const int64_t right =
                        evaluateConstantExpr(range.right, ctx, pkgRegistry, scope, sm);
                    const int64_t hi = std::max(left, right);
                    const int64_t lo = std::min(left, right);
                    const int64_t width = hi - lo + 1;
                    if (lo < 0 || hi > 63) {
                        throwUnsupported(
                            "Constant range-select out of supported range",
                            sm ? std::optional<SourceLoc>(resolveSourceLoc(*expr, *sm)) : std::nullopt);
                    }
                    const uint64_t mask = width >= 64
                        ? ~uint64_t{0}
                        : ((uint64_t{1} << width) - 1);
                    value = static_cast<int64_t>(
                        (static_cast<uint64_t>(value) >> lo) & mask);
                    continue;
                }
                throwUnsupported(
                    "Unsupported selector kind in constant expression: " +
                    std::string(toString(elementSelect->selector->kind)),
                    sm ? std::optional<SourceLoc>(resolveSourceLoc(*expr, *sm)) : std::nullopt);
            }
            return value;
        }

        case SyntaxKind::MemberAccessExpression: {
            // Qualified constant access, e.g. an interface port parameter
            // `_my_modport_if.W` stored in the context as "_my_modport_if.W".
            auto& member = expr->as<MemberAccessExpressionSyntax>();
            if (member.left->kind == SyntaxKind::IdentifierName) {
                std::string qualified =
                    std::string(member.left->as<IdentifierNameSyntax>().identifier.valueText()) +
                    "." + std::string(member.name.valueText());
                auto it = ctx.values.find(qualified);
                if (it != ctx.values.end()) {
                    return int64OrNotConstant(it->second, "Parameter '" + qualified + "'", sm, expr);
                }
                throwUnsupported("Parameter '" + qualified + "' not found in context");
            }
            throwUnsupported(
                "Unsupported member access in constant expression: " +
                std::string(toString(member.left->kind)));
        }

        case SyntaxKind::ParenthesizedExpression: {
            auto& paren = expr->as<ParenthesizedExpressionSyntax>();
            return evaluateConstantExpr(paren.expression, ctx, pkgRegistry, scope, sm);
        }

        case SyntaxKind::UnaryPlusExpression: {
            auto& unary = expr->as<PrefixUnaryExpressionSyntax>();
            return evaluateConstantExpr(unary.operand, ctx, pkgRegistry, scope, sm);
        }

        case SyntaxKind::UnaryMinusExpression: {
            auto& unary = expr->as<PrefixUnaryExpressionSyntax>();
            return -evaluateConstantExpr(unary.operand, ctx, pkgRegistry, scope, sm);
        }

        case SyntaxKind::UnaryLogicalNotExpression: {
            auto& unary = expr->as<PrefixUnaryExpressionSyntax>();
            return evaluateConstantExpr(unary.operand, ctx, pkgRegistry, scope, sm) == 0 ? 1 : 0;
        }

        case SyntaxKind::AddExpression: {
            auto& binary = expr->as<BinaryExpressionSyntax>();
            return evaluateConstantExpr(binary.left, ctx, pkgRegistry, scope, sm) +
                   evaluateConstantExpr(binary.right, ctx, pkgRegistry, scope, sm);
        }

        case SyntaxKind::SubtractExpression: {
            auto& binary = expr->as<BinaryExpressionSyntax>();
            return evaluateConstantExpr(binary.left, ctx, pkgRegistry, scope, sm) -
                   evaluateConstantExpr(binary.right, ctx, pkgRegistry, scope, sm);
        }

        case SyntaxKind::MultiplyExpression: {
            auto& binary = expr->as<BinaryExpressionSyntax>();
            return evaluateConstantExpr(binary.left, ctx, pkgRegistry, scope, sm) *
                   evaluateConstantExpr(binary.right, ctx, pkgRegistry, scope, sm);
        }

        case SyntaxKind::DivideExpression: {
            auto& binary = expr->as<BinaryExpressionSyntax>();
            auto divisor = evaluateConstantExpr(binary.right, ctx, pkgRegistry, scope, sm);
            if (divisor == 0) {
                throwConstantError("Division by zero in constant expression",
                                   constantExprLoc(expr, sm));
            }
            return evaluateConstantExpr(binary.left, ctx, pkgRegistry, scope, sm) / divisor;
        }

        case SyntaxKind::ModExpression: {
            auto& binary = expr->as<BinaryExpressionSyntax>();
            auto divisor = evaluateConstantExpr(binary.right, ctx, pkgRegistry, scope, sm);
            if (divisor == 0) {
                throwConstantError("Modulo by zero in constant expression",
                                   constantExprLoc(expr, sm));
            }
            return evaluateConstantExpr(binary.left, ctx, pkgRegistry, scope, sm) % divisor;
        }

        case SyntaxKind::IntegerVectorExpression: {
            auto& vecExpr = expr->as<IntegerVectorExpressionSyntax>();
            return parseIntegerVectorExpression(vecExpr, sm).value;
        }

        case SyntaxKind::ConcatenationExpression: {
            return static_cast<int64_t>(evaluateConcatenationToUint64(
                expr->as<ConcatenationExpressionSyntax>().expressions, expr,
                ctx, pkgRegistry, scope, sm));
        }

        case SyntaxKind::MultipleConcatenationExpression: {
            const auto& multiConcat = expr->as<MultipleConcatenationExpressionSyntax>();
            const int64_t repeatCount = multipleConcatenationRepeatCount(
                multiConcat, ctx, pkgRegistry, scope, sm);
            requirePositiveStandaloneRepeat(repeatCount, multiConcat, sm);
            uint64_t result = 0;
            int resultWidth = 0;
            bool sawPositiveItem = false;
            for (int64_t i = 0; i < repeatCount; ++i) {
                for (const auto* item : multiConcat.concatenation->expressions) {
                    if (isZeroReplicationItem(item, &ctx, pkgRegistry, scope, sm)) continue;
                    sawPositiveItem = true;
                    const int itemWidth = constantExprWidth(
                        item, sm, &ctx, scope, pkgRegistry);
                    if (itemWidth > 64 || resultWidth > 64 - itemWidth) {
                        throwUnsupported("Constant multiple concatenation does not fit in int64_t",
                                            constantExprLoc(expr, sm));
                    }
                    const uint64_t itemValue = static_cast<uint64_t>(
                        evaluateConstantExpr(item, ctx, pkgRegistry, scope, sm));
                    result = itemWidth == 64
                        ? itemValue
                        : (result << itemWidth) | maskToWidth(itemValue, itemWidth);
                    resultWidth += itemWidth;
                }
            }
            if (!sawPositiveItem) {
                throwConstantError("Replicated concatenation has no positive-size operands",
                                   constantExprLoc(expr, sm));
            }
            return static_cast<int64_t>(result);
        }

        case SyntaxKind::ScopedName: {
            const auto& scoped = expr->as<ScopedNameSyntax>();
            if (!isPackageScopedName(scoped)) {
                if (scoped.left->kind == SyntaxKind::IdentifierName &&
                    scoped.right->kind == SyntaxKind::IdentifierName) {
                    std::string baseName(scoped.left->as<IdentifierNameSyntax>().identifier.valueText());
                    std::string fieldName(scoped.right->as<IdentifierNameSyntax>().identifier.valueText());
                    const ConstName base = resolveConstName(
                        scope, &ctx, pkgRegistry, baseName, constantExprLoc(expr, sm), false);
                    if (base.value()) {
                        return int64OrNotConstant(base.value()->field(fieldName), baseName + "." + fieldName, sm, expr);
                    }
                    // Qualified constant, e.g. an interface port parameter
                    // stored in the context as "<port>.<param>".
                    auto qualifiedIt = ctx.values.find(baseName + "." + fieldName);
                    if (qualifiedIt != ctx.values.end()) {
                        return int64OrNotConstant(qualifiedIt->second, baseName + "." + fieldName, sm, expr);
                    }
                }
                throwUnsupported("Unsupported constant field selection");
            }
            if (!pkgRegistry) {
                throwUnsupported("Package-qualified constant requires package registry");
            }
            std::string pkgName  = std::string(scoped.left->as<IdentifierNameSyntax>().identifier.valueText());
            std::string itemName = std::string(scoped.right->as<IdentifierNameSyntax>().identifier.valueText());
            auto pkgIt = pkgRegistry->find(pkgName);
            if (pkgIt == pkgRegistry->end()) {
                throwConstantError("Unknown package: " + pkgName);
            }
            auto memberIt = pkgIt->second.enumMembers.find(itemName);
            if (memberIt != pkgIt->second.enumMembers.end()) return memberIt->second.first;
            auto constantIt = pkgIt->second.constants.find(itemName);
            if (constantIt != pkgIt->second.constants.end())
                return int64OrNotConstant(constantIt->second, "Package constant " + pkgName + "::" + itemName, sm, expr);
            throwConstantError("Unknown package member: " + pkgName + "::" + itemName);
        }

        case SyntaxKind::EqualityExpression: {
            auto& binary = expr->as<BinaryExpressionSyntax>();
            return evaluateConstantExpr(binary.left, ctx, pkgRegistry, scope, sm) == evaluateConstantExpr(binary.right, ctx, pkgRegistry, scope, sm) ? 1 : 0;
        }
        case SyntaxKind::InequalityExpression: {
            auto& binary = expr->as<BinaryExpressionSyntax>();
            return evaluateConstantExpr(binary.left, ctx, pkgRegistry, scope, sm) != evaluateConstantExpr(binary.right, ctx, pkgRegistry, scope, sm) ? 1 : 0;
        }
        case SyntaxKind::LessThanExpression: {
            auto& binary = expr->as<BinaryExpressionSyntax>();
            return evaluateConstantExpr(binary.left, ctx, pkgRegistry, scope, sm) < evaluateConstantExpr(binary.right, ctx, pkgRegistry, scope, sm) ? 1 : 0;
        }
        case SyntaxKind::LessThanEqualExpression: {
            auto& binary = expr->as<BinaryExpressionSyntax>();
            return evaluateConstantExpr(binary.left, ctx, pkgRegistry, scope, sm) <= evaluateConstantExpr(binary.right, ctx, pkgRegistry, scope, sm) ? 1 : 0;
        }
        case SyntaxKind::GreaterThanExpression: {
            auto& binary = expr->as<BinaryExpressionSyntax>();
            return evaluateConstantExpr(binary.left, ctx, pkgRegistry, scope, sm) > evaluateConstantExpr(binary.right, ctx, pkgRegistry, scope, sm) ? 1 : 0;
        }
        case SyntaxKind::GreaterThanEqualExpression: {
            auto& binary = expr->as<BinaryExpressionSyntax>();
            return evaluateConstantExpr(binary.left, ctx, pkgRegistry, scope, sm) >= evaluateConstantExpr(binary.right, ctx, pkgRegistry, scope, sm) ? 1 : 0;
        }
        case SyntaxKind::LogicalAndExpression: {
            auto& binary = expr->as<BinaryExpressionSyntax>();
            return (evaluateConstantExpr(binary.left, ctx, pkgRegistry, scope, sm) && evaluateConstantExpr(binary.right, ctx, pkgRegistry, scope, sm)) ? 1 : 0;
        }
        case SyntaxKind::LogicalOrExpression: {
            auto& binary = expr->as<BinaryExpressionSyntax>();
            return (evaluateConstantExpr(binary.left, ctx, pkgRegistry, scope, sm) || evaluateConstantExpr(binary.right, ctx, pkgRegistry, scope, sm)) ? 1 : 0;
        }
        case SyntaxKind::ConditionalExpression: {
            const auto& conditional = expr->as<ConditionalExpressionSyntax>();
            if (conditional.predicate->conditions.size() != 1) {
                throwUnsupported("Only single condition supported in constant ternary expression");
            }
            if (conditional.predicate->conditions[0]->matchesClause) {
                throwUnsupported("Matches clause not supported in constant ternary expression");
            }
            return evaluateConstantExpr(
                evaluateConstantExpr(conditional.predicate->conditions[0]->expr, ctx, pkgRegistry, scope, sm)
                    ? conditional.left
                    : conditional.right,
                ctx, pkgRegistry, scope, sm);
        }

        case SyntaxKind::PowerExpression: {
            auto& binary = expr->as<BinaryExpressionSyntax>();
            return intPowConst(evaluateConstantExpr(binary.left, ctx, pkgRegistry, scope, sm),
                               evaluateConstantExpr(binary.right, ctx, pkgRegistry, scope, sm));
        }

        case SyntaxKind::BinaryOrExpression: {
            auto& binary = expr->as<BinaryExpressionSyntax>();
            return evaluateConstantExpr(binary.left, ctx, pkgRegistry, scope, sm) |
                   evaluateConstantExpr(binary.right, ctx, pkgRegistry, scope, sm);
        }
        case SyntaxKind::BinaryAndExpression: {
            auto& binary = expr->as<BinaryExpressionSyntax>();
            return evaluateConstantExpr(binary.left, ctx, pkgRegistry, scope, sm) &
                   evaluateConstantExpr(binary.right, ctx, pkgRegistry, scope, sm);
        }
        case SyntaxKind::BinaryXorExpression: {
            auto& binary = expr->as<BinaryExpressionSyntax>();
            return evaluateConstantExpr(binary.left, ctx, pkgRegistry, scope, sm) ^
                   evaluateConstantExpr(binary.right, ctx, pkgRegistry, scope, sm);
        }
        case SyntaxKind::BinaryXnorExpression: {
            auto& binary = expr->as<BinaryExpressionSyntax>();
            return ~(evaluateConstantExpr(binary.left, ctx, pkgRegistry, scope, sm) ^
                     evaluateConstantExpr(binary.right, ctx, pkgRegistry, scope, sm));
        }
        case SyntaxKind::UnaryBitwiseNotExpression: {
            auto& unary = expr->as<PrefixUnaryExpressionSyntax>();
            return ~evaluateConstantExpr(unary.operand, ctx, pkgRegistry, scope, sm);
        }
        case SyntaxKind::UnbasedUnsizedLiteralExpression: {
            const auto& literal = expr->as<LiteralExpressionSyntax>();
            const auto text = literal.literal.rawText();
            const char ch = text.size() > 1 ? text[1] : '0';
            if (ch == '0') return 0;
            if (ch == '1') return -1;
            throwUnsupported(
                "Unsupported unbased unsized literal in integer constant evaluation: " +
                std::string(text),
                sm ? std::optional<SourceLoc>(resolveSourceLoc(*expr, *sm)) : std::nullopt);
        }
        case SyntaxKind::LogicalShiftLeftExpression:
        case SyntaxKind::ArithmeticShiftLeftExpression: {
            auto& binary = expr->as<BinaryExpressionSyntax>();
            int64_t shift = evaluateConstantExpr(binary.right, ctx, pkgRegistry, scope, sm);
            if (shift < 0 || shift >= 64) return 0;
            return evaluateConstantExpr(binary.left, ctx, pkgRegistry, scope, sm) << shift;
        }
        case SyntaxKind::LogicalShiftRightExpression: {
            auto& binary = expr->as<BinaryExpressionSyntax>();
            int64_t shift = evaluateConstantExpr(binary.right, ctx, pkgRegistry, scope, sm);
            if (shift < 0 || shift >= 64) return 0;
            return static_cast<int64_t>(
                static_cast<uint64_t>(evaluateConstantExpr(binary.left, ctx, pkgRegistry, scope, sm)) >> shift);
        }
        case SyntaxKind::ArithmeticShiftRightExpression: {
            auto& binary = expr->as<BinaryExpressionSyntax>();
            int64_t shift = evaluateConstantExpr(binary.right, ctx, pkgRegistry, scope, sm);
            if (shift < 0 || shift >= 64) return 0;
            return evaluateConstantExpr(binary.left, ctx, pkgRegistry, scope, sm) >> shift;
        }
        case SyntaxKind::CastExpression: {
            auto& castExpr = expr->as<CastExpressionSyntax>();
            int64_t val = evaluateConstantExpr(castExpr.right->expression, ctx, pkgRegistry, scope, sm);
            const auto target = resolveCastTarget(
                *castExpr.left, ctx, pkgRegistry, scope, sm);
            if (target.kind == CastTargetResolution::Kind::Width) {
                if (target.width > 64) {
                    throwUnsupported(
                        std::format("Constant width cast '{}' does not fit in int64_t", target.width),
                        constantExprLoc(expr, sm));
                }
                val = static_cast<int64_t>(maskToWidth(static_cast<uint64_t>(val), target.width));
            }
            return val;
        }
        case SyntaxKind::SignedCastExpression: {
            auto& castExpr = expr->as<SignedCastExpressionSyntax>();
            return evaluateConstantExpr(castExpr.inner->expression, ctx, pkgRegistry, scope, sm);
        }

        case SyntaxKind::InvocationExpression: {
            const auto& invocation = expr->as<InvocationExpressionSyntax>();
            if (invocation.left->kind != SyntaxKind::SystemName) {
                throwUnsupported("Only $clog2 is supported in constant system-function calls");
            }
            const std::string systemName(invocation.left->as<SystemNameSyntax>().systemIdentifier.valueText());
            if (systemName == "$bits") {
                const auto* argument = singleOrderedSystemFunctionArg(invocation, "$bits");
                if (auto width = staticBitsWidth(argument, ctx, pkgRegistry, scope, sm)) {
                    return *width;
                }
                throwUnsupported("$bits argument is not a known type or constant expression",
                                    sm ? std::optional<SourceLoc>(resolveSourceLoc(invocation, *sm))
                                       : std::nullopt);
            }
            if (systemName != "$clog2") {
                throwUnsupported("Only $clog2 and $bits are supported in constant system-function calls");
            }
            const auto* argument = singleOrderedSystemFunctionArg(invocation, "$clog2");
            int64_t value = evaluateConstantExpr(argument, ctx, pkgRegistry, scope, sm);
            if (value < 0) {
                throwUnsupported("$clog2 argument must not be negative");
            }
            int64_t result = 0;
            for (int64_t remaining = value > 0 ? value - 1 : 0;
                 remaining > 0; remaining >>= 1) {
                ++result;
            }
            return result;
        }

        default:
            throwUnsupported(
                "Unsupported expression kind in constant evaluation: " +
                std::string(toString(expr->kind)),
                sm ? std::optional<SourceLoc>(resolveSourceLoc(*expr, *sm)) : std::nullopt);
    }
}

// Overload with source location: reports where the null/bad expression came from.
int64_t evaluateConstantExpr(const ExpressionSyntax* expr, const ParameterContext& ctx,
                              const slang::SourceManager& sm,
                              const slang::syntax::SyntaxNode& contextNode,
                              const PackageRegistry* pkgRegistry,
                              const ConstScope& scope) {
    if (!expr) {
        throwConstantError("Cannot evaluate null expression",
                            resolveSourceLoc(contextNode, sm));
    }
    try {
        return evaluateConstantExpr(expr, ctx, pkgRegistry, scope, &sm);
    } catch (const NotConstant& error) {
        if (error.loc) throw;
        throw NotConstant(error.what(), resolveSourceLoc(*expr, sm));
    } catch (const CompilerError& error) {
        if (error.loc) throw;
        throw CompilerError(error.what(), resolveSourceLoc(*expr, sm));
    }
}

ConstantValue lookupConstantValue(const std::string& name, const ParameterContext& ctx,
                                  const PackageRegistry& pkgRegistry, const ConstScope& scope,
                                  const slang::SourceManager& sm, const SyntaxNode& at) {
    const auto loc = std::optional<SourceLoc>(resolveSourceLoc(at, sm));
    const ConstName resolved = resolveConstName(scope, &ctx, &pkgRegistry, name, loc, true);
    if (resolved.type) throwConstantError("Type name '" + name + "' is not a value", loc);
    if (!resolved.value()) throwConstantError("Parameter '" + name + "' not found in context", loc);
    return *resolved.value();
}

ConstantValue evaluateConstantValue(const ExpressionSyntax* expr,
                                           const Type& expectedType,
                                           const ParameterContext& ctx,
                                           const PackageRegistry& pkgRegistry,
                                           const ConstScope& scope,
                                           const slang::SourceManager& sm) {
    if (!expr) throwConstantError("Cannot evaluate null constant expression");
    switch (expr->kind) {
        case SyntaxKind::IdentifierName: {
            std::string name(expr->as<IdentifierNameSyntax>().identifier.valueText());
            const ConstName resolved = resolveConstName(
                scope, &ctx, &pkgRegistry, name, resolveSourceLoc(*expr, sm), true);
            if (!resolved.value()) {
                throwConstantError(
                    "Parameter '" + name + "' not found in context",
                    resolveSourceLoc(*expr, sm));
            }
            return *resolved.value();
        }
        case SyntaxKind::ScopedName: {
            const auto& scoped = expr->as<ScopedNameSyntax>();
            if (!isPackageScopedName(scoped)) {
                if (scoped.left->kind == SyntaxKind::IdentifierName &&
                    scoped.right->kind == SyntaxKind::IdentifierName) {
                    std::string baseName(scoped.left->as<IdentifierNameSyntax>().identifier.valueText());
                    std::string fieldName(scoped.right->as<IdentifierNameSyntax>().identifier.valueText());
                    const ConstName base = resolveConstName(
                        scope, &ctx, &pkgRegistry, baseName, resolveSourceLoc(*expr, sm), false);
                    if (base.value()) {
                        return base.value()->field(fieldName);
                    }
                    // Qualified constant, e.g. an interface port parameter
                    // stored in the context as "<port>.<param>".
                    auto qualifiedIt = ctx.values.find(baseName + "." + fieldName);
                    if (qualifiedIt != ctx.values.end()) {
                        return qualifiedIt->second;
                    }
                }
                throwConstantError(
                    "Unsupported aggregate constant field selection",
                    resolveSourceLoc(*expr, sm));
            }
            std::string pkgName(scoped.left->as<IdentifierNameSyntax>().identifier.valueText());
            std::string itemName(scoped.right->as<IdentifierNameSyntax>().identifier.valueText());
            auto pkgIt = pkgRegistry.find(pkgName);
            if (pkgIt == pkgRegistry.end()) {
                throwConstantError("Unknown package: " + pkgName, resolveSourceLoc(*expr, sm));
            }
            auto constantIt = pkgIt->second.constants.find(itemName);
            if (constantIt != pkgIt->second.constants.end()) return constantIt->second;
            auto enumIt = pkgIt->second.enumMembers.find(itemName);
            if (enumIt != pkgIt->second.enumMembers.end()) {
                return ConstantValue::bits(enumIt->second.second, enumIt->second.first);
            }
            throwConstantError(
                "Unknown package member: " + pkgName + "::" + itemName,
                resolveSourceLoc(*expr, sm));
        }
        case SyntaxKind::UnbasedUnsizedLiteralExpression: {
            const auto& literal = expr->as<LiteralExpressionSyntax>();
            const auto text = literal.literal.rawText();
            return ConstantValue::fill(expectedType, text.size() > 1 && text[1] == '1');
        }
        case SyntaxKind::IntegerLiteralExpression: {
            const auto& literal = expr->as<LiteralExpressionSyntax>();
            return ConstantValue::integerLiteral(expectedType, literal.literal.rawText());
        }
        case SyntaxKind::StringLiteralExpression: {
            const auto& literal = expr->as<LiteralExpressionSyntax>();
            return lowerStringLiteralConstant(literal.literal.rawText(), expectedType);
        }
        case SyntaxKind::IntegerVectorExpression: {
            const auto& literal = expr->as<IntegerVectorExpressionSyntax>();
            return ConstantValue::vectorLiteral(expectedType, literal.size.rawText(),
                                                literal.base.rawText(), literal.value.rawText());
        }
        case SyntaxKind::ConcatenationExpression: {
            std::vector<ConstantValue> values;
            for (const auto* item : expr->as<ConcatenationExpressionSyntax>().expressions) {
                if (isZeroReplicationItem(item, &ctx, &pkgRegistry, scope, &sm)) continue;
                values.push_back(evaluateConstantValue(
                    item, Type::makeInteger(constantExprWidth(item, &sm, &ctx, scope, &pkgRegistry), false),
                    ctx, pkgRegistry, scope, sm));
            }
            if (values.empty()) {
                throwConstantError(
                    "Concatenation has no positive-size operands (all operands are zero replications)",
                    resolveSourceLoc(*expr, sm));
            }
            return ConstantValue::concatenate(expectedType, values);
        }
        case SyntaxKind::MultipleConcatenationExpression: {
            const auto& multiConcat = expr->as<MultipleConcatenationExpressionSyntax>();
            const int64_t repeatCount = multipleConcatenationRepeatCount(
                multiConcat, ctx, &pkgRegistry, scope, &sm);
            requirePositiveStandaloneRepeat(repeatCount, multiConcat, &sm);
            std::vector<ConstantValue> values;
            const size_t concatItemCount = multiConcat.concatenation->expressions.size();
            if (concatItemCount == 0) {
                throwConstantError("Empty constant multiple concatenation",
                                    resolveSourceLoc(*expr, sm));
            }
            const size_t repeatCountSize = static_cast<size_t>(repeatCount);
            if (repeatCountSize > std::numeric_limits<size_t>::max() / concatItemCount) {
                throwConstantError("Constant multiple concatenation element count exceeds supported range",
                                    resolveSourceLoc(*expr, sm));
            }
            values.reserve(repeatCountSize * concatItemCount);
            for (int64_t i = 0; i < repeatCount; ++i) {
                for (const auto* item : multiConcat.concatenation->expressions) {
                    if (isZeroReplicationItem(item, &ctx, &pkgRegistry, scope, &sm)) continue;
                    values.push_back(evaluateConstantValue(
                        item,
                        Type::makeInteger(
                            constantExprWidth(item, &sm, &ctx, scope, &pkgRegistry), false),
                        ctx, pkgRegistry, scope, sm));
                }
            }
            if (values.empty()) {
                throwConstantError("Replicated concatenation has no positive-size operands",
                                   resolveSourceLoc(*expr, sm));
            }
            return ConstantValue::concatenate(expectedType, values);
        }
        case SyntaxKind::AssignmentPatternExpression: {
            const auto& assignment = expr->as<AssignmentPatternExpressionSyntax>();
            if (expectedType.hasElementLeaves()) {
                // Unpacked array, or packed array of structs (elements are
                // struct constants, first item in the most significant slot).
                const Type elementType = expectedType.elementType();
                const auto dim = expectedType.outerDim();
                if (assignment.pattern->kind == SyntaxKind::StructuredAssignmentPattern) {
                    // '{default: <expr>}: replicate the default value across
                    // every element of this dimension.
                    const auto& pattern =
                        assignment.pattern->as<StructuredAssignmentPatternSyntax>();
                    if (pattern.items.size() != 1 ||
                        pattern.items[0]->key->kind != SyntaxKind::DefaultPatternKeyExpression) {
                        throwConstantError(
                            "Only a single default key is supported in array "
                            "assignment patterns for constants",
                            resolveSourceLoc(*expr, sm));
                    }
                    // '{default: <expr>} descends only into unpacked aggregates
                    // (unpacked arrays and unpacked structs), re-applying the
                    // pattern one dimension down. A packed element (integral,
                    // packed struct, packed array of structs) takes the default
                    // expression as its whole value, coerced to its width.
                    const bool descend = !elementType.unpacked_dims.empty() ||
                        (elementType.isStruct() && !elementType.isPackedStruct());
                    // An item that is itself a pattern is already the pattern
                    // for the next level; only a non-pattern default is
                    // re-applied one dimension down.
                    const bool itemIsPattern = pattern.items[0]->expr->kind ==
                                               SyntaxKind::AssignmentPatternExpression;
                    ConstantValue element = (descend && !itemIsPattern)
                        ? evaluateConstantValue(expr, elementType, ctx,
                                                pkgRegistry, scope, sm)
                        : evaluateConstantValue(pattern.items[0]->expr,
                                                elementType, ctx, pkgRegistry,
                                                scope, sm);
                    const size_t count =
                        static_cast<size_t>(std::abs(dim.right - dim.left)) + 1;
                    std::vector<ConstantValue> values(count, element);
                    return ConstantValue::array(expectedType, std::move(values));
                }
                if (assignment.pattern->kind != SyntaxKind::SimpleAssignmentPattern) {
                    throwConstantError(
                        "Only ordered array assignment patterns are supported for package constants",
                        resolveSourceLoc(*expr, sm));
                }
                const auto& pattern = assignment.pattern->as<SimpleAssignmentPatternSyntax>();
                std::vector<ConstantValue> values;
                values.reserve(pattern.items.size());
                for (const auto* item : pattern.items) {
                    values.push_back(evaluateConstantValue(
                        item, elementType, ctx, pkgRegistry, scope, sm));
                }
                return ConstantValue::array(expectedType, std::move(values));
            }
            if (!expectedType.isStruct() && !expectedType.packed_dims.empty()) {
                // Packed array, e.g. `logic [15:0][3:0] P = '{a, b, ...}`: one
                // item per element of the outermost packed dimension, first
                // item in the most significant slot. That is bit-for-bit the
                // concatenation {a, b, ...} at the element width.
                const auto dim = expectedType.packed_dims.front();
                const int count = dim.size();
                if (count <= 0 || expectedType.width % count != 0) {
                    throwConstantError(
                        "Packed array width is not a multiple of its outer dimension",
                        resolveSourceLoc(*expr, sm));
                }
                Type elementType = expectedType;
                elementType.width = expectedType.width / count;
                elementType.packed_dims.erase(elementType.packed_dims.begin());
                std::vector<ConstantValue> values;
                if (assignment.pattern->kind == SyntaxKind::StructuredAssignmentPattern) {
                    // '{default: <expr>}: replicate across the outer dimension.
                    // IEEE 1800 10.9.1 only descends into structs and unpacked
                    // arrays, so a nested packed element takes the value whole,
                    // at its full width: [2:0][1:0][3:0] '{default: 4'h5} makes
                    // every 8-bit element 8'h05, not 8'h55.
                    const auto& pattern =
                        assignment.pattern->as<StructuredAssignmentPatternSyntax>();
                    if (pattern.items.size() != 1 ||
                        pattern.items[0]->key->kind != SyntaxKind::DefaultPatternKeyExpression) {
                        throwConstantError(
                            "Only a single default key is supported in packed array "
                            "assignment patterns for constants",
                            resolveSourceLoc(*expr, sm));
                    }
                    ConstantValue element = evaluateConstantValue(
                        pattern.items[0]->expr, elementType, ctx,
                        pkgRegistry, scope, sm);
                    values.assign(static_cast<size_t>(count), element);
                } else if (assignment.pattern->kind == SyntaxKind::SimpleAssignmentPattern) {
                    const auto& pattern = assignment.pattern->as<SimpleAssignmentPatternSyntax>();
                    if (pattern.items.size() != static_cast<size_t>(count)) {
                        throwConstantError(
                            std::format("Packed array assignment pattern has {} items, "
                                        "expected {}", pattern.items.size(), count),
                            resolveSourceLoc(*expr, sm));
                    }
                    values.reserve(pattern.items.size());
                    for (const auto* item : pattern.items) {
                        values.push_back(evaluateConstantValue(
                            item, elementType, ctx, pkgRegistry, scope, sm));
                    }
                } else {
                    throwConstantError(
                        "Only ordered or default packed array assignment patterns are "
                        "supported for package constants",
                        resolveSourceLoc(*expr, sm));
                }
                return ConstantValue::concatenate(expectedType, values);
            }
            if (!expectedType.isStruct()) {
                throwConstantError(
                    "Assignment pattern requires an aggregate package constant type",
                    resolveSourceLoc(*expr, sm));
            }
            if (assignment.pattern->kind == SyntaxKind::SimpleAssignmentPattern) {
                const auto& pattern = assignment.pattern->as<SimpleAssignmentPatternSyntax>();
                const auto& fields = expectedType.structInfo().fields;
                if (pattern.items.size() != fields.size()) {
                    throwConstantError(
                        "Struct assignment pattern field count does not match its declared type",
                        resolveSourceLoc(*expr, sm));
                }
                std::vector<ConstantValue> values;
                values.reserve(fields.size());
                for (size_t i = 0; i < fields.size(); ++i) {
                    values.push_back(evaluateConstantValue(
                        pattern.items[i], *fields[i].type, ctx, pkgRegistry, scope, sm));
                }
                return ConstantValue::orderedStruct(expectedType, std::move(values));
            }
            if (assignment.pattern->kind == SyntaxKind::StructuredAssignmentPattern) {
                const auto& pattern = assignment.pattern->as<StructuredAssignmentPatternSyntax>();
                std::map<std::string, const ExpressionSyntax*> expressions;
                const ExpressionSyntax* defaultExpr = nullptr;
                for (const auto* item : pattern.items) {
                    if (item->key->kind == SyntaxKind::DefaultPatternKeyExpression ||
                        (item->key->kind == SyntaxKind::IdentifierName &&
                         item->key->as<IdentifierNameSyntax>().identifier.valueText() == "default")) {
                        if (defaultExpr) {
                            throwConstantError(
                                "Struct assignment pattern has multiple default keys",
                                resolveSourceLoc(*item, sm));
                        }
                        defaultExpr = item->expr;
                        continue;
                    }
                    if (item->key->kind != SyntaxKind::IdentifierName) {
                        throwConstantError(
                            "Only named fields are supported in struct assignment patterns",
                            resolveSourceLoc(*item->key, sm));
                    }
                    std::string name(item->key->as<IdentifierNameSyntax>().identifier.valueText());
                    if (!expressions.emplace(name, item->expr).second) {
                        throwConstantError(
                            "Duplicate field in struct assignment pattern: " + name,
                            resolveSourceLoc(*item->key, sm));
                    }
                }
                std::map<std::string, ConstantValue> values;
                for (const auto& field : expectedType.structInfo().fields) {
                    auto it = expressions.find(field.name);
                    const ExpressionSyntax* fieldExpr =
                        it != expressions.end() ? it->second : defaultExpr;
                    if (!fieldExpr) {
                        throwConstantError(
                            "Struct assignment pattern is missing field: " + field.name,
                            resolveSourceLoc(*expr, sm));
                    }
                    values.emplace(
                        field.name,
                        evaluateConstantValue(fieldExpr, *field.type, ctx, pkgRegistry, scope, sm));
                    if (it != expressions.end()) expressions.erase(it);
                }
                if (!expressions.empty()) {
                    throwConstantError(
                        "Unknown field in struct assignment pattern: " + expressions.begin()->first,
                        resolveSourceLoc(*expr, sm));
                }
                return ConstantValue::namedStruct(expectedType, std::move(values));
            }
            throwConstantError(
                "Replicated struct assignment patterns are not supported",
                resolveSourceLoc(*expr, sm));
        }
        case SyntaxKind::ParenthesizedExpression:
            return evaluateConstantValue(
                expr->as<ParenthesizedExpressionSyntax>().expression, expectedType, ctx, pkgRegistry, scope, sm);
        default:
            break;
    }
    if (expectedType.isAggregate()) {
        throwConstantError(
            "Unsupported aggregate package constant expression: " +
            std::string(toString(expr->kind)),
            resolveSourceLoc(*expr, sm));
    }
    return ConstantValue::bits(expectedType, evaluateConstantExpr(expr, ctx, &pkgRegistry, scope, &sm));
}


// Evaluate the next genvar value from a for-loop iteration expression.
// Supports: i = expr, i++, i--, ++i, --i
int64_t evaluateStepExpr(
        const ExpressionSyntax* iterExpr,
        const std::string& loopVar,
        const ParameterContext& ctx,
        const PackageRegistry* pkgRegistry,
        const ConstScope& scope,
        const slang::SourceManager* sm) {
    switch (iterExpr->kind) {
        case SyntaxKind::AssignmentExpression: {
            auto& assign = iterExpr->as<BinaryExpressionSyntax>();
            return evaluateConstantExpr(assign.right, ctx, pkgRegistry, scope, sm);
        }
        case SyntaxKind::PostincrementExpression:
        case SyntaxKind::UnaryPreincrementExpression: {
            auto it = ctx.values.find(loopVar);
            if (it == ctx.values.end())
                throwConstantError("Loop variable '" + loopVar + "' not found in context during increment");
            return it->second.requireInt64("Loop variable '" + loopVar + "'") + 1;
        }
        case SyntaxKind::PostdecrementExpression:
        case SyntaxKind::UnaryPredecrementExpression: {
            auto it = ctx.values.find(loopVar);
            if (it == ctx.values.end())
                throwConstantError("Loop variable '" + loopVar + "' not found in context during decrement");
            return it->second.requireInt64("Loop variable '" + loopVar + "'") - 1;
        }
        default:
            throwConstantError(
                "Unsupported loop step expression: " + std::string(toString(iterExpr->kind)));
    }
}

namespace {

void flattenConstantLeavesImpl(const ConstantValue& value,
                               const Type& type,
                               const std::optional<SourceLoc>& loc,
                               std::vector<int64_t>& out) {
    if (type.hasElementLeaves()) {
        const Type elem = type.elementType();
        const auto dim = type.outerDim();
        const size_t count =
            static_cast<size_t>(std::abs(dim.right - dim.left)) + 1;
        if (value.isBits() && type.isPackedStruct() && type.unpacked_dims.empty()) {
            // Packed array of packed structs held as flat bits: split it.
            flattenConstantLeavesImpl(
                ConstantValue::bitWords(type, value.asBits().words), type, loc, out);
            return;
        }
        if (!value.isAggregate() || value.asAggregate().elements.size() != count) {
            throwConstantError(std::format(
                "Constant element count does not match unpacked dimension "
                "(expected {}, got {})",
                count,
                value.isAggregate() ? value.asAggregate().elements.size() : 1),
                loc);
        }
        for (size_t i = 0; i < count; ++i) {
            flattenConstantLeavesImpl(value.element(i), elem, loc, out);
        }
        return;
    }
    if (type.isStruct()) {
        const auto& fields = type.structInfo().fields;
        if (value.isAggregate()) {
            const auto& elements = value.asAggregate().elements;
            if (elements.size() != fields.size()) {
                throwConstantError(
                    "Constant struct field count does not match its type", loc);
            }
            for (size_t i = 0; i < fields.size(); ++i) {
                flattenConstantLeavesImpl(elements[i], *fields[i].type, loc, out);
            }
            return;
        }
        // Packed struct value stored as flat bits: slice per field, first
        // field at the MSB (packed struct layout).
        const int64_t all = value.requireBitPatternInt64("packed struct constant", loc);
        int offset = type.width;
        for (const auto& field : fields) {
            const int fieldWidth = field.type->width;
            offset -= fieldWidth;
            if (offset < 0 || fieldWidth <= 0 || fieldWidth > 64) {
                throwConstantError(
                    "Unsupported packed struct constant layout", loc);
            }
            const uint64_t mask = fieldWidth >= 64
                ? ~uint64_t{0}
                : ((uint64_t{1} << fieldWidth) - 1);
            const int64_t fieldValue = static_cast<int64_t>(
                (static_cast<uint64_t>(all) >> offset) & mask);
            flattenConstantLeavesImpl(
                ConstantValue::bits(*field.type, fieldValue), *field.type, loc, out);
        }
        return;
    }
    out.push_back(value.requireBitPatternInt64("constant leaf value", loc));
}

} // namespace

std::vector<int64_t> flattenConstantToLeaves(const ConstantValue& value,
                                             const Type& type,
                                             const std::optional<SourceLoc>& loc) {
    std::vector<int64_t> out;
    flattenConstantLeavesImpl(value, type, loc, out);
    return out;
}

} // namespace mate
