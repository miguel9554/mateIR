#include "frontends/systemverilog/elaboration/type_resolve.h"
#include "mateir/type_rules.h"

#include "frontends/systemverilog/elaboration/constant_eval.h"
#include "frontends/systemverilog/elaboration/expr_build.h"
#include "frontends/systemverilog/syntax_helpers.h"
#include "util/source_loc_resolve.h"

#include "slang/syntax/AllSyntax.h"
#include "slang/syntax/SyntaxKind.h"

#include <cctype>
#include <cstdint>
#include <format>
#include <limits>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace slang::syntax;

namespace mate {

// IntegerType
// KeywordType
// NamedType
// StructUnionType
// EnumType
// TypeReference
// VirtualInterfaceType
// ImplicitType

// Evaluate one `[N]` / `[a:b]` selector as a dimension. A bare `[N]` is
// `[0:N-1]`.
static Dimension resolveSelectorDimension(
        const SelectorSyntax& selector,
        const ParameterContext& ctx,
        const PackageRegistry* pkgRegistry,
        const slang::SourceManager* sm,
        const ConstScope& scope) {
    // A dimension bound is an int: a value out of int range is an error, never truncated.
    auto bound = [&](int64_t value, const ExpressionSyntax& at) {
        if (value < std::numeric_limits<int>::min() || value > std::numeric_limits<int>::max()) {
            throw CompilerError(
                "Dimension bound " + std::to_string(value) + " is out of the supported int range",
                sm ? std::optional<SourceLoc>(resolveSourceLoc(at, *sm)) : std::nullopt);
        }
        return static_cast<int>(value);
    };
    if (selector.kind == SyntaxKind::BitSelect) {
        auto& bitSelect = selector.as<BitSelectSyntax>();
        int64_t size = evaluateConstantExpr(bitSelect.expr, ctx, pkgRegistry, scope, sm);
        const int checkedSize = bound(size, *bitSelect.expr);
        return Dimension{.left = 0, .right = bound(int64_t{checkedSize} - 1, *bitSelect.expr)};
    }
    if (selector.kind == SyntaxKind::SimpleRangeSelect) {
        auto& rangeSelect = selector.as<RangeSelectSyntax>();
        int64_t left = evaluateConstantExpr(rangeSelect.left, ctx, pkgRegistry, scope, sm);
        int64_t right = evaluateConstantExpr(rangeSelect.right, ctx, pkgRegistry, scope, sm);
        return Dimension{.left = bound(left, *rangeSelect.left),
                         .right = bound(right, *rangeSelect.right)};
    }
    throw CompilerError(
        "Only simple range select supported, got: " +
        std::string(toString(selector.kind)),
        sm ? std::optional<SourceLoc>(resolveSourceLoc(selector, *sm)) : std::nullopt);
}

std::vector<Dimension> ResolveDimensions(
        const SyntaxList<VariableDimensionSyntax>& dimensionsSyntaxList,
        const ParameterContext& ctx,
        const PackageRegistry* pkgRegistry,
        const slang::SourceManager* sm,
        const ConstScope& scope){
    std::vector<Dimension> resolvedDimensions;
    // Parse dimensionsSyntax from syntax
    if (!dimensionsSyntaxList.empty()) {
        for (const auto* dimSyntax : dimensionsSyntaxList) {
            if (!dimSyntax->specifier) {
                throw CompilerError("Dimension specifier is null");
            }

            if (dimSyntax->specifier->kind != SyntaxKind::RangeDimensionSpecifier) {
                throw CompilerError(
                    "Only range dimension specifier supported, got: " +
                    std::string(toString(dimSyntax->specifier->kind)),
                    sm ? std::optional<SourceLoc>(resolveSourceLoc(*dimSyntax->specifier, *sm)) : std::nullopt);
            }

            auto& rangeSpec = dimSyntax->specifier->as<RangeDimensionSpecifierSyntax>();

            resolvedDimensions.push_back(resolveSelectorDimension(
                *rangeSpec.selector, ctx, pkgRegistry, sm, scope));
        }
    } else {
        // Commit C represents plain logic as a scalar instead of [0:0].
        resolvedDimensions.push_back(Dimension{.left = 0, .right = 0});
    }
    return resolvedDimensions;
}

void dropLegacySingletonUnpackedDimension(std::vector<Dimension>& dims) {
    // ResolveDimensions uses [0:0] for an omitted range. Commit C distinguishes this
    // placeholder from an explicit [0:0]. Constant formals already keep the explicit range.
    if (dims.size() == 1 && dims.front() == Dimension{0, 0}) {
        dims.clear();
    }
}

Type composeType(Type t,
                 const std::vector<Dimension>& packedDims,
                 const std::vector<Dimension>& unpackedDims,
                 const std::optional<SourceLoc>& loc) {
    if (!packedDims.empty()) {
        if (t.hasUnpackedDimensions()) {
            throw CompilerError(
                "packed dimensions cannot be applied to a type that has unpacked dimensions",
                loc);
        }
        if (t.hasStructBase() && !t.structInfo().is_packed) {
            throw CompilerError(
                "packed dimensions cannot be applied to an unpacked struct", loc);
        }
        t = t.withPackedDimensions(packedDims, loc);
    }
    return unpackedDims.empty() ? t : t.withUnpackedDimensions(unpackedDims, loc);
}

// Dimensions of a typedef/declarator list. Unlike ResolveDimensions, an empty
// list yields no dimensions.
static std::vector<Dimension> resolveOptionalDimensions(
        const SyntaxList<VariableDimensionSyntax>& dims,
        const ParameterContext& ctx,
        const PackageRegistry* pkgRegistry,
        const slang::SourceManager* sm,
        const ConstScope& scope) {
    if (dims.empty()) return {};
    return ResolveDimensions(dims, ctx, pkgRegistry, sm, scope);
}

Type resolveNamedType(const NameSyntax& syntax,
                      const ParameterContext& ctx,
                      const ConstScope& scope,
                      const PackageRegistry* pkgRegistry,
                      const slang::SourceManager* sm) {
    const auto typeLoc =
        sm ? std::optional<SourceLoc>(resolveSourceLoc(syntax, *sm)) : std::nullopt;
    // The name is `T`, `T [p...]`, `pkg::T` or `pkg::T [p...]`; the
    // selectors are packed dimensions applied on top of the named type.
    const NameSyntax* nameNode = &syntax;
    const NameSyntax* pkgNode = nullptr;
    if (nameNode->kind == SyntaxKind::ScopedName) {
        const auto& scoped = nameNode->as<ScopedNameSyntax>();
        if (!isPackageScopedName(scoped)) {
            throw CompilerError("Expected package qualification in type name", typeLoc);
        }
        pkgNode = scoped.left;
        nameNode = scoped.right;
    }
    std::string typeName;
    const SyntaxList<ElementSelectSyntax>* selectors = nullptr;
    if (nameNode->kind == SyntaxKind::IdentifierName) {
        typeName = std::string(nameNode->as<IdentifierNameSyntax>().identifier.valueText());
    } else if (nameNode->kind == SyntaxKind::IdentifierSelectName) {
        const auto& sel = nameNode->as<IdentifierSelectNameSyntax>();
        typeName = std::string(sel.identifier.valueText());
        selectors = &sel.selectors;
    } else {
        throw CompilerError(
            "Unsupported type name: " + std::string(toString(nameNode->kind)), typeLoc);
    }

    Type base = [&]() -> Type {
        if (pkgNode) {
            if (pkgNode->kind != SyntaxKind::IdentifierName) {
                throw CompilerError(
                    "Unsupported package name in type: " + std::string(toString(pkgNode->kind)),
                    typeLoc);
            }
            std::string pkgName(pkgNode->as<IdentifierNameSyntax>().identifier.valueText());
            if (!pkgRegistry) throw CompilerError("No package registry available for qualified type: " + pkgName + "::" + typeName, typeLoc);
            auto pkgIt = pkgRegistry->find(pkgName);
            if (pkgIt == pkgRegistry->end()) throw CompilerError("Unknown package: " + pkgName, typeLoc);
            auto it = pkgIt->second.namedTypes.find(typeName);
            if (it == pkgIt->second.namedTypes.end()) throw CompilerError("Unknown type: " + pkgName + "::" + typeName, typeLoc);
            return it->second;
        } else {
            const Symbol* sym = scope.symbols->lookup(scope.scope, typeName, typeLoc);
            if (!sym) throw CompilerError("Unknown type: " + typeName, typeLoc);
            if (sym->kind != SymKind::Typedef) {
                throw CompilerError("'" + typeName + "' is not a type", typeLoc);
            }
            const Scope& declaring = scope.symbols->scope(sym->scope);
            if (declaring.kind == ScopeKind::Package && pkgRegistry) {
                const auto& types = pkgRegistry->at(declaring.package).namedTypes;
                auto type = types.find(typeName);
                if (type == types.end()) {
                    throw CompilerError("Package type '" + declaring.package + "::" + typeName +
                                        "' is not yet defined", typeLoc);
                }
                return type->second;
            } else {
                if (!sym->type) throw CompilerError("Unknown type: " + typeName, typeLoc);
                return *sym->type;
            }
        }
    }();

    std::vector<Dimension> packedDims;
    if (selectors) {
        for (const auto* elem : *selectors) {
            if (!elem->selector) {
                throw CompilerError("Empty packed dimension on type " + typeName, typeLoc);
            }
            packedDims.push_back(resolveSelectorDimension(
                *elem->selector, ctx, pkgRegistry, sm, scope));
        }
    }
    return composeType(std::move(base), packedDims, {}, typeLoc);
}

static Type buildUnionType(const StructUnionTypeSyntax& syntax,
                           const std::string& typeName, const std::string& typeIdentity,
                           const ParameterContext& ctx, const ConstScope& scope,
                           const PackageRegistry* pkgRegistry, const slang::SourceManager* sm);

std::string enumTypeIdentity(const ConstScope& scope, std::string_view declaration) {
    if (scope.symbols && scope.scope != InvalidScope) {
        const auto& path = scope.symbols->scope(scope.scope).path;
        for (auto id = scope.scope; id != InvalidScope;) {
            const auto& current = scope.symbols->scope(id);
            if (!current.package.empty()) return std::format("{}::{}", current.package, declaration);
            if (!current.occurrence.empty()) {
                return path.empty() ? std::format("{}::{}", current.occurrence, declaration)
                    : std::format("{}.{}::{}", current.occurrence, path, declaration);
            }
            id = current.view_of != InvalidScope ? current.view_of : current.parent;
        }
    }
    return std::format("$unit::{}", declaration);
}

Type resolveType(
    const DataTypeSyntax& syntax,
    const ParameterContext& ctx,
    const ConstScope& scope,
    const PackageRegistry* pkgRegistry,
    const slang::SourceManager* sm,
    const std::string& memberIdentity)
{
    if (syntax.kind == SyntaxKind::NamedType) {
        return resolveNamedType(*syntax.as<NamedTypeSyntax>().name, ctx, scope, pkgRegistry, sm);
    }

    // Inline enum type: resolve directly, generating an anonymous name from the syntax pointer
    // to ensure two references to the same syntax node produce the same type identity.
    if (syntax.kind == SyntaxKind::EnumType) {
        auto& enumSyntax = syntax.as<EnumTypeSyntax>();
        std::string typeName = "$anon_enum_" +
            std::to_string(reinterpret_cast<uintptr_t>(&enumSyntax));
        const auto token = enumSyntax.keyword.location();
        const auto identity = memberIdentity.empty()
            ? enumTypeIdentity(scope, std::format("enum [buffer {}, offset {}]",
                                                  token.buffer().getId(), token.offset()))
            : memberIdentity;
        return resolveEnumType(enumSyntax, std::move(typeName), identity, ctx, scope, pkgRegistry, sm);
    }

    if (syntax.kind == SyntaxKind::StructType || syntax.kind == SyntaxKind::UnionType) {
        const auto& aggregate = syntax.as<StructUnionTypeSyntax>();
        const auto loc = sm ? std::optional(resolveSourceLoc(syntax, *sm)) : std::nullopt;
        const auto keywordLoc = aggregate.keyword.location();
        const bool isStruct = syntax.kind == SyntaxKind::StructType;
        const std::string typeName = !memberIdentity.empty() ? memberIdentity : std::format(
            "unnamed {} at {}", isStruct ? "struct" : "union",
            loc ? loc->str() : std::to_string(keywordLoc.offset()));
        // The raw token position distinguishes both macro expansions and tokens within one expansion.
        const std::string identity = !memberIdentity.empty() ? memberIdentity : std::format(
            "{} [buffer {}, offset {}]", typeName, keywordLoc.buffer().getId(), keywordLoc.offset());
        Type type = isStruct
            ? buildStructType(typeName, identity, aggregate,
                              resolveStructFields(aggregate, typeName, identity, ctx, scope, pkgRegistry, sm), loc)
            : buildUnionType(aggregate, typeName, identity, ctx, scope, pkgRegistry, sm);
        return composeType(std::move(type),
                           resolveOptionalDimensions(aggregate.dimensions, ctx, pkgRegistry, sm, scope), {}, loc);
    }

    SyntaxList<VariableDimensionSyntax> packedDimensionsSyntax = nullptr;

    bool is_signed;
    int scalarWidth = 1;

    switch (syntax.kind){
        case SyntaxKind::ImplicitType: {
            packedDimensionsSyntax = (syntax.as<ImplicitTypeSyntax>()).dimensions;
            is_signed = syntax.as<ImplicitTypeSyntax>().signing.valueText() == "signed";
            break;
        }
        case SyntaxKind::LogicType: {
            packedDimensionsSyntax = (syntax.as<IntegerTypeSyntax>()).dimensions;
            is_signed = (syntax.as<IntegerTypeSyntax>()).signing.rawText() == "signed";
            break;
        }
        case SyntaxKind::BitType: {
            packedDimensionsSyntax = (syntax.as<IntegerTypeSyntax>()).dimensions;
            is_signed = (syntax.as<IntegerTypeSyntax>()).signing.rawText() == "signed";
            break;
        }
        case SyntaxKind::RegType: {
            packedDimensionsSyntax = (syntax.as<IntegerTypeSyntax>()).dimensions;
            is_signed = (syntax.as<IntegerTypeSyntax>()).signing.rawText() == "signed";
            break;
        }
        case SyntaxKind::ByteType:
            scalarWidth = 8;
            is_signed = syntax.as<IntegerTypeSyntax>().signing.rawText() != "unsigned";
            break;
        case SyntaxKind::ShortIntType:
            scalarWidth = 16;
            is_signed = syntax.as<IntegerTypeSyntax>().signing.rawText() != "unsigned";
            break;
        case SyntaxKind::IntType:
        case SyntaxKind::IntegerType:
            scalarWidth = 32;
            is_signed = syntax.as<IntegerTypeSyntax>().signing.rawText() != "unsigned";
            break;
        case SyntaxKind::LongIntType:
        case SyntaxKind::TimeType:
            scalarWidth = 64;
            is_signed = syntax.as<IntegerTypeSyntax>().signing.rawText() != "unsigned";
            break;
        default:
            throw CompilerError(
                "Unsupported type: " +
                std::string(toString(syntax.kind)),
                sm ? std::optional(resolveSourceLoc(syntax, *sm)) : std::nullopt);
    }

    // Commit C rejects extra packed dimensions on predefined-width integer types.
    if (scalarWidth > 1) {
        return Type::makeInteger(scalarWidth, is_signed, {{scalarWidth - 1, 0}});
    }
    const auto packedDimensions = ResolveDimensions(packedDimensionsSyntax, ctx, pkgRegistry, sm, scope);

    return Type::makeInteger(scalarWidth, is_signed).withPackedDimensions(
        packedDimensions, sm ? std::optional(resolveSourceLoc(syntax, *sm)) : std::nullopt);
}

// Type of a parameter declared with an ImplicitType (IEEE 1800-2023 6.20.2).
//   packed dims: the declared type (signing from the keyword).
//   `signed` alone: signed, the value's width.
//   neither: the type of the final value.
// The final value is the override when there is one (its self type, as the parent evaluated it),
// else the default: a name of another constant has that constant's type; any other expression
// its IEEE self-determined type (`3+4` is int, `4'hF+4'h1` is 4-bit unsigned). A bit-vector value
// of an enum or struct type is taken as a flat integer of its width and sign. A string literal
// uses its self-determined byte width, including the NUL byte for "". An aggregate override
// value gives its own type.
static Type resolveImplicitParamType(const UnresolvedParam& param,
                                     const ConstantValue* overrideValue,
                                     const ParameterContext& ctx, const ConstScope& scope,
                                     const PackageRegistry* pkgRegistry,
                                     const slang::SourceManager* sm) {
    const auto& implicitType = param.type.syntax->as<ImplicitTypeSyntax>();
    const bool declaredSigned = implicitType.signing.valueText() == "signed";
    const bool hasSigning = !implicitType.signing.valueText().empty();
    if (!implicitType.dimensions.empty()) {
        return resolveType(*param.type.syntax, ctx, scope, pkgRegistry, sm);
    }
    std::optional<Type> valueType;
    if (overrideValue) {
        if (overrideValue->isAggregate() && !hasSigning) return overrideValue->type();
        if (overrideValue->isBits()) valueType = overrideValue->type();
    } else if (param.defaultValue) {
        const ExpressionSyntax* expr = param.defaultValue;
        while (expr->kind == SyntaxKind::ParenthesizedExpression) {
            expr = expr->as<ParenthesizedExpressionSyntax>().expression;
        }
        if (expr->kind == SyntaxKind::IdentifierName || expr->kind == SyntaxKind::ScopedName) {
            if (!pkgRegistry || !sm) {
                throw CompilerError(
                    "Untyped parameter '" + param.name + "' needs a package registry and source manager");
            }
            const ConstantValue named = namedConstantValue(expr, ctx, *pkgRegistry, scope, *sm);
            if (named.type().isUnpackedStruct() && !hasSigning) return named.type();
            if (named.isBits()) valueType = named.type();
        } else if (expr->kind != SyntaxKind::AssignmentPatternExpression) {
            try {
                if (auto unpacked = evaluateUnpackedConstant(expr, ctx, pkgRegistry, scope, sm);
                    unpacked && !hasSigning) {
                    return unpacked->type();
                }
                valueType = constantSelfType(expr, ctx, pkgRegistry, scope, sm);
            } catch (const CompilerError& error) {
                if (error.loc || !sm) throw;
                throw CompilerError(error.what(), resolveSourceLoc(*expr, *sm));
            }
        }
    }
    if (!valueType) return Type::makeInteger(32, declaredSigned, {{31, 0}});
    const int width = valueType->packedElementWidth();
    return Type::makeInteger(width, hasSigning ? declaredSigned : valueType->integralSigned(),
                             width > 1 ? std::vector<Dimension>{{width - 1, 0}}
                                       : std::vector<Dimension>{});
}

// An override value converted to the parameter's declared type, as an assignment (IEEE 1800-2023
// 23.10, 10.8): a bit-vector value is truncated, or extended by its own sign, to a packed type
// (integral, enum or packed struct; a packed aggregate value is flattened first, except into a
// packed struct, which keeps it). An unpacked aggregate type keeps an aggregate value as given.
// A real value is kept. Anything else is a located error.
static ConstantValue convertParamOverride(const ConstantValue& value, const Type& declared,
                                          const UnresolvedParam& param,
                                          const slang::SourceManager* sm,
                                          const SourceLoc* overrideSite) {
    // The override's own site; without one (a --params value) the parameter's declaration.
    auto loc = [&]() -> std::optional<SourceLoc> {
        if (overrideSite) return *overrideSite;
        if (!sm) return std::nullopt;
        if (param.defaultValue) return resolveSourceLoc(*param.defaultValue, *sm);
        return resolveSourceLoc(*param.type.syntax, *sm);
    };
    if (value.isReal()) return value;
    // An enum-typed parameter takes only a value of that enum (IEEE 1800-2023 6.19.3: any other
    // integral value needs an explicit cast).
    if (declared.isEnum()) {
        const Type& given = value.type();
        if (!given.isEnum() || given.enumInfo().type_name != declared.enumInfo().type_name) {
            throw CompilerError("Parameter '" + param.name + "': override value " +
                                    value.debugString() + " is not of enum type '" +
                                    declared.enumInfo().type_name +
                                    "'; an explicit cast is required (IEEE 1800-2023 6.19.3)",
                                loc());
        }
    }
    const bool packed = !declared.hasUnpackedDimensions() &&
                        !(declared.hasStructBase() && !declared.hasPackedStructBase());
    // An aggregate override must have the declared struct type or unpacked array shape.
    if (value.isAggregate() && (declared.usesAggregateStorage())) {
        const Type& given = value.type();
        // A packed struct array of the same size is assignable whatever its numbering.
        bool same = given.hasStructBase() == declared.hasStructBase() &&
                    given.unpackedRanges().size() == declared.unpackedRanges().size() &&
                    (given.packedRanges() == declared.packedRanges() ||
                     (given.hasStructBase() && !given.hasUnpackedDimensions() &&
                      sameAggregateStructTypedefShape(given, declared, true)));
        for (size_t i = 0; same && i < given.unpackedRanges().size(); ++i) {
            same = given.unpackedRanges()[i].size() == declared.unpackedRanges()[i].size();
        }
        if (same && declared.hasStructBase()) {
            same = given.structInfo().type_identity == declared.structInfo().type_identity;
        } else if (same) {
            same = given.baseKind() == declared.baseKind() && given.packedElementWidth() == declared.packedElementWidth();
            if (same && declared.hasUnpackedDimensions()) {
                if (declared.baseKind() == TypeKind::Enum) {
                    same = given.enumInfo().type_name == declared.enumInfo().type_name;
                } else if (declared.baseKind() == TypeKind::Union) {
                    same = given.unionInfo().type_identity == declared.unionInfo().type_identity;
                } else {
                    same = isSigned(given) == isSigned(declared);
                }
            }
        }
        if (!same) {
            throw CompilerError("Parameter '" + param.name + "': override value " +
                                    value.debugString() +
                                    " does not match the declared aggregate type",
                                loc());
        }
    }
    try {
        if (packed || value.isAggregate()) {
            return convertConstantToType(value, declared, loc());
        }
    } catch (const CompilerError& error) {
        if (error.loc) throw;
        throw CompilerError("Parameter '" + param.name + "': override value " +
                                value.debugString() + " cannot convert to its declared type: " +
                                error.what(),
                            loc());
    }
    throw CompilerError("Parameter '" + param.name + "': override value " + value.debugString() +
                            " cannot convert to its unpacked declared type",
                        loc());
}

namespace {

// True when `value`, read with its own sign, lies in the range of a `width`-bit base type of
// sign `baseSigned` (IEEE 1800-2023 6.19): 0..2^w-1 for an unsigned base, -2^(w-1)..2^(w-1)-1
// for a signed one. `value` is at least `width` bits wide.
bool inBaseRange(const BitVectorValue& value, int width, bool baseSigned) {
    const int have = value.width();
    const bool negative = value.isSigned() && value.getBit(have - 1);
    if (negative && !baseSigned) return false;
    // Every bit from the base's sign bit (signed) or past its top (unsigned) must extend the
    // value's sign.
    for (int bit = baseSigned ? width - 1 : width; bit < have; ++bit) {
        if (value.getBit(bit) != negative) return false;
    }
    return true;
}

// The base type as written, whitespace-normalized ("logic[3:0]", "bit signed[3:0]"); "int" for
// the default base.
std::string enumBaseTypeText(const EnumTypeSyntax& syntax) {
    if (!syntax.baseType) return "int";
    std::string words;  // whitespace runs collapsed to one space, trimmed
    for (const char c : syntax.baseType->toString()) {
        if (!std::isspace(static_cast<unsigned char>(c))) {
            words += c;
        } else if (!words.empty() && words.back() != ' ') {
            words += ' ';
        }
    }
    if (!words.empty() && words.back() == ' ') words.pop_back();
    const auto isBracket = [](char c) {
        return std::string_view("[:]").find(c) != std::string_view::npos;
    };
    std::string text;  // no space next to '[', ':' or ']'
    for (size_t i = 0; i < words.size(); ++i) {
        const bool bracketNext = i + 1 < words.size() && isBracket(words[i + 1]);
        const bool bracketPrev = !text.empty() && isBracket(text.back()) && text.back() != ']';
        if (words[i] == ' ' && (bracketNext || bracketPrev)) continue;
        text += words[i];
    }
    return text;
}

}  // namespace

Type resolveEnumType(const EnumTypeSyntax& syntax, std::string typeName, std::string typeIdentity,
                     const ParameterContext& ctx, const ConstScope& scope,
                     const PackageRegistry* pkgRegistry, const slang::SourceManager* sm) {
    if (!syntax.dimensions.empty()) {
        const bool isTypedef = syntax.parent && syntax.parent->kind == SyntaxKind::TypedefDeclaration;
        throw CompilerError(isTypedef ? "packed dimensions on a typedef enum are not supported"
                                      : "packed dimensions on an unnamed enum are not supported",
                            sm ? std::optional(resolveSourceLoc(syntax, *sm)) : std::nullopt);
    }
    const Type base = syntax.baseType
        ? resolveType(*syntax.baseType, ctx, scope, pkgRegistry, sm)
        : Type::makeInteger(32, true, {{31, 0}});
    if (!base.packed()) {
        throw CompilerError(
            "enum base type must be packed, got '" + enumBaseTypeText(syntax) + "'",
            sm ? std::optional(resolveSourceLoc(*syntax.baseType, *sm)) : std::nullopt);
    }
    const int width = base.packedElementWidth();
    const bool baseSigned = isSigned(base);
    if (syntax.baseType) {
        for (const Dimension& dim : base.packedRanges()) {
            // Commit C keeps the base type and its range. A range other than [N-1:0] would
            // renumber the bits of selects on the enum.
            if (dim.right != 0 || dim.left < 0) {
                const std::optional<SourceLoc> baseLoc =
                    sm ? std::optional<SourceLoc>(resolveSourceLoc(*syntax.baseType, *sm))
                       : std::nullopt;
                throw CompilerError(std::format(
                    "enum base range must be [N-1:0], got [{}:{}] in '{}'",
                    dim.left, dim.right, enumBaseTypeText(syntax)), baseLoc);
            }
        }
    }
    std::vector<EnumMember> members;
    for (const auto* decl : syntax.members) {
        const std::string name(decl->name.valueText());
        const std::optional<SourceLoc> loc =
            sm ? std::optional<SourceLoc>(resolveSourceLoc(*decl, *sm)) : std::nullopt;
        BitVectorValue value;
        if (decl->initializer) {
            const ExpressionSyntax* expr = decl->initializer->expr;
            if (expr->kind == SyntaxKind::IntegerVectorExpression) {
                const auto sizeText = expr->as<IntegerVectorExpressionSyntax>().size.rawText();
                if (!sizeText.empty() && parseLiteralSize(sizeText, loc) != width) {
                    throw CompilerError(std::format(
                        "Enum member '{}': sized literal of {} bits does not match the {}-bit "
                        "base type (IEEE 1800-2023 6.19)",
                        name, parseLiteralSize(sizeText, loc), width), loc);
                }
            }
            // Assignment context: evaluated at max(base, self) width with its own sign.
            const Type self = constantSelfType(expr, ctx, pkgRegistry, scope, sm);
            const BitVectorValue wide = evaluateConstantAt(
                expr, std::max(width, self.packedElementWidth()), isSigned(self), ctx, pkgRegistry, scope, sm);
            // The value must lie in the base type's range, read with its own sign; an unsigned
            // value exactly as wide as the base is taken as its bit pattern (as slang does).
            const bool bitPattern = !isSigned(self) && self.packedElementWidth() == width;
            if (!bitPattern && !inBaseRange(wide, width, baseSigned)) {
                throw CompilerError(std::format(
                    "Enum member '{}': enum value {} is out of range for base type '{}' "
                    "(IEEE 1800-2023 6.19)",
                    name, wide.toDecimalString(), enumBaseTypeText(syntax)), loc);
            }
            value = wide.resized(width, baseSigned);
        } else if (members.empty()) {
            value = BitVectorValue::zero(width, baseSigned);
        } else {
            const BitVectorValue& previous = members.back().value;
            value = previous.add(BitVectorValue::fromU64(1, width, baseSigned))
                        .resized(width, baseSigned);
            const bool overflow = baseSigned
                ? (!previous.getBit(width - 1) && value.getBit(width - 1))
                : value.isZero();
            if (overflow) {
                throw CompilerError(std::format(
                    "Enum member '{}': the value after '{}' ({}) overflows the {}-bit base type "
                    "(IEEE 1800-2023 6.19)",
                    name, members.back().name, previous.toDecimalString(), width), loc);
            }
        }
        for (const auto& prior : members) {
            if (prior.value.eq(value)) {
                throw CompilerError(std::format(
                    "Enum members '{}' and '{}' have the same value {} (IEEE 1800-2023 6.19)",
                    prior.name, name, value.toDecimalString()), loc);
            }
        }
        members.push_back({name, std::move(value)});
    }
    return Type::makeEnum({std::move(typeName), std::move(typeIdentity)}, base, std::move(members));
}

ConstantValue enumMemberConstant(const Type& enumType, const EnumMember& member) {
    const auto words = member.value.words();
    return ConstantValue::bitWords(enumType, std::vector<uint64_t>(words.begin(), words.end()));
}

// Resolve an UnresolvedParam to Param
// TODO: Actually evaluate the type syntax and dimension expressions
Param resolveParameter(const UnresolvedParam& param, const ParameterContext& topCtx,
                               ParameterContext& localCtx, bool isLocal,
                               const ConstScope& scope,
                               const PackageRegistry* pkgRegistry,
                               const slang::SourceManager* sm,
                               const ParamOverrideSites* overrideSites) {
    // An override: the value the parent evaluated (self-determined, in its own scope).
    const ConstantValue* overrideValue = nullptr;
    if (!isLocal) {
        if (auto it = topCtx.values.find(param.name); it != topCtx.values.end()) {
            overrideValue = &it->second;
        }
    }
    ParameterContext mergedForType = topCtx;
    for (const auto& [k, v] : localCtx.values) mergedForType.values[k] = v;
    Param resolved{{param.name, param.type.syntax->kind == SyntaxKind::ImplicitType
        ? resolveImplicitParamType(param, overrideValue, mergedForType, scope, pkgRegistry, sm)
        : resolveType(
            *param.type.syntax, localCtx,
            scope,
            pkgRegistry,
            sm)}};

    if (param.dimensions.syntax && !param.dimensions.syntax->empty()) {
        resolved.type = composeType(
            std::move(resolved.type), {},
            ResolveDimensions(*param.dimensions.syntax, localCtx, pkgRegistry, sm, scope),
            param.valueParamLoc);
    }

    // Localparams cannot be overridden by instantiation context
    if (isLocal) {
        if (!param.defaultValue) {
            throw CompilerError(
                "Localparam '" + param.name + "' must have a default value");
        }
        ParameterContext mergedCtx = topCtx;
        for (const auto& [k, v] : localCtx.values) {
            mergedCtx.values[k] = v;
        }
        if (!pkgRegistry || !sm) {
            throw CompilerError("Typed localparam evaluation requires package registry and source manager");
        }
        try {
            resolved.value = evaluateConstantValue(
                param.defaultValue, resolved.type, mergedCtx, *pkgRegistry, scope, *sm);
        } catch (const CompilerError& error) {
            if (error.loc) throw;
            throw CompilerError(error.what(), resolveSourceLoc(*param.defaultValue, *sm));
        }
        localCtx.values[param.name] = resolved.value;
        return resolved;
    }

    // An override, converted to the declared type. The local context, which later lookups prefer
    // over the parent's, holds the converted value.
    if (overrideValue) {
        const SourceLoc* site = nullptr;
        if (overrideSites) {
            if (auto it = overrideSites->find(param.name); it != overrideSites->end()) {
                site = &it->second;
            }
        }
        resolved.value = convertParamOverride(*overrideValue, resolved.type, param, sm, site);
        localCtx.values[param.name] = resolved.value;
    } else if (param.defaultValue) {
        // Evaluate the default value expression
        // First merge contexts
        ParameterContext mergedCtx = topCtx;
        for (const auto& [k, v] : localCtx.values) {
            mergedCtx.values[k] = v;
        }

        if (!pkgRegistry || !sm) {
            throw CompilerError("Typed parameter evaluation requires package registry and source manager");
        }
        try {
            resolved.value = evaluateConstantValue(
                param.defaultValue, resolved.type, mergedCtx, *pkgRegistry, scope, *sm);
        } catch (const CompilerError& error) {
            if (error.loc) throw;
            throw CompilerError(error.what(), resolveSourceLoc(*param.defaultValue, *sm));
        }
        localCtx.values[param.name] = resolved.value;
    } else {
        std::ostringstream oss;

        oss << "Parameter '" << param.name
            << "' has no value in context and no default value.\n\n";

        oss << "Top context values:\n";
        for (const auto& [k, v] : topCtx.values) {
            oss << "  '" << k << "' -> '" << v.debugString() << "'\n";
        }

        oss << "\nLocal context values:\n";
        for (const auto& [k, v] : localCtx.values) {
            oss << "  '" << k << "' -> '" << v.debugString() << "'\n";
        }

        throw CompilerError(oss.str());
    }

    return resolved;
}

std::vector<StructField> resolveStructFields(
    const StructUnionTypeSyntax& structSyntax,
    const std::string& typeName,
    const std::string& typeIdentity,
    const ParameterContext& ctx,
    const ConstScope& scope,
    const PackageRegistry* pkgRegistry,
    const slang::SourceManager* sm) {
    std::vector<StructField> fields;
    std::set<std::string> seenNames;
    for (const auto* member : structSyntax.members) {
        const std::string memberIdentity =
            typeIdentity + "." + std::string(member->declarators[0]->name.valueText());
        Type memberType = resolveType(*member->type, ctx, scope, pkgRegistry, sm, memberIdentity);
        for (const auto* declarator : member->declarators) {
            const auto loc = sm ? std::optional(resolveSourceLoc(*declarator, *sm)) : std::nullopt;
            if (declarator->initializer) {
                throw CompilerError("struct member initializers/defaults are not supported", loc);
            }
            const auto dims =
                resolveOptionalDimensions(declarator->dimensions, ctx, pkgRegistry, sm, scope);
            std::string fieldName(declarator->name.valueText());
            if (!seenNames.insert(fieldName).second) {
                throw CompilerError("duplicate field name in struct typedef '" + typeName + "': " + fieldName, loc);
            }
            fields.push_back({
                .name = fieldName,
                .type = composeType(memberType, {}, dims, loc),
            });
        }
    }
    return fields;
}

Type buildStructType(const std::string& typeName,
                     const std::string& typeIdentity,
                     const StructUnionTypeSyntax& structSyntax,
                     std::vector<StructField> fields,
                     const std::optional<SourceLoc>& loc) {
    // An omitted optional keyword is a default token whose isMissing() is false; test the kind.
    const bool isPacked = structSyntax.packed.kind == slang::parsing::TokenKind::PackedKeyword;
    if (isPacked) {
        for (const auto& field : fields) {
            if (field.type.isUnpackedStruct() || field.type.hasUnpackedDimensions()) {
                throw CompilerError("packed struct '" + typeName + "' member '" + field.name +
                                        "' has an unpacked type (IEEE 1800-2023 7.2.1)",
                                    loc);
            }
        }
    }
    return Type::makeStruct({typeName, typeIdentity}, isPacked, std::move(fields), loc);
}

Type resolveStructTypedef(const UnresolvedTypedef& typedefDecl,
                                 const ParameterContext& ctx,
                                 const ConstScope& scope,
                                 const std::string& typeIdentity,
                                 const PackageRegistry* pkgRegistry,
                                 const slang::SourceManager* sm) {
    if (typedefDecl.syntax->kind != SyntaxKind::StructType) {
        throw CompilerError("Expected struct typedef syntax");
    }
    const auto& structSyntax = typedefDecl.syntax->as<StructUnionTypeSyntax>();
    auto fields = resolveStructFields(structSyntax, typedefDecl.name, typeIdentity, ctx, scope, pkgRegistry, sm);
    return buildStructType(typedefDecl.name, typeIdentity, structSyntax, std::move(fields),
                           sm ? std::optional<SourceLoc>(resolveSourceLoc(*typedefDecl.syntax, *sm))
                              : std::nullopt);
}

Type resolveUnionTypedef(const UnresolvedTypedef& typedefDecl,
                         const ParameterContext& ctx, const ConstScope& scope,
                         const std::string& typeIdentity, const PackageRegistry* pkgRegistry,
                         const slang::SourceManager& sm) {
    return buildUnionType(typedefDecl.syntax->as<StructUnionTypeSyntax>(), typedefDecl.name,
                          typeIdentity, ctx, scope, pkgRegistry, &sm);
}

static Type buildUnionType(const StructUnionTypeSyntax& syntax,
                           const std::string& typeName, const std::string& typeIdentity,
                           const ParameterContext& ctx, const ConstScope& scope,
                           const PackageRegistry* pkgRegistry, const slang::SourceManager* sm) {
    std::vector<StructField> members;
    std::set<std::string> names;
    int width = 0;
    for (const auto* member : syntax.members) {
        const std::string memberIdentity =
            typeIdentity + "." + std::string(member->declarators[0]->name.valueText());
        Type type = resolveType(*member->type, ctx, scope, pkgRegistry, sm, memberIdentity);
        for (const auto* declarator : member->declarators) {
            const auto loc = sm ? std::optional(resolveSourceLoc(*declarator, *sm)) : std::nullopt;
            const std::string name(declarator->name.valueText());
            if (!names.insert(name).second) {
                throw CompilerError("duplicate union member '" + name + "'", loc);
            }
            if (declarator->initializer) {
                throw CompilerError("union member initializers are not supported", loc);
            }
            if ((type.hasStructBase() && !type.hasPackedStructBase()) || type.hasUnpackedDimensions() ||
                !declarator->dimensions.empty()) {
                throw CompilerError("union member '" + name + "' has an unpacked type", loc);
            }
            if (members.empty()) width = type.packedElementWidth();
            if (width != type.packedElementWidth()) {
                throw CompilerError(
                    std::format("union member '{}' is {} bits, expected {} (IEEE 1800-2023 7.3.1)",
                                name, type.packedElementWidth(), width), loc);
            }
            members.push_back({name, type});
        }
    }
    if (width <= 0) {
        throw CompilerError("packed union must have a positive width",
                            sm ? std::optional(resolveSourceLoc(syntax, *sm)) : std::nullopt);
    }
    return Type::makeUnion({typeName, typeIdentity}, std::move(members));
}

Type resolveLocalparamType(const UnresolvedParam& param,
                           const ParameterContext& ctx,
                           const ConstScope& scope,
                           const std::string& typeIdentity,
                           const PackageRegistry& pkgRegistry,
                           const slang::SourceManager& sourceManager) {
    if (!param.defaultType) {
        throw CompilerError("Type localparam '" + param.name + "' requires a default type",
                            param.typeParamLoc);
    }
    if (param.defaultType->kind == SyntaxKind::StructType) {
        const auto& syntax = param.defaultType->as<StructUnionTypeSyntax>();
        // An absent optional keyword is an empty token, for which isMissing() is false.
        if (!syntax.packed) {
            throw CompilerError("Unpacked structs in type localparams are not supported",
                                param.typeParamLoc);
        }
        if (syntax.signing) {
            throw CompilerError("Explicit struct signing in type localparams is not supported",
                                param.typeParamLoc);
        }
        if (!syntax.dimensions.empty()) {
            throw CompilerError("Trailing struct dimensions in type localparams are not supported",
                                param.typeParamLoc);
        }
        return resolveStructTypedef({.name = param.name, .syntax = param.defaultType},
                                    ctx, scope, typeIdentity, &pkgRegistry, &sourceManager);
    }
    if (param.defaultType->kind == SyntaxKind::EnumType) {
        throw CompilerError("Inline enums in type localparams are not supported",
                            param.typeParamLoc);
    }
    if (param.defaultType->kind == SyntaxKind::UnionType) {
        return resolveUnionTypedef({.name = param.name, .syntax = param.defaultType},
                                   ctx, scope, typeIdentity, &pkgRegistry, sourceManager);
    }
    return resolveType(*param.defaultType, ctx, scope, &pkgRegistry, &sourceManager);
}

NamedTypeRegistry declareFileScopeTypedefs(
    const std::vector<UnresolvedFileScopeTypedef>& typedefs, std::span<const ImportSpec> imports,
    SymbolTable& table, ScopeId unitScope,
    ParameterContext& ctx, const PackageRegistry& registry, const slang::SourceManager& sm) {
    const ConstScope scope{&table, unitScope};
    NamedTypeRegistry types;
    size_t applied = 0;
    for (const auto& [td, importCount] : typedefs) {
        applyImports(imports.subspan(applied, importCount - applied), registry, table, unitScope);
        applied = importCount;
        const auto loc = resolveSourceLoc(*td.syntax, sm);
        if (table.findInScope(unitScope, td.name)) {
            throw CompilerError("Duplicate compilation-unit typedef: " + td.name, loc);
        }
        const Type base = [&]() -> Type {
            if (td.syntax->kind == SyntaxKind::EnumType) {
                return resolveEnumType(td.syntax->as<EnumTypeSyntax>(), td.name, "$unit::" + td.name, ctx, scope,
                                       &registry, &sm);
            }
            if (td.syntax->kind == SyntaxKind::StructType) {
                return resolveStructTypedef(td, ctx, scope, "$unit::" + td.name, &registry, &sm);
            }
            if (td.syntax->kind == SyntaxKind::UnionType) {
                return resolveUnionTypedef(td, ctx, scope, "$unit::" + td.name, &registry, sm);
            }
            return resolveType(*td.syntax, ctx, scope, &registry, &sm);
        }();
        auto dims = td.dimensions
            ? resolveOptionalDimensions(*td.dimensions, ctx, &registry, &sm, scope)
            : std::vector<Dimension>{};
        types.insert_or_assign(td.name, composeType(base, {}, dims, loc));
        table.declareTypedef(unitScope, td.name, types.at(td.name), loc);
        if (td.syntax->kind == SyntaxKind::EnumType) {
            for (const auto& member : base.enumInfo().members) {
                ctx.values[member.name] = enumMemberConstant(base, member);
                table.declare(unitScope, member.name, SymKind::EnumMember, base,
                              ParamRef{member.name}, loc);
            }
        }
    }
    applyImports(imports.subspan(applied), registry, table, unitScope);
    return types;
}

// Resolve all packages into a PackageRegistry
PackageRegistry resolvePackages(
    const std::vector<std::unique_ptr<UnresolvedPackage>>& packages,
    const slang::SourceManager& sourceManager)
{
    PackageRegistry registry;
    std::set<std::string> packageNames;
    for (const auto& pkg : packages) packageNames.insert(pkg->name);
    SymbolTable table;
    for (const auto& pkg : packages) {
        // Names inside a package resolve lexically in the package (IEEE 1800-2023 26.2): a
        // scope of its own, filled as the declarations are elaborated in order. The entry sits
        // in the registry while it is built, where the evaluator reads package constants.
        auto [position, inserted] = registry.try_emplace(pkg->name);
        if (!inserted) throw CompilerError("Duplicate package '" + pkg->name + "'", pkg->loc);
        PackageEntry& entry = position->second;
        const ScopeId pkgScope = table.addPackageScope(pkg->name);
        const ConstScope scope{&table, pkgScope};
        ParameterContext& packageCtx = entry.paramCtx;
        const auto recordDeclaration = [&](SymbolId id) {
            const Symbol& sym = table.symbol(id);
            entry.members.emplace_back(PackageEntry::Declaration{sym.name, sym.kind, sym.loc});
        };
        const auto packageImports = [&](const MemberSyntax& member) {
            std::vector<ImportSpec> imports;
            appendPackageImports(member.as<PackageImportDeclarationSyntax>(), imports, sourceManager);
            for (const auto& spec : imports) {
                if (spec.package_name == pkg->name) {
                    throw CompilerError("Package '" + pkg->name + "' cannot import itself", spec.loc);
                }
                if (!registry.contains(spec.package_name) &&
                    packageNames.contains(spec.package_name)) {
                    throw CompilerError("package '" + spec.package_name +
                                        "' is used before it is defined; reorder the sources",
                                        spec.loc);
                }
            }
            return imports;
        };
        const auto packageParams = [&](const MemberSyntax& member) {
            const auto& statement = member.as<ParameterDeclarationStatementSyntax>();
            const bool allowType =
                statement.parameter->keyword.kind == slang::parsing::TokenKind::LocalParamKeyword;
            return extractParameter(statement.parameter, {}, sourceManager, allowType);
        };
        // Forward calls use a position-limited view of the lexical declarations. Values
        // and types still become available only in the evaluation pass below.
        if (!pkg->functions.empty()) {
            const ScopeId lexical = table.addPackageLexicalScope(pkgScope);
            for (const auto* member : pkg->members) {
                const auto loc = resolveSourceLoc(*member, sourceManager);
                switch (member->kind) {
                    case SyntaxKind::PackageImportDeclaration:
                        applyImports(packageImports(*member), registry, table, lexical);
                        break;
                    case SyntaxKind::ParameterDeclarationStatement:
                        for (const auto& param : packageParams(*member)) {
                            if (param.kind == UnresolvedParam::Kind::Type) {
                                table.declareTypedef(lexical, param.name, std::nullopt, param.typeParamLoc);
                            } else {
                                const auto location = param.defaultValue
                                    ? std::optional(resolveSourceLoc(*param.defaultValue, sourceManager))
                                    : param.valueParamLoc;
                                table.declare(lexical, param.name, SymKind::Localparam, std::nullopt,
                                              ParamRef{param.name}, location);
                            }
                        }
                        break;
                    case SyntaxKind::TypedefDeclaration: {
                        const auto& td = member->as<TypedefDeclarationSyntax>();
                        table.declareTypedef(lexical, std::string(td.name.valueText()), std::nullopt, loc);
                        if (td.type->kind == SyntaxKind::EnumType) {
                            for (const auto* enumerator : td.type->as<EnumTypeSyntax>().members) {
                                const std::string name(enumerator->name.valueText());
                                table.declare(lexical, name, SymKind::EnumMember, std::nullopt,
                                              ParamRef{name}, loc);
                            }
                        }
                        break;
                    }
                    case SyntaxKind::FunctionDeclaration: {
                        const auto* fn = &member->as<FunctionDeclarationSyntax>();
                        const std::string name = getFuncName(*fn);
                        const SymbolId id = table.declareFunction(lexical, name, fn, loc);
                        table.registerForwardFunction(pkgScope, id);
                        entry.functions.emplace(name, fn);
                        break;
                    }
                    case SyntaxKind::TaskDeclaration:
                        table.declare(lexical, getFuncName(member->as<FunctionDeclarationSyntax>()),
                                      SymKind::Task, std::nullopt, SymbolTarget{}, loc);
                        break;
                    default:
                        break;
                }
            }
        }
        for (const auto* member : pkg->members) {
            if (member->kind == SyntaxKind::PackageImportDeclaration) {
                auto imports = packageImports(*member);
                applyImports(imports, registry, table, pkgScope);
                for (auto& spec : imports) entry.members.emplace_back(std::move(spec));
                continue;
            }
            if (member->kind == SyntaxKind::ParameterDeclarationStatement) {
                auto params = packageParams(*member);
                for (const auto& param : params) {
                    if (param.kind == UnresolvedParam::Kind::Type) {
                        if (entry.namedTypes.contains(param.name)) {
                            throw CompilerError("Duplicate typedef in package '" + pkg->name +
                                                "': " + param.name, param.typeParamLoc);
                        }
                        const Type type = resolveLocalparamType(
                            param, packageCtx, scope, pkg->name + "::" + param.name,
                            registry, sourceManager);
                        recordDeclaration(
                            table.declareTypedef(pkgScope, param.name, type, param.typeParamLoc));
                        entry.namedTypes.emplace(param.name, type);
                        continue;
                    }
                    if (!param.defaultValue) {
                        throw CompilerError(
                            "Package constant '" + pkg->name + "::" + param.name +
                            "' must have a default value");
                    }
                    Type type = param.type.syntax->kind == SyntaxKind::ImplicitType
                        ? resolveImplicitParamType(param, nullptr, packageCtx, scope, &registry, &sourceManager)
                        : resolveType(*param.type.syntax, packageCtx, scope, &registry, &sourceManager);
                    if (param.dimensions.syntax && !param.dimensions.syntax->empty()) {
                        type = composeType(
                            std::move(type), {},
                            ResolveDimensions(*param.dimensions.syntax, packageCtx, &registry, &sourceManager, scope),
                            param.valueParamLoc);
                    }
                    ConstantValue value = [&]() {
                        try {
                            return evaluateConstantValue(
                                param.defaultValue, type, packageCtx, registry, scope, sourceManager);
                        } catch (const CompilerError& error) {
                            if (error.loc) throw;
                            throw CompilerError(
                                error.what(), resolveSourceLoc(*param.defaultValue, sourceManager),
                                error.notes);
                        }
                    }();
                    if (entry.constants.contains(param.name) || entry.enumMembers.contains(param.name)) {
                        throw CompilerError(
                            "Duplicate package member in '" + pkg->name + "': " + param.name);
                    }
                    entry.constants.emplace(param.name, value);
                    packageCtx.values[param.name] = value;
                    recordDeclaration(table.declare(
                        pkgScope, param.name, SymKind::Localparam, type, ParamRef{param.name},
                        resolveSourceLoc(*param.defaultValue, sourceManager)));
                }
                continue;
            }
            if (member->kind == SyntaxKind::TypedefDeclaration) {
                const auto& syntax = member->as<TypedefDeclarationSyntax>();
                UnresolvedTypedef td{
                    .name = std::string(syntax.name.valueText()),
                    .syntax = syntax.type,
                };
                const auto typedefLoc =
                    std::optional<SourceLoc>(resolveSourceLoc(syntax, sourceManager));
                auto typedefUnpackedDims = [&]() {
                    return resolveOptionalDimensions(
                        syntax.dimensions, packageCtx, &registry, &sourceManager,
                        scope);
                };
                if (entry.namedTypes.contains(td.name)) {
                    throw CompilerError("Duplicate typedef in package '" + pkg->name + "': " + td.name);
                }
                if (td.syntax->kind == SyntaxKind::EnumType) {
                    const Type enumType = resolveEnumType(
                        td.syntax->as<EnumTypeSyntax>(), td.name, pkg->name + "::" + td.name, packageCtx, scope, &registry,
                        &sourceManager);
                    entry.namedTypes.insert_or_assign(td.name, composeType(
                        enumType, {}, typedefUnpackedDims(), typedefLoc));
                    recordDeclaration(
                        table.declareTypedef(pkgScope, td.name, entry.namedTypes.at(td.name), typedefLoc));
                    for (const auto& enumMember : enumType.enumInfo().members) {
                        entry.enumMembers[enumMember.name] = enumMemberConstant(enumType, enumMember);
                        packageCtx.values[enumMember.name] = entry.enumMembers[enumMember.name];
                        recordDeclaration(table.declare(pkgScope, enumMember.name,
                            SymKind::EnumMember, enumType, ParamRef{enumMember.name}, typedefLoc));
                    }
                    continue;
                }
                if (td.syntax->kind == SyntaxKind::StructType) {
                    entry.namedTypes.insert_or_assign(td.name, composeType(
                        resolveStructTypedef(
                            td, packageCtx, scope, pkg->name + "::" + td.name, &registry,
                            &sourceManager),
                        {}, typedefUnpackedDims(), typedefLoc));
                    recordDeclaration(
                        table.declareTypedef(pkgScope, td.name, entry.namedTypes.at(td.name), typedefLoc));
                    continue;
                }
                entry.namedTypes.insert_or_assign(td.name, composeType(
                    td.syntax->kind == SyntaxKind::UnionType
                        ? resolveUnionTypedef(td, packageCtx, scope, pkg->name + "::" + td.name,
                                              &registry, sourceManager)
                        : resolveType(*td.syntax, packageCtx, scope, &registry, &sourceManager),
                    {}, typedefUnpackedDims(), typedefLoc));
                recordDeclaration(
                    table.declareTypedef(pkgScope, td.name, entry.namedTypes.at(td.name), typedefLoc));
                continue;
            }
            if (member->kind == SyntaxKind::FunctionDeclaration) {
                const auto* fn = &member->as<FunctionDeclarationSyntax>();
                const std::string name = getFuncName(*fn);
                recordDeclaration(table.declareFunction(
                    pkgScope, name, fn, resolveSourceLoc(*fn, sourceManager)));
            } else if (member->kind == SyntaxKind::TaskDeclaration) {
                recordDeclaration(table.declare(
                    pkgScope, getFuncName(member->as<FunctionDeclarationSyntax>()), SymKind::Task,
                    std::nullopt, SymbolTarget{}, resolveSourceLoc(*member, sourceManager)));
            }
        }
    }
    return registry;
}

ScopeId ensurePackageScope(SymbolTable& symbols, const PackageRegistry& registry,
                           const std::string& packageName,
                           const std::optional<SourceLoc>& loc) {
    if (const ScopeId existing = symbols.findPackageScope(packageName); existing != InvalidScope) {
        return existing;
    }
    const auto it = registry.find(packageName);
    if (it == registry.end()) throw CompilerError("Unknown package: " + packageName, loc);
    const PackageEntry& entry = it->second;
    const ScopeId id = symbols.addPackageScope(packageName);
    for (const auto& member : entry.members) {
        if (const auto* spec = std::get_if<ImportSpec>(&member)) {
            applyImports(std::span<const ImportSpec>(spec, 1), registry, symbols, id);
            continue;
        }
        const auto& [name, kind, declLoc] = std::get<PackageEntry::Declaration>(member);
        switch (kind) {
            case SymKind::Localparam:
                symbols.declare(id, name, kind, entry.constants.at(name).type(),
                                ParamRef{name}, declLoc);
                break;
            case SymKind::EnumMember:
                symbols.declare(id, name, kind, entry.enumMembers.at(name).type(),
                                ParamRef{name}, declLoc);
                break;
            case SymKind::Typedef:
                symbols.declareTypedef(id, name, entry.namedTypes.at(name), declLoc);
                break;
            case SymKind::Function:
                symbols.declareFunction(id, name, entry.functions.at(name), declLoc);
                break;
            case SymKind::Task:
                symbols.declare(id, name, kind, std::nullopt, SymbolTarget{}, declLoc);
                break;
            default:
                throw CompilerError("Unexpected package declaration '" + name + "'", declLoc);
        }
    }
    return id;
}

// Record a list of import specs on `scope` in the symbol table: explicit imports and wildcard
// imports, resolved lazily at lookup. Constant evaluation and type resolution read the same
// table, so nothing is copied into a registry.
void applyImports(
    std::span<const ImportSpec> imports,
    const PackageRegistry& pkgRegistry,
    SymbolTable& symbols,
    ScopeId scope)
{
    for (const auto& spec : imports) {
        const ScopeId pkg = ensurePackageScope(symbols, pkgRegistry, spec.package_name, spec.loc);
        if (spec.item) symbols.importExplicit(scope, pkg, *spec.item, spec.loc);
        else symbols.importWildcard(scope, pkg, spec.loc);
    }
}

} // namespace mate
