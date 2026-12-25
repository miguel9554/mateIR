#include "frontends/systemverilog/elaboration/access_path.h"
#include "mateir/type_rules.h"
#include "frontends/systemverilog/elaboration/constant_eval.h"
#include "frontends/systemverilog/elaboration/constant_function.h"
#include "frontends/systemverilog/elaboration/expr_build.h"
#include "frontends/systemverilog/elaboration/expr_types.h"
#include "frontends/systemverilog/elaboration/select_path.h"
#include "frontends/systemverilog/elaboration/type_resolve.h"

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
        case '\n': return;
        case '\r':
            if (index < text.size() && text[index] == '\n') ++index;
            return;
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
    if (expectedType.usesAggregateStorage()) {
        throwConstantError("String literal constant requires an integral destination type");
    }
    if (expectedType.packedRanges().size() > 1) {
        throwConstantError(
            "String literal constants are not supported for multidimensional packed arrays");
    }
    if (expectedType.packedElementWidth() <= 0) {
        throwConstantError("Integral constant type must have a positive width");
    }
    return ConstantValue::bitWords(
        expectedType, lowerFrontendStringLiteralToWords(text, expectedType.packedElementWidth()));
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
        case SymKind::Typedef: {
            const Scope& declaring = scope.symbols->scope(out.sym->scope);
            if (declaring.kind == ScopeKind::Package && pkgRegistry) {
                const auto& types = pkgRegistry->at(declaring.package).namedTypes;
                auto type = types.find(name);
                if (type == types.end()) {
                    throwConstantError("Package type '" + declaring.package + "::" + name +
                                       "' is not yet defined", loc);
                }
                out.type = &type->second;
                return out;
            }
            out.type = out.sym->type ? &*out.sym->type : nullptr;
            return out;
        }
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
                    out.stored = &m->second;
                } else {
                    throwConstantError("Package constant '" + declaring.package + "::" + name +
                                       "' must be defined before the constant function call", loc);
                }
            } else if (ctx) {
                if (auto it = ctx->values.find(name); it != ctx->values.end()) out.stored = &it->second;
                if (scope.moduleConstantCall && declaring.kind == ScopeKind::Module &&
                    (!out.sym->typed || !out.stored ||
                     (out.sym->loc && ((!out.sym->loc->member_path.empty() &&
                                        scope.moduleConstantCall->member_path.empty()) ||
                                       SourceLoc::before(*scope.moduleConstantCall, *out.sym->loc))))) {
                    throwConstantError("Parameter '" + declaring.definition + "::" + name +
                                       "' must be defined before the constant function call (13.4.3)", loc);
                }
            }
            return out;
        }
        case SymKind::SubroutineLocal:
            if (scope.frame) {
                if (auto local = scope.frame->locals.find(out.sym->id);
                    local != scope.frame->locals.end()) {
                    out.stored = &local->second;
                    return out;
                }
                throwConstantError("Local '" + name + "' is used before its declaration", loc);
            }
            [[fallthrough]];
        case SymKind::Net:
        case SymKind::Var:
        case SymKind::Port:
        case SymKind::Flop:
        case SymKind::Function:
        case SymKind::Task:
            if (scope.moduleConstantCall) {
                throwConstantError("'" + name + "' is not a parameter, function or local (13.4.3)", loc);
            }
            if (requireConstant) throwUnsupported("'" + name + "' is not a constant", loc);
            out.sym = nullptr;
            return out;
    }
    throwConstantError("resolveConstName: unhandled symbol kind", loc);
}

int64_t multipleConcatenationRepeatCount(const MultipleConcatenationExpressionSyntax& multiConcat,
                                         const ParameterContext& ctx,
                                         const PackageRegistry* pkgRegistry,
                                         const ConstScope& scope,
                                         const slang::SourceManager* sm) {
    const auto countScope = scope.withoutInlineValues();
    const int64_t repeatCount = evaluateConstantExpr(
        multiConcat.expression, ctx, pkgRegistry,
        scope.frame ? countScope.withoutFunctionCalls() : countScope, sm);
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

// Digits of a literal token -> little-endian 64-bit words, any width (underscores allowed).
// Never a prefix parse. x/z/? digits are 4-state values, which constants do not model
// (unsupported); any other non-digit is malformed.
std::vector<uint64_t> parseLiteralWords(std::string_view text, int base, const std::string& literal,
                                        const std::optional<SourceLoc>& loc) {
    std::vector<uint64_t> words(1, 0);
    bool sawDigit = false;
    for (const char ch : text) {
        if (ch == '_' && sawDigit) continue;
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
        unsigned __int128 carry = static_cast<unsigned>(digit);
        for (auto& word : words) {
            const unsigned __int128 next = static_cast<unsigned __int128>(word) * base + carry;
            word = static_cast<uint64_t>(next);
            carry = next >> 64;
        }
        if (carry != 0) words.push_back(static_cast<uint64_t>(carry));
    }
    if (!sawDigit) throwConstantError("Literal '" + literal + "' has no digits", loc);
    return words;
}

int significantBits(const std::vector<uint64_t>& words) {
    for (size_t i = words.size(); i-- > 0;) {
        if (words[i] != 0) return static_cast<int>(i * 64 + 64 - __builtin_clzll(words[i]));
    }
    return 0;
}

}  // namespace

int parseLiteralSize(std::string_view text, const std::optional<SourceLoc>& loc) {
    const auto words = parseLiteralWords(text, 10, std::string(text), loc);
    if (significantBits(words) > 31) {
        throwUnsupported("Literal size '" + std::string(text) + "' exceeds supported width", loc);
    }
    if (words[0] == 0) {
        throwConstantError("Literal size '" + std::string(text) + "' must be non-zero", loc);
    }
    return static_cast<int>(words[0]);
}

int literalBaseRadix(std::string_view baseText, const std::optional<SourceLoc>& loc) {
    // baseText is "'" [s|S] (d|D|h|H|o|O|b|B)
    std::string_view rest = baseText;
    if (rest.empty() || rest[0] != '\'') {
        throwConstantError("Malformed literal base '" + std::string(baseText) + "'", loc);
    }
    rest.remove_prefix(1);
    if (!rest.empty() && (rest[0] == 's' || rest[0] == 'S')) rest.remove_prefix(1);
    if (rest.size() == 1) {
        switch (rest[0]) {
            case 'h': case 'H': return 16;
            case 'd': case 'D': return 10;
            case 'o': case 'O': return 8;
            case 'b': case 'B': return 2;
            default: break;
        }
    }
    throwConstantError("Malformed literal base '" + std::string(baseText) + "'", loc);
}

// The one integer-literal parser (IEEE 1800-2023 5.7.1). Returns the literal's own type:
//   unsized decimal (5)      signed,   32 bits (wider only if the value needs it)
//   sized (8'd5, 4'hF)       unsigned, the given width; 's makes it signed
//   unsized based ('hF)      unsigned, max(32, its digits' bits) for 'h/'o/'b ('h0_FFFF_FFFF is
//                            36 bits); 'd: 32 bits, wider only if the value needs it (and a sign
//                            bit if 's); 's makes it signed
// Values are never truncated except by an explicit size (8'd300 keeps 8 bits). x/z digits are
// rejected (unsupported). '0/'1/'x/'z fills are context-determined and not handled here.
ConstantValue parseIntegerLiteral(const ExpressionSyntax& expr, const slang::SourceManager* sm) {
    const auto loc = constantExprLoc(&expr, sm);
    constexpr int kDefaultWidth = 32;
    if (expr.kind == SyntaxKind::IntegerLiteralExpression) {
        const auto text = expr.as<LiteralExpressionSyntax>().literal.rawText();
        const auto words = parseLiteralWords(text, 10, std::string(text), loc);
        const int width = std::max(kDefaultWidth, significantBits(words) + 1);
        return ConstantValue::bitWords(Type::makeInteger(width, true), words);
    }
    if (expr.kind != SyntaxKind::IntegerVectorExpression) {
        throw CompilerError("parseIntegerLiteral called on a non-integer-literal expression", loc);
    }
    const auto& vec = expr.as<IntegerVectorExpressionSyntax>();
    const std::string sizeText(vec.size.rawText());
    const std::string baseText(vec.base.rawText());
    const std::string valueText(vec.value.rawText());
    const int base = literalBaseRadix(baseText, loc);
    const bool isSigned = baseText.find_first_of("sS") != std::string::npos;
    const auto words = parseLiteralWords(valueText, base, sizeText + baseText + valueText, loc);
    int width = 0;
    if (!sizeText.empty()) {
        width = parseLiteralSize(sizeText, loc);
    } else if (base == 10) {
        // An unsized signed decimal wider than 32 bits keeps a sign bit above its value.
        width = std::max(kDefaultWidth, significantBits(words) + (isSigned ? 1 : 0));
    } else {
        // Unsized hex / octal / binary: as wide as its digits (T3a.4 decision 2).
        const int bitsPerDigit = base == 16 ? 4 : base == 8 ? 3 : 1;
        const auto digits = static_cast<int64_t>(
            std::count_if(valueText.begin(), valueText.end(), [](char ch) { return ch != '_'; }));
        if (digits > std::numeric_limits<int>::max() / bitsPerDigit) {
            throwUnsupported("Literal '" + baseText + valueText + "' exceeds supported width", loc);
        }
        width = std::max<int>(kDefaultWidth, static_cast<int>(digits) * bitsPerDigit);
    }
    return ConstantValue::bitWords(Type::makeVector(width, isSigned), words);
}

// An integer literal as an int64: its zero-extended bit pattern, whatever its sign (used for
// cast widths, where the sign does not matter). Wider values are a located error.
int64_t integerLiteralInt64(const ExpressionSyntax& expr, const slang::SourceManager* sm) {
    const ConstantValue value = parseIntegerLiteral(expr, sm);
    return value.requireBitPatternInt64("Integer literal", constantExprLoc(&expr, sm));
}

CasezItemPattern parseCasezItemPattern(
    const std::string& valueText, int base,
    const std::optional<int>& explicitWidth,
    const std::optional<SourceLoc>& loc)
{
    if (base != 2 && base != 16) {
        throwConstantError(
            "casez wildcard patterns are only supported in binary or hex literals", loc);
    }
    const int bitsPerDigit = base == 2 ? 1 : 4;
    // The digits' bits, LSB first: value bits and `?`/`z` bits.
    std::vector<bool> valueBits;
    std::vector<bool> wildBits;
    for (int i = static_cast<int>(valueText.size()) - 1; i >= 0; --i) {
        const char c = valueText[i];
        if (c == '?' || c == 'z' || c == 'Z') {
            for (int b = 0; b < bitsPerDigit; ++b) {
                valueBits.push_back(false);
                wildBits.push_back(true);
            }
            continue;
        }
        if (c == 'x' || c == 'X') {
            throwConstantError(
                "'x' bits are not supported in casez items; use '?' for don't-care", loc);
        }
        int digit = -1;
        if (c >= '0' && c <= '9') digit = c - '0';
        else if (c >= 'a' && c <= 'f') digit = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') digit = c - 'A' + 10;
        if (digit < 0 || digit >= base) {
            throwConstantError(std::format("Invalid character '{}' in casez {} literal", c,
                                           base == 2 ? "binary" : "hex"),
                               loc);
        }
        for (int b = 0; b < bitsPerDigit; ++b) {
            valueBits.push_back(((digit >> b) & 1) != 0);
            wildBits.push_back(false);
        }
    }
    const int digitBits = static_cast<int>(valueBits.size());

    // An unsized literal is max(32, its digits' bits) wide (T3a.4 decision 2).
    const int width = explicitWidth ? *explicitWidth : std::max(32, digitBits);
    BitVectorValue value = BitVectorValue::zero(width, false);
    BitVectorValue wildcard = BitVectorValue::zero(width, false);
    for (int bit = 0; bit < std::min(width, digitBits); ++bit) {
        if (valueBits[static_cast<size_t>(bit)]) value.setBit(bit, true);
        if (wildBits[static_cast<size_t>(bit)]) wildcard.setBit(bit, true);
    }
    // A leftmost `?`/`z` pads the bits above the digits with `?` up to the literal's width
    // (IEEE 1800-2023 5.7.1). An unsized literal's width is that of the expression it is in:
    // the caller pads from `fill_from` at the case's context width.
    int fill_from = 0;
    const char leftmost = valueText.empty() ? '0' : valueText.front();
    if (leftmost == '?' || leftmost == 'z' || leftmost == 'Z') {
        if (!explicitWidth) {
            fill_from = digitBits;
        } else {
            for (int bit = digitBits; bit < width; ++bit) wildcard.setBit(bit, true);
        }
    }
    return {std::move(value), std::move(wildcard), width, fill_from};
}

// One constant selector over a constant of type `type`: offsets and the result type come from
// packedStepFromConstant (select_path.cpp), the same rules the DFG paths use.
static ConstantPathStep constantSelectStep(const Type& type, const SelectorSyntax* selector,
                                     const ParameterContext& ctx,
                                     const PackageRegistry* pkgRegistry,
                                     const ConstScope& scope,
                                     const slang::SourceManager* sm,
                                     const ExpressionSyntax* at, bool typeOnly = false) {
    const std::optional<SourceLoc> loc = constantExprLoc(at, sm);
    if (!selector) throwConstantError("Empty selector in constant expression", loc);
    if (selector->kind == SyntaxKind::BitSelect) {
        const auto& bit = selector->as<BitSelectSyntax>();
        const int64_t index = typeOnly
            ? (!type.hasUnpackedDimensions() && !type.hasPackedDimensions() ? 0 : indexRange(type).right)
            : evaluateConstantExpr(bit.expr, ctx, pkgRegistry, scope, sm);
        if (type.usesElementLeaves()) {
            const auto dim = indexRange(type);
            if (index < std::min(dim.left, dim.right) || index > std::max(dim.left, dim.right)) {
                throwConstantError(std::format("{} index {} out of bounds [{}:{}]",
                                              !type.hasUnpackedDimensions() ? "Packed" : "Unpacked",
                                              index, dim.left, dim.right), loc);
            }
            // Aggregate elements are stored from the declared left bound to the right bound.
            return {type.arrayElementType(), static_cast<size_t>(std::abs(index - dim.left))};
        }
        const auto step = packedStepFromConstant(type, ConstSelectKind::Element, index, 0, loc);
        return {step.after, std::nullopt, static_cast<int>(step.lowOffset)};
    }
    ConstSelectKind kind;
    switch (selector->kind) {
        case SyntaxKind::SimpleRangeSelect: kind = ConstSelectKind::Range; break;
        case SyntaxKind::AscendingRangeSelect: kind = ConstSelectKind::IndexedUp; break;
        case SyntaxKind::DescendingRangeSelect: kind = ConstSelectKind::IndexedDown; break;
        default:
            throwUnsupported("Unsupported selector kind in constant expression: " +
                             std::string(toString(selector->kind)), loc);
    }
    const auto& range = selector->as<RangeSelectSyntax>();
    const auto constantScope = scope.withoutInlineValues();
    const auto widthScope = scope.frame ? constantScope.withoutFunctionCalls() : constantScope;
    const auto& baseScope = kind == ConstSelectKind::Range ? widthScope : scope;
    if (type.usesElementLeaves() && type.hasUnpackedDimensions()) {
        const int64_t a = evaluateConstantExpr(range.left, ctx, pkgRegistry,
            kind == ConstSelectKind::Range ? constantScope : scope, sm);
        const int64_t b = evaluateConstantExpr(range.right, ctx, pkgRegistry, constantScope, sm);
        const AccessStep access{
            kind == ConstSelectKind::Range ? AccessStep::Kind::Range
                : kind == ConstSelectKind::IndexedUp ? AccessStep::Kind::IndexedUp
                                                     : AccessStep::Kind::IndexedDown,
            loc, {}, range.left, range.right};
        const auto place = resolvePlace(type, {&access, 1},
            [&](const ExpressionSyntax* expr, bool) -> std::optional<int64_t> {
                return expr == range.left ? a : b;
            }, nullptr, /*writeTarget=*/true);
        // Elements are stored left to right; a Place counts from the low end.
        const size_t count = static_cast<size_t>(indexRange(place->type).size());
        const size_t stride = static_cast<size_t>(place->width) / count;
        const size_t first = static_cast<size_t>(indexRange(type).size()) - count -
                             static_cast<size_t>(place->lowBit) / stride;
        return {place->type, std::nullopt, 0, first, count};
    }
    const int64_t a = evaluateConstantExpr(range.left, ctx, pkgRegistry, baseScope, sm);
    const int64_t b = evaluateConstantExpr(range.right, ctx, pkgRegistry, widthScope, sm);
    const auto step = packedStepFromConstant(type, kind, a, b, loc);
    return {step.after, std::nullopt, static_cast<int>(step.lowOffset)};
}

