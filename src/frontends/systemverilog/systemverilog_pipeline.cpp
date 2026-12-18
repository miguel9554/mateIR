#include "frontends/systemverilog/systemverilog_pipeline.h"

#include "frontends/systemverilog/passes/cdc_annotations.h"
#include "frontends/systemverilog/passes/cdc_emit.h"
#include "frontends/systemverilog/passes/condition_normalization.h"
#include "frontends/systemverilog/passes/constant_fold.h"
#include "frontends/systemverilog/passes/cse.h"
#include "frontends/systemverilog/passes/vectorize.h"
#include "frontends/systemverilog/passes/dce.h"
#include "frontends/systemverilog/passes/dfg_inline.h"
#include "frontends/systemverilog/passes/domains_propagate_and_check.h"
#include "frontends/systemverilog/elaboration/constant_eval.h"
#include "frontends/systemverilog/elaboration/elaboration.h"
#include "frontends/systemverilog/elaboration/symbol_table.h"
#include "frontends/systemverilog/elaboration/expr_types.h"
#include "frontends/systemverilog/passes/flop_resolve.h"
#include "frontends/systemverilog/passes/global_domain_resolve.h"
#include "frontends/systemverilog/passes/io_domains_set.h"
#include "frontends/systemverilog/passes/top_io_domains_emit.h"
#include "frontends/systemverilog/passes/top_io_domains_infer.h"
#include "frontends/systemverilog/passes/type_propagation.h"
#include "frontends/systemverilog/passes/undriven_struct_members.h"
#include "frontends/systemverilog/domain_facts.h"
#include "mateir/dfg_types.h"
#include "mateir/ir_json.h"
#include "mateir/lang_metadata.h"
#include "util/debug.h"
#include "util/source_loc_resolve.h"

#include "yaml-cpp/yaml.h"
#include "slang/diagnostics/DiagnosticEngine.h"
#include "slang/syntax/AllSyntax.h"
#include "slang/syntax/SyntaxTree.h"

#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <iostream>
#include <optional>
#include <sstream>
#include <set>
#include <unordered_set>

