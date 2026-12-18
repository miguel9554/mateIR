#pragma once

// Generate-block elaboration for pass 2: NBA target scanning, generate-scope
// declaration pre-population, and generate member resolution.
// Extracted verbatim from elaboration.cpp; internal to the elaboration pass.

#include "frontends/systemverilog/elaboration/elaboration_internal.h"

namespace slang::syntax {
struct ArgumentListSyntax;
}

namespace mate {

void evaluateElabSystemTask(const std::string& name,
    const slang::syntax::ArgumentListSyntax* arguments, const SourceLoc& loc,
    const ParameterContext& params, const PackageRegistry& registry, const ConstScope& scope,
    const slang::SourceManager& sm, const std::string& hierarchy);

void collectGenerateNBATargetsFromMember(const slang::syntax::MemberSyntax* member,
                                         const ParameterContext& ctx,
                                         const slang::SourceManager& sm,
                                         const PackageRegistry& pkgRegistry,
                                         SymbolTable& symbols,
                                         ScopeId scope,
                                         std::set<std::string>& out);

void resolveGenerateMembersInPlace(
        const slang::syntax::SyntaxList<slang::syntax::MemberSyntax>& members,
        ResolutionContext& ctx);

void resolveGenerateMemberInPlace(
        const slang::syntax::MemberSyntax* member,
        ResolutionContext& ctx);

} // namespace mate
