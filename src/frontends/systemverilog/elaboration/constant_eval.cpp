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
#include "slang/syntax/SyntaxVisitor.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <exception>
#include <format>
#include <functional>
#include <limits>
#include <list>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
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
                                     const ExpressionSyntax* at,
                                     const std::unordered_map<const ExpressionSyntax*, int64_t>* quantities = nullptr) {
    const std::optional<SourceLoc> loc = constantExprLoc(at, sm);
    if (!selector) throwConstantError("Empty selector in constant expression", loc);
    if (selector->kind == SyntaxKind::BitSelect) {
        const auto& bit = selector->as<BitSelectSyntax>();
        const int64_t index = evaluateConstantExpr(bit.expr, ctx, pkgRegistry, scope, sm);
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
    const auto read = [&](const ExpressionSyntax* expr, const ConstScope& evalScope) {
        if (quantities) {
            if (auto it = quantities->find(expr); it != quantities->end()) return it->second;
        }
        return evaluateConstantExpr(expr, ctx, pkgRegistry, evalScope, sm);
    };
    const auto constantScope = scope.withoutInlineValues();
    const auto widthScope = scope.frame ? constantScope.withoutFunctionCalls() : constantScope;
    const auto& baseScope = kind == ConstSelectKind::Range ? widthScope : scope;
    if (type.usesElementLeaves() && type.hasUnpackedDimensions()) {
        const int64_t a = read(range.left, kind == ConstSelectKind::Range ? constantScope : scope);
        const int64_t b = read(range.right, constantScope);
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
    const int64_t a = read(range.left, baseScope);
    const int64_t b = read(range.right, widthScope);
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
    if (!equivalent(*lhs, *rhs)) {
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

struct ExpressionFacts {
    std::optional<Type> type;
    std::exception_ptr typeError;
    bool fill = false;
    bool constant = true;
    std::exception_ptr nonconstantOperand;
    const Symbol* symbol = nullptr;
    std::optional<int64_t> repeatCount;
    std::optional<Type> castOperandTarget;

    const Type& requireType() const {
        if (typeError) std::rethrow_exception(typeError);
        if (!type) throw std::logic_error("Expression analysis did not record a type or error");
        return *type;
    }

    void readOperand(const ExpressionFacts& operand) {
        constant &= operand.constant;
        if (!nonconstantOperand) nonconstantOperand = operand.nonconstantOperand;
    }
};

struct NestedExpressions : SyntaxVisitor<NestedExpressions> {
    std::function<void(const ExpressionSyntax&)> operand;
    void handle(const ExpressionSyntax& expression) { operand(expression); }
};

static bool needsExpressionTarget(const ExpressionSyntax& expression) {
    switch (expression.kind) {
        case SyntaxKind::ParenthesizedExpression:
            return needsExpressionTarget(*expression.as<ParenthesizedExpressionSyntax>().expression);
        case SyntaxKind::ConditionalExpression: {
            const auto& value = expression.as<ConditionalExpressionSyntax>();
            return needsExpressionTarget(*value.left) || needsExpressionTarget(*value.right);
        }
        case SyntaxKind::AssignmentPatternExpression:
            return !expression.as<AssignmentPatternExpressionSyntax>().type;
        case SyntaxKind::ConcatenationExpression:
            return true;
        default:
            return false;
    }
}

class ExpressionAnalysis {
public:
    const ExpressionFacts* find(const ExpressionSyntax* expr, const Type* target) const {
        const auto it = entries_.find(expr);
        if (it == entries_.end()) return nullptr;
        for (const auto& entry : it->second) {
            if (target ? entry.target && sameType(*target, *entry.target) : !entry.target) {
                return &entry.facts;
            }
        }
        return nullptr;
    }

    const ExpressionFacts& insert(const ExpressionSyntax* expr, const Type* target,
                                  ExpressionFacts facts) {
        auto& entries = entries_[expr];
        entries.push_back({target ? std::optional<Type>(*target) : std::nullopt, std::move(facts)});
        return entries.back().facts;
    }

private:
    struct Entry {
        std::optional<Type> target;
        ExpressionFacts facts;
    };
    // A default pattern item can be analyzed against several different member types.
    std::unordered_map<const ExpressionSyntax*, std::list<Entry>> entries_;
};

struct ExpressionBinding {
    const Symbol* symbol = nullptr;
    std::optional<Type> type;
    bool constant = false;
    std::exception_ptr missingValue;
};

// The frame and module bindings use the same lexical lookup. Only local values
// come from different storage (interpreter frame or current hardware bindings).
class ExpressionEnv {
public:
    ExpressionEnv(const ParameterContext& params, const PackageRegistry* packages,
                  const ConstScope& scope, const slang::SourceManager* sm)
        : params(params), packages(packages), scope(scope), sm(sm) {}

    ExpressionBinding lookup(const AccessRoot& root) const;

    const ParameterContext& params;
    const PackageRegistry* packages;
    ConstScope scope;
    const slang::SourceManager* sm;
};

static const ConstantValue* findPackageValue(const PackageEntry& package, const std::string& name) {
    if (auto member = package.enumMembers.find(name); member != package.enumMembers.end()) {
        return &member->second;
    }
    if (auto constant = package.constants.find(name); constant != package.constants.end()) {
        return &constant->second;
    }
    return nullptr;
}

// An interface member is declared as "base.member"; the indices of an interface array stay as
// steps of that name, or are dropped for a parameter, as in the builder's parseAccessPath.
static AccessPath constantAccessPath(const ExpressionSyntax& expr, const ParameterContext& params,
                                     const PackageRegistry* packages, const ConstScope& scope,
                                     const slang::SourceManager* sm) {
    AccessPath path = parseAccessPath(expr, sm);
    auto& root = path.root;
    if (!root.package.empty() || root.name.empty()) return path;
    const auto member = std::ranges::find(path.steps, AccessStep::Kind::Member, &AccessStep::kind);
    if (member == path.steps.end() || scope.symbols->lookup(scope.scope, root.name, root.loc)) return path;
    if (joinInterfaceArrayParameter(path, params, packages, scope, sm)) return path;
    std::string qualified = root.name + "." + member->member;
    if ((member == path.steps.begin() && params.values.contains(qualified)) ||
        scope.symbols->lookup(scope.scope, qualified, member->loc)) {
        root.name = std::move(qualified);
        root.loc = member->loc;
        path.steps.erase(member);
    }
    return path;
}

ExpressionBinding ExpressionEnv::lookup(const AccessRoot& root) const {
    ExpressionBinding binding;
    if (!root.package.empty()) {
        if (!packages) {
            binding.missingValue = std::make_exception_ptr(
                NotConstant("Package-qualified constant requires package registry", root.loc));
            return binding;
        }
        const auto package = packages->find(root.package);
        if (package == packages->end()) {
            throwConstantError("Unknown package: " + root.package, root.loc);
        }
        binding.symbol = scope.symbols->findPackageDeclaration(root.package, root.name);
        if (const auto* value = findPackageValue(package->second, root.name)) {
            binding.type = value->type();
            binding.constant = true;
        } else if (const auto type = package->second.namedTypes.find(root.name);
                   type != package->second.namedTypes.end()) {
            binding.type = type->second;
            binding.constant = true;
        } else if (binding.symbol) {
            binding.type = binding.symbol->type;
            binding.missingValue = std::make_exception_ptr(CompilerError(
                "Package constant " + root.package + "::" + root.name +
                    " must be defined before the constant function call", root.loc));
        } else {
            throwConstantError("Unknown package member: " + root.package + "::" + root.name, root.loc);
        }
        return binding;
    }

    const auto* symbol = scope.symbols->lookup(scope.scope, root.name, root.loc);
    if (!symbol) {
        if (auto value = params.values.find(root.name);
            root.name.find('.') != std::string::npos && value != params.values.end()) {
            binding.type = value->second.type();
            binding.constant = true;
            return binding;
        }
        throwConstantError("Parameter '" + root.name + "' not found in context", root.loc);
    }
    binding.symbol = symbol;
    binding.type = symbol->type;
    const auto& declaring = scope.symbols->scope(symbol->scope);
    const ConstantValue* value = nullptr;
    switch (symbol->kind) {
        case SymKind::Param:
        case SymKind::Localparam:
        case SymKind::Genvar:
        case SymKind::EnumMember:
        case SymKind::LoopVar:
            binding.constant = true;
            if (declaring.kind == ScopeKind::Package && packages) {
                value = findPackageValue(packages->at(declaring.package), root.name);
            } else if (auto it = params.values.find(root.name); it != params.values.end()) {
                value = &it->second;
            }
            break;
        case SymKind::SubroutineLocal:
            if (scope.frame) {
                const auto it = scope.frame->locals.find(symbol->id);
                if (it == scope.frame->locals.end()) {
                    throwConstantError("Local '" + root.name + "' is used before its declaration", root.loc);
                }
                binding.constant = true;
                value = &it->second;
            }
            break;
        case SymKind::Typedef:
            if (declaring.kind == ScopeKind::Package && packages) {
                const auto& types = packages->at(declaring.package).namedTypes;
                if (auto it = types.find(root.name); it != types.end()) binding.type = it->second;
            }
            binding.constant = true;
            return binding;
        case SymKind::Net:
        case SymKind::Var:
        case SymKind::Port:
        case SymKind::Flop:
        case SymKind::Function:
        case SymKind::Task:
            break;
    }
    if (value) {
        binding.type = value->type();
    } else if (scope.moduleConstantCall) {
        binding.missingValue = std::make_exception_ptr(CompilerError(
            "'" + root.name + "' is not a parameter, function or local (13.4.3)", root.loc));
    } else {
        binding.missingValue = std::make_exception_ptr(
            NotConstant("'" + root.name + "' is not a constant", root.loc));
    }
    return binding;
}

// IEEE 1800-2023 §11.6 / §11.8 constant evaluation over the syntax tree, in the two phases of
// the DFG builder's context chains: analyze() gives an expression's self-determined type, bottom-up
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

    const ExpressionFacts& analyze(const ExpressionSyntax* expr, const Type* target = nullptr) const;
    const Type& typeOf(const ExpressionSyntax* expr, const Type* target = nullptr) const;
    void requireConstant(const ExpressionSyntax* expr, const Type* target = nullptr) const;
    BitVectorValue at(const ExpressionSyntax* expr, int width, bool isSigned,
                      const Type* target = nullptr) const;
    bool insideItemMatches(const ExpressionSyntax& item, const Type& selectorType,
                           const BitVectorValue& selector,
                           const std::optional<CasezItemPattern>& pattern,
                           const std::optional<SourceLoc>& at) const;
    BitVectorValue selfValue(const ExpressionSyntax* expr) const {
        const Type type = typeOf(expr);
        return at(expr, type.packedElementWidth(), isSigned(type));
    }
    // The value of an expression of unpacked struct (or unpacked array) type: a name, a cast, a
    // call, a pattern, or a `?:` of those; nullopt for any other expression.
    std::optional<ConstantValue> aggregateValue(const ExpressionSyntax* expr,
                                                const Type* patternType = nullptr) const;
    ConstantValue namedConstant(const ExpressionSyntax* expr, std::string& what) const;

private:
    const ParameterContext& ctx_;
    const PackageRegistry* pkgRegistry_;
    mutable ConstantBudget budget_;
    ConstScope scope_;
    const slang::SourceManager* sm_;
    mutable ExpressionAnalysis analysis_;
    mutable std::unordered_map<const ExpressionSyntax*, int64_t> widths_;

    int64_t typeQuantity(const ExpressionSyntax* expr, bool allowCalls) const {
        if (const auto it = widths_.find(expr); it != widths_.end()) return it->second;
        const auto base = scope_.withoutInlineValues();
        const auto scope = allowCalls ? base : base.withoutFunctionCalls();
        const int64_t value = evaluateRequiredConstantExpr(expr, ctx_, pkgRegistry_, scope, sm_);
        widths_.emplace(expr, value);
        return value;
    }

    std::optional<SourceLoc> loc(const SyntaxNode* node) const { return constantExprLoc(node, sm_); }
    static const ExpressionSyntax* strip(const ExpressionSyntax* expr) {
        while (expr->kind == SyntaxKind::ParenthesizedExpression) {
            expr = expr->as<ParenthesizedExpressionSyntax>().expression;
        }
        return expr;
    }

    // Primaries (not operators): their value at their self type.
    BitVectorValue primaryValue(const ExpressionSyntax* expr, const Type* target = nullptr) const;
    BitVectorValue insideValue(const InsideExpressionSyntax& inside) const;

    const ExpressionSyntax* conditionOf(const ConditionalExpressionSyntax& cond) const;
    ConstantValue typedPatternValue(const ExpressionSyntax* expr, const Type& type) const;
    BitVectorValue concatValue(const ExpressionSyntax* expr) const;
    ConstantValue memberBase(const ExpressionSyntax* expr) const;
    // An unpacked struct as a bit stream, first member in the MSBs (§6.24.3), and back.
    static BitVectorValue unpackedStructBits(const ConstantValue& value,
                                             const std::optional<SourceLoc>& at);
    static ConstantValue unpackedStructFromBits(const Type& type, const BitVectorValue& bits);
    // Equality of two unpacked constants: whether it holds (every leaf equal); nullopt
    // when neither operand is an unpacked aggregate (the integral path applies).
    std::optional<bool> aggregateEquality(const ExpressionSyntax* expr) const;
    // A cast's target as a flat integer type (`sizeCast`: an N'(x) cast), and its value.
    BitVectorValue castValue(const CastExpressionSyntax& cast, const Type& target) const;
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

const ExpressionFacts& ConstEvaluator::analyze(const ExpressionSyntax* expr, const Type* target) const {
    if (!expr) throwConstantError("Cannot evaluate null constant expression");
    if (expr->kind != SyntaxKind::ParenthesizedExpression &&
        expr->kind != SyntaxKind::ConditionalExpression &&
        expr->kind != SyntaxKind::AssignmentPatternExpression &&
        expr->kind != SyntaxKind::TaggedUnionExpression &&
        expr->kind != SyntaxKind::ConcatenationExpression) {
        target = nullptr;
    }
    if (const auto* existing = analysis_.find(expr, target)) return *existing;

    ExpressionFacts facts;
    const auto operand = [&](const ExpressionSyntax* child, const Type* childTarget = nullptr)
        -> const ExpressionFacts& {
        const auto& childFacts = analyze(child, childTarget);
        facts.readOperand(childFacts);
        return childFacts;
    };
    const auto requireType = [&](auto&& determine) {
        try {
            facts.type = determine();
        } catch (const CompilerError&) {
            facts.typeError = std::current_exception();
        }
    };
    const auto op = toString(expr->kind);
    // Resolved only for an error: it is too costly to compute for every node evaluated.
    const auto at = [&] { return loc(expr); };
    NestedExpressions nested;
    nested.operand = [&](const ExpressionSyntax& child) { operand(&child); };
    const auto unsupported = [&]() -> Type {
        throwUnsupported("Unsupported expression kind in constant evaluation: " + std::string(op), at());
    };

    if (const auto form = ieee::operatorForm(expr->kind); form && *form != ieee::OperatorForm::Concat) {
        switch (*form) {
            case ieee::OperatorForm::Arithmetic: {
                const auto& binary = expr->as<BinaryExpressionSyntax>();
                const auto& left = operand(binary.left);
                const auto& right = operand(binary.right);
                requireType([&] { return ieee::selfArithmetic(op, left.requireType(), right.requireType(), at()); });
                break;
            }
            case ieee::OperatorForm::Unary: {
                const auto& argument = operand(expr->as<PrefixUnaryExpressionSyntax>().operand);
                requireType([&] { return ieee::selfUnary(op, argument.requireType(), at()); });
                break;
            }
            case ieee::OperatorForm::Shift:
            case ieee::OperatorForm::Power: {
                const auto& binary = expr->as<BinaryExpressionSyntax>();
                const auto& left = operand(binary.left);
                operand(binary.right);
                requireType([&] {
                    return *form == ieee::OperatorForm::Power
                        ? ieee::selfPower(op, left.requireType(), at())
                        : ieee::selfShift(op, left.requireType(), at());
                });
                break;
            }
            case ieee::OperatorForm::Conditional: {
                const auto& conditional = expr->as<ConditionalExpressionSyntax>();
                for (const auto* condition : conditional.predicate->conditions) {
                    operand(condition->expr);
                    if (condition->matchesClause) nested.visitDefault(*condition->matchesClause);
                }
                const auto& left = operand(conditional.left, target);
                const auto& right = operand(conditional.right, target);
                requireType([&] {
                    const Type& a = left.requireType();
                    const Type& b = right.requireType();
                    if (a.isEnum() && sameType(a, b)) return a;
                    if (!a.packed() || !b.packed()) {
                        if (equivalent(a, b)) return a;
                        throwConstantError("the arms of ?: are not values of the same unpacked type", at());
                    }
                    return ieee::selfArithmetic(op, a, b, at());
                });
                break;
            }
            case ieee::OperatorForm::Logical:
            case ieee::OperatorForm::Compare: {
                const auto check = [&](const ExpressionSyntax* child) {
                    operand(child);
                };
                switch (expr->kind) {
                    case SyntaxKind::UnaryLogicalNotExpression:
                    case SyntaxKind::UnaryBitwiseAndExpression:
                    case SyntaxKind::UnaryBitwiseNandExpression:
                    case SyntaxKind::UnaryBitwiseOrExpression:
                    case SyntaxKind::UnaryBitwiseNorExpression:
                    case SyntaxKind::UnaryBitwiseXorExpression:
                    case SyntaxKind::UnaryBitwiseXnorExpression:
                        check(expr->as<PrefixUnaryExpressionSyntax>().operand);
                        break;
                    default: {
                        const auto& binary = expr->as<BinaryExpressionSyntax>();
                        check(binary.left);
                        check(binary.right);
                        break;
                    }
                }
                facts.type = ieee::selfOneBit();
                break;
            }
            case ieee::OperatorForm::Concat:
                throw std::logic_error("Concatenation in operator analysis");
        }
        // A shift count, exponent, condition or logical operand is integral. The operator's type
        // does not come from it, so an operand without a type stays accepted.
        const auto integral = [&](const ExpressionSyntax* child) {
            const auto& type = analyze(child).type;
            if (!type || type->packed()) return;
            facts.type.reset();
            facts.typeError = std::make_exception_ptr(CompilerError(
                std::string(op) + " requires an integral operand", loc(child)));
        };
        if (*form == ieee::OperatorForm::Shift || *form == ieee::OperatorForm::Power) {
            integral(expr->as<BinaryExpressionSyntax>().right);
        } else if (*form == ieee::OperatorForm::Conditional) {
            for (const auto* condition : expr->as<ConditionalExpressionSyntax>().predicate->conditions) {
                integral(condition->expr);
            }
        } else if (*form == ieee::OperatorForm::Logical) {
            if (PrefixUnaryExpressionSyntax::isKind(expr->kind)) {
                integral(expr->as<PrefixUnaryExpressionSyntax>().operand);
            } else {
                integral(expr->as<BinaryExpressionSyntax>().left);
                integral(expr->as<BinaryExpressionSyntax>().right);
            }
        }
        return analysis_.insert(expr, target, std::move(facts));
    }

    switch (expr->kind) {
        case SyntaxKind::ParenthesizedExpression:
            facts = operand(expr->as<ParenthesizedExpressionSyntax>().expression, target);
            break;
        case SyntaxKind::IdentifierName:
        case SyntaxKind::IdentifierSelectName:
        case SyntaxKind::ScopedName:
        case SyntaxKind::ElementSelectExpression:
        case SyntaxKind::MemberAccessExpression: {
            const auto path = constantAccessPath(*expr, ctx_, pkgRegistry_, scope_, sm_);
            const auto& root = path.root;
            std::optional<Type> base;
            if (root.name.empty()) {
                const auto& source = operand(root.expression);
                facts.symbol = source.symbol;
                base = source.type;
                facts.typeError = source.typeError;
            } else {
                const auto binding = ExpressionEnv(ctx_, pkgRegistry_, scope_, sm_).lookup(root);
                facts.symbol = binding.symbol;
                facts.constant = binding.constant;
                if (!binding.constant) facts.nonconstantOperand = binding.missingValue;
                base = binding.type;
            }
            std::vector<std::pair<const ExpressionFacts*, const ExpressionSyntax*>> indices;
            for (const auto& step : path.steps) {
                if (step.first) indices.emplace_back(&operand(step.first), step.first);
                if (step.second) indices.emplace_back(&operand(step.second), step.second);
            }
            requireType([&] {
                if (facts.typeError) std::rethrow_exception(facts.typeError);
                if (!base) {
                    if (facts.nonconstantOperand) std::rethrow_exception(facts.nonconstantOperand);
                    throwUnsupported("Cannot determine a type for this name", at());
                }
                for (const auto& [index, child] : indices) {
                    if (index->type && !index->type->packed()) {
                        throwConstantError("Select index requires an integral operand", loc(child));
                    }
                }
                Type result = *base;
                for (const auto& step : path.steps) {
                    switch (step.kind) {
                        case AccessStep::Kind::Member:
                            result = result.isStructType()
                                ? constantMemberStep(result, step.member, loc(step.owner)).type
                                : fieldType(result, step.member, loc(step.owner));
                            break;
                        case AccessStep::Kind::Index:
                            result = indexedType(result, step.loc);
                            break;
                        case AccessStep::Kind::Range:
                        {
                            const auto a = typeQuantity(step.first, !scope_.frame);
                            const auto b = typeQuantity(step.second, !scope_.frame);
                            validateRangeDirection(indexRange(result, step.loc), a, b, step.loc);
                            if (a < std::numeric_limits<int>::min() || a > std::numeric_limits<int>::max() ||
                                b < std::numeric_limits<int>::min() || b > std::numeric_limits<int>::max()) {
                                throwConstantError("Range select bound is out of range", step.loc);
                            }
                            result = slicedType(result, {static_cast<int>(a), static_cast<int>(b)}, false, step.loc);
                            break;
                        }
                        case AccessStep::Kind::IndexedUp:
                        case AccessStep::Kind::IndexedDown: {
                            const auto count = typeQuantity(step.second, !scope_.frame);
                            if (count <= 0 || count > std::numeric_limits<int>::max()) {
                                throwConstantError("Indexed part-select width must be positive and in range", step.loc);
                            }
                            const auto range = indexRange(result, step.loc);
                            const int last = static_cast<int>(count - 1);
                            Dimension selected = range.left <= range.right ? Dimension{0, last}
                                                                           : Dimension{last, 0};
                            if (result.hasUnpackedDimensions() && analyze(step.first).constant) {
                                const auto start = typeQuantity(step.first, true);
                                const int64_t delta = step.kind == AccessStep::Kind::IndexedUp ? last : -last;
                                int64_t end;
                                if (__builtin_add_overflow(start, delta, &end) ||
                                    std::min(start, end) < std::numeric_limits<int>::min() ||
                                    std::max(start, end) > std::numeric_limits<int>::max()) {
                                    throwConstantError("Indexed part-select endpoint out of bounds", step.loc);
                                }
                                const int low = static_cast<int>(std::min(start, end));
                                const int high = static_cast<int>(std::max(start, end));
                                selected = range.left <= range.right ? Dimension{low, high} : Dimension{high, low};
                            }
                            result = slicedType(result, selected, true, step.loc);
                            break;
                        }
                    }
                }
                return result;
            });
            break;
        }
        case SyntaxKind::UnbasedUnsizedLiteralExpression:
            facts.fill = true;
            facts.type = Type::makeInteger(1, false);
            break;
        case SyntaxKind::IntegerLiteralExpression:
            requireType([&] { return parseIntegerLiteral(*expr, sm_).type(); });
            break;
        case SyntaxKind::IntegerVectorExpression:
            requireType([&] {
                const auto& literal = expr->as<IntegerVectorExpressionSyntax>();
                const auto digits = literal.value.rawText();
                if (digits.find_first_of("xXzZ?") == std::string_view::npos) {
                    return parseIntegerLiteral(*expr, sm_).type();
                }
                const auto size = literal.size.rawText();
                const auto baseText = literal.base.rawText();
                const bool sign = baseText.find_first_of("sS") != std::string_view::npos;
                if (!size.empty()) return Type::makeVector(parseLiteralSize(size, at()), sign);
                const int base = literalBaseRadix(baseText, at());
                const int stride = base == 16 ? 4 : base == 8 ? 3 : 1;
                const auto count = std::ranges::count_if(digits, [](char digit) { return digit != '_'; });
                if (count > std::numeric_limits<int>::max() / stride) {
                    throwUnsupported("Literal exceeds supported width", at());
                }
                return Type::makeVector(base == 10 ? 32 : std::max(32, static_cast<int>(count) * stride), sign);
            });
            break;
        case SyntaxKind::StringLiteralExpression:
            requireType([&] {
                const auto bytes = decodeFrontendStringLiteral(expr->as<LiteralExpressionSyntax>().literal.rawText());
                const auto count = std::max<size_t>(bytes.size(), 1);
                if (count > static_cast<size_t>(std::numeric_limits<int>::max() / 8)) {
                    throwUnsupported("String literal width exceeds supported range", at());
                }
                return Type::makeInteger(static_cast<int>(count * 8), false);
            });
            break;
        case SyntaxKind::InsideExpression: {
            const auto& inside = expr->as<InsideExpressionSyntax>();
            operand(inside.expr);
            for (const auto* range : inside.ranges->valueRanges) operand(range);
            facts.type = ieee::selfOneBit();
            break;
        }
        case SyntaxKind::ValueRangeExpression: {
            const auto& range = expr->as<ValueRangeExpressionSyntax>();
            const auto& left = operand(range.left);
            const auto& right = operand(range.right);
            requireType([&] { return ieee::compareContext(op, left.requireType(), right.requireType(), at()); });
            break;
        }
        case SyntaxKind::MinTypMaxExpression: {
            const auto& delay = expr->as<MinTypMaxExpressionSyntax>();
            operand(delay.min);
            const auto& typical = operand(delay.typ);
            operand(delay.max);
            requireType([&] { return typical.requireType(); });
            break;
        }
        case SyntaxKind::AssignmentExpression:
        case SyntaxKind::AddAssignmentExpression:
        case SyntaxKind::SubtractAssignmentExpression:
        case SyntaxKind::MultiplyAssignmentExpression:
        case SyntaxKind::DivideAssignmentExpression:
        case SyntaxKind::ModAssignmentExpression:
        case SyntaxKind::AndAssignmentExpression:
        case SyntaxKind::OrAssignmentExpression:
        case SyntaxKind::XorAssignmentExpression:
        case SyntaxKind::LogicalLeftShiftAssignmentExpression:
        case SyntaxKind::LogicalRightShiftAssignmentExpression:
        case SyntaxKind::ArithmeticLeftShiftAssignmentExpression:
        case SyntaxKind::ArithmeticRightShiftAssignmentExpression:
        case SyntaxKind::NonblockingAssignmentExpression: {
            const auto& assignment = expr->as<BinaryExpressionSyntax>();
            const auto& left = operand(assignment.left);
            operand(assignment.right, left.type ? &*left.type : nullptr);
            requireType([&] { return left.requireType(); });
            break;
        }
        case SyntaxKind::UnaryPreincrementExpression:
        case SyntaxKind::UnaryPredecrementExpression: {
            const auto& value = operand(expr->as<PrefixUnaryExpressionSyntax>().operand);
            requireType([&] { return value.requireType(); });
            break;
        }
        case SyntaxKind::PostincrementExpression:
        case SyntaxKind::PostdecrementExpression: {
            const auto& value = operand(expr->as<PostfixUnaryExpressionSyntax>().operand);
            requireType([&] { return value.requireType(); });
            break;
        }
        case SyntaxKind::TaggedUnionExpression: {
            const auto& tagged = expr->as<TaggedUnionExpressionSyntax>();
            if (tagged.expr) operand(tagged.expr);
            requireType([&] {
                if (target) return *target;
                return unsupported();
            });
            break;
        }
        case SyntaxKind::SignedCastExpression: {
            const auto& cast = expr->as<SignedCastExpressionSyntax>();
            const auto& source = operand(cast.inner);
            requireType([&] {
                return ieee::selfSignCast(cast.signing.valueText() == "signed", source.requireType(), at());
            });
            break;
        }
        case SyntaxKind::CastExpression: {
            const auto& cast = expr->as<CastExpressionSyntax>();
            operand(cast.left);
            std::optional<CastTargetResolution> destination;
            try {
                destination = resolveCastTarget(*cast.left, ctx_, pkgRegistry_, scope_, sm_);
            } catch (const CompilerError&) {
                facts.typeError = std::current_exception();
            }
            const bool sizeCast = destination && destination->kind == CastTargetResolution::Kind::Width;
            const auto* inner = strip(cast.right->expression);
            const bool arrayBitstream = destination && destination->type.hasUnpackedDimensions() &&
                (inner->kind == SyntaxKind::ConcatenationExpression ||
                 inner->kind == SyntaxKind::MultipleConcatenationExpression);
            if (destination && !sizeCast && !arrayBitstream) facts.castOperandTarget = destination->type;
            const auto& source = operand(cast.right, facts.castOperandTarget ? &*facts.castOperandTarget : nullptr);
            requireType([&] {
                if (facts.typeError) std::rethrow_exception(facts.typeError);
                if (sizeCast) {
                    if (!source.requireType().packed()) {
                        throwConstantError("Size cast requires an integral operand", loc(inner));
                    }
                    return ieee::selfSizeCast(destination->width, source.requireType());
                }
                const auto& castType = destination->type;
                if (arrayBitstream) {
                    const auto message = "cast with array concatenation requires one exact-width item per element";
                    if (inner->kind != SyntaxKind::ConcatenationExpression) throwConstantError(message, loc(inner));
                    const auto& items = inner->as<ConcatenationExpressionSyntax>().expressions;
                    if (items.size() != static_cast<size_t>(indexRange(castType).size())) {
                        throwConstantError(message, loc(inner));
                    }
                    const auto width = bitstreamWidth(castType.arrayElementType(), at());
                    for (const auto* item : items) {
                        const auto& argument = analyze(item);
                        if (argument.fill || !argument.requireType().packed() ||
                            bitstreamWidth(argument.requireType(), loc(item)) != width) {
                            throwConstantError(message, loc(item));
                        }
                    }
                } else if (!castType.packed() || (source.type && !source.type->packed())) {
                    const auto& sourceType = source.requireType();
                    requireBitstreamCastSize(sourceType, bitstreamWidth(sourceType, loc(inner)),
                                             castType, bitstreamWidth(castType, at()), at());
                }
                return destination->type;
            });
            break;
        }
        case SyntaxKind::ConcatenationExpression:
        case SyntaxKind::MultipleConcatenationExpression: {
            const MultipleConcatenationExpressionSyntax* multi = nullptr;
            if (expr->kind == SyntaxKind::MultipleConcatenationExpression) {
                multi = &expr->as<MultipleConcatenationExpressionSyntax>();
                operand(multi->expression);
                operand(multi->concatenation);
            } else {
                for (const auto* item : expr->as<ConcatenationExpressionSyntax>().expressions) operand(item);
            }
            requireType([&] {
                if (multi) {
                    const auto repeat = typeQuantity(multi->expression, !scope_.frame);
                    facts.repeatCount = repeat;
                    if (repeat < 0) throwConstantError("Constant multiple concatenation repeat count cannot be negative", at());
                    requirePositiveStandaloneRepeat(repeat, *multi, sm_);
                    const int itemWidth = typeOf(multi->concatenation).packedElementWidth();
                    if (itemWidth <= 0) throwConstantError("Replicated concatenation has no positive-size operands", at());
                    if (repeat > std::numeric_limits<int>::max() / itemWidth) {
                        throwUnsupported("Constant multiple concatenation width exceeds supported range", at());
                    }
                    return ieee::selfConcat(static_cast<int>(repeat * itemWidth), at());
                }
                if (target && target->hasUnpackedDimensions()) return *target;
                int64_t bits = 0;
                for (const auto* item : expr->as<ConcatenationExpressionSyntax>().expressions) {
                    const auto& child = analyze(item);
                    if (child.repeatCount == 0) continue;
                    const auto& type = child.requireType();
                    if (type.hasUnpackedDimensions()) throwConstantError("Cannot concatenate an unpacked array constant", loc(item));
                    if (type.isUnpackedStruct()) throwConstantError("Cannot concatenate an unpacked struct constant", loc(item));
                    bits += type.packedElementWidth();
                    if (bits > std::numeric_limits<int>::max()) {
                        throwUnsupported("Constant concatenation width exceeds supported range", at());
                    }
                }
                if (bits == 0) throwConstantError("Concatenation has no positive-size operands (all operands are zero replications)", at());
                return ieee::selfConcat(static_cast<int>(bits), at());
            });
            break;
        }
        case SyntaxKind::AssignmentPatternExpression: {
            const auto& assignment = expr->as<AssignmentPatternExpressionSyntax>();
            requireType([&] {
                if (assignment.type) return operand(assignment.type).requireType();
                if (target) return *target;
                throwUnsupported("Assignment pattern requires an integral type in this context", at());
            });
            std::optional<Type> element;
            std::optional<TypeFields> fields;
            if (facts.type) {
                if (facts.type->isStructType()) fields = facts.type->structInfo().fields;
                else if (facts.type->hasUnpackedDimensions() || facts.type->hasPackedDimensions()) {
                    element = facts.type->arrayElementType();
                }
            }
            switch (assignment.pattern->kind) {
                case SyntaxKind::SimpleAssignmentPattern: {
                    size_t index = 0;
                    for (const auto* item : assignment.pattern->as<SimpleAssignmentPatternSyntax>().items) {
                        auto itemType = element;
                        if (fields && index < fields->size()) itemType = (*fields)[index].type;
                        operand(item, itemType ? &*itemType : nullptr);
                        ++index;
                    }
                    break;
                }
                case SyntaxKind::ReplicatedAssignmentPattern: {
                    const auto& replicated = assignment.pattern->as<ReplicatedAssignmentPatternSyntax>();
                    operand(replicated.countExpr);
                    for (const auto* item : replicated.items) operand(item, element ? &*element : nullptr);
                    break;
                }
                case SyntaxKind::StructuredAssignmentPattern:
                    for (const auto* item : assignment.pattern->as<StructuredAssignmentPatternSyntax>().items) {
                        if (fields && item->key->kind == SyntaxKind::DefaultPatternKeyExpression &&
                            fields->size() != 0) {
                            for (const auto& field : fields->values()) operand(item->expr, &field.type);
                            continue;
                        }
                        auto itemType = element;
                        if (fields && item->key->kind == SyntaxKind::IdentifierName) {
                            const auto key = item->key->as<IdentifierNameSyntax>().identifier.valueText();
                            if (const auto index = findField(*fields, key)) itemType = (*fields)[*index].type;
                        } else if (item->key->kind != SyntaxKind::DefaultPatternKeyExpression &&
                                   (element || item->key->kind != SyntaxKind::IdentifierName)) {
                            // Without an array type, an identifier key may name a member.
                            operand(item->key);
                        }
                        operand(item->expr, itemType ? &*itemType : nullptr);
                    }
                    break;
                default:
                    throw std::logic_error("Unhandled assignment pattern in expression analysis");
            }
            break;
        }
        case SyntaxKind::InvocationExpression: {
            const auto& call = expr->as<InvocationExpressionSyntax>();
            const bool system = call.left->kind == SyntaxKind::SystemName;
            if (!system && pkgRegistry_ && sm_) {
                facts.symbol = &lookupSubroutineSymbol(call.left, *at(), *scope_.symbols,
                                                       scope_.scope, *pkgRegistry_, scope_.frame);
            }
            std::vector<const ExpressionFacts*> arguments;
            std::vector<const ExpressionSyntax*> actualExpressions;
            if (call.arguments) {
                for (const auto* argument : call.arguments->parameters) {
                    const ExpressionSyntax* value = nullptr;
                    if (argument->kind == SyntaxKind::OrderedArgument) {
                        value = extractPortExpr(*argument->as<OrderedArgumentSyntax>().expr);
                    } else if (argument->kind == SyntaxKind::NamedArgument &&
                               argument->as<NamedArgumentSyntax>().expr) {
                        value = extractPortExpr(*argument->as<NamedArgumentSyntax>().expr);
                    }
                    if (value) actualExpressions.push_back(value);
                }
            }
            std::vector<FormalArg> formalTypes;
            std::vector<const ExpressionSyntax*> bindings;
            if (facts.symbol && std::ranges::any_of(actualExpressions, [](const auto* arg) {
                    return needsExpressionTarget(*arg);
                })) {
                try {
                    formalTypes = functionArgumentTypes(*facts.symbol, *pkgRegistry_, *scope_.symbols, *sm_, *at());
                    const auto& declaration = *std::get<FunctionRef>(facts.symbol->target).decl;
                    bindings = matchFunctionArguments(call, declaration, formalTypes, facts.symbol->name, *sm_);
                } catch (const CompilerError&) {
                    // Actual binding does not determine the call's result type.
                }
            }
            for (const auto* actual : actualExpressions) {
                const auto binding = std::ranges::find(bindings, actual);
                const Type* formal = binding == bindings.end() ? nullptr : &formalTypes[binding - bindings.begin()].type;
                arguments.push_back(&operand(actual, formal));
            }
            if (!system) {
                requireType([&] { return constantFunctionType(call, pkgRegistry_, scope_, sm_); });
                break;
            }
            const auto name = call.left->as<SystemNameSyntax>().systemIdentifier.valueText();
            if (name == "$bits" || name == "$high") {
                const bool fixedType = arguments.size() == 1 && arguments.front()->type.has_value();
                facts.constant = fixedType;
                // Without a type, the reason is the operand's own error.
                facts.nonconstantOperand = !fixedType && arguments.size() == 1
                    ? arguments.front()->typeError : nullptr;
                facts.type = Type::makeInteger(32, true);
            } else if (name == "$signed" || name == "$unsigned") {
                requireType([&] {
                    if (arguments.size() != 1) singleOrderedSystemFunctionArg(call, name, at());
                    return ieee::selfSignCast(name == "$signed", arguments.at(0)->requireType(), at());
                });
            } else if (name == "$clog2") {
                facts.type = Type::makeInteger(32, true);
            } else {
                facts.constant = facts.constant && constantSystemFunction(name);
                requireType([&]() -> Type {
                    throwUnsupported("Only $clog2 and $bits are supported in constant system-function calls", at());
                });
            }
            break;
        }
        case SyntaxKind::StreamingConcatenationExpression: {
            const auto& stream = expr->as<StreamingConcatenationExpressionSyntax>();
            if (stream.sliceSize) operand(stream.sliceSize);
            int64_t bits = 0;
            std::exception_ptr firstError;
            for (const auto* item : stream.expressions) {
                const auto& value = operand(item->expression);
                if (item->withRange && item->withRange->range->selector) {
                    const auto* selector = item->withRange->range->selector;
                    if (selector->kind == SyntaxKind::BitSelect) {
                        operand(selector->as<BitSelectSyntax>().expr);
                    } else {
                        const auto& range = selector->as<RangeSelectSyntax>();
                        operand(range.left);
                        operand(range.right);
                    }
                }
                try {
                    bits += bitstreamWidth(value.requireType(), loc(item));
                } catch (const CompilerError&) {
                    if (!firstError) firstError = std::current_exception();
                }
            }
            requireType([&] {
                if (firstError) std::rethrow_exception(firstError);
                if (bits <= 0 || bits > std::numeric_limits<int>::max()) {
                    throwConstantError("Streaming concatenation width is out of range", at());
                }
                return ieee::selfConcat(static_cast<int>(bits), at());
            });
            break;
        }
        case SyntaxKind::RealLiteralExpression:
        case SyntaxKind::TimeLiteralExpression:
        case SyntaxKind::NullLiteralExpression:
        case SyntaxKind::WildcardLiteralExpression:
        case SyntaxKind::DefaultPatternKeyExpression:
        case SyntaxKind::EmptyQueueExpression:
        case SyntaxKind::SystemName:
        case SyntaxKind::EmptyIdentifierName:
        case SyntaxKind::LocalScope:
        case SyntaxKind::UnitScope:
        case SyntaxKind::RootScope:
        case SyntaxKind::ThisHandle:
        case SyntaxKind::SuperHandle:
        case SyntaxKind::ArrayUniqueMethod:
        case SyntaxKind::ArrayAndMethod:
        case SyntaxKind::ArrayOrMethod:
        case SyntaxKind::ArrayXorMethod:
        case SyntaxKind::ConstructorName:
            requireType(unsupported);
            break;
        case SyntaxKind::ClassName:
        case SyntaxKind::NewArrayExpression:
        case SyntaxKind::NewClassExpression:
        case SyntaxKind::CopyClassExpression:
        case SyntaxKind::SuperNewDefaultedArgsExpression:
        case SyntaxKind::TimingControlExpression:
        case SyntaxKind::ExpressionOrDist:
        case SyntaxKind::ArrayOrRandomizeMethodExpression:
            nested.visitDefault(*expr);
            requireType(unsupported);
            break;
        default: {
            if (const auto* data = expressionDataType(*expr)) {
                if (data->kind != SyntaxKind::NamedType) nested.visitDefault(*data);
                requireType([&] { return resolveType(*data, ctx_, scope_, pkgRegistry_, sm_); });
                break;
            }
            throw std::logic_error("Unhandled expression kind in analysis: " + std::string(op));
        }
    }
    return analysis_.insert(expr, target, std::move(facts));
}

const Type& ConstEvaluator::typeOf(const ExpressionSyntax* expr, const Type* target) const {
    const auto& facts = analyze(expr, target);
    return facts.requireType();
}

}  // namespace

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
        case SyntaxKind::PowerExpression:
            if (a.isZero() && isNegativeValue(b)) {
                throwUnsupported("Constant 0 ** (negative exponent) is x (constants are 2-state)", where);
            }
            return a.pow(b);
        default: break;
    }
    throwConstantError("[BUG] Unsupported constant arithmetic operator", where);
}

namespace {

BitVectorValue ConstEvaluator::at(const ExpressionSyntax* expr, int width, bool isSigned,
                                   const Type* target) const {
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
        return primaryValue(expr, target).resized(width, isSigned);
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
            return arithmeticValue(expr->kind, base, exponent, width, isSigned, loc(expr));
        }
        case ieee::OperatorForm::Conditional: {
            const auto& cond = expr->as<ConditionalExpressionSyntax>();
            return at(truth(selfValue(conditionOf(cond))) ? cond.left : cond.right, width,
                      isSigned, target);
        }
        case ieee::OperatorForm::Compare: {
            const auto& binary = expr->as<BinaryExpressionSyntax>();
            if (const auto same = aggregateEquality(expr)) return bit(*same);
            const Type shared = ieee::compareContext(toString(expr->kind), typeOf(binary.left),
                                                     typeOf(binary.right), loc(expr));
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

BitVectorValue ConstEvaluator::concatValue(const ExpressionSyntax* expr) const {
    const auto itemValues = [&](const auto& items, std::vector<BitVectorValue>& parts) {
        for (const auto* item : items) {
            if (analyze(item).repeatCount == 0) continue;
            parts.push_back(selfValue(item));
        }
    };
    const auto& facts = analyze(expr);
    const int width = facts.requireType().packedElementWidth();
    std::vector<BitVectorValue> parts;
    if (expr->kind == SyntaxKind::ConcatenationExpression) {
        itemValues(expr->as<ConcatenationExpressionSyntax>().expressions, parts);
    } else {
        const auto& multiConcat = expr->as<MultipleConcatenationExpressionSyntax>();
        const int64_t repeatCount = facts.repeatCount.value();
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

bool concatElementCompatible(const Type& given, const Type& target) {
    if (given.hasUnpackedDimensions() || target.hasUnpackedDimensions() ||
        target.isUnpackedStruct() || target.isEnum()) {
        return equivalent(given, target);
    }
    return !given.isUnpackedStruct();
}

std::optional<ConstantValue> ConstEvaluator::aggregateValue(const ExpressionSyntax* expr,
                                                           const Type* patternType) const {
    expr = strip(expr);
    const auto& facts = analyze(expr, patternType);
    const auto& type = facts.type;
    if (!type || (!type->isUnpackedStruct() && !type->hasUnpackedDimensions())) return std::nullopt;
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
        const auto inner = aggregateValue(operand, facts.castOperandTarget ? &*facts.castOperandTarget : nullptr);
        if (inner && type->isUnpackedStruct() && !inner->type().hasUnpackedDimensions() &&
            sameType(inner->type(), *type)) return inner;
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
    if (!lhs) (void)typeOf(binary.left);
    if (!rhs) (void)typeOf(binary.right);
    if ((lhs && lhs->type().hasUnpackedDimensions()) ||
        (rhs && rhs->type().hasUnpackedDimensions())) {
        if (!lhs || !rhs || !equivalent(lhs->type(), rhs->type())) {
            throwConstantError("unpacked array equality requires equivalent operand types", loc(expr));
        }
    } else {
        requireComparableStructs(lhs ? &lhs->type() : nullptr, rhs ? &rhs->type() : nullptr,
                                 loc(expr));
    }
    const auto leftLeaves = lhs->scalarLeaves();
    const auto rightLeaves = rhs->scalarLeaves();
    if (lhs->type().hasUnpackedDimensions() && !std::ranges::equal(leftLeaves, rightLeaves,
            [](const auto* left, const auto* right) { return left->type().width() == right->type().width(); })) {
        return unpackedStructBits(*lhs, loc(expr)).eq(unpackedStructBits(*rhs, loc(expr))) != negate;
    }
    const bool same = std::ranges::equal(leftLeaves, rightLeaves, [](auto* left, auto* right) {
        if (left->isReal() && right->isReal()) return left->asReal().value == right->asReal().value;
        return left->toBitVectorValue().eq(right->toBitVectorValue());
    });
    return same != negate;
}


ConstantValue ConstEvaluator::memberBase(const ExpressionSyntax* expr) const {
    expr = strip(expr);
    std::string what;
    switch (expr->kind) {
        case SyntaxKind::IdentifierName:
        case SyntaxKind::IdentifierSelectName:
        case SyntaxKind::MemberAccessExpression:
        case SyntaxKind::ElementSelectExpression:
        case SyntaxKind::ScopedName:
            return namedConstant(expr, what);
        case SyntaxKind::InvocationExpression: {
            const auto& invocation = expr->as<InvocationExpressionSyntax>();
            if (invocation.left->kind == SyntaxKind::SystemName) break;
            return evaluateConstantFunction(invocation, ctx_, pkgRegistry_, scope_, sm_);
        }
        case SyntaxKind::CastExpression: {
            if (auto value = aggregateValue(expr)) return *value;
            const auto& cast = expr->as<CastExpressionSyntax>();
            const Type type = typeOf(expr);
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
    const Type type = typeOf(expr);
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

ConstantValue ConstEvaluator::namedConstant(const ExpressionSyntax* expr, std::string& what) const {
    const auto access = constantAccessPath(*expr, ctx_, pkgRegistry_, scope_, sm_);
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
        value = memberBase(root.expression);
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
        what = "Parameter '" + root.name + "'";
        // Interface parameters are qualified names without a symbol.
        const auto param = ctx_.values.find(root.name);
        if (root.name.find('.') != std::string::npos && param != ctx_.values.end()) {
            value = param->second;
        } else {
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
                                       scope_, sm_, step.owner, &widths_).read(value);
        }
    }
    return value;
}
BitVectorValue ConstEvaluator::castValue(const CastExpressionSyntax& cast,
                                         const Type& target) const {
    // The operand converts as an assignment to the target would (§6.24.1): it is evaluated at
    // max(target, its own width) with its own sign, then truncated. A size cast keeps the
    // operand's sign; a type cast takes the type's.
    const ExpressionSyntax* inner = cast.right->expression;
    if (const auto aggregate = aggregateValue(inner)) {
        // A bit-stream cast (§6.24.3); a size cast of an aggregate was rejected by analyze().
        const BitVectorValue bits = unpackedStructBits(*aggregate, loc(&cast));
        requireBitstreamCastSize(aggregate->type(), bits.width(), target, target.packedElementWidth(), loc(&cast));
        return bits.resized(target.packedElementWidth(), isSigned(target));
    }
    const auto& context = analyze(&cast).castOperandTarget;
    const Type* operandTarget = context ? &*context : nullptr;
    const Type own = typeOf(inner, operandTarget);
    return at(inner, std::max(target.packedElementWidth(), own.packedElementWidth()), isSigned(own), operandTarget)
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
    if (systemName == "$high") {
        const auto* argument = singleOrderedSystemFunctionArg(invocation, "$high");
        const auto& type = analyze(argument).requireType();
        if ((type.isUnpackedStruct() || type.packedElementWidth() <= 0) &&
            !type.hasUnpackedDimensions()) {
            throwConstantError("$high requires an integral or array argument", loc(&invocation));
        }
        const auto range = indexRange(type, loc(&invocation));
        return BitVectorValue::fromI64(std::max(range.left, range.right), 32, true);
    }
    if (systemName == "$bits") {
        const auto* argument = singleOrderedSystemFunctionArg(invocation, "$bits");
        return result(bitstreamWidth(typeOf(argument), loc(argument)));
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

BitVectorValue ConstEvaluator::primaryValue(const ExpressionSyntax* expr, const Type* target) const {
    switch (expr->kind) {
        case SyntaxKind::InsideExpression:
            return insideValue(expr->as<InsideExpressionSyntax>());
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
            const Type type = typeOf(expr);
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
            return castValue(cast, typeOf(expr));
        }
        case SyntaxKind::AssignmentPatternExpression:
            return typedPatternValue(expr, typeOf(expr, target)).toBitVectorValue();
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
            const auto name = invocation.left->as<SystemNameSyntax>().systemIdentifier.valueText();
            if (name != "$bits" && name != "$high" && name != "$signed" && name != "$unsigned" && name != "$clog2") {
                throwUnsupported("Only $clog2 and $bits are supported in constant system-function calls", loc(expr));
            }
            return systemCallValue(invocation);
        }
        default:
            throwUnsupported("Unsupported expression kind in constant evaluation: " +
                                   std::string(toString(expr->kind)),
                               loc(expr));
    }
}

BitVectorValue evaluateBits(const ExpressionSyntax* expr, const std::optional<Type>& context,
                            const ConstEvaluator& evaluator, const slang::SourceManager* sm) {
    const Type* target = context ? &*context : nullptr;
    const Type self = evaluator.typeOf(expr, target);
    if (!context) return evaluator.at(expr, self.packedElementWidth(), isSigned(self));
    if (context->packedElementWidth() <= 0 || context->usesAggregateStorage()) {
        throwConstantError("[BUG] constant evaluation context must be a flat integral type",
                           constantExprLoc(expr, sm));
    }
    // Assignment context (§11.6.1): evaluated at max(context, self) with the expression's own
    // sign (§11.8.1), then truncated to the context and given its type.
    const bool contextSigned = context->integralSigned();
    return evaluator.at(expr, std::max(context->packedElementWidth(), self.packedElementWidth()), isSigned(self), target)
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
                                                   eval.typeOf(assign.right), where);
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
        const std::optional<SourceLoc>& loc) {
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

static BitVectorValue caseKeyAt(const BitVectorValue& selector, const Type& context) {
    return selector.resized(selector.width(), isSigned(context))
                   .resized(context.packedElementWidth(), isSigned(context));
}

static bool matchesCasePattern(const BitVectorValue& selector, const CasezItemPattern& pattern) {
    const int width = std::max(selector.width(), pattern.width);
    auto mask = pattern.wildcard_mask.resized(width, false);
    for (int i = pattern.fill_from; i > 0 && i < width; ++i) mask.setBit(i, true);
    const auto key = caseKeyAt(selector, Type::makeInteger(width, false));
    return key.bitwiseXor(pattern.value.resized(width, false))
              .bitwiseAnd(mask.bitwiseNot()).isZero();
}

bool ConstEvaluator::insideItemMatches(const ExpressionSyntax& item, const Type& selectorType,
                                       const BitVectorValue& selector,
                                       const std::optional<CasezItemPattern>& pattern,
                                       const std::optional<SourceLoc>& where) const {
    using slang::parsing::TokenKind;
    if (item.kind == SyntaxKind::ValueRangeExpression) {
        const auto& range = item.as<ValueRangeExpressionSyntax>();
        if (range.op.kind != TokenKind::Colon) {
            throw CompilerError("Unsupported constant function case inside range", loc(&range));
        }
        const auto context = ieee::compareContext("case inside", selectorType,
            ieee::compareContext("case inside", typeOf(range.left), typeOf(range.right), where), where);
        const bool sign = isSigned(context);
        const auto key = caseKeyAt(selector, context);
        const auto low = at(range.left, context.packedElementWidth(), sign);
        const auto high = at(range.right, context.packedElementWidth(), sign);
        return sign ? !key.signedLt(low) && !high.signedLt(key)
                    : !key.unsignedLt(low) && !high.unsignedLt(key);
    }
    if (pattern) return matchesCasePattern(selector, *pattern);
    const auto context = ieee::compareContext("case inside", selectorType, typeOf(&item), where);
    return caseKeyAt(selector, context).eq(at(&item, context.packedElementWidth(), isSigned(context)));
}

BitVectorValue ConstEvaluator::insideValue(const InsideExpressionSyntax& inside) const {
    const Type type = typeOf(inside.expr);
    const auto selector = at(inside.expr, type.packedElementWidth(), isSigned(type));
    for (const auto* item : inside.ranges->valueRanges) {
        const auto pattern = constantCasePattern(*item, slang::parsing::TokenKind::CaseKeyword,
                                                 true, loc(item));
        if (insideItemMatches(*item, type, selector, pattern, loc(&inside))) {
            return BitVectorValue::fromU64(1, 1, false);
        }
    }
    return BitVectorValue::zero(1, false);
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
    const Type selectorType = eval.typeOf(node.expr);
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
            auto pattern = constantCasePattern(*expr, node.caseKeyword.kind, inside, resolveSourceLoc(*expr, sm));
            if (!inside) {
                const Type itemType = pattern ? Type::makeInteger(pattern->width, false)
                                              : eval.typeOf(expr);
                shared = ieee::compareContext("case", shared, itemType, at);
            }
            items.push_back({expr, arm.clause, std::move(pattern)});
        }
    }

    const auto selector = eval.at(node.expr, shared.packedElementWidth(), isSigned(shared));
    for (const auto& item : items) {
        if (inside) {
            if (eval.insideItemMatches(*item.expr, selectorType, selector, item.pattern, at)) return item.clause;
        } else if (item.pattern) {
            if (matchesCasePattern(selector, *item.pattern)) return item.clause;
        } else if (selector.eq(eval.at(item.expr, shared.packedElementWidth(), isSigned(shared)))) {
            return item.clause;
        }
    }
    return fallback;
}

Type constantSelfType(const ExpressionSyntax* expr, const ParameterContext& ctx,
                      const PackageRegistry* pkgRegistry, const ConstScope& scope,
                      const slang::SourceManager* sm) {
    return ConstEvaluator(ctx, pkgRegistry, scope, sm).typeOf(expr);
}

std::optional<Type> staticSystemOperandType(
    const ExpressionSyntax* expr, const ParameterContext& ctx, const PackageRegistry* registry,
    const ConstScope& scope, const slang::SourceManager* sm) {
    if (!expr) throwConstantError("$bits argument cannot be null");
    if (expr->kind == SyntaxKind::ScopedName) {
        const auto& name = expr->as<ScopedNameSyntax>();
        if (!registry || !isPackageScopedName(name) || name.left->kind != SyntaxKind::IdentifierName ||
            name.right->kind != SyntaxKind::IdentifierName) return std::nullopt;
    } else if (expr->kind != SyntaxKind::IdentifierName) {
        return std::nullopt;
    }
    const ConstEvaluator evaluator(ctx, registry, scope, sm);
    const auto& facts = evaluator.analyze(expr);
    // The builder still lowers runtime operands in this migration step.
    if (!facts.constant) return std::nullopt;
    return facts.type;
}

void requireConstantExpression(const ExpressionSyntax* expr, const ParameterContext& ctx,
        const PackageRegistry* registry, const ConstScope& scope, const slang::SourceManager* sm,
        const Type* target) {
    ConstEvaluator(ctx, registry, scope, sm).requireConstant(expr, target);
}

void ConstEvaluator::requireConstant(const ExpressionSyntax* expr, const Type* target) const {
    const auto& facts = analyze(expr, target);
    if (facts.constant) return;
    if (facts.nonconstantOperand) std::rethrow_exception(facts.nonconstantOperand);
    if (facts.typeError) std::rethrow_exception(facts.typeError);
    throwUnsupported("Expression is not a constant", loc(expr));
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

std::optional<ConstantValue> fold(const ExpressionSyntax* expr, const std::optional<Type>& target,
                                  const ParameterContext& ctx, const PackageRegistry& registry,
                                  const ConstScope& scope, const slang::SourceManager& sm) {
    const auto foldScope = scope.withoutFunctionCalls();
    try {
        if (target && target->usesAggregateStorage()) {
            return evaluateConstantValue(expr, *target, ctx, registry, foldScope, sm);
        }
        return evaluateConstant(expr, target, ctx, &registry, foldScope, &sm);
    } catch (const NotConstant&) {
        return std::nullopt;
    }
}

BitVectorValue evaluateConstantAt(const ExpressionSyntax* expr, int width, bool isSigned,
                                  const ParameterContext& ctx, const PackageRegistry* pkgRegistry,
                                  const ConstScope& scope, const slang::SourceManager* sm) {
    if (width <= 0) {
        throwConstantError("[BUG] constant evaluation context has no width",
                           constantExprLoc(expr, sm));
    }
    const ConstEvaluator evaluator(ctx, pkgRegistry, scope, sm);
    const Type self = evaluator.typeOf(expr);
    return evaluator.at(expr, std::max(width, self.packedElementWidth()), isSigned).resized(width, isSigned);
}

static std::optional<int64_t> int64Fill(const ExpressionSyntax* expr) {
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
    return std::nullopt;
}

// The int64 view of a self-determined constant. Signed values must fit int64_t.
// Unsigned values must fit uint64_t and are returned as two's-complement bit patterns.
static int64_t constantBitsToInt64(const BitVectorValue& bits, const ExpressionSyntax* expr,
                                   const slang::SourceManager* sm) {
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

static int64_t evaluateInt64(const ExpressionSyntax* expr, const ConstEvaluator& evaluator,
                            const slang::SourceManager* sm, std::source_location caller) {
    if (!expr) {
        throwConstantError(
            std::string("Cannot evaluate null expression (called from ") +
            caller.file_name() + ":" + std::to_string(caller.line()) + ")");
    }
    if (const auto fill = int64Fill(expr)) return *fill;
    return constantBitsToInt64(evaluateBits(expr, std::nullopt, evaluator, sm), expr, sm);
}

std::optional<int64_t> foldIndex(const ExpressionSyntax& expr, const ParameterContext& ctx,
                                 const PackageRegistry& registry, const ConstScope& scope,
                                 const slang::SourceManager& sm) {
    try {
        if (const auto fill = int64Fill(&expr)) return fill;
        if (const auto value = fold(&expr, std::nullopt, ctx, registry, scope, sm)) {
            return constantBitsToInt64(value->toBitVectorValue(), &expr, &sm);
        }
        return std::nullopt;
    } catch (const CompilerError& error) {
        if (error.loc) throw;
        throw CompilerError(error.what(), resolveSourceLoc(expr, sm), error.notes);
    }
}

int64_t evaluateConstantExpr(const ExpressionSyntax* expr, const ParameterContext& ctx,
        const PackageRegistry* registry, const ConstScope& scope, const slang::SourceManager* sm,
        std::source_location caller) {
    return evaluateInt64(expr, ConstEvaluator(ctx, registry, scope, sm), sm, caller);
}

int64_t evaluateRequiredConstantExpr(const ExpressionSyntax* expr, const ParameterContext& ctx,
        const PackageRegistry* registry, const ConstScope& scope, const slang::SourceManager* sm) {
    const ConstEvaluator evaluator(ctx, registry, scope, sm);
    evaluator.requireConstant(expr);
    return evaluateInt64(expr, evaluator, sm, std::source_location::current());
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
    if (auto value = evaluateUnpackedConstant(defaultExpr, ctx, &pkgRegistry, scope, &sm)) {
        return convertConstantToType(*value, structType, resolveSourceLoc(*defaultExpr, sm));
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

ConstantValue convertConstantToType(const ConstantValue& value, const Type& target,
                                    const std::optional<SourceLoc>& loc) {
    if (value.isReal()) return value;
    const Type& given = value.type();
    if (target.packed() && target.isEnum()) {
        checkAssign(target, given, loc,
                    "Type error: cannot assign integer to enum type '" +
                        target.enumInfo().type_name + "' without cast");
    } else if (!target.packed() || !given.packed()) {
        checkAssign(target, given, loc,
                    std::string(value.isAggregate() ? "an aggregate of another type"
                                                   : "an integral value") +
                        " cannot be assigned to " + describeOperandType(&target) +
                        " (IEEE 1800-2023 10.9)");
    }
    if (sameType(target, given)) return value;
    if (target.hasUnpackedDimensions()) {
        const Type elementType = target.arrayElementType();
        std::vector<ConstantValue> elements;
        for (const auto& element : value.asAggregate().elements) {
            elements.push_back(convertConstantToType(element, elementType, loc));
        }
        return ConstantValue::array(target, std::move(elements));
    }
    return ConstantValue::resizedBits(value.flattenToBits(), target);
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
        auto value = evaluator.aggregateValue(expr, &expectedType);
        if (value && equivalent(value->type(), expectedType)) return *value;
        if (!value) (void)evaluator.typeOf(expr, &expectedType);
        throwConstantError((value ? "a value of another type" : "an integral value") +
                               std::string(" cannot initialize ") +
                               describeOperandType(&expectedType) + " (IEEE 1800-2023 7.2.1)",
                           resolveSourceLoc(*expr, sm));
    }
    if (expectedType.packed() && expectedType.isEnum() &&
        expr->kind != SyntaxKind::AssignmentPatternExpression &&
        expr->kind != SyntaxKind::ParenthesizedExpression) {
        const ConstEvaluator evaluator(ctx, &pkgRegistry, scope, &sm);
        checkAssign(expectedType, evaluator.typeOf(expr, &expectedType), resolveSourceLoc(*expr, sm));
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
                        const Type type = evaluator.typeOf(item);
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
                checkAssign(expectedType, explicitType, loc,
                            "assignment pattern prefix does not match the target type");
                const auto value = evaluateConstantValueImpl(expr, explicitType, ctx, pkgRegistry, scope, sm, false);
                return convertConstantToType(value, expectedType, loc);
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
                checkAssign(expectedType, value->type(), loc,
                            expr->kind == SyntaxKind::CastExpression
                                ? "unpacked array cast does not match the target type"
                                : "unpacked array conditional does not match the target type");
            }
            return convertConstantToType(*value, expectedType, loc);
        }
        if (expr->kind == SyntaxKind::ConditionalExpression || expr->kind == SyntaxKind::CastExpression) {
            (void)evaluator.typeOf(expr, &expectedType);
        }
        throwConstantError(
            "Unsupported aggregate package constant expression: " +
            std::string(toString(expr->kind)),
            resolveSourceLoc(*expr, sm));
    }
    if (expectedType.packedElementWidth() <= 0) {
        throwConstantError("Integral constant type must have a positive width");
    }
    const ConstEvaluator evaluator(ctx, &pkgRegistry, scope, &sm);
    const Type& actual = evaluator.typeOf(expr, &expectedType);
    if (!actual.packed()) checkAssign(expectedType, actual, resolveSourceLoc(*expr, sm));
    const int width = expectedType.packedElementWidth();
    const auto bits = evaluator.at(expr, std::max(width, actual.packedElementWidth()), isSigned(actual), &expectedType)
        .resized(width, isSigned(expectedType));
    return ConstantValue::bitWords(expectedType, {bits.words().begin(), bits.words().end()});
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