namespace mate {

namespace {

std::string loadTopDomainPath(
        const std::vector<std::string>& domainFiles,
        const std::string& topModuleName) {
    if (domainFiles.empty()) {
        throw CompilerError(std::format(
            "No top-level domains file provided for module '{}' "
            "(use --domains or --infer-top-domains)", topModuleName));
    }
    std::optional<std::string> topDomainPath;
    for (const auto& path : domainFiles) {
        YAML::Node cfg = YAML::LoadFile(path);
        if (!cfg["module_name"]) {
            throw CompilerError(std::format(
                "Domain file '{}' is missing 'module_name' key", path));
        }
        std::string modName = cfg["module_name"].as<std::string>();
        if (modName != topModuleName) {
            throw CompilerError(std::format(
                "Domain file '{}' is for non-top module '{}'; main domains YAML "
                "is only supported for top module '{}'",
                path, modName, topModuleName));
        }
        if (topDomainPath) {
            throw CompilerError(std::format(
                "Duplicate top-level domain file for module '{}': '{}' and '{}'",
                topModuleName, *topDomainPath, path));
        }
        topDomainPath = path;
    }
    return *topDomainPath;
}

// Scan the directories holding the given files for "<module><suffix>" sidecars.
// `kind` names the sidecar in the duplicate-sidecar error message.
std::map<std::string, std::string> discoverSidecarsByModule(
        const std::vector<std::string>& sourceFiles,
        const std::vector<std::string>& domainFiles,
        const std::vector<std::string>& suffixes,
        const std::string& kind) {
    // A bare file name ("top.sv") has an empty parent path: it lives in the
    // current directory, which must be searched like any other.
    auto dirOf = [](const std::string& path) {
        std::filesystem::path dir = std::filesystem::path(path).parent_path();
        return dir.empty() ? std::filesystem::path(".") : dir;
    };
    std::set<std::filesystem::path> searchDirs;
    for (const auto& path : sourceFiles)
        searchDirs.insert(dirOf(path));
    for (const auto& path : domainFiles)
        searchDirs.insert(dirOf(path));

    std::map<std::string, std::string> pathsByModule;
    for (const auto& dir : searchDirs) {
        if (!std::filesystem::exists(dir)) continue;
        for (const auto& entry : std::filesystem::directory_iterator(dir)) {
            if (!entry.is_regular_file()) continue;
            std::string filename = entry.path().filename().string();
            std::string moduleName;
            for (const auto& suffix : suffixes) {
                if (filename.size() > suffix.size() && filename.ends_with(suffix)) {
                    moduleName = filename.substr(0, filename.size() - suffix.size());
                    break;
                }
            }
            if (moduleName.empty()) continue;

            std::string path = entry.path().string();
            if (pathsByModule.contains(moduleName)) {
                throw CompilerError(std::format(
                    "Duplicate {} sidecar for module '{}': '{}' and '{}'",
                    kind, moduleName, pathsByModule[moduleName], path));
            }
            pathsByModule[moduleName] = path;
        }
    }
    return pathsByModule;
}

std::map<std::string, std::string> loadCdcPathsByModule(
        const std::vector<std::string>& sourceFiles,
        const std::vector<std::string>& domainFiles) {
    return discoverSidecarsByModule(sourceFiles, domainFiles,
                                    {".cdc.yaml", ".cdc.yml"}, "CDC");
}

// Every module's domains sidecar, keyed by module name. Only external modules
// are looked up here -- the top module's own file arrives via --domains -- but
// discovery cannot tell them apart, so it collects all of them.
std::map<std::string, std::string> loadDomainPathsByModule(
        const std::vector<std::string>& sourceFiles,
        const std::vector<std::string>& domainFiles) {
    return discoverSidecarsByModule(sourceFiles, domainFiles,
                                    {".domains.yaml", ".domains.yml"}, "domains");
}

std::string instancePathString(const InstancePath& path) {
    std::string out;
    for (const auto& elem : path.elems) {
        if (!out.empty()) out += ".";
        out += elem;
    }
    return out.empty() ? "<top>" : out;
}

// An external module's body is never elaborated, so the domain of each of its
// ports is knowable only from its sidecar. There is no inference to fall back
// on: a missing file is an error, not a reason to guess.
void loadExternalModuleDomains(
        Module& module,
        const InstancePath& path,
        const std::map<std::string, std::string>& domainPathsByModule,
        FrontendDomainFacts& domainFacts) {
    for (auto& sub : module.hierarchyInstantiation) {
        InstancePath subPath = path;
        subPath.elems.push_back(sub.instance_name);
        if (sub.external) {
            auto it = domainPathsByModule.find(sub.name);
            if (it == domainPathsByModule.end()) {
                throw CompilerError(std::format(
                    "external module '{}' (instance '{}') has no '{}.domains.yaml' sidecar; "
                    "mate never sees its body, so every port's clock domain must be declared",
                    sub.name, instancePathString(subPath), sub.name));
            }
            loadExternalIODomains(sub, subPath, it->second, domainFacts);
        }
        loadExternalModuleDomains(sub, subPath, domainPathsByModule, domainFacts);
    }
}

bool debugPathMatches(const std::string& currentPath,
                      const std::string& modulePath) {
    return modulePath.empty() ||
           currentPath == modulePath ||
           currentPath.ends_with("." + modulePath);
}

const DFGNode* findDebugLeaf(const Module& module,
                             const std::string& nodeName) {
    return findModuleDebugLeafNode(module, nodeName);
}

// Every non-external flop must carry its declaration loc after elaboration.
void requireFlopLocs(const Module& module, const std::string& path) {
    if (!module.external) {
        for (const auto& flop : module.flops) {
            if (!flop.loc) {
                throw CompilerError(std::format("flop '{}' in module '{}' has no source loc after elaboration",
                                                flop.name, path));
            }
        }
    }
    for (const auto& sub : module.hierarchyInstantiation) {
        if (!sub.instance_loc) {
            throw CompilerError(std::format("instance '{}' in module '{}' has no instance loc after elaboration",
                                            sub.instance_name, path));
        }
        requireFlopLocs(sub, path + "." + sub.instance_name);
    }
}

// Records on each FlopInfo whether the domain facts name it a synchronizer, so the IR carries the
// annotation. Origin is the run mode: with --infer-synchronizers cdc.yaml files are not loaded
// (every entry is inferred); otherwise every entry comes from cdc.yaml.
void annotateSynchronizers(Module& module, const InstancePath& path, const FrontendDomainFacts& facts,
                           SynchronizerOrigin origin, std::set<ModuleOccurrenceKey>& visited) {
    const ModuleOccurrenceKey key{path, module.name};
    visited.insert(key);
    const ModuleDomainFacts* mf = facts.find(key);
    if (!mf) {
        throw CompilerError(std::format("synchronizer annotation: missing domain facts for module '{}'",
                                        module.name));
    }
    std::set<std::string> matched;
    for (auto& flop : module.flops) {
        if (mf->cdc.synchronizer_flops.contains(flop.name)) {
            flop.synchronizer = origin;
            matched.insert(flop.name);
        }
    }
    for (const auto& name : mf->cdc.synchronizer_flops) {
        if (!matched.contains(name)) {
            throw CompilerError(std::format("synchronizer flop '{}' matches no flop of module '{}'",
                                            name, module.name));
        }
    }
    for (auto& sub : module.hierarchyInstantiation) {
        InstancePath child = path;
        child.elems.push_back(sub.instance_name);
        annotateSynchronizers(sub, child, facts, origin, visited);
    }
}

// Walks the hierarchy annotating synchronizers, then requires that every facts entry naming
// synchronizer flops was reached by the walk (a key mismatch must not silently drop them).
void annotateSynchronizers(Module& top, const FrontendDomainFacts& facts, SynchronizerOrigin origin) {
    std::set<ModuleOccurrenceKey> visited;
    annotateSynchronizers(top, {}, facts, origin, visited);
    for (const auto& [key, mf] : facts.modules) {
        if (mf.cdc.synchronizer_flops.empty() || visited.contains(key)) continue;
        std::string path;
        for (const auto& e : key.instance_path.elems) path += (path.empty() ? "" : ".") + e;
        throw CompilerError(std::format(
                "synchronizer annotation: facts entry for module '{}' at instance path '{}' names "
                "synchronizer flops but matches no module in the hierarchy",
                key.module_name, path));
    }
}

void validateDebugSpecsBeforePipeline(const Module& topModule,
                                      const std::vector<DebugNodeSpec>& specs,
                                      const std::string& optionName) {
    if (specs.empty()) return;

    std::set<size_t> foundSpecs;
    std::function<void(const Module&, const std::string&)> validate =
            [&](const Module& module, const std::string& currentPath) {
        for (const auto& sub : module.hierarchyInstantiation)
            validate(sub, currentPath + "." + sub.instance_name);

        for (size_t i = 0; i < specs.size(); i++) {
            const auto& spec = specs[i];
            if (!debugPathMatches(currentPath, spec.module_path))
                continue;

            bool found = findDebugLeaf(module, spec.node_name) != nullptr;

            if (!found && !spec.module_path.empty())
                throw CompilerError(std::format(
                    "{}: node '{}' not found in module '{}' outputs, signals, or flop .d/.q leaves",
                    optionName, spec.node_name, module.name));

            if (found) foundSpecs.insert(i);
        }
    };

    validate(topModule, topModule.name);

    for (size_t i = 0; i < specs.size(); i++) {
        if (!foundSpecs.contains(i))
            throw CompilerError(std::format(
                "{}: node '{}' not found in any module outputs, signals, or flop .d/.q leaves",
                optionName, specs[i].node_name));
    }
}

void runMateIRPipeline(MateIR& ir,
                       LangMetadata&& langMeta,
                       const std::optional<std::string>& topDomainPath,
                       TopDomainMode topDomainMode,
                       bool inferSynchronizers,
                       const std::optional<std::string>& emitInferredDomainsPath,
                       const std::optional<std::string>& emitInferredSynchronizersDir,
                       const std::map<std::string, std::string>& cdcPathsByModule,
                       const std::map<std::string, std::string>& domainPathsByModule,
                       FrontendDomainFacts& domainFacts,
                       const std::vector<DebugNodeSpec>& debugSpecs,
                       bool dumpPasses,
                       DfgTypeCheckMode checkDfgTypesMode) {
    Module& topModule = ir.top;

    validateDebugSpecsBeforePipeline(topModule, debugSpecs, "debug_dfg_nodes");

    std::set<size_t> satisfiedDebugSpecs;
    DfgTypeCheckReport typeCheckReport;

    std::function<void(Module&, const std::string&)> runPipeline =
            [&](Module& module, const std::string& currentPath) {
        if (!module.dfg) return;

        std::cout << "========================================" << std::endl;
        std::cout << "Module: " << module.name << std::endl;
        std::cout << "========================================" << std::endl;

        auto findInlinedNode = [&](const std::string& modulePath,
                                   const std::string& nodeName) -> const DFGNode* {
            std::function<const DFGNode*(const Module&, const std::string&)> recurse =
                [&](const Module& mod, const std::string& prefix) -> const DFGNode* {
                    if (debugPathMatches(prefix, modulePath)) {
                        if (auto* n = findDebugLeaf(mod, nodeName)) return n;
                    }
                    for (const auto& sub : mod.hierarchyInstantiation) {
                        const std::string subPath = prefix.empty()
                            ? sub.instance_name
                            : prefix + "." + sub.instance_name;
                        if (auto* n = recurse(sub, subPath)) return n;
                    }
                    return nullptr;
                };
            return recurse(module, "");
        };

        auto runPass = [&](const int number, const std::string& passName, auto passFn) {
            std::cout << "========================================" << std::endl;
            std::cout << "Performing " << passName << "..." << std::endl;
            std::cout << "========================================" << std::endl;
            module.dfg->validate();

            DfgTypeSnapshot typesBefore;
            if (checkDfgTypesMode != DfgTypeCheckMode::Off && passName == "type_propagation") {
                typesBefore = snapshotDfgTypes(*module.dfg);
            }
            try {
                passFn();
                module.dfg->validate();
            } catch (const CompilerError& e) {
                std::string dir = DEBUG_OUTPUT_DIR + "/" + module.name;
                std::filesystem::create_directories(dir);
                std::set<const DFGNode*> errorNodes;
                if (e.errorNode) errorNodes.insert(e.errorNode);
                std::ofstream(std::format("{}/{:02}_{}_ERROR.dot", dir, number, passName))
                    << module.dfg->toDot(passName + "_ERROR", errorNodes);
                throw;
            }

            if (checkDfgTypesMode == DfgTypeCheckMode::Check) {
                assertDfgNodeTypeShape(*module.dfg, std::format("{:02}_{}", number, passName));
                assertDfgContracts(*module.dfg, std::format("{:02}_{}", number, passName),
                                   module.name,
                                   passName == "type_propagation" ? &typesBefore : nullptr);
            }
            if (checkDfgTypesMode == DfgTypeCheckMode::Log && passName == "type_propagation") {
                ieee::compareRecorded(*module.dfg, passName);
            }
            if (checkDfgTypesMode == DfgTypeCheckMode::Log) {
                typeCheckReport.merge(
                    checkDfgTypes(*module.dfg, std::format("{:02}_{}", number, passName)));
                const std::string numbered = std::format("{:02}_{}", number, passName);
                checkDfgOperandContracts(*module.dfg, numbered, module.name, typeCheckReport);
                if (passName == "type_propagation") {
                    checkTypePropagationChanges(*module.dfg, typesBefore, numbered, module.name,
                                                typeCheckReport);
                }
            }

            std::string dir = DEBUG_OUTPUT_DIR + "/" + module.name;
            if (dumpPasses || !debugSpecs.empty()) {
                std::filesystem::create_directories(dir);
            }
            if (dumpPasses) {
                std::ofstream(std::format("{}/{:02}_{}.dot", dir, number, passName)) << module.dfg->toDot(passName);
                std::ofstream(std::format("{}/{:02}_{}.json", dir, number, passName)) << module.dfg->toJson();
            }

            if (!debugSpecs.empty()) {
                for (size_t specIdx = 0; specIdx < debugSpecs.size(); specIdx++) {
                    const auto& spec = debugSpecs[specIdx];

                    const DFGNode* node = nullptr;
                    bool pathMatches = debugPathMatches(currentPath, spec.module_path);

                    if (pathMatches) {
                        node = findDebugLeaf(module, spec.node_name);

                        if (!node) {
                            if (!spec.module_path.empty())
                                throw CompilerError(std::format(
                                    "debug_dfg_nodes: node '{}' not found in module '{}' outputs, signals, or flop .d/.q leaves",
                                    spec.node_name, module.name));
                            continue;
                        }
                    } else {
                        node = findInlinedNode(spec.module_path, spec.node_name);
                        if (!node) continue;
                    }

                    satisfiedDebugSpecs.insert(specIdx);
                    std::ofstream(std::format("{}/{:02}_{}_cone_{}.dot", dir, number, passName, spec.node_name))
                        << module.dfg->toDotCone(node, passName + "_cone_" + spec.node_name);
                    std::ofstream(std::format("{}/{:02}_{}_cone_{}.json", dir, number, passName, spec.node_name))
                        << module.dfg->toJsonCone(node);
                }
            }

        };

        std::function<void(const Module&, std::ostream&)> dumpFlopsRecursive =
            [&](const Module& mod, std::ostream& f) {
                if (!mod.flops.empty()) {
                    f << "=== " << mod.name << " ===\n";
                    for (const auto& flop : mod.flops)
                        flop.print(f);
                }
                for (const auto& sub : mod.hierarchyInstantiation)
                    dumpFlopsRecursive(sub, f);
            };

        runPass(0, "elaboration", []{});
        runPass(1, "dfg_inline", [&]{ inlineDFGs(module); });
        rejectUndrivenStructMembers(module);
        auto collectRoots = [&](const ModuleRootSelection& selection) {
            std::unordered_set<DFGNode*> roots;
            collectModuleRoots(module, roots, selection);
            return roots;
        };
        const auto preOptRoots = collectRoots(ModuleRootSelection{
            .internal_nodes = true,
            .recurse_hierarchy = true,
        });
        runPass(2, "constant_fold", [&]{ constantFold(*module.dfg, preOptRoots); });
        runPass(3, "type_propagation", [&]{ propagateTypes(*module.dfg); });
        runPass(4, "condition_normalization", [&]{ normalizeConditions(*module.dfg, preOptRoots); });
        runPass(5, "constant_fold", [&]{ constantFold(*module.dfg, preOptRoots); });
        runPass(6, "cse", [&]{ eliminateCommonSubexpressions(*module.dfg, preOptRoots); });
        runPass(7, "flop_resolve", [&]{ resolveFlops(module, domainFacts); });
        if (dumpPasses) {
            std::string dir = DEBUG_OUTPUT_DIR + "/" + module.name;
            std::ofstream f(std::format("{}/07_flop_resolve_flops.txt", dir));
            dumpFlopsRecursive(module, f);
        }
        // After flop_resolve so lane merging sees the same graph the backends
        // see and cannot disturb flop pattern matching.
        runPass(8, "vectorize", [&]{ vectorizeDFG(*module.dfg, preOptRoots); });
        // Only the top is ever inferred; an external module's ports are always
        // declared by its sidecar, loaded the same way in both modes.
        if (topDomainMode == TopDomainMode::Yaml) {
            runPass(9, "load_top_io_domains", [&]{
                loadTopIODomains(module, *topDomainPath, domainFacts);
                loadExternalModuleDomains(module, {}, domainPathsByModule, domainFacts);
            });
        } else {
            runPass(9, "infer_top_clock_reset_domains", [&]{
                loadExternalModuleDomains(module, {}, domainPathsByModule, domainFacts);
                inferTopClockResetDomains(module, domainFacts);
            });
        }
        runPass(10, "cdc_annotations", [&]{
            if (inferSynchronizers) {
                loadCdcAnnotations(module, {}, domainFacts);
            } else {
                loadCdcAnnotations(module, cdcPathsByModule, domainFacts);
            }
        });
        runPass(11, "global_domain_resolve", [&]{
            scanClockResetUses(ir, domainFacts);
            if (topDomainMode == TopDomainMode::Infer) {
                inferTopExternalClockDomains(domainFacts);
            }
            resolveGlobalDomains(ir, domainFacts);
        });
        if (topDomainMode == TopDomainMode::Infer) {
            runPass(12, "infer_top_data_input_domains", [&]{
                inferTopDataInputDomains(ir, domainFacts);
            });
        }
        runPass(topDomainMode == TopDomainMode::Infer ? 13 : 12, "dce", [&]{
            auto keepAlive = collectRoots(ModuleRootSelection{
                .parameters = true,
                .localparams = true,
                .inputs = true,
                .outputs = true,
                .internal_nodes = true,
                .flop_d = true,
                .flop_q = true,
                .recurse_hierarchy = true,
            });
            eliminateDeadCode(*module.dfg, keepAlive);
        });
        module.dfg->validateNoOrphans();
        module.dfg->validateStrictLiveDFG();
        // Domain propagation recursively walks flop fan-in and requires an acyclic graph.
        validateNoCombLoops(module);
        validateFrontendDomainFacts(module, domainFacts);
        runPass(topDomainMode == TopDomainMode::Infer ? 14 : 13,
                "domains_propagate_and_check",
                [&]{ domainsPropagateAndCheck(ir, domainFacts, inferSynchronizers); });
        if (dumpPasses) {
            std::string dir = DEBUG_OUTPUT_DIR + "/" + module.name;
            std::ofstream f(std::format("{}/{}_domains_propagate_flops.txt",
                                        dir,
                                        topDomainMode == TopDomainMode::Infer ? "14" : "13"));
            dumpFlopsRecursive(module, f);
        }
        if (!debugSpecs.empty()) {
            std::string dir = DEBUG_OUTPUT_DIR + "/" + module.name;
            std::filesystem::create_directories(dir);
            for (const auto& spec : debugSpecs) {
                const DFGNode* node = nullptr;
                bool pathMatches = debugPathMatches(currentPath, spec.module_path);
                if (pathMatches) {
                    node = findDebugLeaf(module, spec.node_name);
                } else {
                    node = findInlinedNode(spec.module_path, spec.node_name);
                }
                if (!node) continue;
                std::ofstream(std::format("{}/{}.dot", dir, spec.node_name))
                    << module.dfg->toDotCone(node, spec.node_name);
                std::ofstream(std::format("{}/{}.json", dir, spec.node_name))
                    << module.dfg->toJsonCone(node);
            }
        }

    };

    // Sidecar integrity rests on this invariant: named Module entities are
    // created by elaboration and never renamed nor deleted by any pass.
    const NamedEntitySnapshot namedEntitiesBefore = collectNamedEntities(topModule);

    requireFlopLocs(topModule, topModule.name);  // pre-pipeline: blames elaboration, not a pass
    runPipeline(topModule, topModule.name);

    assertNamedEntitiesUnchanged(namedEntitiesBefore, topModule);

    if (checkDfgTypesMode == DfgTypeCheckMode::Log) {
        const std::string checkDir = DEBUG_OUTPUT_DIR + "/" + topModule.name;
        std::filesystem::create_directories(checkDir);
        std::ofstream(checkDir + "/dfg_type_check.log") << formatDfgTypeCheckLog(typeCheckReport);
        std::ofstream(checkDir + "/dfg_operand_check.log") << formatDfgOperandLog(typeCheckReport);
        std::cerr << formatDfgTypeCheckSummary(typeCheckReport) << std::endl;
    }

    // Attach the language-metadata sidecar only now that all passes have run:
    // passes never had an access path to it. Then verify every record.
    ir.lang_metadata = std::move(langMeta);
    validateLangMetadata(ir.lang_metadata, ir.top);
    validateBoundLeafInvariants(ir.top);
    validateFlopDeclarations(ir.top);
    requireFlopLocs(ir.top, ir.top.name);
    annotateSynchronizers(ir.top, domainFacts,
                          inferSynchronizers ? SynchronizerOrigin::Inferred : SynchronizerOrigin::CdcYaml);

    std::string dir = DEBUG_OUTPUT_DIR + "/" + topModule.name;
    std::filesystem::create_directories(dir);
    {
        std::ofstream irOut(dir + "/mateir.json");
        if (!irOut) throw CompilerError("cannot open " + dir + "/mateir.json for writing");
        writeMateIRJson(ir, irOut);
    }

    if (topDomainMode == TopDomainMode::Infer && emitInferredDomainsPath) {
        emitInferredTopDomainsYaml(topModule, domainFacts, *emitInferredDomainsPath);
    }
    if (inferSynchronizers && emitInferredSynchronizersDir) {
        emitInferredCdcYamls(domainFacts, *emitInferredSynchronizersDir);
    }
}

// A `--params NAME=TEXT` value: TEXT parsed as an SV constant expression (literals and operators;
// no names) and evaluated at its self-determined type, as a #() override value is
// (evaluateParamOverride); resolveParameter converts it to the declared type.
ConstantValue evaluateCliParam(const std::string& name, const std::string& text) {
    using namespace slang::syntax;
    const std::string source = "module __mate_cli_params #(parameter __v = " + text + "); endmodule\n";
    const std::string bufferName = "--params " + name;
    auto tree = SyntaxTree::fromFileInMemory(source, SyntaxTree::getDefaultSourceManager(),
                                             bufferName);
    auto fail = [&](const std::string& why) -> CompilerError {
        return CompilerError("--params " + name + "=" + text + ": " + why);
    };
    // Warnings are fine (e.g. a literal too large for its default width); only errors fail.
    for (const auto& diag : tree->diagnostics()) {
        if (diag.isError()) {
            slang::DiagnosticEngine engine(tree->sourceManager());
            throw fail("not an SV constant expression (" + std::string(engine.getMessage(diag.code)) +
                       ")");
        }
    }
    if (tree->root().kind != SyntaxKind::CompilationUnit) {
        throw fail("not an SV constant expression");
    }
    const auto& unit = tree->root().as<CompilationUnitSyntax>();
    if (unit.members.size() != 1 || unit.members[0]->kind != SyntaxKind::ModuleDeclaration) {
        throw fail("not an SV constant expression");
    }
    const auto& header = *unit.members[0]->as<ModuleDeclarationSyntax>().header;
    if (!header.parameters || header.parameters->declarations.size() != 1 ||
        header.parameters->declarations[0]->kind != SyntaxKind::ParameterDeclaration) {
        throw fail("not an SV constant expression");
    }
    const auto& decl = header.parameters->declarations[0]->as<ParameterDeclarationSyntax>();
    if (decl.declarators.size() != 1 || !decl.declarators[0]->initializer) {
        throw fail("not an SV constant expression");
    }
    SymbolTable table;
    const ScopeId cliScope = table.addScope(InvalidScope, ScopeKind::Module, "");
    try {
        return evaluateConstant(decl.declarators[0]->initializer->expr, std::nullopt,
                                ParameterContext{}, nullptr, ConstScope{&table, cliScope},
                                &tree->sourceManager());
    } catch (const CompilerError& error) {
        throw fail(error.what());
    }
}

} // namespace

std::set<std::string> loadExternalModuleNames(
        const std::vector<std::string>& sourceFiles,
        const std::vector<std::string>& domainFiles) {
    auto pathsByModule = discoverSidecarsByModule(
        sourceFiles, domainFiles, {".external.yaml", ".external.yml"}, "external-module");

    std::set<std::string> names;
    for (const auto& [moduleName, path] : pathsByModule) {
        YAML::Node cfg = YAML::LoadFile(path);
        if (!cfg["module_name"]) {
            throw CompilerError(std::format(
                "External-module sidecar '{}' is missing 'module_name' key", path));
        }
        std::string declared = cfg["module_name"].as<std::string>();
        if (declared != moduleName) {
            throw CompilerError(std::format(
                "External-module sidecar '{}' declares module_name '{}', which does not "
                "match the file name (expected '{}')", path, declared, moduleName));
        }
        names.insert(declared);
    }
    return names;
}

MateIR lowerSystemVerilogToMateIR(ExtractedIR& extracted,
                                  const slang::SourceManager& sourceManager,
                                  const SystemVerilogCompileOptions& options) {
    MateIR ir;
    FrontendDomainFacts domainFacts;
    LangMetadata langMeta;
    ieee::setCheckEnabled(options.check_dfg_types == DfgTypeCheckMode::Log);
    ir.top = [&]() -> Module {
        if (options.top_module) {
            ParameterContext topParams;
            for (const auto& [name, value] : options.parameters) {
                topParams.values[name] = evaluateCliParam(name, value);
            }
            return resolveModules(extracted.modules, extracted.packages, extracted.interfaces,
                                  sourceManager, *options.top_module, topParams, &domainFacts,
                                  &langMeta, options.allow_flop_initial_values);
        }
        return resolveModules(extracted.modules, extracted.packages, extracted.interfaces,
                              sourceManager, &domainFacts, &langMeta,
                              options.allow_flop_initial_values);
    }();
    ir.source_files = options.source_files;
    ir.frontend_module_count = extracted.modules.size();

    // sv.port_type records: the externally-referenceable qualified type name
    // of a top-level port (e.g. "pkg::payload_t") is a source fact destroyed
    // by lowering and not recomputable from the IR.
    {
        const UnresolvedModule* topUnresolved = nullptr;
        for (const auto& module : extracted.modules) {
            if (module->name == ir.top.name) {
                topUnresolved = module.get();
                break;
            }
        }
        if (!topUnresolved) {
            throw CompilerError(std::format(
                "top module '{}' not found in extracted modules", ir.top.name));
        }
        auto emitPortTypes = [&](const std::vector<UnresolvedSignal>& signals) {
            for (const auto& signal : signals) {
                auto qualified = externalPortTypeName(
                    signal, *topUnresolved, topUnresolved->unitImports,
                    extracted.packages);
                if (!qualified) {
                    auto* port = findNode(ir.top, signal.name);
                    if (port && !port->loc && signal.type.syntax &&
                        (port->type.isStruct() || port->type.kind == TypeKind::Union ||
                         port->type.kind == TypeKind::Enum)) {
                        port->loc = resolveSourceLoc(*signal.type.syntax, sourceManager);
                    }
                    continue;
                }
                LangMetaRecord record;
                record.kind = "sv.port_type";
                record.name = signal.name;
                record.attrs["type"] = *qualified;
                record.bindings.push_back(
                    {"port", {"", "module_node", signal.name}});
                langMeta.records.push_back(std::move(record));
            }
        };
        emitPortTypes(topUnresolved->inputs);
        emitPortTypes(topUnresolved->outputs);
    }

    std::optional<std::string> topDomainPath;
    if (options.top_domain_mode == TopDomainMode::Yaml) {
        topDomainPath = loadTopDomainPath(options.domain_files, ir.top.name);
    }
    auto cdcPathsByModule = loadCdcPathsByModule(options.source_files, options.domain_files);
    auto domainPathsByModule =
        loadDomainPathsByModule(options.source_files, options.domain_files);
    runMateIRPipeline(ir, std::move(langMeta), topDomainPath, options.top_domain_mode,
                      options.infer_synchronizers,
                      options.emit_inferred_domains_path,
                      options.emit_inferred_synchronizers_dir,
                      cdcPathsByModule, domainPathsByModule, domainFacts,
                      options.debug_dfg_nodes, options.dump_passes,
                      options.check_dfg_types);

    return ir;
}

} // namespace mate