static ConstantPathStep constantMemberStep(const Type& type, std::string_view member,
                                           const std::optional<SourceLoc>& loc) {
    if (!type.isStructType()) throwConstantError("Field selection requires a struct constant", loc);
    const auto fields = type.structInfo().fields;
    if (const auto index = findField(fields, member)) return {fields[*index].type, *index};
    throwConstantError("Unknown constant struct field: " + std::string(member), loc);
}

ConstantValue ConstantPathStep::read(const ConstantValue& base) const {
    if (element) return base.element(*element);
    if (count) {
        std::vector<ConstantValue> elements;
        for (size_t i = 0; i < count; ++i) elements.push_back(base.element(first + i));
        return ConstantValue::array(type, std::move(elements));
    }
    const auto bits = base.toBitVectorValue().slice(lowBit + type.packedElementWidth() - 1, lowBit);
    return ConstantValue::bitWords(type, {bits.words().begin(), bits.words().end()});
}

ConstantLvalue resolveConstantLvalue(const ExpressionSyntax& expr, const ParameterContext& params,
    const PackageRegistry& registry, const ConstScope& scope, const slang::SourceManager& sm) {
    const auto access = parseAccessPath(expr, sm);
    const auto& root = access.root;
    const auto& where = root.loc;
    if (root.name.empty() || !root.package.empty()) {
        throw CompilerError("Unsupported constant function assignment target", where);
    }
    const auto* symbol = scope.symbols->lookup(scope.scope, root.name, where);
    if (!symbol || !scope.frame->locals.contains(symbol->id)) {
        throw CompilerError("Constant function may only write a local variable or its result", where);
    }
    ConstantLvalue path{symbol->id, {}};
    for (const auto& step : access.steps) {
        const Type& type = path.steps.empty()
            ? scope.frame->locals.at(path.root).type() : path.steps.back().type;
        const auto at = resolveSourceLoc(*step.owner, sm);
        path.steps.push_back(step.kind == AccessStep::Kind::Member
            ? constantMemberStep(type, step.member, at)
            : constantSelectStep(type, step.selector, params, &registry, scope, &sm, step.owner));
    }
    return path;
}

// A name's width is its bit-stream width (as $bits; aggregates included). Any other expression's
// is its IEEE self-determined width (constantSelfType).
int constantExprWidth(const ExpressionSyntax* expr,
                      const slang::SourceManager* sm,
                      const ParameterContext* paramCtx,
                      const ConstScope& scope,
                      const PackageRegistry* pkgRegistry) {
    if (!expr) throwConstantError("Cannot determine width of null constant expression");
    if (!paramCtx) {
        throwUnsupported("Cannot determine width of a constant expression without parameter context",
                         constantExprLoc(expr, sm));
    }
    if (auto width = staticBitsWidth(expr, *paramCtx, pkgRegistry, scope, sm)) {
        return *width;
    }
    return constantSelfType(expr, *paramCtx, pkgRegistry, scope, sm).packedElementWidth();
}

int bitstreamWidth(const Type& type, const std::optional<SourceLoc>& loc) {
    const int bits = width(type, loc);
    if (bits <= 0) throwUnsupported("Cannot determine bit-stream width for type");
    return bits;
}

static std::string describeOperandType(const Type* type) {
    if (!type) return "an integral value";
    if (type->hasUnpackedDimensions()) return "an unpacked array";
    if (!type->hasStructBase()) return "an integral value";
    return std::string(type->hasPackedStructBase() ? "packed struct '" : "unpacked struct '") +
           type->structInfo().type_name + "'";
}

void requireComparableStructs(const Type* lhs, const Type* rhs,
                              const std::optional<SourceLoc>& loc) {
    if (!lhs || !rhs || !lhs->isUnpackedStruct() || !rhs->isUnpackedStruct()) {
        throwConstantError("cannot compare " + describeOperandType(lhs) + " with " +
                               describeOperandType(rhs) +
                               " (only two unpacked structs of the same type can be compared)",
                           loc);
    }
    if (!sameAggregateStructTypedefShape(*lhs, *rhs)) {
        throwConstantError("cannot compare unpacked structs of different types '" +
                               lhs->structInfo().type_name + "' and '" +
                               rhs->structInfo().type_name + "'",
                           loc);
    }
}

void requireBitstreamCastSize(const Type& from, int64_t fromBits, const Type& to, int64_t toBits,
                              const std::optional<SourceLoc>& loc) {
    if (fromBits == toBits) return;
    if (to.isUnpackedStruct() || to.hasUnpackedDimensions()) {
        throwConstantError("bit-stream cast to " + describeOperandType(&to) + " needs exactly " +
                               std::to_string(toBits) + " bits, the operand has " +
                               std::to_string(fromBits) + " (IEEE 1800-2023 6.24.3)",
                           loc);
    }
    throwConstantError("bit-stream cast of " + describeOperandType(&from) +
                           " needs a target of exactly " + std::to_string(fromBits) +
                           " bits, the target has " + std::to_string(toBits) +
                           " (IEEE 1800-2023 6.24.3)",
                       loc);
}

const ExpressionSyntax* singleOrderedSystemFunctionArg(
    const InvocationExpressionSyntax& invocation,
    std::string_view functionName, const std::optional<SourceLoc>& loc) {
    if (!invocation.arguments || invocation.arguments->parameters.size() != 1 ||
        invocation.arguments->parameters[0]->kind != SyntaxKind::OrderedArgument) {
        throwConstantError(std::string(functionName) + " requires exactly one ordered argument", loc);
    }
    return extractPortExpr(
        *invocation.arguments->parameters[0]->as<OrderedArgumentSyntax>().expr);
}

std::optional<Type> staticSystemOperandType(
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
        if (resolved.type) return *resolved.type;
        if (resolved.value()) return resolved.value()->type();
        return std::nullopt;
    }
    if (expr->kind == SyntaxKind::ScopedName) {
        const auto& scoped = expr->as<ScopedNameSyntax>();
        if (!isPackageScopedName(scoped) ||
            scoped.left->kind != SyntaxKind::IdentifierName ||
            scoped.right->kind != SyntaxKind::IdentifierName) return std::nullopt;
        if (!pkgRegistry) return std::nullopt;
        std::string pkgName(scoped.left->as<IdentifierNameSyntax>().identifier.valueText());
        std::string itemName(scoped.right->as<IdentifierNameSyntax>().identifier.valueText());
        auto pkgIt = pkgRegistry->find(pkgName);
        if (pkgIt == pkgRegistry->end()) return std::nullopt;
        auto typeIt = pkgIt->second.namedTypes.find(itemName);
        if (typeIt != pkgIt->second.namedTypes.end()) return typeIt->second;
        auto constantIt = pkgIt->second.constants.find(itemName);
        if (constantIt != pkgIt->second.constants.end()) return constantIt->second.type();
        auto enumIt = pkgIt->second.enumMembers.find(itemName);
        if (enumIt != pkgIt->second.enumMembers.end()) return enumIt->second.type();
    }
    return std::nullopt;
}

std::optional<int> staticBitsWidth(
    const ExpressionSyntax* expr,
    const ParameterContext& ctx,
    const PackageRegistry* pkgRegistry,
    const ConstScope& scope,
    const slang::SourceManager* sm) {
    if (auto type = staticSystemOperandType(expr, ctx, pkgRegistry, scope, sm)) {
        return bitstreamWidth(*type, constantExprLoc(expr, sm));
    }
    return std::nullopt;
}

static void requireConstantWidthNames(const SyntaxNode& node, const ConstScope& scope,
                                      const slang::SourceManager* sm) {
    const auto checkName = [&](std::string name) {
        const auto loc = constantExprLoc(&node, sm);
        const Symbol* symbol = scope.symbols->lookup(scope.scope, name, loc);
        if (symbol && (symbol->kind == SymKind::LoopVar ||
                       symbol->kind == SymKind::SubroutineLocal)) {
            throwConstantError("Variable '" + name + "' is not constant in a width cast", loc);
        }
    };

    switch (node.kind) {
        case SyntaxKind::IdentifierName:
            checkName(std::string(node.as<IdentifierNameSyntax>().identifier.valueText()));
            return;
        case SyntaxKind::IdentifierSelectName:
            checkName(std::string(node.as<IdentifierSelectNameSyntax>().identifier.valueText()));
            break;
        case SyntaxKind::ScopedName: {
            const auto& name = node.as<ScopedNameSyntax>();
            if (!isPackageScopedName(name)) requireConstantWidthNames(*name.left, scope, sm);
            // A field or package item is resolved relative to its qualifier.
            if (name.right->kind == SyntaxKind::IdentifierSelectName) {
                for (const auto* select : name.right->as<IdentifierSelectNameSyntax>().selectors) {
                    requireConstantWidthNames(*select, scope, sm);
                }
            }
            return;
        }
        case SyntaxKind::InvocationExpression: {
            const auto& call = node.as<InvocationExpressionSyntax>();
            if (call.left->kind == SyntaxKind::SystemName &&
                call.left->as<SystemNameSyntax>().systemIdentifier.valueText() == "$bits") {
                return;  // The argument is unevaluated.
            }
            if (call.arguments) requireConstantWidthNames(*call.arguments, scope, sm);
            return;
        }
        default:
            break;
    }

    for (uint32_t i = 0; i < node.getChildCount(); ++i) {
        if (const auto* child = node.childNode(i)) requireConstantWidthNames(*child, scope, sm);
    }
}

CastTargetResolution resolveCastTarget(const SyntaxNode& targetSyntax,
                                       const ParameterContext& ctx,
                                       const PackageRegistry* pkgRegistry,
                                       const ConstScope& callerScope,
                                       const slang::SourceManager* sm) {
    const auto scope = callerScope.withoutInlineValues();
    auto loc = sm ? std::optional<SourceLoc>(resolveSourceLoc(targetSyntax, *sm)) : std::nullopt;
    // Slang can wrap an ambiguous name in a NamedType, including dotted member names.
    const SyntaxNode& castTargetSyntax = targetSyntax.kind == SyntaxKind::NamedType
        ? static_cast<const SyntaxNode&>(*targetSyntax.as<NamedTypeSyntax>().name)
        : targetSyntax;

    const auto resolveWidth = [&](const ExpressionSyntax& widthExpr,
                                  const std::string& debugName) -> CastTargetResolution {
        int64_t widthValue = sm
            ? evaluateConstantExpr(&widthExpr, ctx, *sm, targetSyntax, pkgRegistry, scope)
            : evaluateConstantExpr(&widthExpr, ctx, pkgRegistry, scope, sm);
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
        if (scoped.left->kind != SyntaxKind::IdentifierName ||
            scoped.right->kind != SyntaxKind::IdentifierName) {
            throwUnsupported("Unsupported selector on package-qualified cast target", loc);
        }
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
            .width = it->second.packedElementWidth(),
        };
    };

    const auto resolveMemberWidth = [&](const ExpressionSyntax& expr) -> CastTargetResolution {
        const ExpressionSyntax* base = &expr;
        while (base->kind != SyntaxKind::IdentifierName) {
            if (base->kind == SyntaxKind::MemberAccessExpression) {
                base = base->as<MemberAccessExpressionSyntax>().left;
            } else if (base->kind == SyntaxKind::ScopedName) {
                const auto& member = base->as<ScopedNameSyntax>();
                if (member.separator.rawText() != "." ||
                    member.right->kind != SyntaxKind::IdentifierName) {
                    throwUnsupported("Unsupported width-cast target expression", loc);
                }
                base = member.left;
            } else {
                throwUnsupported("Unsupported width-cast target expression", loc);
            }
        }
        requireConstantWidthNames(expr, scope, sm);
        return resolveWidth(expr, expr.toString());
    };

    switch (castTargetSyntax.kind) {
        case SyntaxKind::IdentifierName: {
            const auto& ident = castTargetSyntax.as<IdentifierNameSyntax>();
            std::string name(ident.identifier.valueText());
            if (const ConstName resolved =
                    resolveConstName(scope, &ctx, pkgRegistry, name, loc, false);
                resolved.type) {
                return CastTargetResolution{
                    .kind = CastTargetResolution::Kind::NamedType,
                    .type = *resolved.type,
                    .width = resolved.type->packedElementWidth(),
                };
            }
            return resolveWidth(ident, name);
        }

        case SyntaxKind::ScopedName: {
            const auto& scoped = castTargetSyntax.as<ScopedNameSyntax>();
            if (scoped.separator.rawText() == ".") return resolveMemberWidth(scoped);
            if (auto resolved = tryResolvePackageNamedType(scoped)) {
                return *resolved;
            }
            if (scoped.left->kind != SyntaxKind::IdentifierName ||
                scoped.right->kind != SyntaxKind::IdentifierName) {
                throwUnsupported("Unsupported selector on package-qualified cast target", loc);
            }
            throwConstantError(
                "Unknown type in cast: " +
                    std::string(scoped.left->as<IdentifierNameSyntax>().identifier.valueText()) +
                    "::" +
                    std::string(scoped.right->as<IdentifierNameSyntax>().identifier.valueText()),
                loc);
        }

        case SyntaxKind::MemberAccessExpression:
            return resolveMemberWidth(castTargetSyntax.as<MemberAccessExpressionSyntax>());

        case SyntaxKind::InvocationExpression:
            requireConstantWidthNames(castTargetSyntax, scope, sm);
            return resolveWidth(castTargetSyntax.as<InvocationExpressionSyntax>(),
                                castTargetSyntax.toString());

        case SyntaxKind::IntegerLiteralExpression: {
            const auto& literal = castTargetSyntax.as<LiteralExpressionSyntax>();
            int64_t widthValue = integerLiteralInt64(castTargetSyntax.as<ExpressionSyntax>(), sm);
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

        case SyntaxKind::ParenthesizedExpression: {
            // A parenthesized target is a constant width expression (IEEE 1800-2023 6.24.1:
            // a type name is only allowed unparenthesized).
            const ExpressionSyntax* inner = castTargetSyntax.as<ParenthesizedExpressionSyntax>().expression;
            while (inner->kind == SyntaxKind::ParenthesizedExpression) {
                inner = inner->as<ParenthesizedExpressionSyntax>().expression;
            }
            if (inner->kind == SyntaxKind::IdentifierName) {
                const std::string name(inner->as<IdentifierNameSyntax>().identifier.valueText());
                if (resolveConstName(scope, &ctx, pkgRegistry, name, loc, false).type) {
                    throwConstantError("A cast target in parentheses must be a constant width, not the type '" +
                                           name + "'",
                                       loc);
                }
            }
            return resolveWidth(*inner, inner->toString());
        }

        case SyntaxKind::BitType:
        case SyntaxKind::LogicType:
        case SyntaxKind::RegType:
        case SyntaxKind::ByteType:
        case SyntaxKind::ShortIntType:
        case SyntaxKind::IntType:
        case SyntaxKind::IntegerType:
        case SyntaxKind::LongIntType: {
            // The integer keyword types convert exactly as a named type does.
            const Type type = resolveType(castTargetSyntax.as<DataTypeSyntax>(), ctx, scope, pkgRegistry, sm);
            return CastTargetResolution{
                .kind = CastTargetResolution::Kind::NamedType,
                .type = type,
                .width = type.packedElementWidth(),
            };
        }

        case SyntaxKind::TimeType:
        case SyntaxKind::RealType:
        case SyntaxKind::ShortRealType:
        case SyntaxKind::RealTimeType:
        case SyntaxKind::StringType:
            throwConstantError(std::format("A cast to '{}' is not supported",
                                           castTargetSyntax.getFirstToken().valueText()),
                               loc);

        default:
            throwUnsupported("Only named-type, built-in integer type and width casts are supported", loc);
    }
}

