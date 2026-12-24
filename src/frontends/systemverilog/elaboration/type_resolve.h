#pragma once

// Type, dimension, parameter, and package resolution for elaboration (pass 2).
// Extracted verbatim from elaboration.cpp; internal to the elaboration pass.

#include "frontends/systemverilog/elaboration/elaboration_internal.h"
#include "frontends/systemverilog/unresolved.h"
#include "mateir/module.h"

#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slang {
class SourceManager;
}
namespace slang::syntax {
struct EnumTypeSyntax;
}

namespace mate {

// IntegerType
// KeywordType
// NamedType
// StructUnionType
// EnumType
// TypeReference
// VirtualInterfaceType
// ImplicitType

// Compose a declaration `T [packedDims] id [unpackedDims]` onto an already
// resolved `T`: packed dims are prepended to T's packed dims (width scaled),
// unpacked dims are prepended to T's unpacked dims. Throws if packed dims are
// applied to a type with unpacked dims or to an unpacked struct.
Type composeType(Type t,
                 const std::vector<Dimension>& packedDims,
                 const std::vector<Dimension>& unpackedDims,
                 const std::optional<SourceLoc>& loc = std::nullopt);

Type resolveType(
    const slang::syntax::DataTypeSyntax& syntax,
    const ParameterContext& ctx,
    const ConstScope& scope,
    const PackageRegistry* pkgRegistry,
    const slang::SourceManager* sm,
    const std::string& memberIdentity = {});

NamedTypeRegistry declareFileScopeTypedefs(
    const std::vector<UnresolvedFileScopeTypedef>& typedefs, std::span<const ImportSpec> imports,
    SymbolTable& table, ScopeId unitScope,
    ParameterContext& ctx, const PackageRegistry& registry, const slang::SourceManager& sm);

Type resolveNamedType(
    const slang::syntax::NameSyntax& syntax,
    const ParameterContext& ctx,
    const ConstScope& scope,
    const PackageRegistry* pkgRegistry,
    const slang::SourceManager* sm);

void dropLegacySingletonUnpackedDimension(std::vector<Dimension>& dims);

std::vector<Dimension> ResolveDimensions(
    const slang::syntax::SyntaxList<slang::syntax::VariableDimensionSyntax>& dimensionsSyntaxList,
    const ParameterContext& ctx,
    const PackageRegistry* pkgRegistry,
    const slang::SourceManager* sm,
    const ConstScope& scope);

// The one enum resolver (IEEE 1800-2023 6.19): the base type (int by default) and the member
// values at it. A member without an initializer is the previous value + 1 (the first is 0); an
// increment past the base type's maximum is an error. An initializer is evaluated in assignment
// context at the base type; it is an error if the value does not fit the base width as a signed
// or an unsigned value, or if it is a sized literal whose size is not the base width. Two
// members with the same value are an error. Errors are located at the member when `sm` is given.
std::string enumTypeIdentity(const ConstScope& scope, std::string_view declaration);
Type resolveEnumType(const slang::syntax::EnumTypeSyntax& syntax,
                     std::string typeName, std::string typeIdentity,
                     const ParameterContext& ctx,
                     const ConstScope& scope,
                     const PackageRegistry* pkgRegistry,
                     const slang::SourceManager* sm);

// An enum member's value as a constant typed `enumType`.
ConstantValue enumMemberConstant(const Type& enumType, const EnumMember& member);

// Resolve an UnresolvedParam to Param
// TODO: Actually evaluate the type syntax and dimension expressions
Param resolveParameter(const UnresolvedParam& param, const ParameterContext& topCtx,
                       ParameterContext& localCtx, bool isLocal,
                       const ConstScope& scope,
                       const PackageRegistry* pkgRegistry,
                       const slang::SourceManager* sm,
                       const ParamOverrideSites* overrideSites = nullptr);

std::vector<StructField> resolveStructFields(
    const slang::syntax::StructUnionTypeSyntax& structSyntax,
    const std::string& typeName,
    const std::string& typeIdentity,
    const ParameterContext& ctx,
    const ConstScope& scope,
    const PackageRegistry* pkgRegistry,
    const slang::SourceManager* sm);

// Builds the struct type of a struct typedef: packed iff the syntax has the `packed` keyword.
// Throws if a packed struct has an unpacked member.
Type buildStructType(const std::string& typeName,
                     const std::string& typeIdentity,
                     const slang::syntax::StructUnionTypeSyntax& structSyntax,
                     std::vector<StructField> fields,
                     const std::optional<SourceLoc>& loc = std::nullopt);

Type resolveStructTypedef(const UnresolvedTypedef& typedefDecl,
                          const ParameterContext& ctx,
                          const ConstScope& scope,
                          const std::string& typeIdentity,
                          const PackageRegistry* pkgRegistry,
                          const slang::SourceManager* sm = nullptr);

Type resolveUnionTypedef(const UnresolvedTypedef& typedefDecl,
                         const ParameterContext& ctx, const ConstScope& scope,
                         const std::string& typeIdentity, const PackageRegistry* pkgRegistry,
                         const slang::SourceManager& sm);

Type resolveLocalparamType(const UnresolvedParam& param,
                           const ParameterContext& ctx,
                           const ConstScope& scope,
                           const std::string& typeIdentity,
                           const PackageRegistry& pkgRegistry,
                           const slang::SourceManager& sourceManager);

// Resolve all packages into a PackageRegistry
PackageRegistry resolvePackages(
    const std::vector<std::unique_ptr<UnresolvedPackage>>& packages,
    const slang::SourceManager& sourceManager);

// Builds the Package scope for `packageName` in the table (constants, enum members, typedefs,
// functions), once per module. Throws a located "Unknown package" error.
ScopeId ensurePackageScope(SymbolTable& symbols, const PackageRegistry& registry,
                           const std::string& packageName,
                           const std::optional<SourceLoc>& loc);

// Apply a list of import specs on `scope`: explicit / wildcard imports go on the scope in the
// symbol table, and every lookup (constants, types, identifiers) resolves them lazily.
void applyImports(
    std::span<const ImportSpec> imports,
    const PackageRegistry& pkgRegistry,
    SymbolTable& symbols,
    ScopeId scope);

} // namespace mate
