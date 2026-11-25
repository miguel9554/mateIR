#include "frontends/systemverilog/passes/top_io_domains_emit.h"

#include <algorithm>
#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <set>
#include <sstream>
#include <vector>

namespace mate {

namespace {

const char* clockPolarityName(edge_t edge) {
    return edge == POSEDGE ? "posedge" : "negedge";
}

const char* resetPolarityName(edge_t edge) {
    return edge == POSEDGE ? "positive" : "negative";
}

std::vector<std::string> topInputOrder(const Module& module) {
    std::vector<std::string> names;
    forEachInputNode(module, [&](const ModuleNode& input) {
        names.push_back(input.name);
    });
    forEachOutputNode(module, [&](const ModuleNode& output) {
        names.push_back(output.name);
    });
    return names;
}

// Output ports are derived, not inferred: by emission time propagation has
// already resolved each one's sync_type, so record that. An output whose domain
// is not determinable from the design alone -- a purely combinational function
// of inputs, say -- propagates to Async, which is the honest answer to emit and
// the one the designer then promotes by hand.
TopInputDomainFacts withOutputPortFacts(const Module& module, TopInputDomainFacts topInputs) {
    std::map<ClockId, std::string> domainNameById;
    for (const auto& [domainName, resolved] : topInputs.resolved_clocks)
        domainNameById[resolved.clock_domain] = domainName;

    forEachOutputNode(module, [&](const ModuleNode& output) {
        if (const auto* clock = std::get_if<ClockSignal>(&output.sync_type)) {
            if (auto it = domainNameById.find(clock->clock_domain); it != domainNameById.end()) {
                topInputs.clocks[it->second].outputed_at.push_back(output.name);
                return;
            }
        } else if (const auto* sync = std::get_if<SyncSignal>(&output.sync_type)) {
            if (auto it = domainNameById.find(sync->clock_domain); it != domainNameById.end()) {
                topInputs.sync_inputs[output.name] = TopSyncInputFact{
                    .port_name = output.name,
                    .clock_domain_name = it->second,
                    .synced_into_domain_synchronizer_flops = {},
                };
                return;
            }
        }
        topInputs.async_inputs.insert(output.name);
    });
    return topInputs;
}

template<typename Fact, typename Fn>
std::vector<std::string> orderedNamesByTopPort(
        const std::vector<std::string>& portOrder,
        const std::map<std::string, Fact>& facts,
        Fn portNameFn) {
    std::vector<std::string> orderedNames;
    std::set<std::string> used;

    for (const auto& portName : portOrder) {
        for (const auto& [name, fact] : facts) {
            if (used.contains(name) || portNameFn(fact) != portName) continue;
            orderedNames.push_back(name);
            used.insert(name);
        }
    }

    for (const auto& [name, fact] : facts) {
        (void)fact;
        if (!used.contains(name)) orderedNames.push_back(name);
    }
    return orderedNames;
}

std::vector<std::string> orderedSyncInputsForDomain(
        const std::vector<std::string>& portOrder,
        const TopInputDomainFacts& topInputs,
        const std::string& domainName) {
    std::vector<std::string> syncInputs;
    std::set<std::string> seen;
    for (const auto& portName : portOrder) {
        auto it = topInputs.sync_inputs.find(portName);
        if (it == topInputs.sync_inputs.end()) continue;
        if (it->second.clock_domain_name != domainName) continue;
        syncInputs.push_back(portName);
        seen.insert(portName);
    }
    for (const auto& [portName, fact] : topInputs.sync_inputs) {
        if (fact.clock_domain_name != domainName || seen.contains(portName)) continue;
        syncInputs.push_back(portName);
    }
    return syncInputs;
}

std::vector<std::string> orderedAsyncInputs(
        const std::vector<std::string>& portOrder,
        const TopInputDomainFacts& topInputs) {
    std::vector<std::string> asyncInputs;
    std::set<std::string> seen;
    for (const auto& portName : portOrder) {
        if (!topInputs.async_inputs.contains(portName)) continue;
        asyncInputs.push_back(portName);
        seen.insert(portName);
    }
    for (const auto& portName : topInputs.async_inputs) {
        if (!seen.contains(portName)) asyncInputs.push_back(portName);
    }
    return asyncInputs;
}

void validateTopInputFactsForEmission(const Module& module,
                                      const FrontendDomainFacts& domainFacts) {
    if (!domainFacts.top_inputs) {
        throw CompilerError("top_io_domains_emit: missing top input facts");
    }

    const auto& topInputs = *domainFacts.top_inputs;
    forEachInputNode(module, [&](const ModuleNode& input) {
        const bool isClock = std::ranges::any_of(
            topInputs.clocks, [&](const auto& entry) { return entry.second.input_port == input.name; });
        const bool isReset = std::ranges::any_of(
            topInputs.resets, [&](const auto& entry) { return entry.second.signal_name == input.name; });
        const bool isSync = topInputs.sync_inputs.contains(input.name);
        const bool isAsync = topInputs.async_inputs.contains(input.name);

        const int classifications =
            static_cast<int>(isClock) +
            static_cast<int>(isReset) +
            static_cast<int>(isSync) +
            static_cast<int>(isAsync);
        if (classifications != 1) {
            throw CompilerError(std::format(
                "top_io_domains_emit: top input '{}' in module '{}' does not have exactly one "
                "domain classification",
                input.name, module.name));
        }
    });

    for (const auto& [domainName, clock] : topInputs.clocks) {
        (void)clock;
        if (!topInputs.resolved_clocks.contains(domainName)) {
            throw CompilerError(std::format(
                "top_io_domains_emit: unresolved top clock domain '{}'", domainName));
        }
    }

    for (const auto& [resetName, reset] : topInputs.resets) {
        (void)reset;
        if (!topInputs.resolved_resets.contains(resetName)) {
            throw CompilerError(std::format(
                "top_io_domains_emit: unresolved top reset domain '{}'", resetName));
        }
    }

    for (const auto& [portName, syncFact] : topInputs.sync_inputs) {
        (void)portName;
        if (!topInputs.clocks.contains(syncFact.clock_domain_name)) {
            throw CompilerError(std::format(
                "top_io_domains_emit: sync input '{}' references unknown clock domain '{}'",
                syncFact.port_name, syncFact.clock_domain_name));
        }
    }
}

} // namespace

void writeAtomically(const std::string& outputPath, const std::string& contents) {
    namespace fs = std::filesystem;

    fs::path finalPath(outputPath);
    if (finalPath.has_parent_path()) {
        fs::create_directories(finalPath.parent_path());
    }

    fs::path tempPath = finalPath;
    tempPath += ".tmp";

    {
        std::ofstream out(tempPath);
        if (!out) {
            throw CompilerError(std::format(
                "top_io_domains_emit: failed to open '{}' for writing", tempPath.string()));
        }
        out << contents;
        if (!out) {
            throw CompilerError(std::format(
                "top_io_domains_emit: failed to write '{}'", tempPath.string()));
        }
    }

    std::error_code ec;
    fs::rename(tempPath, finalPath, ec);
    if (ec) {
        fs::remove(finalPath, ec);
        ec.clear();
        fs::rename(tempPath, finalPath, ec);
    }
    if (ec) {
        fs::remove(tempPath);
        throw CompilerError(std::format(
            "top_io_domains_emit: failed to move '{}' into place at '{}': {}",
            tempPath.string(), finalPath.string(), ec.message()));
    }
}

// The edges an external module's output port is used as an independent clock at,
// as recorded by clock inference: the union over every instance of the type, since
// the per-type sidecar is what this emits. Empty when the port is not one.
std::set<edge_t> independentOutputClockEdges(const FrontendDomainFacts& domainFacts,
                                             const Module& module,
                                             const std::string& portName) {
    std::set<edge_t> edges;
    for (const auto& [key, moduleFacts] : domainFacts.modules) {
        if (key.module_name != module.name || key.instance_path.elems.empty()) continue;
        auto it = moduleFacts.independent_output_clocks.find(portName);
        if (it != moduleFacts.independent_output_clocks.end())
            edges.insert(it->second.begin(), it->second.end());
    }
    return edges;
}

// An external module's ports are model-boundary IOs, so infer mode classifies
// them like the top's own and the same file format describes them -- keyed on
// the module's own port names, since a black box has no name for the top's.
//
// Everything needed is already on the ports by emission time: a clock pin
// carries ClockSignal (it keeps its identity through the wiring that reaches
// it), a reset pin ResetSignal, and data ports the domain propagation derived
// or inference assigned.
std::string externalModuleDomainsYaml(const Module& module,
                                      const FrontendDomainFacts& domainFacts) {
    std::map<ClockId, edge_t> clockEdges;
    std::map<ResetId, edge_t> resetEdges;
    if (domainFacts.top_inputs) {
        for (const auto& [name, clock] : domainFacts.top_inputs->resolved_clocks) {
            (void)name;
            clockEdges[clock.clock_domain] = clock.edge;
        }
        for (const auto& [name, reset] : domainFacts.top_inputs->resolved_resets) {
            (void)name;
            resetEdges[reset.reset_domain] = reset.active_edge;
        }
    }

    // The module's own port that carries each domain: without one there is no
    // way to name the domain in this module's file.
    std::map<ClockId, std::string> clockPortByDomain;
    std::map<ResetId, std::string> resetPortByDomain;
    std::vector<std::string> portOrder;
    forEachInputNode(module, [&](const ModuleNode& port) {
        portOrder.push_back(port.name);
        if (const auto* clock = std::get_if<ClockSignal>(&port.sync_type))
            clockPortByDomain.emplace(clock->clock_domain, port.name);
        else if (const auto* reset = std::get_if<ResetSignal>(&port.sync_type))
            resetPortByDomain.emplace(reset->reset_domain, port.name);
    });
    forEachOutputNode(module, [&](const ModuleNode& port) {
        portOrder.push_back(port.name);
        if (const auto* clock = std::get_if<ClockSignal>(&port.sync_type))
            clockPortByDomain.emplace(clock->clock_domain, port.name);
    });

    std::map<std::string, std::vector<std::string>> syncPortsByClockPort;
    std::vector<std::string> asyncPorts;
    std::map<std::string, std::vector<std::string>> outputedAtByClockPort;

    auto classify = [&](const ModuleNode& port) {
        if (const auto* clock = std::get_if<ClockSignal>(&port.sync_type)) {
            const std::string& clockPort = clockPortByDomain.at(clock->clock_domain);
            // A second port carrying the same clock is one it is driven out on.
            if (clockPort != port.name) outputedAtByClockPort[clockPort].push_back(port.name);
            return;
        }
        if (std::holds_alternative<ResetSignal>(port.sync_type)) return;
        if (const auto* sync = std::get_if<SyncSignal>(&port.sync_type)) {
            auto it = clockPortByDomain.find(sync->clock_domain);
            if (it == clockPortByDomain.end()) {
                throw CompilerError(std::format(
                    "top_io_domains_emit: external module '{}' port '{}' is synchronous to a "
                    "clock domain that reaches no port of the module, so it cannot be named in "
                    "the module's own interface file; wire that clock to '{}' or write "
                    "'{}.domains.yaml' by hand",
                    module.name, port.name, module.name, module.name));
            }
            syncPortsByClockPort[it->second].push_back(port.name);
            return;
        }
        asyncPorts.push_back(port.name);
    };
    forEachInputNode(module, classify);
    forEachOutputNode(module, classify);

    std::ostringstream yaml;
    yaml << "module_name: " << module.name << "\n";

    if (!resetPortByDomain.empty()) {
        yaml << "resets:\n";
        for (const auto& [domain, portName] : resetPortByDomain) {
            yaml << "  " << portName << ":\n";
            auto edge = resetEdges.find(domain);
            yaml << "    polarity: "
                 << resetPolarityName(edge == resetEdges.end() ? POSEDGE : edge->second) << "\n";
        }
    }

    if (!clockPortByDomain.empty()) {
        yaml << "clock_domains:\n";
        for (const auto& [domain, portName] : clockPortByDomain) {
            // An output that is its own clock source: no `outputed_at`, since
            // inference cannot know how it relates to any input clock. Used at
            // both edges it gets one domain per edge, named as a top input's
            // are; the port's own ClockSignal is the first (posedge) one, so
            // the data ports synchronous to it go there.
            const auto outEdges = independentOutputClockEdges(domainFacts, module, portName);
            if (!outEdges.empty()) {
                bool first = true;
                for (edge_t outEdge : outEdges) {
                    yaml << "  " << portName
                         << (outEdges.size() > 1 ? std::format("_{}", clockPolarityName(outEdge))
                                                  : std::string())
                         << ":\n";
                    yaml << "    source: " << portName << "\n";
                    yaml << "    polarity: " << clockPolarityName(outEdge) << "\n";
                    yaml << "    inputs_outputs:\n";
                    if (first) {
                        for (const auto& name : syncPortsByClockPort[portName])
                            yaml << "      - " << name << "\n";
                        first = false;
                    }
                }
                continue;
            }
            yaml << "  " << portName << ":\n";
            yaml << "    source: " << portName << "\n";
            auto edge = clockEdges.find(domain);
            yaml << "    polarity: "
                 << clockPolarityName(edge == clockEdges.end() ? POSEDGE : edge->second) << "\n";
            auto outputed = outputedAtByClockPort.find(portName);
            if (outputed != outputedAtByClockPort.end()) {
                yaml << "    outputed_at:\n";
                for (const auto& name : outputed->second) yaml << "      - " << name << "\n";
            }
            yaml << "    inputs_outputs:\n";
            for (const auto& name : syncPortsByClockPort[portName])
                yaml << "      - " << name << "\n";
        }
    }

    if (!asyncPorts.empty()) {
        yaml << "async_domain:\n";
        for (const auto& name : asyncPorts) yaml << "  - " << name << "\n";
    }
    return yaml.str();
}

void collectExternalModules(const Module& module,
                            std::map<std::string, const Module*>& byType) {
    for (const auto& sub : module.hierarchyInstantiation) {
        // Occurrences that disagree are rejected during inference, so the first
        // of each type speaks for the type -- which is what the sidecar is.
        if (sub.external) byType.emplace(sub.name, &sub);
        collectExternalModules(sub, byType);
    }
}

void emitInferredTopDomainsYaml(const Module& module,
                                const FrontendDomainFacts& domainFacts,
                                const std::string& outputPath) {
    validateTopInputFactsForEmission(module, domainFacts);
    const auto topInputs = withOutputPortFacts(module, *domainFacts.top_inputs);
    const auto portOrder = topInputOrder(module);

    const auto orderedClockNames = orderedNamesByTopPort(
        portOrder, topInputs.clocks, [](const TopClockInputFact& fact) { return fact.input_port; });
    const auto orderedResetNames = orderedNamesByTopPort(
        portOrder, topInputs.resets, [](const TopResetInputFact& fact) { return fact.signal_name; });
    const auto orderedAsyncInputNames = orderedAsyncInputs(portOrder, topInputs);

    std::ostringstream yaml;
    yaml << "module_name: " << module.name << "\n";

    if (!orderedResetNames.empty()) {
        yaml << "resets:\n";
        for (const auto& resetName : orderedResetNames) {
            const auto& reset = topInputs.resets.at(resetName);
            yaml << "  " << resetName << ":\n";
            if (reset.signal_name != resetName) {
                yaml << "    signal_name: " << reset.signal_name << "\n";
            }
            yaml << "    polarity: " << resetPolarityName(reset.active_edge) << "\n";
        }
    }

    if (!orderedClockNames.empty()) {
        yaml << "clock_domains:\n";
        for (const auto& domainName : orderedClockNames) {
            const auto& clock = topInputs.clocks.at(domainName);
            yaml << "  " << domainName << ":\n";
            if (clock.external_source) {
                // `<inst path>.<port>`: the registry's display name for the clock.
                yaml << "    source: ";
                for (const auto& elem : clock.external_source->instance_path.elems)
                    yaml << elem << ".";
                yaml << clock.external_source->name << "\n";
            } else {
                yaml << "    source: " << clock.input_port << "\n";
            }
            yaml << "    polarity: " << clockPolarityName(clock.edge) << "\n";
            if (!clock.outputed_at.empty()) {
                yaml << "    outputed_at:\n";
                for (const auto& portName : clock.outputed_at) {
                    yaml << "      - " << portName << "\n";
                }
            }
            yaml << "    inputs_outputs:\n";
            for (const auto& portName : orderedSyncInputsForDomain(portOrder, topInputs, domainName)) {
                yaml << "      - " << portName << "\n";
            }
        }
    }

    if (!orderedAsyncInputNames.empty()) {
        yaml << "async_domain:\n";
        for (const auto& portName : orderedAsyncInputNames) {
            yaml << "  - " << portName << "\n";
        }
    }

    writeAtomically(outputPath, yaml.str());

    // One timing sidecar per external module type, beside the top's file, so a
    // design bootstrapped in infer mode ends up with every timing file it needs
    // to run in YAML mode.
    std::map<std::string, const Module*> externalByType;
    collectExternalModules(module, externalByType);
    const auto outputDir = std::filesystem::path(outputPath).parent_path();
    for (const auto& [moduleName, external] : externalByType) {
        writeAtomically((outputDir / std::format("{}.inferred.domains.yaml", moduleName)).string(),
                        externalModuleDomainsYaml(*external, domainFacts));
    }
}

} // namespace mate