namespace {

// A constant's integral type. Reals and unpacked aggregates have no integral view.
Type scalarConstantType(const ConstantValue& value, const std::string& what,
                        const std::optional<SourceLoc>& loc) {
    const Type& type = value.type();
    if (value.isReal()) throwUnsupported(what + " is a real constant, not an integer", loc);
    if (type.hasUnpackedDimensions() || type.isUnpackedStruct()) {
        throwUnsupported(what + " is an unpacked aggregate constant, not an integer", loc);
    }
    return type;
}

BitVectorValue scalarConstantBits(const ConstantValue& value, const Type& flat) {
    return value.toBitVectorValue().resized(flat.packedElementWidth(), isSigned(flat));
}

uint64_t shiftAmount(const BitVectorValue& count) {
    // The count is always unsigned (§11.4.10); any amount past 2^64 shifts everything out.
    for (int bit = 64; bit < count.width(); ++bit) {
        if (count.getBit(bit)) return std::numeric_limits<uint64_t>::max();
    }
    return count.lowU64();
}

bool isNegativeValue(const BitVectorValue& value) {
    return value.isSigned() && value.width() > 0 && value.getBit(value.width() - 1);
}

// IEEE 1800-2023 §11.6 / §11.8 constant evaluation over the syntax tree, in the two phases of
// the DFG builder's context chains: selfType() is an expression's self-determined type, bottom-up
// from ieee::self*; at() evaluates it at a propagated (width, sign), which passes unchanged to
// the context-determined operands (ieee::operatorForm) and converts each primary to it, extending
// by the propagated sign (§11.8.2). Self-determined operands restart at their own type. Op
// semantics are BitVectorValue's.
class ConstEvaluator {
public:
    ConstEvaluator(const ParameterContext& ctx, const PackageRegistry* pkgRegistry,
                   const ConstScope& scope, const slang::SourceManager* sm)
        : ctx_(ctx), pkgRegistry_(pkgRegistry), scope_(scope), sm_(sm) {
        if (!scope_.budget) scope_.budget = &budget_;
    }

    Type selfType(const ExpressionSyntax* expr) const;
    BitVectorValue at(const ExpressionSyntax* expr, int width, bool isSigned) const;
    BitVectorValue selfValue(const ExpressionSyntax* expr) const {
        const Type type = selfType(expr);
        return at(expr, type.packedElementWidth(), isSigned(type));
    }
    // The type and the value of an expression of unpacked struct (or unpacked array) type: a name,
    // a cast to an unpacked struct, or a `?:` of those; nullopt for any other expression.
    std::optional<Type> aggregateType(const ExpressionSyntax* expr,
                                      const Type* patternType = nullptr) const;
    std::optional<ConstantValue> aggregateValue(const ExpressionSyntax* expr,
                                                const Type* patternType = nullptr) const;
    ConstantValue namedConstant(const ExpressionSyntax* expr, std::string& what,
                                bool typeOnly = false) const;

private:
    const ParameterContext& ctx_;
    const PackageRegistry* pkgRegistry_;
    mutable ConstantBudget budget_;
    ConstScope scope_;
    const slang::SourceManager* sm_;

    std::optional<SourceLoc> loc(const SyntaxNode* node) const { return constantExprLoc(node, sm_); }
    static const ExpressionSyntax* strip(const ExpressionSyntax* expr) {
        while (expr->kind == SyntaxKind::ParenthesizedExpression) {
            expr = expr->as<ParenthesizedExpressionSyntax>().expression;
        }
        return expr;
    }

    // Primaries (not operators): their self type, and their value at that type.
    Type primaryType(const ExpressionSyntax* expr) const;
    BitVectorValue primaryValue(const ExpressionSyntax* expr) const;

