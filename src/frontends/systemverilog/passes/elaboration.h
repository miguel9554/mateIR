#pragma once

#include "frontends/systemverilog/unresolved.h"
#include "frontends/systemverilog/domain_facts.h"
#include "mateir/module.h"

#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace slang { class SourceManager; }

namespace mate {

// ============================================================================
// Resolution functions (pass 2)
// ============================================================================

// Module lookup table: maps module name -> unresolved module
using ModuleLookup = std::unordered_map<std::string, const UnresolvedModule*>;

// Named type registry: typedef name → Type (enum/struct)
using NamedTypeRegistry = std::map<std::string, Type>;

// Package registry: package name → its resolved enum types and members
struct PackageEntry;
using PackageRegistry = std::map<std::string, PackageEntry>;

// Context for early-phase elaboration helpers (before ResolutionContext is constructed)
// Provides mandatory access to SourceManager and type registries for error reporting.
struct EarlyResolutionContext {
    const slang::SourceManager& sm;
    const PackageRegistry& pkgRegistry;
    const NamedTypeRegistry& namedTypes;
};

// Resolve the single module in the input (errors if there are multiple — use --top)
Module resolveModules(
    const std::vector<std::unique_ptr<UnresolvedModule>>& modules,
    const std::vector<std::unique_ptr<UnresolvedPackage>>& packages,
    const std::vector<ImportSpec>& globalImports,
    const slang::SourceManager& sourceManager,
    FrontendDomainFacts* domainFacts = nullptr);

// Resolve only the named top module, embedding submodules in its hierarchy
Module resolveModules(
    const std::vector<std::unique_ptr<UnresolvedModule>>& modules,
    const std::vector<std::unique_ptr<UnresolvedPackage>>& packages,
    const std::vector<ImportSpec>& globalImports,
    const slang::SourceManager& sourceManager,
    const std::string& topModuleName,
    const ParameterContext& topParams,
    FrontendDomainFacts* domainFacts = nullptr);

} // namespace mate
