#pragma once

// Hierarchy elaboration for pass 2: DFG node pre-population, submodule
// instantiation, port connections, and interface lowering.
// Extracted verbatim from elaboration.cpp; internal to the elaboration pass.

#include "frontends/systemverilog/elaboration/elaboration_internal.h"

namespace mate {

ModuleNode resolveModuleNode(const UnresolvedSignal& signal, const ParameterContext& ctx,
                             const ConstScope& scope,
                             const PackageRegistry* pkgRegistry = nullptr,
                             const slang::SourceManager* sm = nullptr);

void prePopulateInput(DFG& graph, ModuleNode& sig);
void prePopulateOutput(DFG& graph, ModuleNode& sig);
// External modules reverse port direction: see hierarchy_elaboration.cpp.
void prePopulateExternalInput(DFG& graph, ModuleNode& sig);
void prePopulateExternalOutput(DFG& graph, ModuleNode& sig);
void prePopulateModuleNode(DFG& graph, ModuleNode& sig);
void prePopulateFlopNodes(DFG& graph, FlopInfo& flop);

// The overrides of a #(...) at an instantiation of `child`; `sites` receives where each was
// written. A name that is not a header parameter of `child` is a located error.
ParameterContext parseParameterValueAssignment(
        const slang::syntax::ParameterValueAssignmentSyntax& paramAssign,
        const UnresolvedModule& child,
        const ParameterContext& evalCtx,
        const PackageRegistry& pkgRegistry,
        const slang::SourceManager& sm,
        const ConstScope& scope,
        ParamOverrideSites& sites);

const UnresolvedModport* findModport(const UnresolvedInterface& iface,
                                     const std::string& modportName);

ParameterContext resolveInterfaceParams(
        const UnresolvedInterface& iface,
        const std::string& useSiteName,
        const std::map<std::string, ConstantValue>& overrides,
        const PackageRegistry& pkgRegistry,
        const slang::SourceManager& sm);

std::map<std::string, ConstantValue> parseInterfaceParamOverrides(
        const slang::syntax::ParameterValueAssignmentSyntax* paramAssign,
        const UnresolvedInterface& iface,
        const ParameterContext& evalCtx,
        const PackageRegistry& pkgRegistry,
        const slang::SourceManager& sm,
        const ConstScope& scope);


void instantiateSubmoduleInstance(
        const UnresolvedModule& submoduleUnresolved,
        const std::string& submoduleName,
        const slang::syntax::HierarchicalInstanceSyntax& inst,
        const std::string& instanceName,
        const ParameterContext& instCtx,
        const ParamOverrideSites& instSites,
        const InstancePath& childOccurrencePath,
        ResolutionContext& ctx);

} // namespace mate