    const ExpressionSyntax* conditionOf(const ConditionalExpressionSyntax& cond) const;
    ConstantValue typedPatternValue(const ExpressionSyntax* expr, const Type& type) const;
    Type arrayCastSourceType(const ExpressionSyntax* operand, const Type& target) const;
    int concatWidth(const ExpressionSyntax* expr) const;
    BitVectorValue concatValue(const ExpressionSyntax* expr) const;
    ConstantValue memberBase(const ExpressionSyntax* expr, bool typeOnly) const;
    // An unpacked struct as a bit stream, first member in the MSBs (§6.24.3), and back.
    static BitVectorValue unpackedStructBits(const ConstantValue& value,
                                             const std::optional<SourceLoc>& at);
    static ConstantValue unpackedStructFromBits(const Type& type, const BitVectorValue& bits);
    // Equality of two unpacked constants: whether it holds (every leaf equal); nullopt
    // when neither operand is an unpacked aggregate (the integral path applies).
    std::optional<bool> aggregateEquality(const ExpressionSyntax* expr) const;
    // A cast's target as a flat integer type (`sizeCast`: an N'(x) cast), and its value.
    BitVectorValue castValue(const CastExpressionSyntax& cast, const Type& target) const;
    Type castTargetType(const CastExpressionSyntax& cast, bool& sizeCast) const;
    BitVectorValue systemCallValue(const InvocationExpressionSyntax& invocation) const;
};

const ExpressionSyntax* ConstEvaluator::conditionOf(const ConditionalExpressionSyntax& cond) const {
    if (cond.predicate->conditions.size() != 1) {
        throwUnsupported("Only single condition supported in constant ternary expression",
                         loc(&cond));
    }
    if (cond.predicate->conditions[0]->matchesClause) {
        throwUnsupported("Matches clause not supported in constant ternary expression",
                         loc(&cond));
    }
    return cond.predicate->conditions[0]->expr;
}

Type ConstEvaluator::selfType(const ExpressionSyntax* expr) const {
    if (!expr) throwConstantError("Cannot evaluate null constant expression");
    expr = strip(expr);
    const auto form = ieee::operatorForm(expr->kind);
    if (!form) return primaryType(expr);
    const std::string op(toString(expr->kind));
    switch (*form) {
        case ieee::OperatorForm::Arithmetic: {
            const auto& binary = expr->as<BinaryExpressionSyntax>();
            return ieee::selfArithmetic(op, selfType(binary.left), selfType(binary.right),
                                        loc(expr));
        }
        case ieee::OperatorForm::Unary:
            return ieee::selfUnary(op, selfType(expr->as<PrefixUnaryExpressionSyntax>().operand),
                                   loc(expr));
        case ieee::OperatorForm::Shift:
            if (scope_.checkSelfDeterminedOperands) {
                (void)selfType(expr->as<BinaryExpressionSyntax>().right);
            }
            return ieee::selfShift(op, selfType(expr->as<BinaryExpressionSyntax>().left),
                                   loc(expr));
        case ieee::OperatorForm::Power:
            if (scope_.checkSelfDeterminedOperands) {
                (void)selfType(expr->as<BinaryExpressionSyntax>().right);
            }
            return ieee::selfPower(op, selfType(expr->as<BinaryExpressionSyntax>().left),
                                   loc(expr));
        case ieee::OperatorForm::Conditional: {
            const auto& cond = expr->as<ConditionalExpressionSyntax>();
            const auto* predicate = conditionOf(cond);
            if (scope_.checkSelfDeterminedOperands) (void)selfType(predicate);
            const Type left = selfType(cond.left);
            const Type right = selfType(cond.right);
            if (left.isEnum() && right.isEnum() &&
                left.enumInfo().type_name == right.enumInfo().type_name) return left;
            return ieee::selfArithmetic(op, left, right, loc(expr));
        }
        case ieee::OperatorForm::Compare:
        case ieee::OperatorForm::Logical: {
            if (scope_.checkSelfDeterminedOperands) {
                if (expr->kind == SyntaxKind::UnaryLogicalNotExpression ||
                    expr->kind == SyntaxKind::UnaryBitwiseAndExpression ||
                    expr->kind == SyntaxKind::UnaryBitwiseNandExpression ||
                    expr->kind == SyntaxKind::UnaryBitwiseOrExpression ||
                    expr->kind == SyntaxKind::UnaryBitwiseNorExpression ||
                    expr->kind == SyntaxKind::UnaryBitwiseXorExpression ||
                    expr->kind == SyntaxKind::UnaryBitwiseXnorExpression) {
                    (void)selfType(expr->as<PrefixUnaryExpressionSyntax>().operand);
                } else {
                    const auto& binary = expr->as<BinaryExpressionSyntax>();
                    (void)selfType(binary.left);
                    (void)selfType(binary.right);
                }
            }
            return ieee::selfOneBit();
        }
        case ieee::OperatorForm::Concat:
            return ieee::selfConcat(concatWidth(expr), loc(expr));
    }
    throwConstantError("selfType: unhandled operator form", loc(expr));
}

BitVectorValue arithmeticValue(SyntaxKind kind, const BitVectorValue& a,
        const BitVectorValue& b, int width, bool isSigned, const std::optional<SourceLoc>& where) {
    switch (kind) {
        case SyntaxKind::AddExpression: return a.add(b);
        case SyntaxKind::SubtractExpression: return a.sub(b);
        case SyntaxKind::MultiplyExpression: return a.mul(b).resized(width, isSigned);
        case SyntaxKind::DivideExpression:
            if (b.isZero()) {
                throwConstantError("Division by zero in constant expression", where);
            }
            return isSigned ? a.sdiv(b) : a.udiv(b);
        case SyntaxKind::ModExpression:
            if (b.isZero()) {
                throwConstantError("Modulo by zero in constant expression", where);
            }
            return isSigned ? a.smod(b) : a.umod(b);
        case SyntaxKind::BinaryAndExpression: return a.bitwiseAnd(b);
        case SyntaxKind::BinaryOrExpression: return a.bitwiseOr(b);
        case SyntaxKind::BinaryXorExpression: return a.bitwiseXor(b);
        case SyntaxKind::BinaryXnorExpression: return a.bitwiseXnor(b);
        default: break;
    }
    throwConstantError("[BUG] Unsupported constant arithmetic operator", where);
}

BitVectorValue ConstEvaluator::at(const ExpressionSyntax* expr, int width, bool isSigned) const {
    if (!expr) throwConstantError("Cannot evaluate null constant expression");
    expr = strip(expr);
    const auto form = ieee::operatorForm(expr->kind);
    if (!form) {
        if (expr->kind == SyntaxKind::UnbasedUnsizedLiteralExpression) {
            // '0 / '1 fill the width they are propagated (§5.7.1).
            const BitVectorValue own = primaryValue(expr);
            return own.isZero() ? BitVectorValue::zero(width, isSigned)
                                : BitVectorValue::ones(width, isSigned);
        }
        return primaryValue(expr).resized(width, isSigned);
    }
    const auto truth = [](const BitVectorValue& value) { return !value.isZero(); };
    const auto bit = [&](bool value) {
        return BitVectorValue::fromU64(value ? 1 : 0, 1, false).resized(width, isSigned);
    };
    switch (*form) {
        case ieee::OperatorForm::Arithmetic: {
            const auto& binary = expr->as<BinaryExpressionSyntax>();
            const BitVectorValue a = at(binary.left, width, isSigned);
            const BitVectorValue b = at(binary.right, width, isSigned);
            return arithmeticValue(expr->kind, a, b, width, isSigned, loc(expr));
        }
        case ieee::OperatorForm::Unary: {
            const BitVectorValue a =
                at(expr->as<PrefixUnaryExpressionSyntax>().operand, width, isSigned);
            switch (expr->kind) {
                case SyntaxKind::UnaryMinusExpression: return a.negated();
                case SyntaxKind::UnaryBitwiseNotExpression: return a.bitwiseNot();
                default: return a;  // unary plus
            }
        }
        case ieee::OperatorForm::Shift: {
            const auto& binary = expr->as<BinaryExpressionSyntax>();
            const BitVectorValue a = at(binary.left, width, isSigned);
            const uint64_t amount = shiftAmount(selfValue(binary.right));
            switch (expr->kind) {
                case SyntaxKind::LogicalShiftLeftExpression:
                case SyntaxKind::ArithmeticShiftLeftExpression: return a.shl(amount);
                case SyntaxKind::LogicalShiftRightExpression: return a.shr(amount, false);
                default: return a.shr(amount, a.isSigned());  // `>>>`: arithmetic only when signed
            }
        }
        case ieee::OperatorForm::Power: {
            const auto& binary = expr->as<BinaryExpressionSyntax>();
            const BitVectorValue base = at(binary.left, width, isSigned);
            const BitVectorValue exponent = selfValue(binary.right);
            if (base.isZero() && isNegativeValue(exponent)) {
                throwUnsupported("Constant 0 ** (negative exponent) is x (constants are 2-state)",
                                 loc(expr));
            }
            return base.pow(exponent);
        }
        case ieee::OperatorForm::Conditional: {
            const auto& cond = expr->as<ConditionalExpressionSyntax>();
            return at(truth(selfValue(conditionOf(cond))) ? cond.left : cond.right, width,
                      isSigned);
        }
        case ieee::OperatorForm::Compare: {
            const auto& binary = expr->as<BinaryExpressionSyntax>();
            if (const auto same = aggregateEquality(expr)) return bit(*same);
            const Type shared = ieee::compareContext(toString(expr->kind), selfType(binary.left),
                                                     selfType(binary.right), loc(expr));
            const bool comparisonSigned = mate::isSigned(shared);
            const BitVectorValue a = at(binary.left, shared.packedElementWidth(), comparisonSigned);
            const BitVectorValue b = at(binary.right, shared.packedElementWidth(), comparisonSigned);
            const auto lt = [&](const BitVectorValue& x, const BitVectorValue& y) {
                return comparisonSigned ? x.signedLt(y) : x.unsignedLt(y);
            };
            switch (expr->kind) {
                case SyntaxKind::EqualityExpression:
                case SyntaxKind::CaseEqualityExpression:
                case SyntaxKind::WildcardEqualityExpression: return bit(a.eq(b));
                case SyntaxKind::InequalityExpression:
                case SyntaxKind::CaseInequalityExpression:
                case SyntaxKind::WildcardInequalityExpression: return bit(!a.eq(b));
                case SyntaxKind::LessThanExpression: return bit(lt(a, b));
                case SyntaxKind::LessThanEqualExpression: return bit(!lt(b, a));
                case SyntaxKind::GreaterThanExpression: return bit(lt(b, a));
                case SyntaxKind::GreaterThanEqualExpression: return bit(!lt(a, b));
                default: break;
            }
            break;
        }
        case ieee::OperatorForm::Logical: {
            if (expr->kind == SyntaxKind::UnaryLogicalNotExpression ||
                expr->kind == SyntaxKind::UnaryBitwiseAndExpression ||
                expr->kind == SyntaxKind::UnaryBitwiseNandExpression ||
                expr->kind == SyntaxKind::UnaryBitwiseOrExpression ||
                expr->kind == SyntaxKind::UnaryBitwiseNorExpression ||
                expr->kind == SyntaxKind::UnaryBitwiseXorExpression ||
                expr->kind == SyntaxKind::UnaryBitwiseXnorExpression) {
                const BitVectorValue a = selfValue(expr->as<PrefixUnaryExpressionSyntax>().operand);
                switch (expr->kind) {
                    case SyntaxKind::UnaryLogicalNotExpression: return bit(!truth(a));
                    case SyntaxKind::UnaryBitwiseAndExpression: return bit(a.reductionAnd());
                    case SyntaxKind::UnaryBitwiseNandExpression: return bit(!a.reductionAnd());
                    case SyntaxKind::UnaryBitwiseOrExpression: return bit(a.reductionOr());
                    case SyntaxKind::UnaryBitwiseNorExpression: return bit(!a.reductionOr());
                    case SyntaxKind::UnaryBitwiseXorExpression: return bit(a.reductionXor());
                    default: return bit(!a.reductionXor());
                }
            }
            // Binary: the right operand is evaluated only when it decides the result.
            const auto& binary = expr->as<BinaryExpressionSyntax>();
            const bool l = truth(selfValue(binary.left));
            switch (expr->kind) {
                case SyntaxKind::LogicalAndExpression:
                    return bit(l && truth(selfValue(binary.right)));
                case SyntaxKind::LogicalOrExpression:
                    return bit(l || truth(selfValue(binary.right)));
                case SyntaxKind::LogicalImplicationExpression:
                    return bit(!l || truth(selfValue(binary.right)));
                case SyntaxKind::LogicalEquivalenceExpression:
                    return bit(l == truth(selfValue(binary.right)));
                default: break;
            }
            break;
        }
        case ieee::OperatorForm::Concat:
            return concatValue(expr).resized(width, isSigned);
    }
    throwConstantError("Unhandled operator in constant evaluation: " +
                           std::string(toString(expr->kind)),
                       loc(expr));
}

int ConstEvaluator::concatWidth(const ExpressionSyntax* expr) const {
    const auto itemsWidth = [&](const auto& items, const char* emptyMessage) {
        int64_t total = 0;
        bool sawPositiveItem = false;
        for (const auto* item : items) {
            if (isZeroReplicationItem(item, &ctx_, pkgRegistry_, scope_, sm_)) continue;
            sawPositiveItem = true;
            if (const auto* bare = strip(item); bare->kind == SyntaxKind::IdentifierName ||
                                                 bare->kind == SyntaxKind::ScopedName ||
                                                 bare->kind == SyntaxKind::MemberAccessExpression) {
                std::string what;
                if (namedConstant(bare, what, true).type().hasUnpackedDimensions()) {
                    throwConstantError("Cannot concatenate an unpacked array constant", loc(item));
                }
            }
            total += selfType(item).packedElementWidth();
            if (total > std::numeric_limits<int>::max()) {
                throwUnsupported("Constant concatenation width exceeds supported range", loc(expr));
            }
        }
        if (!sawPositiveItem) throwConstantError(emptyMessage, loc(expr));
        return total;
    };
    if (expr->kind == SyntaxKind::ConcatenationExpression) {
        return static_cast<int>(itemsWidth(
            expr->as<ConcatenationExpressionSyntax>().expressions,
            "Concatenation has no positive-size operands (all operands are zero replications)"));
    }
    const auto& multiConcat = expr->as<MultipleConcatenationExpressionSyntax>();
    const int64_t repeatCount =
        multipleConcatenationRepeatCount(multiConcat, ctx_, pkgRegistry_, scope_, sm_);
    requirePositiveStandaloneRepeat(repeatCount, multiConcat, sm_);
    const int64_t itemWidth = itemsWidth(multiConcat.concatenation->expressions,
                                         "Replicated concatenation has no positive-size operands");
    if (repeatCount > std::numeric_limits<int>::max() / itemWidth) {
        throwUnsupported("Constant multiple concatenation width exceeds supported range",
                         loc(expr));
    }
    return static_cast<int>(repeatCount * itemWidth);
}

BitVectorValue ConstEvaluator::concatValue(const ExpressionSyntax* expr) const {
    const auto itemValues = [&](const auto& items, std::vector<BitVectorValue>& parts) {
        for (const auto* item : items) {
            if (isZeroReplicationItem(item, &ctx_, pkgRegistry_, scope_, sm_)) continue;
            parts.push_back(selfValue(item));
        }
    };
    const int width = concatWidth(expr);  // validates sizes and zero replications
    std::vector<BitVectorValue> parts;
    if (expr->kind == SyntaxKind::ConcatenationExpression) {
        itemValues(expr->as<ConcatenationExpressionSyntax>().expressions, parts);
    } else {
        const auto& multiConcat = expr->as<MultipleConcatenationExpressionSyntax>();
        const int64_t repeatCount =
            multipleConcatenationRepeatCount(multiConcat, ctx_, pkgRegistry_, scope_, sm_);
        std::vector<BitVectorValue> once;
        itemValues(multiConcat.concatenation->expressions, once);
        const BitVectorValue item = BitVectorValue::concat(once);
        parts.assign(static_cast<size_t>(repeatCount), item);
    }
    BitVectorValue result = BitVectorValue::concat(parts);
    if (result.width() != width) {
        throwConstantError("[BUG] constant concatenation width differs from its self type",
                           loc(expr));
    }
    return result;
}

// Fixed unpacked arrays match by dimension sizes and equivalent element types (§6.22.2).
bool equivalentConstantTypes(Type lhs, Type rhs) {
    if (lhs.unpackedRanges().size() != rhs.unpackedRanges().size()) return false;
    for (size_t i = 0; i < lhs.unpackedRanges().size(); ++i) {
        if (lhs.unpackedRanges()[i].size() != rhs.unpackedRanges()[i].size()) return false;
    }
    lhs = lhs.withoutUnpackedDimensions();
    rhs = rhs.withoutUnpackedDimensions();
    if (lhs.baseKind() != rhs.baseKind() || lhs.packedElementWidth() != rhs.packedElementWidth() ||
        lhs.integralSigned() != rhs.integralSigned()) return false;
    if (lhs.hasStructBase()) return sameAggregateStructTypedefShape(lhs, rhs);
    if (lhs.baseKind() == TypeKind::Enum) return lhs.enumInfo().type_name == rhs.enumInfo().type_name;
    if (lhs.baseKind() == TypeKind::Union) {
        return lhs.unionInfo().type_identity == rhs.unionInfo().type_identity;
    }
    return true;
}

bool concatElementCompatible(const Type& given, const Type& target) {
    if (given.hasUnpackedDimensions() || target.hasUnpackedDimensions() ||
        target.isUnpackedStruct() || target.isEnum()) {
        return equivalentConstantTypes(given, target);
    }
    return !given.isUnpackedStruct();
}

std::optional<Type> ConstEvaluator::aggregateType(const ExpressionSyntax* expr,
                                                 const Type* patternType) const {
    expr = strip(expr);
    switch (expr->kind) {
        case SyntaxKind::InvocationExpression: {
            const auto& invocation = expr->as<InvocationExpressionSyntax>();
            if (invocation.left->kind == SyntaxKind::SystemName) return std::nullopt;
            const Type type = constantFunctionType(invocation, pkgRegistry_, scope_, sm_);
            return type.isUnpackedStruct() || type.hasUnpackedDimensions()
                ? std::optional<Type>(type) : std::nullopt;
        }
        case SyntaxKind::IdentifierName:
        case SyntaxKind::IdentifierSelectName:
        case SyntaxKind::ElementSelectExpression:
        case SyntaxKind::MemberAccessExpression:
        case SyntaxKind::ScopedName: {
            std::string what;
            Type type = namedConstant(expr, what, true).type();
            if (!type.isUnpackedStruct() && !type.hasUnpackedDimensions()) return std::nullopt;
            return type;
        }
        case SyntaxKind::ConditionalExpression: {
            const auto& cond = expr->as<ConditionalExpressionSyntax>();
            const auto left = aggregateType(cond.left, patternType);
            const auto right = aggregateType(cond.right, patternType);
            if (!left && !right) return std::nullopt;
            // Rejects an arm that is not a constant (NotConstant) before calling it integral.
            if (!left) (void)selfType(cond.left);
            if (!right) (void)selfType(cond.right);
            if (!left || !right || !equivalentConstantTypes(*left, *right)) {
                throwConstantError("the arms of ?: are not values of the same unpacked type",
                                   loc(expr));
            }
            return left;
        }
        case SyntaxKind::CastExpression: {
            const Type type = resolveCastTarget(*expr->as<CastExpressionSyntax>().left, ctx_,
                                                pkgRegistry_, scope_, sm_).type;
            if (type.hasUnpackedDimensions()) {
                const ExpressionSyntax* operand = expr->as<CastExpressionSyntax>().right->expression;
                const Type source = arrayCastSourceType(operand, type);
                requireBitstreamCastSize(source, bitstreamWidth(source, loc(operand)), type,
                                         bitstreamWidth(type, loc(expr)), loc(expr));
                return type;
            }
            return type.isUnpackedStruct() ? std::optional<Type>(type) : std::nullopt;
        }
        case SyntaxKind::AssignmentPatternExpression: {
            const auto* prefix = expr->as<AssignmentPatternExpressionSyntax>().type;
            if (!prefix) return patternType ? std::optional<Type>(*patternType) : std::nullopt;
            const Type type = resolveType(*prefix, ctx_, scope_, pkgRegistry_, sm_);
            if (type.hasUnpackedDimensions() || type.isUnpackedStruct()) return type;
            return std::nullopt;
        }
        default:
            return std::nullopt;
    }
}

std::optional<ConstantValue> ConstEvaluator::aggregateValue(const ExpressionSyntax* expr,
                                                           const Type* patternType) const {
    expr = strip(expr);
    const auto type = aggregateType(expr, patternType);
    if (!type) return std::nullopt;
    if (expr->kind == SyntaxKind::InvocationExpression) {
        return evaluateConstantFunction(expr->as<InvocationExpressionSyntax>(), ctx_,
                                        pkgRegistry_, scope_, sm_);
    }
    if (expr->kind == SyntaxKind::ConditionalExpression) {
        const auto& cond = expr->as<ConditionalExpressionSyntax>();
        return convertConstantToType(
            *aggregateValue(selfValue(conditionOf(cond)).isZero() ? cond.right : cond.left, patternType),
            *type, loc(expr));
    }
    if (expr->kind == SyntaxKind::AssignmentPatternExpression) return typedPatternValue(expr, *type);
    if (expr->kind == SyntaxKind::CastExpression) {
        const ExpressionSyntax* operand = expr->as<CastExpressionSyntax>().right->expression;
        const auto inner = aggregateValue(operand);
        if (inner && type->isUnpackedStruct() && !inner->type().hasUnpackedDimensions() &&
            sameAggregateStructTypedefShape(inner->type(), *type)) return inner;
        if (inner && type->isUnpackedStruct() && inner->type().hasUnpackedDimensions()) {
            throwUnsupported("Constant cast of an unpacked array is not supported", loc(expr));
        }
        const BitVectorValue bits =
            inner ? unpackedStructBits(*inner, loc(expr)) : selfValue(operand);
        requireBitstreamCastSize(inner ? inner->type() : Type::makeInteger(bits.width(), false),
                                 bits.width(), *type, bitstreamWidth(*type, loc(expr)), loc(expr));
        return unpackedStructFromBits(*type, bits);
    }
    std::string what;
    return namedConstant(expr, what);
}

ConstantValue ConstEvaluator::typedPatternValue(const ExpressionSyntax* expr, const Type& type) const {
    if (!sm_) throwUnsupported("Typed assignment pattern requires source context", loc(expr));
    static const PackageRegistry emptyRegistry;
    return evaluateConstantValue(expr, type, ctx_, pkgRegistry_ ? *pkgRegistry_ : emptyRegistry, scope_, *sm_);
}

Type ConstEvaluator::arrayCastSourceType(const ExpressionSyntax* operand, const Type& target) const {
    operand = strip(operand);
    if (operand->kind == SyntaxKind::ConcatenationExpression ||
        operand->kind == SyntaxKind::MultipleConcatenationExpression) {
        const auto message = "cast with array concatenation requires one exact-width item per element";
        if (operand->kind != SyntaxKind::ConcatenationExpression) throwConstantError(message, loc(operand));
        const auto& items = operand->as<ConcatenationExpressionSyntax>().expressions;
        if (items.size() != static_cast<size_t>(indexRange(target).size())) {
            throwConstantError(message, loc(operand));
        }
        const int width = bitstreamWidth(target.arrayElementType(), loc(operand));
        for (const auto* item : items) {
            if (aggregateType(item) || strip(item)->kind == SyntaxKind::UnbasedUnsizedLiteralExpression ||
                bitstreamWidth(selfType(item), loc(item)) != width) {
                throwConstantError(message, loc(item));
            }
        }
        return Type::makeInteger(bitstreamWidth(target, loc(operand)), false);
    }
    if (auto type = aggregateType(operand)) return *type;
    return selfType(operand);
}

BitVectorValue ConstEvaluator::unpackedStructBits(const ConstantValue& value,
                                                  const std::optional<SourceLoc>& at) {
    if (!value.type().isUnpackedStruct() && !value.type().hasUnpackedDimensions()) {
        throwUnsupported("Constant cast of an unpacked array is not supported", at);
    }
    std::vector<BitVectorValue> parts;
    for (const ConstantValue* leaf : value.scalarLeaves()) parts.push_back(leaf->toBitVectorValue());
    return BitVectorValue::concat(parts);
}

ConstantValue ConstEvaluator::unpackedStructFromBits(const Type& type, const BitVectorValue& bits) {
    if (type.hasUnpackedDimensions()) {
        const Type elementType = type.arrayElementType();
        const int width = bitstreamWidth(elementType);
        std::vector<ConstantValue> elements;
        for (int i = indexRange(type).size(); i-- > 0;) {
            const int low = i * width;
            elements.push_back(unpackedStructFromBits(elementType, bits.slice(low + width - 1, low)));
        }
        return ConstantValue::array(type, std::move(elements));
    }
    if (!type.isUnpackedStruct()) {
        const auto words = bits.words();
        return ConstantValue::bitWords(type, std::vector<uint64_t>(words.begin(), words.end()));
    }
    std::vector<ConstantValue> fields;
    int low = bits.width();
    for (const auto& field : type.structInfo().fields.values()) {
        const int width = bitstreamWidth(field.type);
        low -= width;
        fields.push_back(unpackedStructFromBits(field.type, bits.slice(low + width - 1, low)));
    }
    return ConstantValue::orderedStruct(type, std::move(fields));
}

std::optional<bool> ConstEvaluator::aggregateEquality(const ExpressionSyntax* expr) const {
    const bool negate = expr->kind == SyntaxKind::InequalityExpression ||
                        expr->kind == SyntaxKind::CaseInequalityExpression;
    if (!negate && expr->kind != SyntaxKind::EqualityExpression &&
        expr->kind != SyntaxKind::CaseEqualityExpression) {
        return std::nullopt;
    }
    const auto& binary = expr->as<BinaryExpressionSyntax>();
    const auto lhs = aggregateValue(binary.left);
    const auto rhs = aggregateValue(binary.right);
    if (!lhs && !rhs) return std::nullopt;
    // Rejects an operand that is not a constant (NotConstant) before calling it integral.
    if (!lhs) (void)selfType(binary.left);
    if (!rhs) (void)selfType(binary.right);
    if ((lhs && lhs->type().hasUnpackedDimensions()) ||
        (rhs && rhs->type().hasUnpackedDimensions())) {
        if (!lhs || !rhs || !equivalentConstantTypes(lhs->type(), rhs->type())) {
            throwConstantError("unpacked array equality requires equivalent operand types", loc(expr));
        }
    } else {
        requireComparableStructs(lhs ? &lhs->type() : nullptr, rhs ? &rhs->type() : nullptr,
                                 loc(expr));
    }
    const auto leftLeaves = lhs->scalarLeaves();
    const auto rightLeaves = rhs->scalarLeaves();
    const bool same = std::ranges::equal(leftLeaves, rightLeaves, [](auto* left, auto* right) {
        if (left->isReal() && right->isReal()) return left->asReal().value == right->asReal().value;
        return left->toBitVectorValue().eq(right->toBitVectorValue());
    });
    return same != negate;
}


ConstantValue ConstEvaluator::memberBase(const ExpressionSyntax* expr, bool typeOnly) const {
    expr = strip(expr);
    std::string what;
    switch (expr->kind) {
        case SyntaxKind::IdentifierName:
        case SyntaxKind::IdentifierSelectName:
        case SyntaxKind::MemberAccessExpression:
        case SyntaxKind::ElementSelectExpression:
        case SyntaxKind::ScopedName:
            return namedConstant(expr, what, typeOnly);
        case SyntaxKind::InvocationExpression: {
            const auto& invocation = expr->as<InvocationExpressionSyntax>();
            if (invocation.left->kind == SyntaxKind::SystemName) break;
            if (typeOnly) {
                return zeroConstant(constantFunctionType(invocation, pkgRegistry_, scope_, sm_));
            }
            return evaluateConstantFunction(invocation, ctx_, pkgRegistry_, scope_, sm_);
        }
        case SyntaxKind::CastExpression: {
            if (auto value = aggregateValue(expr)) return *value;
            const auto& cast = expr->as<CastExpressionSyntax>();
            const Type type = resolveCastTarget(*cast.left, ctx_, pkgRegistry_, scope_, sm_).type;
            if (type.hasPackedStructBase()) {
                const auto bits = castValue(cast, type);
                return ConstantValue::bitWords(type, {bits.words().begin(), bits.words().end()});
            }
            break;
        }
        case SyntaxKind::ConditionalExpression:
            if (auto value = aggregateValue(expr)) return *value;
            break;
        default:
            break;
    }
    const Type type = selfType(expr);
    const auto bits = at(expr, type.packedElementWidth(), isSigned(type));
    return ConstantValue::bitWords(type,
                                   {bits.words().begin(), bits.words().end()});
}

// Read the same version of an inlined input formal as the hardware builder. In particular a
// merged conditional write is a MUX, and a write to a sibling field cannot change this field.
static std::optional<ConstantValue> readInlineValue(const ResolutionContext& ctx, SymbolId id,
                                                     const Type& type, const std::string& leaf) {
    if (type.usesElementLeaves()) {
        const auto dim = indexRange(type);
        const int step = dim.left <= dim.right ? 1 : -1;
        std::vector<ConstantValue> elements;
        for (int64_t index = dim.left;; index += step) {
            auto value = readInlineValue(ctx, id, type.arrayElementType(),
                                         leaf + "[" + std::to_string(index) + "]");
            if (!value) return std::nullopt;
            elements.push_back(std::move(*value));
            if (index == dim.right) break;
        }
        return ConstantValue::array(type, std::move(elements));
    }
    if (type.isStructType()) {
        std::vector<ConstantValue> fields;
        for (const auto& field : type.structInfo().fields.values()) {
            auto value = readInlineValue(ctx, id, field.type, leaf + "." + field.name);
            if (!value) return std::nullopt;
            fields.push_back(std::move(*value));
        }
        return ConstantValue::orderedStruct(type, std::move(fields));
    }
    const TargetKey key{.sym = id, .leaf = leaf};
    const auto* node = readCurrent(ctx, key);
    if (!node) return std::nullopt;
    if (node->kind() == DFGOp::CONST) {
        const auto bits = node->constValue();
        return ConstantValue::bitWords(type, {bits.words().begin(), bits.words().end()});
    }
    const auto it = ctx.inlineFormals->constants.find({key, node});
    if (it != ctx.inlineFormals->constants.end()) return it->second;
    return std::nullopt;
}

ConstantValue ConstEvaluator::namedConstant(const ExpressionSyntax* expr, std::string& what,
                                          bool typeOnly) const {
    const auto access = parseAccessPath(*expr, sm_);
    const auto& root = access.root;
    size_t firstStep = 0;
    ConstantValue value;
    if (!root.package.empty()) {
        if (!pkgRegistry_) {
            throwUnsupported("Package-qualified constant requires package registry", root.loc);
        }
        what = "Package constant " + root.package + "::" + root.name;
        const auto pkg = pkgRegistry_->find(root.package);
        if (pkg == pkgRegistry_->end()) {
            throwConstantError("Unknown package: " + root.package, root.loc);
        }
        if (const auto member = pkg->second.enumMembers.find(root.name);
            member != pkg->second.enumMembers.end()) {
            value = member->second;
        } else if (const auto constant = pkg->second.constants.find(root.name);
                   constant != pkg->second.constants.end()) {
            value = constant->second;
        } else {
            const auto* decl = scope_.symbols->findPackageDeclaration(root.package, root.name);
            if (decl && (decl->kind == SymKind::Localparam || decl->kind == SymKind::EnumMember)) {
                throwConstantError(what + " must be defined before the constant function call", root.loc);
            }
            throwConstantError("Unknown package member: " + root.package + "::" + root.name, root.loc);
        }
    } else if (root.name.empty()) {
        if (access.steps.empty()) throwConstantError("[BUG] namedConstant on a non-name expression", loc(expr));
        value = memberBase(root.expression, typeOnly);
    } else if (const auto* symbol = scope_.inlineContext
                   ? scope_.symbols->lookup(scope_.scope, root.name, root.loc) : nullptr;
               symbol && scope_.inlineContext->inlineFormals->formalIds.contains(symbol->id)) {
        Type selected = symbol->type.value();
        std::string leaf;
        while (selected.isStructType() && firstStep < access.steps.size() &&
               access.steps[firstStep].kind == AccessStep::Kind::Member) {
            const auto& member = access.steps[firstStep++];
            selected = constantMemberStep(selected, member.member, loc(member.owner)).type;
            leaf += "." + member.member;
        }
        auto current = readInlineValue(*scope_.inlineContext, symbol->id, selected, leaf);
        if (!current) throwUnsupported("'" + root.name + leaf + "' is not a constant", root.loc);
        what = "Inlined formal '" + root.name + leaf + "'";
        value = std::move(*current);
    } else {
        const auto* first = access.steps.empty() ? nullptr : &access.steps.front();
        if (first && first->kind == AccessStep::Kind::Member &&
            root.expression->kind == SyntaxKind::IdentifierName) {
            const auto resolved = resolveConstName(scope_, &ctx_, pkgRegistry_,
                                                   root.name, loc(first->owner), false);
            if (!resolved.value()) {
                const auto param = ctx_.values.find(root.name + "." + first->member);
                if (param != ctx_.values.end()) {
                    what = "Constant member '" + first->member + "'";
                    value = param->second;
                    firstStep = 1;
                }
            }
        }
        if (firstStep == 0) {
            what = "Parameter '" + root.name + "'";
            const auto resolved = resolveConstName(scope_, &ctx_, pkgRegistry_, root.name, root.loc, true);
            if (resolved.type) {
                throwConstantError("Type name '" + root.name + "' cannot be used as an integer constant",
                                   root.loc);
            }
            if (!resolved.value()) {
                throwUnsupported("Parameter '" + root.name + "' not found in context", root.loc);
            }
            value = *resolved.value();
        }
    }
    for (size_t i = firstStep; i < access.steps.size(); ++i) {
        const auto& step = access.steps[i];
        if (step.kind == AccessStep::Kind::Member) {
            what = "Constant member '" + step.member + "'";
            value = constantMemberStep(value.type(), step.member, loc(step.owner)).read(value);
        } else {
            if (step.owner->kind == SyntaxKind::ElementSelectExpression) what = "Selected constant";
            value = constantSelectStep(value.type(), step.selector, ctx_, pkgRegistry_,
                                       scope_, sm_, step.owner, typeOnly).read(value);
        }
    }
    return value;
}
Type ConstEvaluator::castTargetType(const CastExpressionSyntax& cast, bool& sizeCast) const {
    const auto target = resolveCastTarget(*cast.left, ctx_, pkgRegistry_, scope_, sm_);
    sizeCast = target.kind == CastTargetResolution::Kind::Width;
    if (sizeCast) {
        return ieee::selfSizeCast(target.width, selfType(cast.right->expression));
    }
    const Type& type = target.type;
    if (type.hasUnpackedDimensions() || type.isUnpackedStruct()) {
        throwUnsupported("Constant cast to an unpacked aggregate type is not supported",
                         loc(&cast));
    }
    return type;
}

BitVectorValue ConstEvaluator::castValue(const CastExpressionSyntax& cast,
                                         const Type& target) const {
    // The operand converts as an assignment to the target would (§6.24.1): it is evaluated at
    // max(target, its own width) with its own sign, then truncated. A size cast keeps the
    // operand's sign; a type cast takes the type's.
    const ExpressionSyntax* inner = cast.right->expression;
    if (const auto aggregate = aggregateValue(inner)) {
        // A bit-stream cast (§6.24.3); a size cast was rejected by castTargetType.
        const BitVectorValue bits = unpackedStructBits(*aggregate, loc(&cast));
        requireBitstreamCastSize(aggregate->type(), bits.width(), target, target.packedElementWidth(), loc(&cast));
        return bits.resized(target.packedElementWidth(), isSigned(target));
    }
    const Type own = selfType(inner);
    return at(inner, std::max(target.packedElementWidth(), own.packedElementWidth()), isSigned(own))
        .resized(target.packedElementWidth(), isSigned(target));
}

BitVectorValue ConstEvaluator::systemCallValue(const InvocationExpressionSyntax& invocation) const {
    const std::string systemName(
        invocation.left->as<SystemNameSyntax>().systemIdentifier.valueText());
    const auto result = [&](int64_t value) {
        if (value < 0 || value > std::numeric_limits<int32_t>::max()) {
            throwUnsupported(systemName + " result does not fit in a 32-bit integer",
                             loc(&invocation));
        }
        return BitVectorValue::fromI64(value, 32, true);
    };
    if (systemName == "$bits") {
        const auto* argument = singleOrderedSystemFunctionArg(invocation, "$bits");
        if (auto width = staticBitsWidth(argument, ctx_, pkgRegistry_, scope_, sm_)) {
            return result(*width);
        }
        const auto* stripped = strip(argument);
        if (stripped->kind == SyntaxKind::IdentifierName) {
            throwUnsupported("$bits argument is not a known type or constant expression",
                             loc(&invocation));
        }
        if (const auto aggregate = aggregateType(argument)) return result(bitstreamWidth(*aggregate, loc(argument)));
        return result(selfType(argument).packedElementWidth());
    }
    if (systemName == "$signed" || systemName == "$unsigned") {
        const auto bits = selfValue(singleOrderedSystemFunctionArg(invocation, systemName));
        return bits.resized(bits.width(), systemName == "$signed");
    }
    // $clog2 reads its argument as unsigned (IEEE 1800-2023 §20.8.1).
    const auto* argument = singleOrderedSystemFunctionArg(invocation, "$clog2");
    const BitVectorValue value = selfValue(argument);
    const BitVectorValue unsignedValue = value.resized(value.width(), false);
    if (unsignedValue.unsignedLt(BitVectorValue::fromU64(2, value.width() + 2, false))) {
        return result(0);
    }
    const BitVectorValue below = unsignedValue.sub(BitVectorValue::fromU64(1, value.width(), false));
    int top = below.width() - 1;
    while (top > 0 && !below.getBit(top)) --top;
    return result(top + 1);
}

Type ConstEvaluator::primaryType(const ExpressionSyntax* expr) const {
    switch (expr->kind) {
        case SyntaxKind::IntegerLiteralExpression:
        case SyntaxKind::IntegerVectorExpression:
            return parseIntegerLiteral(*expr, sm_).type();
        case SyntaxKind::UnbasedUnsizedLiteralExpression:
            // Self-determined, '0 / '1 are one bit (§5.7.1); in a context they fill it.
            (void)primaryValue(expr);  // rejects 'x / 'z
            return Type::makeInteger(1, false);
        case SyntaxKind::StringLiteralExpression: {
            const auto bytes = decodeFrontendStringLiteral(
                expr->as<LiteralExpressionSyntax>().literal.rawText());
            // "" is one NUL byte (§5.9).
            const size_t count = std::max<size_t>(bytes.size(), 1);
            if (count > static_cast<size_t>(std::numeric_limits<int>::max() / 8)) {
                throwUnsupported("String literal width exceeds supported range", loc(expr));
            }
            return Type::makeInteger(static_cast<int>(count * 8), false);
        }
        case SyntaxKind::IdentifierName:
        case SyntaxKind::IdentifierSelectName:
        case SyntaxKind::ElementSelectExpression:
        case SyntaxKind::MemberAccessExpression:
        case SyntaxKind::ScopedName: {
            std::string what;
            const ConstantValue value = namedConstant(expr, what, true);
            return scalarConstantType(value, what, loc(expr));
        }
        case SyntaxKind::CastExpression: {
            bool sizeCast = false;
            const auto& cast = expr->as<CastExpressionSyntax>();
            const Type target = castTargetType(cast, sizeCast);
            if (!sizeCast) {
                if (const auto source = aggregateType(cast.right->expression);
                    source && source->hasUnpackedDimensions()) {
                    requireBitstreamCastSize(*source, bitstreamWidth(*source, loc(expr)), target,
                                             bitstreamWidth(target, loc(expr)), loc(expr));
                }
            }
            return target;
        }
        case SyntaxKind::AssignmentPatternExpression: {
            const auto* prefix = expr->as<AssignmentPatternExpressionSyntax>().type;
            if (prefix) {
                const Type type = resolveType(*prefix, ctx_, scope_, pkgRegistry_, sm_);
                if (!type.hasUnpackedDimensions() && !type.isUnpackedStruct()) return type;
            }
            throwUnsupported("Assignment pattern requires an integral type in this context", loc(expr));
        }
        case SyntaxKind::SignedCastExpression: {
            const auto& cast = expr->as<SignedCastExpressionSyntax>();
            return ieee::selfSignCast(cast.signing.valueText() == "signed",
                                      selfType(cast.inner->expression), loc(expr));
        }
        case SyntaxKind::InvocationExpression: {
            const auto& invocation = expr->as<InvocationExpressionSyntax>();
            if (invocation.left->kind != SyntaxKind::SystemName) {
                return constantFunctionType(invocation, pkgRegistry_, scope_, sm_);
            }
            const std::string systemName(
                invocation.left->as<SystemNameSyntax>().systemIdentifier.valueText());
            if (systemName == "$signed" || systemName == "$unsigned") {
                return ieee::selfSignCast(systemName == "$signed",
                    selfType(singleOrderedSystemFunctionArg(invocation, systemName)), loc(expr));
            }
            if (systemName != "$clog2" && systemName != "$bits") {
                throwUnsupported(
                    "Only $clog2 and $bits are supported in constant system-function calls",
                    loc(expr));
            }
            if (scope_.checkSelfDeterminedOperands && systemName == "$clog2") {
                (void)selfType(singleOrderedSystemFunctionArg(invocation, systemName));
            }
            return Type::makeInteger(32, true);  // both return an integer
        }
        default:
            throwUnsupported("Unsupported expression kind in constant evaluation: " +
                                 std::string(toString(expr->kind)),
                             loc(expr));
    }
}

BitVectorValue ConstEvaluator::primaryValue(const ExpressionSyntax* expr) const {
    switch (expr->kind) {
        case SyntaxKind::IntegerLiteralExpression:
        case SyntaxKind::IntegerVectorExpression:
            return parseIntegerLiteral(*expr, sm_).toBitVectorValue();
        case SyntaxKind::UnbasedUnsizedLiteralExpression: {
            const auto text = expr->as<LiteralExpressionSyntax>().literal.rawText();
            const char ch = text.size() > 1 ? text[1] : '0';
            if (ch == '0' || ch == '1') return BitVectorValue::fromU64(ch == '1' ? 1 : 0, 1, false);
            throwUnsupported(
                "Unsupported unbased unsized literal in integer constant evaluation: " +
                    std::string(text),
                loc(expr));
        }
        case SyntaxKind::StringLiteralExpression: {
            const Type type = primaryType(expr);
            return lowerStringLiteralConstant(
                       expr->as<LiteralExpressionSyntax>().literal.rawText(), type)
                .toBitVectorValue();
        }
        case SyntaxKind::IdentifierName:
        case SyntaxKind::IdentifierSelectName:
        case SyntaxKind::ElementSelectExpression:
        case SyntaxKind::MemberAccessExpression:
        case SyntaxKind::ScopedName: {
            std::string what;
            const ConstantValue value = namedConstant(expr, what);
            return scalarConstantBits(value, scalarConstantType(value, what, loc(expr)));
        }
        case SyntaxKind::CastExpression: {
            const auto& cast = expr->as<CastExpressionSyntax>();
            bool sizeCast = false;
            const Type target = castTargetType(cast, sizeCast);
            return castValue(cast, target);
        }
        case SyntaxKind::AssignmentPatternExpression:
            return typedPatternValue(expr, primaryType(expr)).toBitVectorValue();
        case SyntaxKind::SignedCastExpression: {
            const auto& cast = expr->as<SignedCastExpressionSyntax>();
            const BitVectorValue inner = selfValue(cast.inner->expression);
            return inner.resized(inner.width(), cast.signing.valueText() == "signed");
        }
        case SyntaxKind::InvocationExpression: {
            const auto& invocation = expr->as<InvocationExpressionSyntax>();
            if (invocation.left->kind != SyntaxKind::SystemName) {
                return evaluateConstantFunction(invocation, ctx_, pkgRegistry_, scope_, sm_)
                    .flattenToBits().toBitVectorValue();
            }
            (void)primaryType(expr);
            return systemCallValue(invocation);
        }
        default:
            (void)primaryType(expr);
            throwConstantError("[BUG] primaryValue: unhandled primary " +
                                   std::string(toString(expr->kind)),
                               loc(expr));
    }
}

BitVectorValue evaluateBits(const ExpressionSyntax* expr, const std::optional<Type>& context,
                            const ConstEvaluator& evaluator, const slang::SourceManager* sm) {
    const Type self = evaluator.selfType(expr);
    if (!context) return evaluator.at(expr, self.packedElementWidth(), isSigned(self));
    if (context->packedElementWidth() <= 0 || context->usesAggregateStorage()) {
        throwConstantError("[BUG] constant evaluation context must be a flat integral type",
                           constantExprLoc(expr, sm));
    }
    // Assignment context (§11.6.1): evaluated at max(context, self) with the expression's own
    // sign (§11.8.1), then truncated to the context and given its type.
    const bool contextSigned = context->integralSigned();
    return evaluator.at(expr, std::max(context->packedElementWidth(), self.packedElementWidth()), isSigned(self))
        .resized(context->packedElementWidth(), contextSigned);
}

ConstantValue bitsToConstant(const BitVectorValue& bits, const Type& type) {
    const auto words = bits.words();
    return ConstantValue::bitWords(type, std::vector<uint64_t>(words.begin(), words.end()));
}

}  // namespace


