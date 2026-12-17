#pragma once

#include "frontends/systemverilog/unresolved.h"
#include "slang/text/SourceManager.h"

// Forward declarations for slang types
namespace slang::syntax {
struct ModuleHeaderSyntax;
struct PackageImportDeclarationSyntax;
struct DataTypeSyntax;
struct ExpressionSyntax;
struct FunctionDeclarationSyntax;
struct PropertyExprSyntax;
struct ScopedNameSyntax;
}

namespace mate {

// Extract ExpressionSyntax from a PropertyExpr
// Port connection expressions are: PropertyExpr -> SimplePropertyExpr -> SimpleSequenceExpr -> Expression
const slang::syntax::ExpressionSyntax* extractPortExpr(
    const slang::syntax::PropertyExprSyntax& propExpr);

bool isPackageScopedName(const slang::syntax::ScopedNameSyntax& scoped);

std::string getFuncName(const slang::syntax::FunctionDeclarationSyntax& decl);

// Extract type information - just captures the syntax pointer (no resolution)
UnresolvedType extractDataType(const slang::syntax::DataTypeSyntax& syntax);

void appendPackageImports(const slang::syntax::PackageImportDeclarationSyntax& declaration,
                          std::vector<ImportSpec>& imports, const slang::SourceManager& sm);

// Extract module header information (name, ports, parameters) - all unresolved
UnresolvedModule extractModuleHeader(
    const slang::syntax::ModuleHeaderSyntax& header,
    const slang::SourceManager& sm,
    bool allowTypeParameters,
    const std::vector<const slang::syntax::MemberSyntax*>& bodyMembers = {});

std::vector<UnresolvedParam> extractParameter(
    const slang::syntax::ParameterDeclarationBaseSyntax* declaration,
    std::vector<UnresolvedParam> params, const slang::SourceManager& sm,
    bool allowTypeParameters = false);

} // namespace mate
