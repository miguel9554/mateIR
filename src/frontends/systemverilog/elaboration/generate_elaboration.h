#pragma once

// Generate-block elaboration for pass 2: NBA target scanning, generate-scope
// declaration pre-population, and generate member resolution.
// Extracted verbatim from elaboration.cpp; internal to the elaboration pass.

#include "frontends/systemverilog/elaboration/elaboration_internal.h"

#include <functional>

namespace slang::syntax {
struct ArgumentListSyntax;
}

namespace mate {

void evaluateElabSystemTask(const std::string& name,
    const slang::syntax::ArgumentListSyntax* arguments, const SourceLoc& loc,
    const ParameterContext& params, const PackageRegistry& registry, const ConstScope& scope,
    const slang::SourceManager& sm, const std::string& hierarchy);

struct OrderedDeclaration {
    SourceLoc loc;
    std::function<void()> run;
};

class DeclarationPass {
public:
    explicit DeclarationPass(std::vector<OrderedDeclaration> declarations);
    void runBefore(const SourceLoc& boundary);
    void finish();

private:
    std::vector<OrderedDeclaration> declarations_;
    std::size_t next_ = 0;
};

Param declareBodyLocalparam(const UnresolvedParam& param,
    const ParameterContext& outer, ParameterContext& values,
    const PackageRegistry& packages, const slang::SourceManager& sm,
    SymbolTable& symbols, ScopeId scope, const std::string& path = {});

Type declareBodyTypedef(const UnresolvedTypedef& declaration, const SourceLoc& loc,
    const std::string& identity, ParameterContext& values, const PackageRegistry& packages,
    const slang::SourceManager& sm, SymbolTable& symbols, ScopeId scope);

struct ElaboratedGenerate {
    const slang::syntax::MemberSyntax* syntax = nullptr;
    ScopeId scope = InvalidScope;
    std::string path;
    std::optional<ParameterContext> params;
    std::vector<Param> localparams;
    std::vector<ElaboratedGenerate> children;
    bool memberList = false;
    bool propagateBindings = false;
};

ElaboratedGenerate elaborateGenerate(const slang::syntax::MemberSyntax* member,
    const ParameterContext& params, const slang::SourceManager& sm,
    const PackageRegistry& packages, SymbolTable& symbols, ScopeId scope,
    const std::string& moduleName, const std::string& hierarchy);
using GenerateNBATargets = std::map<ScopeId, std::set<std::string>>;
void collectGenerateNBATargets(const ElaboratedGenerate& generate,
    const slang::SourceManager& sm, const SymbolTable& symbols, ScopeId scope,
    GenerateNBATargets& targets);
void lowerGenerate(const ElaboratedGenerate& generate,
                   const GenerateNBATargets& targets, ResolutionContext& ctx);

} // namespace mate