std::optional<SyntaxKind> constantCompoundOperation(SyntaxKind kind) {
    switch (kind) {
        case SyntaxKind::AddAssignmentExpression: return SyntaxKind::AddExpression;
        case SyntaxKind::SubtractAssignmentExpression: return SyntaxKind::SubtractExpression;
        case SyntaxKind::MultiplyAssignmentExpression: return SyntaxKind::MultiplyExpression;
        case SyntaxKind::DivideAssignmentExpression: return SyntaxKind::DivideExpression;
        case SyntaxKind::ModAssignmentExpression: return SyntaxKind::ModExpression;
        case SyntaxKind::AndAssignmentExpression: return SyntaxKind::BinaryAndExpression;
        case SyntaxKind::OrAssignmentExpression: return SyntaxKind::BinaryOrExpression;
        case SyntaxKind::XorAssignmentExpression: return SyntaxKind::BinaryXorExpression;
        case SyntaxKind::LogicalLeftShiftAssignmentExpression: return SyntaxKind::LogicalShiftLeftExpression;
        case SyntaxKind::LogicalRightShiftAssignmentExpression: return SyntaxKind::LogicalShiftRightExpression;
        case SyntaxKind::ArithmeticLeftShiftAssignmentExpression: return SyntaxKind::ArithmeticShiftLeftExpression;
        case SyntaxKind::ArithmeticRightShiftAssignmentExpression: return SyntaxKind::ArithmeticShiftRightExpression;
        default: return std::nullopt;
    }
}

