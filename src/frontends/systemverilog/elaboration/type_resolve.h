#pragma once

// Type, dimension, parameter, and package resolution for elaboration (pass 2).
// Extracted verbatim from elaboration.cpp; internal to the elaboration pass.

#include "frontends/systemverilog/elaboration/elaboration_internal.h"
#include "frontends/systemverilog/unresolved.h"
#include "mateir/module.h"

#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace slang {
class SourceManager;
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
    const slang::SourceManager* sm = nullptr);

std::vector<Dimension> ResolveDimensions(
    const slang::syntax::SyntaxList<slang::syntax::VariableDimensionSyntax>& dimensionsSyntaxList,
    const ParameterContext& ctx,
    const PackageRegistry* pkgRegistry,
    const slang::SourceManager* sm,
    const ConstScope& scope);

// Resolve an UnresolvedParam to Param
// TODO: Actually evaluate the type syntax and dimension expressions
Param resolveParameter(const UnresolvedParam& param, const ParameterContext& topCtx,
                       ParameterContext& localCtx, bool isLocal,
                       const ConstScope& scope,
                       const PackageRegistry* pkgRegistry,
                       const slang::SourceManager* sm);

std::vector<StructField> resolveStructFields(
    const slang::syntax::StructUnionTypeSyntax& structSyntax,
    const std::string& typeName,
    const ParameterContext& ctx,
    const ConstScope& scope,
    const PackageRegistry* pkgRegistry);

Type resolveStructTypedef(const UnresolvedTypedef& typedefDecl,
                          const ParameterContext& ctx,
                          const ConstScope& scope,
                          const std::string& typeIdentity,
                          const PackageRegistry* pkgRegistry);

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
    const std::vector<ImportSpec>& imports,
    const PackageRegistry& pkgRegistry,
    SymbolTable& symbols,
    ScopeId scope);

} // namespace mate