ConstantValue evaluateConstantCompoundAssignment(const BinaryExpressionSyntax& assign,
        SyntaxKind operation, const ConstantValue& current, const ParameterContext& params,
        const PackageRegistry& registry, const ConstScope& scope, const slang::SourceManager& sm) {
    const ConstEvaluator eval(params, &registry, scope, &sm);
    const auto where = resolveSourceLoc(assign, sm);
    const auto form = ieee::operatorForm(operation);
    const Type& target = current.type();
    const Type left = scalarConstantType(current, "Assignment target", where);
    const bool shift = form == ieee::OperatorForm::Shift;
    const Type type = shift ? ieee::selfShift(toString(operation), left, where)
                            : ieee::selfArithmetic(toString(operation), left,
                                                   eval.selfType(assign.right), where);
    const int width = std::max(type.packedElementWidth(), target.packedElementWidth());
    const bool sign = isSigned(type);
    const auto a = current.toBitVectorValue().resized(width, sign);
    if (shift) {
        const uint64_t amount = shiftAmount(eval.selfValue(assign.right));
        const bool leftShift = operation == SyntaxKind::LogicalShiftLeftExpression ||
                               operation == SyntaxKind::ArithmeticShiftLeftExpression;
        return convertConstantToType(bitsToConstant(
            leftShift ? a.shl(amount) : a.shr(amount, operation == SyntaxKind::ArithmeticShiftRightExpression && sign),
            Type::makeInteger(width, sign)), target, where);
    }
    const auto b = eval.at(assign.right, width, sign);
    return convertConstantToType(bitsToConstant(arithmeticValue(operation, a, b, width, sign, where),
                                                Type::makeInteger(width, sign)), target, where);
}

static std::optional<CasezItemPattern> constantCasePattern(
        const ExpressionSyntax& item, slang::parsing::TokenKind keyword, bool inside,
        const SourceLoc& loc) {
    using slang::parsing::TokenKind;
    if (!inside && keyword == TokenKind::CaseKeyword) return std::nullopt;
    if (item.kind != SyntaxKind::IntegerVectorExpression) return std::nullopt;
    const auto& literal = item.as<IntegerVectorExpressionSyntax>();
    std::string digits(literal.value.rawText());
    if (digits.find_first_of("?zZxX") == std::string::npos) return std::nullopt;
    if (inside || keyword == TokenKind::CaseXKeyword) {
        std::replace(digits.begin(), digits.end(), 'x', '?');
        std::replace(digits.begin(), digits.end(), 'X', '?');
    }
    digits.erase(std::remove(digits.begin(), digits.end(), '_'), digits.end());
    const auto size = literal.size.rawText();
    return parseCasezItemPattern(digits, literalBaseRadix(literal.base.rawText(), loc),
        size.empty() ? std::nullopt : std::optional(parseLiteralSize(size, loc)), loc);
}

const SyntaxNode* selectConstantCaseClause(const CaseStatementSyntax& node,
        const ParameterContext& params, const PackageRegistry& registry, const ConstScope& scope,
        const slang::SourceManager& sm) {
    using slang::parsing::TokenKind;
    const auto modifier = node.matchesOrInside.kind;
    if (modifier == TokenKind::MatchesKeyword) {
        throw CompilerError("case matches is not supported in constant functions",
                            resolveSourceLoc(node, sm));
    }

    const bool inside = modifier == TokenKind::InsideKeyword;
    const ConstEvaluator eval(params, &registry, scope, &sm);
    const auto at = resolveSourceLoc(node, sm);
    const Type selectorType = eval.selfType(node.expr);
    Type shared = selectorType;

    struct Item {
        const ExpressionSyntax* expr;
        const SyntaxNode* clause;
        std::optional<CasezItemPattern> pattern;
    };
    std::vector<Item> items;
    const SyntaxNode* fallback = nullptr;
    for (const auto* item : node.items) {
        if (item->kind == SyntaxKind::DefaultCaseItem) {
            fallback = item->as<DefaultCaseItemSyntax>().clause;
            continue;
        }
        if (item->kind != SyntaxKind::StandardCaseItem) {
            throw CompilerError("Unsupported constant function case item", resolveSourceLoc(*item, sm));
        }
        const auto& arm = item->as<StandardCaseItemSyntax>();
        for (const auto* expr : arm.expressions) {
            auto pattern = constantCasePattern(*expr, node.caseKeyword.kind, inside,
                                              resolveSourceLoc(*expr, sm));
            if (!inside) {
                const Type itemType = pattern ? Type::makeInteger(pattern->width, false)
                                              : eval.selfType(expr);
                shared = ieee::compareContext("case", shared, itemType, at);
            }
            items.push_back({expr, arm.clause, std::move(pattern)});
        }
    }

    const auto selector = eval.at(node.expr, shared.packedElementWidth(), isSigned(shared));
    const auto keyAt = [&](const Type& context) {
        return selector.resized(selector.width(), isSigned(context))
                       .resized(context.packedElementWidth(), isSigned(context));
    };
    for (const auto& item : items) {
        if (inside && item.expr->kind == SyntaxKind::ValueRangeExpression) {
            const auto& range = item.expr->as<ValueRangeExpressionSyntax>();
            if (range.op.kind != TokenKind::Colon) {
                throw CompilerError("Unsupported constant function case inside range",
                                    resolveSourceLoc(range, sm));
            }
            const auto context = ieee::compareContext("case inside", selectorType,
                ieee::compareContext("case inside", eval.selfType(range.left),
                                     eval.selfType(range.right), at), at);
            const bool sign = isSigned(context);
            const auto key = keyAt(context);
            const auto low = eval.at(range.left, context.packedElementWidth(), sign);
            const auto high = eval.at(range.right, context.packedElementWidth(), sign);
            if (sign ? !key.signedLt(low) && !high.signedLt(key)
                     : !key.unsignedLt(low) && !high.unsignedLt(key)) return item.clause;
        } else if (item.pattern) {
            const auto& pattern = *item.pattern;
            const int width = std::max(selector.width(), pattern.width);
            auto mask = pattern.wildcard_mask.resized(width, false);
            for (int i = pattern.fill_from; i > 0 && i < width; ++i) mask.setBit(i, true);
            const auto key = keyAt(Type::makeInteger(width, false));
            if (key.bitwiseXor(pattern.value.resized(width, false))
                   .bitwiseAnd(mask.bitwiseNot()).isZero()) return item.clause;
        } else {
            const auto context = inside ? ieee::compareContext("case inside", selectorType,
                                                              eval.selfType(item.expr), at)
                                        : shared;
            if (keyAt(context).eq(eval.at(item.expr, context.packedElementWidth(), isSigned(context)))) {
                return item.clause;
            }
        }
    }
    return fallback;
}

Type constantSelfType(const ExpressionSyntax* expr, const ParameterContext& ctx,
                      const PackageRegistry* pkgRegistry, const ConstScope& scope,
                      const slang::SourceManager* sm) {
    return ConstEvaluator(ctx, pkgRegistry, scope, sm).selfType(expr);
}

std::optional<ConstantValue> evaluateUnpackedConstant(const ExpressionSyntax* expr,
                                                      const ParameterContext& ctx,
                                                      const PackageRegistry* pkgRegistry,
                                                      const ConstScope& scope,
                                                      const slang::SourceManager* sm) {
    return ConstEvaluator(ctx, pkgRegistry, scope, sm).aggregateValue(expr);
}

ConstantValue evaluateConstant(const ExpressionSyntax* expr, const std::optional<Type>& context,
                               const ParameterContext& ctx, const PackageRegistry* pkgRegistry,
                               const ConstScope& scope, const slang::SourceManager* sm) {
    const ConstEvaluator evaluator(ctx, pkgRegistry, scope, sm);
    const BitVectorValue bits = evaluateBits(expr, context, evaluator, sm);
    return bitsToConstant(bits, Type::makeInteger(bits.width(), bits.isSigned()));
}

BitVectorValue evaluateConstantAt(const ExpressionSyntax* expr, int width, bool isSigned,
                                  const ParameterContext& ctx, const PackageRegistry* pkgRegistry,
                                  const ConstScope& scope, const slang::SourceManager* sm) {
    if (width <= 0) {
        throwConstantError("[BUG] constant evaluation context has no width",
                           constantExprLoc(expr, sm));
    }
    const ConstEvaluator evaluator(ctx, pkgRegistry, scope, sm);
    const Type self = evaluator.selfType(expr);
    return evaluator.at(expr, std::max(width, self.packedElementWidth()), isSigned).resized(width, isSigned);
}

// The int64 view of a self-determined constant. A signed value must fit int64_t; an unsigned
// value's bits above 63 must be zero, and its low 64 bits are returned as a two's-complement
// pattern (64'hFFFF_FFFF_0000_0000 round-trips). Anything else is a located CompilerError, not
// NotConstant: the value is a constant, so a probe site must not take it as a dynamic one.
int64_t evaluateConstantExpr(const ExpressionSyntax* expr, const ParameterContext& ctx,
                             const PackageRegistry* pkgRegistry, const ConstScope& scope,
                             const slang::SourceManager* sm, std::source_location caller) {
    if (!expr) {
        throwConstantError(
            std::string("Cannot evaluate null expression (called from ") +
            caller.file_name() + ":" + std::to_string(caller.line()) + ")");
    }
    const ExpressionSyntax* stripped = expr;
    while (stripped->kind == SyntaxKind::ParenthesizedExpression) {
        stripped = stripped->as<ParenthesizedExpressionSyntax>().expression;
    }
    if (stripped->kind == SyntaxKind::UnbasedUnsizedLiteralExpression) {
        // A bare '0 / '1 keeps its legacy int64 fill (0 / -1) until its callers take a
        // context type (T3a.4d).
        const auto text = stripped->as<LiteralExpressionSyntax>().literal.rawText();
        const char ch = text.size() > 1 ? text[1] : '0';
        if (ch == '0') return 0;
        if (ch == '1') return -1;
    }
    const ConstEvaluator evaluator(ctx, pkgRegistry, scope, sm);
    const BitVectorValue bits = evaluateBits(expr, std::nullopt, evaluator, sm);
    const int width = bits.width();
    if (bits.isSigned()) {
        const bool negative = width > 0 && bits.getBit(width - 1);
        for (int bit = 63; bit < width; ++bit) {
            if (bits.getBit(bit) != negative) {
                throwConstantError(std::format("Constant value does not fit in int64_t ({}-bit signed)",
                                             width),
                                 constantExprLoc(expr, sm));
            }
        }
        uint64_t raw = bits.lowU64();
        if (negative && width < 64) raw |= ~uint64_t{0} << width;
        return static_cast<int64_t>(raw);
    }
    for (int bit = 64; bit < width; ++bit) {
        if (bits.getBit(bit)) {
            throwConstantError(std::format("Constant value 'h{} does not fit in 64 bits",
                                         bits.toHexString()),
                             constantExprLoc(expr, sm));
        }
    }
    return static_cast<int64_t>(bits.lowU64());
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
        throw CompilerError(error.what(), resolveSourceLoc(*expr, sm), error.notes);
    }
}

bool evaluateConstantCondition(const ExpressionSyntax* expr, const ParameterContext& ctx,
                               const slang::SourceManager& sm,
                               const slang::syntax::SyntaxNode& contextNode,
                               const PackageRegistry* pkgRegistry, const ConstScope& scope) {
    if (!expr) {
        throwConstantError("Cannot evaluate null expression", resolveSourceLoc(contextNode, sm));
    }
    try {
        return !evaluateConstant(expr, std::nullopt, ctx, pkgRegistry, scope, &sm)
                    .toBitVectorValue()
                    .isZero();
    } catch (const NotConstant& error) {
        if (error.loc) throw;
        throw NotConstant(error.what(), resolveSourceLoc(*expr, sm));
    } catch (const CompilerError& error) {
        if (error.loc) throw;
        throw CompilerError(error.what(), resolveSourceLoc(*expr, sm), error.notes);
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

// `'{default: expr}` reaching a member or element that is itself an unpacked struct: `expr` is the
// whole value when it has that struct type (or is a pattern); otherwise every leaf takes it (IEEE
// 1800-2023 10.9.2), one value per leaf, at the leaf's own type.
static ConstantValue evaluateAggregateDefault(const ExpressionSyntax* defaultExpr,
                                           const Type& structType,
                                           const ParameterContext& ctx,
                                           const PackageRegistry& pkgRegistry,
                                           const ConstScope& scope,
                                           const slang::SourceManager& sm) {
    if (defaultExpr->kind == SyntaxKind::AssignmentPatternExpression ||
        (!structType.isUnpackedStruct() && !structType.hasUnpackedDimensions())) {
        return evaluateConstantValue(defaultExpr, structType, ctx, pkgRegistry, scope, sm);
    }
    if (auto value = evaluateUnpackedConstant(defaultExpr, ctx, &pkgRegistry, scope, &sm);
        value && sameAggregateStructTypedefShape(value->type(), structType)) {
        return *value;
    }
    if (structType.hasUnpackedDimensions()) {
        auto element = evaluateAggregateDefault(defaultExpr, structType.arrayElementType(),
                                                ctx, pkgRegistry, scope, sm);
        return ConstantValue::array(
            structType, std::vector<ConstantValue>(indexRange(structType).size(), element));
    }
    std::map<std::string, ConstantValue> values;
    for (const auto& field : structType.structInfo().fields.values()) {
        values.emplace(field.name,
                       evaluateAggregateDefault(defaultExpr, field.type, ctx, pkgRegistry, scope, sm));
    }
    return ConstantValue::namedStruct(structType, std::move(values));
}

bool scalarVectorConstantArrayMatch(const Type& lhs, const Type& rhs) {
    if (!lhs.hasUnpackedDimensions() || !rhs.hasUnpackedDimensions() ||
        lhs.baseKind() != TypeKind::Integer || rhs.baseKind() != TypeKind::Integer ||
        lhs.packedElementWidth() != 1 || rhs.packedElementWidth() != 1 ||
        isSigned(lhs) != isSigned(rhs)) return false;
    const auto left = lhs.packedRanges();
    const auto right = rhs.packedRanges();
    const std::vector<Dimension> singleton{{0, 0}};
    return (left.empty() && right == singleton) || (right.empty() && left == singleton);
}

// IEEE 1800-2023 10.7 / 10.8: `value` converted to the declared type `target`. An integral
// value (bit vector, packed aggregate, enum) is truncated, or extended by the SOURCE's
// signedness, and the result has the target's type. An enum target takes an integral value or
// a member of the same enum (another enum type is an error). An unpacked struct or array
// target takes only an aggregate of the same shape and struct type. A packed struct target
// takes an aggregate of the same struct type as is. A real value is kept. Anything else
// throws a CompilerError at `loc`.
ConstantValue convertConstantToType(const ConstantValue& value, const Type& target,
                                    const std::optional<SourceLoc>& loc) {
    if (value.isReal()) return value;
    const Type& given = value.type();
    if (target.isEnum() && given.isEnum() &&
        given.enumInfo().type_name != target.enumInfo().type_name) {
        throwConstantError("enum '" + given.enumInfo().type_name + "' cannot be assigned to enum '" +
                               target.enumInfo().type_name +
                               "'; an explicit cast is required (IEEE 1800-2023 6.19.3)",
                           loc);
    }
    const bool packedTarget = !target.hasUnpackedDimensions() &&
                              !(target.hasStructBase() && !target.hasPackedStructBase());
    if (!packedTarget) {
        bool same = value.isAggregate() && given.hasStructBase() == target.hasStructBase() &&
                    given.unpackedRanges().size() == target.unpackedRanges().size() &&
                    (given.packedRanges() == target.packedRanges() ||
                     scalarVectorConstantArrayMatch(given, target));
        for (size_t i = 0; same && i < given.unpackedRanges().size(); ++i) {
            same = given.unpackedRanges()[i].size() == target.unpackedRanges()[i].size();
        }
        if (same && target.hasStructBase()) {
            same = given.structInfo().type_identity == target.structInfo().type_identity;
        } else if (same) {
            same = given.baseKind() == target.baseKind() && given.packedElementWidth() == target.packedElementWidth();
        }
        if (!same) {
            throwConstantError(std::string(value.isAggregate() ? "an aggregate of another type"
                                                               : "an integral value") +
                                   " cannot be assigned to " + describeOperandType(&target) +
                                   " (IEEE 1800-2023 10.9)",
                               loc);
        }
        if (target.hasUnpackedDimensions() &&
            (given.unpackedRanges() != target.unpackedRanges() ||
             given.packedRanges() != target.packedRanges())) {
            std::vector<ConstantValue> elements;
            const Type elementType = target.arrayElementType();
            for (const auto& element : value.asAggregate().elements) {
                elements.push_back(convertConstantToType(element, elementType, loc));
            }
            return ConstantValue::array(target, std::move(elements));
        }
        return value;
    }
    if (value.isAggregate() && target.hasStructBase()) {
        if (!given.hasStructBase() || given.structInfo().type_identity != target.structInfo().type_identity) {
            throwConstantError("an aggregate of another type cannot be assigned to " +
                                   describeOperandType(&target) + " (IEEE 1800-2023 10.9)",
                               loc);
        }
        if (given.packedRanges() != target.packedRanges() &&
            sameAggregateStructTypedefShape(given, target, true)) {
            // A one-element range of a struct array is also a single struct.
            if (given.packedRanges().size() > target.packedRanges().size()) {
                return convertConstantToType(value.element(0), target, loc);
            }
            if (given.packedRanges().size() < target.packedRanges().size()) {
                return ConstantValue::aggregate(target, {value});
            }
            return ConstantValue::aggregate(target, value.asAggregate().elements);
        }
        return value;
    }
    try {
        return ConstantValue::resizedBits(value.flattenToBits(), target);
    } catch (const CompilerError& error) {
        if (error.loc) throw;
        throwConstantError(std::string("a value cannot be converted to its declared type: ") +
                               error.what(),
                           loc);
    }
}

ConstantValue namedConstantValue(const ExpressionSyntax* expr,
                                 const ParameterContext& ctx,
                                 const PackageRegistry& pkgRegistry,
                                 const ConstScope& scope,
                                 const slang::SourceManager& sm) {

    std::string what;
    return ConstEvaluator(ctx, &pkgRegistry, scope, &sm).namedConstant(expr, what);
}

static std::vector<const ExpressionSyntax*> replicatedPatternItems(
        const ReplicatedAssignmentPatternSyntax& pattern, size_t targetCount,
        const ParameterContext& params, const PackageRegistry& registry, const ConstScope& scope,
        const slang::SourceManager& sm) {
    const auto count = evaluateConstantExpr(pattern.countExpr, params, &registry,
        scope.frame ? scope.withoutFunctionCalls() : scope, &sm);
    const size_t items = pattern.items.size();
    if (count <= 0 || items == 0 || targetCount % items != 0 ||
        static_cast<uint64_t>(count) != targetCount / items) {
        throw CompilerError("Replicated assignment pattern item count does not match its declared type",
                            resolveSourceLoc(pattern, sm));
    }
    std::vector<const ExpressionSyntax*> result;
    result.reserve(targetCount);
    for (int64_t i = 0; i < count; ++i) {
        for (const auto* item : pattern.items) result.push_back(item);
    }
    return result;
}

static ConstantValue convertUnpackedArrayConstant(const ConstantValue& value, const Type& target,
                                                  const std::optional<SourceLoc>& loc) {
    if (!target.hasUnpackedDimensions()) {
        if (target.isUnpackedStruct()) return convertConstantToType(value, target, loc);
        return ConstantValue::resizedBits(value.flattenToBits(), target);
    }
    const Type elementType = target.arrayElementType();
    std::vector<ConstantValue> elements;
    for (const auto& element : value.asAggregate().elements) {
        elements.push_back(convertUnpackedArrayConstant(element, elementType, loc));
    }
    return ConstantValue::array(target, std::move(elements));
}

static ConstantValue evaluateConstantValueImpl(const ExpressionSyntax* expr,
                                           const Type& expectedType,
                                           const ParameterContext& ctx,
                                           const PackageRegistry& pkgRegistry,
                                    const ConstScope& callerScope,
                                    const slang::SourceManager& sm,
                                    bool usePatternPrefix) {
    ConstantBudget budget;
    ConstScope scope = callerScope;
    if (!scope.budget) scope.budget = &budget;
    if (!expr) throwConstantError("Cannot evaluate null constant expression");
    if (expr->kind == SyntaxKind::InvocationExpression) {
        const auto& invocation = expr->as<InvocationExpressionSyntax>();
        if (invocation.left->kind != SyntaxKind::SystemName) {
            return convertConstantToType(
                evaluateConstantFunction(invocation, ctx, &pkgRegistry, scope, &sm),
                expectedType, resolveSourceLoc(*expr, sm));
        }
    }
    if (expectedType.isUnpackedStruct() && expr->kind != SyntaxKind::ParenthesizedExpression &&
        expr->kind != SyntaxKind::AssignmentPatternExpression) {
        const ConstEvaluator evaluator(ctx, &pkgRegistry, scope, &sm);
        auto value = evaluator.aggregateValue(expr);
        if (value && sameAggregateStructTypedefShape(value->type(), expectedType)) return *value;
        if (!value) (void)evaluator.selfType(expr);  // rejects what is not a constant
        throwConstantError((value ? "a value of another type" : "an integral value") +
                               std::string(" cannot initialize ") +
                               describeOperandType(&expectedType) + " (IEEE 1800-2023 7.2.1)",
                           resolveSourceLoc(*expr, sm));
    }
    switch (expr->kind) {
        case SyntaxKind::IdentifierName:
        case SyntaxKind::ScopedName:
        case SyntaxKind::MemberAccessExpression:
        case SyntaxKind::IdentifierSelectName:
        case SyntaxKind::ElementSelectExpression:
            return convertConstantToType(namedConstantValue(expr, ctx, pkgRegistry, scope, sm),
                                         expectedType, resolveSourceLoc(*expr, sm));
        case SyntaxKind::UnbasedUnsizedLiteralExpression: {
            const auto& literal = expr->as<LiteralExpressionSyntax>();
            const auto text = literal.literal.rawText();
            if (text != "'0" && text != "'1") {
                throwConstantError("x/z literals are not supported in constant expressions",
                                   resolveSourceLoc(*expr, sm));
            }
            return ConstantValue::fill(expectedType, text.size() > 1 && text[1] == '1');
        }
        case SyntaxKind::IntegerLiteralExpression:
        case SyntaxKind::IntegerVectorExpression:
            return ConstantValue::resizedBits(parseIntegerLiteral(*expr, &sm), expectedType);
        case SyntaxKind::StringLiteralExpression: {
            const auto& literal = expr->as<LiteralExpressionSyntax>();
            return lowerStringLiteralConstant(literal.literal.rawText(), expectedType);
        }
        case SyntaxKind::ConcatenationExpression:
        case SyntaxKind::MultipleConcatenationExpression: {
            const ConstEvaluator evaluator(ctx, &pkgRegistry, scope, &sm);
            if (expectedType.hasUnpackedDimensions()) {
                const auto loc = resolveSourceLoc(*expr, sm);
                if (expr->kind == SyntaxKind::MultipleConcatenationExpression) {
                    throwConstantError("Unpacked array concatenation cannot use replication", loc);
                }
                const Type elementType = expectedType.arrayElementType();
                std::vector<ConstantValue> elements;
                for (const auto* item : expr->as<ConcatenationExpressionSyntax>().expressions) {
                    const auto itemLoc = resolveSourceLoc(*item, sm);
                    const auto aggregate = evaluator.aggregateValue(item);
                    if (!aggregate) {
                        const Type type = evaluator.selfType(item);
                        if (!elementType.hasUnpackedDimensions() && !elementType.isUnpackedStruct()) {
                            elements.push_back(convertConstantToType(
                                bitsToConstant(evaluator.at(item, type.packedElementWidth(), isSigned(type)), type),
                                elementType, itemLoc));
                            continue;
                        }
                    } else if (concatElementCompatible(aggregate->type(), elementType)) {
                        elements.push_back(convertConstantToType(*aggregate, elementType, itemLoc));
                        continue;
                    } else if (aggregate->type().hasUnpackedDimensions() &&
                               concatElementCompatible(aggregate->type().arrayElementType(), elementType)) {
                        for (const auto& element : aggregate->asAggregate().elements) {
                            elements.push_back(convertConstantToType(element, elementType, itemLoc));
                        }
                        continue;
                    }
                    throwConstantError("Incompatible unpacked array concatenation item", itemLoc);
                }
                if (elements.size() != static_cast<size_t>(indexRange(expectedType).size())) {
                    throwConstantError("Unpacked array concatenation element count does not match its type",
                                       loc);
                }
                return ConstantValue::array(expectedType, std::move(elements));
            }
            // The concatenation's self value (ConstEvaluator: items self-determined), then
            // zero-extended or truncated to the expected type.
            const BitVectorValue bits = evaluator.selfValue(expr);
            return ConstantValue::resizedBits(
                bitsToConstant(bits, Type::makeInteger(bits.width(), false)), expectedType);
        }
        case SyntaxKind::AssignmentPatternExpression: {
            const auto& assignment = expr->as<AssignmentPatternExpressionSyntax>();
            if (usePatternPrefix && assignment.type) {
                const Type explicitType = resolveType(*assignment.type, ctx, scope, &pkgRegistry, &sm);
                const auto loc = resolveSourceLoc(*expr, sm);
                const bool array = expectedType.hasUnpackedDimensions() || explicitType.hasUnpackedDimensions();
                if ((array && !equivalentUnpackedArrayAssignmentTypes(explicitType, expectedType)) ||
                    (!array && (expectedType.isUnpackedStruct() || explicitType.isUnpackedStruct()) &&
                     !sameAggregateStructTypedefShape(explicitType, expectedType))) {
                    throwConstantError("assignment pattern prefix does not match the target type",
                                       loc);
                }
                const auto value = evaluateConstantValueImpl(expr, explicitType, ctx, pkgRegistry, scope, sm, false);
                if (array) return convertUnpackedArrayConstant(value, expectedType, loc);
                if (expectedType.isUnpackedStruct() ||
                    (value.isAggregate() && sameAggregateStructTypedefShape(explicitType, expectedType) &&
                     isSigned(explicitType) == isSigned(expectedType))) {
                    return convertConstantToType(value, expectedType, loc);
                }
                return convertConstantToType(value.flattenToBits(), expectedType, loc);
            }
            if (expectedType.usesElementLeaves()) {
                // Unpacked array, or packed array of structs (elements are
                // struct constants, first item in the most significant slot).
                const Type elementType = expectedType.arrayElementType();
                const auto dim = indexRange(expectedType);
                if (assignment.pattern->kind == SyntaxKind::StructuredAssignmentPattern) {
                    const auto& pattern = assignment.pattern->as<StructuredAssignmentPatternSyntax>();
                    const auto loc = resolveSourceLoc(*expr, sm);
                    std::map<int64_t, const ExpressionSyntax*> indexed;
                    const ExpressionSyntax* defaultExpr = nullptr;
                    for (const auto* item : pattern.items) {
                        if (item->key->kind == SyntaxKind::DefaultPatternKeyExpression) {
                            if (defaultExpr) throwConstantError("Assignment pattern has multiple default keys", loc);
                            defaultExpr = item->expr;
                            continue;
                        }
                        const int64_t index = evaluateConstantExpr(item->key, ctx, sm, *item->key,
                                                                    &pkgRegistry, scope);
                        if (index < std::min(dim.left, dim.right) || index > std::max(dim.left, dim.right)) {
                            throwConstantError(std::format("Assignment pattern index {} is out of bounds", index), loc);
                        }
                        if (!indexed.emplace(index, item->expr).second) {
                            throwConstantError(std::format("Assignment pattern has multiple keys for index {}", index), loc);
                        }
                    }
                    std::optional<ConstantValue> defaultValue;
                    std::vector<ConstantValue> values;
                    const int64_t step = dim.left <= dim.right ? 1 : -1;
                    for (int64_t index = dim.left;; index += step) {
                        if (auto it = indexed.find(index); it != indexed.end()) {
                            values.push_back(evaluateConstantValue(it->second, elementType, ctx,
                                                                   pkgRegistry, scope, sm));
                        } else {
                            if (!defaultExpr) {
                                throwConstantError(std::format("Assignment pattern does not cover index {}", index), loc);
                            }
                            if (!defaultValue) {
                                defaultValue = evaluateAggregateDefault(defaultExpr, elementType, ctx,
                                                                        pkgRegistry, scope, sm);
                            }
                            values.push_back(*defaultValue);
                        }
                        if (index == dim.right) break;
                    }
                    return ConstantValue::array(expectedType, std::move(values));
                }
                if (assignment.pattern->kind == SyntaxKind::ReplicatedAssignmentPattern) {
                    const auto items = replicatedPatternItems(
                        assignment.pattern->as<ReplicatedAssignmentPatternSyntax>(), dim.size(),
                        ctx, pkgRegistry, scope, sm);
                    std::vector<ConstantValue> values;
                    values.reserve(items.size());
                    for (const auto* item : items) {
                        values.push_back(evaluateConstantValue(item, elementType, ctx,
                                                               pkgRegistry, scope, sm));
                    }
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
            if (!expectedType.hasStructBase() && expectedType.hasPackedDimensions()) {
                // Packed array, e.g. `logic [15:0][3:0] P = '{a, b, ...}`: one
                // item per element of the outermost packed dimension, first
                // item in the most significant slot. That is bit-for-bit the
                // concatenation {a, b, ...} at the element width.
                const auto dim = expectedType.withoutUnpackedDimensions().outerRange();
                const int count = dim.size();
                if (count <= 0 || expectedType.packedElementWidth() % count != 0) {
                    throwConstantError(
                        "Packed array width is not a multiple of its outer dimension",
                        resolveSourceLoc(*expr, sm));
                }
                const Type elementType = expectedType.arrayElementType();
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
                } else if (assignment.pattern->kind == SyntaxKind::ReplicatedAssignmentPattern) {
                    const auto items = replicatedPatternItems(
                        assignment.pattern->as<ReplicatedAssignmentPatternSyntax>(), count,
                        ctx, pkgRegistry, scope, sm);
                    values.reserve(items.size());
                    for (const auto* item : items) {
                        values.push_back(evaluateConstantValue(item, elementType, ctx,
                                                               pkgRegistry, scope, sm));
                    }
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
            if (!expectedType.hasStructBase()) {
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
                        pattern.items[i], fields[i].type, ctx, pkgRegistry, scope, sm));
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
                for (const auto& field : expectedType.structInfo().fields.values()) {
                    auto it = expressions.find(field.name);
                    const ExpressionSyntax* fieldExpr =
                        it != expressions.end() ? it->second : defaultExpr;
                    if (!fieldExpr) {
                        throwConstantError(
                            "Struct assignment pattern is missing field: " + field.name,
                            resolveSourceLoc(*expr, sm));
                    }
                    // Only `default:` descends into an unpacked struct member; an explicit item
                    // must be a value of that member's type.
                    const bool descend = it == expressions.end() &&
                        (field.type.isUnpackedStruct() || field.type.hasUnpackedDimensions());
                    values.emplace(
                        field.name,
                        descend ? evaluateAggregateDefault(fieldExpr, field.type, ctx, pkgRegistry,
                                                        scope, sm)
                                : evaluateConstantValue(fieldExpr, field.type, ctx, pkgRegistry,
                                                        scope, sm));
                    if (it != expressions.end()) expressions.erase(it);
                }
                if (!expressions.empty()) {
                    throwConstantError(
                        "Unknown field in struct assignment pattern: " + expressions.begin()->first,
                        resolveSourceLoc(*expr, sm));
                }
                return ConstantValue::namedStruct(expectedType, std::move(values));
            }
            const auto& fields = expectedType.structInfo().fields;
            const auto items = replicatedPatternItems(
                assignment.pattern->as<ReplicatedAssignmentPatternSyntax>(), fields.size(),
                ctx, pkgRegistry, scope, sm);
            std::vector<ConstantValue> values;
            values.reserve(fields.size());
            for (size_t i = 0; i < fields.size(); ++i) {
                values.push_back(evaluateConstantValue(items[i], fields[i].type, ctx,
                                                       pkgRegistry, scope, sm));
            }
            return ConstantValue::orderedStruct(expectedType, std::move(values));
        }
        case SyntaxKind::ParenthesizedExpression:
            return evaluateConstantValue(
                expr->as<ParenthesizedExpressionSyntax>().expression, expectedType, ctx, pkgRegistry, scope, sm);
        default:
            break;
    }
    if (expectedType.hasUnpackedDimensions()) {
        const ConstEvaluator evaluator(ctx, &pkgRegistry, scope, &sm);
        if (auto value = evaluator.aggregateValue(expr, &expectedType)) {
            const auto loc = resolveSourceLoc(*expr, sm);
            if (value->type().hasUnpackedDimensions() && hasExplicitAggregateArm(expr)) {
                if (!equivalentUnpackedArrayAssignmentTypes(value->type(), expectedType)) {
                    throwConstantError(expr->kind == SyntaxKind::CastExpression
                                           ? "unpacked array cast does not match the target type"
                                           : "unpacked array conditional does not match the target type", loc);
                }
                if (expr->kind == SyntaxKind::CastExpression) {
                    return convertUnpackedArrayConstant(*value, expectedType, loc);
                }
            }
            return convertConstantToType(*value, expectedType, loc);
        }
        throwConstantError(
            "Unsupported aggregate package constant expression: " +
            std::string(toString(expr->kind)),
            resolveSourceLoc(*expr, sm));
    }
    if (expectedType.packedElementWidth() <= 0) {
        throwConstantError("Integral constant type must have a positive width");
    }
    // Assignment context: the declared type (IEEE 1800-2023 §11.6.1).
    const ConstantValue flat = evaluateConstant(
        expr, Type::makeInteger(expectedType.packedElementWidth(), expectedType.integralSigned()), ctx,
        &pkgRegistry, scope, &sm);
    return ConstantValue::bitWords(expectedType, flat.asBits().words);
}


ConstantValue evaluateConstantValue(const ExpressionSyntax* expr,
                                    const Type& expectedType,
                                    const ParameterContext& ctx,
                                    const PackageRegistry& pkgRegistry,
                                    const ConstScope& scope,
                                    const slang::SourceManager& sm) {
    return evaluateConstantValueImpl(expr, expectedType, ctx, pkgRegistry, scope, sm, true);
}

// Evaluate the next genvar value from a for-loop iteration expression.
// Supports: i = expr, i++, i--, ++i, --i
ConstantValue evaluateStepExpr(
        const ExpressionSyntax* iterExpr,
        const std::string& loopVar,
        const Type& varType,
        const ParameterContext& ctx,
        const PackageRegistry* pkgRegistry,
        const ConstScope& scope,
        const slang::SourceManager* sm) {
    const auto step = [&](bool increment) {
        auto it = ctx.values.find(loopVar);
        if (it == ctx.values.end()) {
            throwConstantError("Loop variable '" + loopVar + "' not found in context during " +
                                   (increment ? "increment" : "decrement"),
                               constantExprLoc(iterExpr, sm));
        }
        const BitVectorValue current =
            it->second.toBitVectorValue().resized(varType.packedElementWidth(), varType.integralSigned());
        const BitVectorValue one = BitVectorValue::fromU64(1, varType.packedElementWidth(), varType.integralSigned());
        const BitVectorValue next = increment ? current.add(one) : current.sub(one);
        return bitsToConstant(next.resized(varType.packedElementWidth(), varType.integralSigned()), varType);
    };
    switch (iterExpr->kind) {
        case SyntaxKind::AssignmentExpression: {
            auto& assign = iterExpr->as<BinaryExpressionSyntax>();
            return bitsToConstant(
                evaluateConstant(assign.right, varType, ctx, pkgRegistry, scope, sm)
                    .toBitVectorValue(),
                varType);
        }
        case SyntaxKind::PostincrementExpression:
        case SyntaxKind::UnaryPreincrementExpression:
            return step(true);
        case SyntaxKind::PostdecrementExpression:
        case SyntaxKind::UnaryPredecrementExpression:
            return step(false);
        default:
            throwConstantError(
                "Unsupported loop step expression: " + std::string(toString(iterExpr->kind)),
                constantExprLoc(iterExpr, sm));
    }
}

void LoopUnrollGuard::enter(const ConstantValue& value) {
    const BitVectorValue bits = value.toBitVectorValue();
    if (!seen_.insert(bits.toHexString()).second) {
        throwConstantError(std::format(
            "Loop never terminates: loop variable '{}' repeats the value {}", loopVar_,
            bits.toDecimalString()), loc_);
    }
    if (seen_.size() > static_cast<size_t>(kMaxIterations)) {
        throwConstantError(std::format(
            "Loop over '{}' exceeds the unroll limit of {} iterations (resource limit)", loopVar_,
            kMaxIterations), loc_);
    }
}

namespace {

void flattenConstantLeavesImpl(const ConstantValue& value,
                               const Type& type,
                               const std::optional<SourceLoc>& loc,
                               std::vector<BitVectorValue>& out) {
    if (type.usesElementLeaves()) {
        const Type elem = type.arrayElementType();
        const auto dim = indexRange(type);
        const size_t count =
            static_cast<size_t>(std::abs(dim.right - dim.left)) + 1;
        if (value.isBits() && type.hasPackedStructBase() && !type.hasUnpackedDimensions()) {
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
    if (type.hasStructBase()) {
        const auto& fields = type.structInfo().fields;
        if (value.isAggregate()) {
            const auto& elements = value.asAggregate().elements;
            if (elements.size() != fields.size()) {
                throwConstantError(
                    "Constant struct field count does not match its type", loc);
            }
            for (size_t i = 0; i < fields.size(); ++i) {
                flattenConstantLeavesImpl(elements[i], fields[i].type, loc, out);
            }
            return;
        }
        // Packed struct value stored as flat bits: slice per field, first
        // field at the MSB (packed struct layout).
        const BitVectorValue all = value.toBitVectorValue().resized(type.packedElementWidth(), false);
        int offset = type.packedElementWidth();
        for (const auto& field : fields.values()) {
            const int fieldWidth = field.type.packedElementWidth();
            offset -= fieldWidth;
            if (offset < 0 || fieldWidth <= 0) {
                throwConstantError(
                    "Unsupported packed struct constant layout", loc);
            }
            const auto words = all.slice(offset + fieldWidth - 1, offset).words();
            flattenConstantLeavesImpl(
                ConstantValue::bitWords(field.type,
                                        std::vector<uint64_t>(words.begin(), words.end())),
                field.type, loc, out);
        }
        return;
    }
    const ConstantValue flat =
        (value.isAggregate() && value.type().hasPackedStructBase()) ? value.flattenToBits() : value;
    if (!flat.isBits() || type.packedElementWidth() <= 0) {
        throwConstantError("constant leaf value is not a bit-vector constant", loc);
    }
    // The value's bits zero-extended or truncated to the leaf, typed as the leaf.
    const BitVectorValue bits = flat.toBitVectorValue();
    out.push_back(bits.resized(bits.width(), false)
                      .resized(type.packedElementWidth(), false)
                      .resized(type.packedElementWidth(), isSigned(type)));
}

} // namespace

std::vector<BitVectorValue> flattenConstantToLeaves(const ConstantValue& value,
                                                    const Type& type,
                                                    const std::optional<SourceLoc>& loc) {
    std::vector<BitVectorValue> out;
    flattenConstantLeavesImpl(value, type, loc, out);
    return out;
}

} // namespace mate
