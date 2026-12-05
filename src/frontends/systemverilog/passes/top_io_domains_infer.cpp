#include "frontends/systemverilog/passes/top_io_domains_infer.h"

#include "frontends/systemverilog/passes/clock_reset_demands.h"

#include <algorithm>
#include <iostream>
#include <format>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace mate {

namespace {

struct TopInputInferenceEvidence {
    std::set<ClockId> clock_domains;
    std::set<ClockId> impossible_clock_domains;
    std::set<std::string> synchronizer_flops;
    std::map<ClockId, std::set<std::string>> impossible_domain_synchronizer_flops;
};

std::string edgeSuffix(edge_t edge) {
    return edge == POSEDGE ? "posedge" : "negedge";
}

std::string reserveUniqueName(const std::string& base, std::set<std::string>& usedNames) {
    if (usedNames.insert(base).second) return base;
    for (size_t n = 2;; ++n) {
        std::string candidate = std::format("{}_{}", base, n);
        if (usedNames.insert(candidate).second) return candidate;
    }
}

InstancePath childPath(InstancePath path, const std::string& instanceName) {
    path.elems.push_back(instanceName);
    return path;
}

std::string pathString(const InstancePath& path) {
    std::string out;
    for (const auto& elem : path.elems) {
        if (!out.empty()) out += ".";
        out += elem;
    }
    return out.empty() ? "<top>" : out;
}

// The leaves of the top module's input ports, by port name. mate infers only
// the top; an external module's ports are declared in its own sidecar.
std::map<const DFGNode*, std::string> collectTopInputLeaves(Module& top) {
    std::map<const DFGNode*, std::string> topInputByLeaf;
    forEachInputNode(top, [&](ModuleNode& input) {
        for (DFGNode* leaf : moduleNodeLeaves(input)) {
            if (leaf) topInputByLeaf[leaf] = input.name;
        }
    });
    return topInputByLeaf;
}

void walkConeForTopInputs(
        const DFGNode* root,
        const std::map<const DFGNode*, std::string>& topInputByLeaf,
        std::set<std::string>& foundPorts) {
    if (!root) return;

    std::vector<const DFGNode*> stack = {root};
    std::set<const DFGNode*> visited;
    while (!stack.empty()) {
        const DFGNode* node = stack.back();
        stack.pop_back();

        if (!node || !visited.insert(node).second) continue;
        if (node->kind() == DFGOp::CONST) continue;

        if (auto it = topInputByLeaf.find(node); it != topInputByLeaf.end()) {
            foundPorts.insert(it->second);
            continue;
        }

        DFGTraversal::forEachInput(node, [&](size_t, const DFGOutput& input) {
            stack.push_back(input.node);
        });
    }
}

void collectFlopConeEvidence(
        const Module& module,
        const InstancePath& path,
        const FrontendDomainFacts& domainFacts,
        const std::map<const DFGNode*, std::string>& topInputByLeaf,
        const std::set<std::string>& excludedPorts,
        std::map<std::string, TopInputInferenceEvidence>& evidenceByPort) {
    ModuleOccurrenceKey key{path, module.name};
    const auto* moduleFacts = domainFacts.find(key);
    if (!moduleFacts) {
        throw CompilerError(std::format(
            "top_io_domains_infer: missing domain facts for module '{}' at {}",
            module.name, pathString(path)));
    }

    for (const auto& flop : module.flops) {
        std::set<std::string> conePorts;
        for (DFGNode* leaf : flopDLeaves(flop))
            walkConeForTopInputs(leaf, topInputByLeaf, conePorts);

        bool isSynchronizer = moduleFacts->cdc.synchronizer_flops.contains(flop.name);
        for (const auto& portName : conePorts) {
            if (excludedPorts.contains(portName)) continue;
            if (isSynchronizer) {
                std::string flopRef = path.elems.empty()
                    ? flop.name
                    : std::format("{}.{}", pathString(path), flop.name);
                evidenceByPort[portName].impossible_clock_domains.insert(flop.clock_domain);
                evidenceByPort[portName].synchronizer_flops.insert(flopRef);
                evidenceByPort[portName].impossible_domain_synchronizer_flops[flop.clock_domain]
                    .insert(std::move(flopRef));
            } else {
                evidenceByPort[portName].clock_domains.insert(flop.clock_domain);
            }
        }
    }

    for (const auto& sub : module.hierarchyInstantiation)
        collectFlopConeEvidence(
            sub,
            childPath(path, sub.instance_name),
            domainFacts,
            topInputByLeaf,
            excludedPorts,
            evidenceByPort);
}

// A top input that reaches a boundary sink leaves mate's view without being
// sampled: a top output, or an external module's input that its sidecar does
// not declare sync. An external input declared sync to clock X is instead a
// sampling point on X, exactly like a flop clocked by X, so it feeds the same
// evidence set as flops (X resolved from the sidecar's declaration).
// Reaching a boundary sink never forces async; it only picks the reason
// (OutputOnly vs Unused) when there is no sampling evidence
// (outputReachablePorts is read only where that reason is chosen).
void collectBoundarySinkReachability(
        Module& module,
        const InstancePath& path,
        const FrontendDomainFacts& domainFacts,
        const std::map<const DFGNode*, std::string>& topInputByLeaf,
        const std::set<std::string>& excludedPorts,
        std::map<std::string, TopInputInferenceEvidence>& evidenceByPort,
        std::set<std::string>& outputReachablePorts) {
    auto walkCone = [&](ModuleNode& sink) {
        std::set<std::string> conePorts;
        for (DFGNode* leaf : moduleNodeLeaves(sink))
            walkConeForTopInputs(leaf, topInputByLeaf, conePorts);
        return conePorts;
    };
    auto walkSink = [&](ModuleNode& sink) {
        for (const auto& portName : walkCone(sink)) {
            if (!excludedPorts.contains(portName))
                outputReachablePorts.insert(portName);
        }
    };

    if (path.elems.empty()) {
        forEachOutputNode(module, walkSink);
    } else if (module.external) {
        const auto* extFacts = domainFacts.find(ModuleOccurrenceKey{path, module.name});
        if (!extFacts) {
            throw CompilerError(std::format(
                "top_io_domains_infer: missing domain facts for external module '{}' at {}",
                module.name, pathString(path)));
        }
        forEachInputNode(module, [&](ModuleNode& input) {
            auto portIt = extFacts->ports.find(input.name);
            if (portIt == extFacts->ports.end() ||
                    portIt->second.cls != LocalPortClass::Sync) {
                walkSink(input);
                return;
            }
            if (!portIt->second.local_domain_name) {
                throw CompilerError(std::format(
                    "top_io_domains_infer: sync port '{}' of external instance '{}' has no "
                    "local clock domain fact",
                    input.name, pathString(path)));
            }
            auto resolvedIt =
                extFacts->resolved_input_domains.find(*portIt->second.local_domain_name);
            if (resolvedIt == extFacts->resolved_input_domains.end() ||
                    !resolvedIt->second.clock_domain) {
                throw CompilerError(std::format(
                    "top_io_domains_infer: port '{}' of external instance '{}' references "
                    "unresolved clock domain '{}'",
                    input.name, pathString(path), *portIt->second.local_domain_name));
            }
            for (const auto& portName : walkCone(input)) {
                if (!excludedPorts.contains(portName))
                    evidenceByPort[portName].clock_domains.insert(*resolvedIt->second.clock_domain);
            }
        });
    }

    for (auto& sub : module.hierarchyInstantiation)
        collectBoundarySinkReachability(sub, childPath(path, sub.instance_name),
                                        domainFacts, topInputByLeaf, excludedPorts,
                                        evidenceByPort, outputReachablePorts);
}

std::optional<std::string> resolvedTopClockDomainName(
        const FrontendDomainFacts& domainFacts,
        ClockId clockId) {
    if (!domainFacts.top_inputs) return std::nullopt;
    for (const auto& [domainName, resolved] : domainFacts.top_inputs->resolved_clocks) {
        if (resolved.clock_domain == clockId) return domainName;
    }
    return std::nullopt;
}

std::string clockDomainList(const MateIR& ir, const std::set<ClockId>& domains) {
    std::vector<std::string> labels;
    labels.reserve(domains.size());
    for (ClockId id : domains) {
        if (id.value < ir.clocks.size()) {
            labels.push_back(ir.clocks[id.value].display_name);
        } else {
            labels.push_back(std::format("clock_{}", id.value));
        }
    }
    std::ranges::sort(labels);

    std::string joined;
    for (size_t i = 0; i < labels.size(); ++i) {
        if (i) joined += ", ";
        joined += labels[i];
    }
    return joined;
}

std::string sinkDomainsSummary(const MateIR& ir,
                               const std::set<ClockId>& domains) {
    return domains.empty() ? "none" : clockDomainList(ir, domains);
}

template <typename MapT>
std::string synchronizedIntoSummary(const MateIR& ir, const MapT& syncedInto) {
    std::vector<std::string> refs;
    for (const auto& [domain, flops] : syncedInto) {
        std::string domainName = domain.value < ir.clocks.size()
            ? ir.clocks[domain.value].display_name
            : std::format("clock_{}", domain.value);
        for (const auto& flop : flops) {
            refs.push_back(domainName + "@" + flop);
        }
    }
    std::ranges::sort(refs);

    std::string joined;
    for (size_t i = 0; i < refs.size(); ++i) {
        if (i) joined += ", ";
        joined += refs[i];
    }
    return joined;
}

std::string synchronizerExclusionSummaryOrNone(const MateIR& ir,
                                               const TopAsyncInputFact& asyncFact) {
    const std::string summary = synchronizedIntoSummary(ir, asyncFact.impossible_domain_synchronizer_flops);
    return summary.empty() ? "none" : summary;
}

void emitAsyncDiagnostic(
        const MateIR& ir,
        const std::string& portName,
        const TopAsyncInputFact& asyncFact) {
    std::cout << "top_io_domains_infer: top input '" << portName
              << "' inferred async (sinks: "
              << sinkDomainsSummary(ir, asyncFact.evidence_clock_domains)
              << "; synced-into: "
              << synchronizerExclusionSummaryOrNone(ir, asyncFact);
    std::cout << ")" << std::endl;
}

void emitSyncDiagnostic(
        const MateIR& ir,
        const std::string& portName,
        const TopSyncInputFact& syncFact) {
    std::cout << "top_io_domains_infer: top input '" << portName
              << "' inferred sync (sinks: "
              << syncFact.clock_domain_name
              << "; synced-into: "
              << (synchronizedIntoSummary(ir, syncFact.synced_into_domain_synchronizer_flops).empty()
                    ? "none"
                    : synchronizedIntoSummary(ir, syncFact.synced_into_domain_synchronizer_flops))
              << ")" << std::endl;
}

} // namespace

void inferTopClockResetDomains(Module& module, FrontendDomainFacts& domainFacts) {
    ModuleDomainFacts& moduleFacts = domainFacts.getOrCreate({{}, module.name});
    moduleFacts.ports.clear();
    moduleFacts.yaml_clocks.clear();
    moduleFacts.yaml_resets.clear();
    moduleFacts.resolved_input_domains.clear();
    domainFacts.top_inputs = TopInputDomainFacts{};

    auto demands = collectInferredClockResetDemands(module, {}, domainFacts);

    for (const auto& demandKey : sortedDemandKeys(demands)) {
        const auto& demand = demands.at(demandKey);
        if (!findInputNode(module, demandKey.signal_name)) {
            throw CompilerError(std::format(
                "top_io_domains_infer: inferred top-level {} '{}' in module '{}' is not an input port",
                demand.cls == LocalPortClass::Clock ? "clock" : "reset",
                demandKey.signal_name, module.name));
        }
        moduleFacts.ports[demandKey.signal_name] = LocalPortDomainFact{
            .port_name = demandKey.signal_name,
            .cls = demand.cls,
            .local_domain_name = std::nullopt,
            .edge = demand.edge,
        };
    }

    std::map<std::string, std::set<edge_t>> clockEdgesByPort;
    for (const auto& demandKey : sortedDemandKeys(demands)) {
        const auto& demand = demands.at(demandKey);
        if (demand.cls == LocalPortClass::Clock) {
            clockEdgesByPort[demandKey.signal_name].insert(demand.edge);
        }
    }

    std::set<std::string> usedNames;
    for (const auto& demandKey : sortedDemandKeys(demands)) {
        const auto& demand = demands.at(demandKey);
        if (demand.cls == LocalPortClass::Clock) {
            std::string baseName = clockEdgesByPort.at(demandKey.signal_name).size() == 1
                ? demandKey.signal_name
                : std::format("{}_{}", demandKey.signal_name, edgeSuffix(demand.edge));
            std::string domainName = reserveUniqueName(baseName, usedNames);
            domainFacts.top_inputs->clocks[domainName] = TopClockInputFact{
                .domain_name = domainName,
                .input_port = demandKey.signal_name,
                .edge = demand.edge,
            };
        } else if (demand.cls == LocalPortClass::Reset) {
            std::string resetName = reserveUniqueName(demandKey.signal_name, usedNames);
            domainFacts.top_inputs->resets[resetName] = TopResetInputFact{
                .reset_name = resetName,
                .signal_name = demandKey.signal_name,
                .active_edge = demand.edge,
            };
        }
    }
}

void inferTopExternalClockDomains(FrontendDomainFacts& domainFacts) {
    if (!domainFacts.top_inputs) {
        throw CompilerError(
            "top_io_domains_infer: missing top input facts before external clock inference");
    }
    std::set<std::string> usedNames;
    for (const auto& [name, clock] : domainFacts.top_inputs->clocks) usedNames.insert(name);
    for (const auto& [name, reset] : domainFacts.top_inputs->resets) usedNames.insert(name);

    // An external output its sidecar declares an independent clock is a
    // top-level clock domain just like a top clock input, sourced at
    // `<inst path>.<port>` and named by its registry display name (with the
    // edge appended when there are two). Only the edges something uses become
    // domains; a port nothing uses keeps every declared edge, as the registry does.
    for (const auto& [key, extFacts] : domainFacts.modules) {
        if (key.instance_path.elems.empty()) continue;
        for (const auto& [portName, declaredEdges] : extFacts.independent_output_clocks) {
            auto usedIt = extFacts.used_output_clock_edges.find(portName);
            const std::set<edge_t>& edges =
                usedIt != extFacts.used_output_clock_edges.end() ? usedIt->second : declaredEdges;
            HierSignalRef source{key.instance_path, SignalNamespace::Output, portName};
            std::string display = pathString(key.instance_path) + "." + portName;
            for (edge_t edge : edges) {
                std::string domainName = reserveUniqueName(
                    edges.size() == 1 ? display
                                      : std::format("{}_{}", display, edgeSuffix(edge)),
                    usedNames);
                domainFacts.top_inputs->clocks[domainName] = TopClockInputFact{
                    .domain_name = domainName,
                    .input_port = "",
                    .edge = edge,
                    .external_source = source,
                };
            }
        }
    }
}

void inferTopDataInputDomains(MateIR& ir, FrontendDomainFacts& domainFacts) {
    Module& module = ir.top;
    ModuleDomainFacts& moduleFacts = domainFacts.getOrCreate({{}, module.name});

    if (!domainFacts.top_inputs) {
        throw CompilerError(
            "top_io_domains_infer: missing top input facts before data-input inference");
    }

    domainFacts.top_inputs->sync_inputs.clear();
    domainFacts.top_inputs->async_inputs.clear();
    domainFacts.top_inputs->async_input_facts.clear();

    for (auto it = moduleFacts.ports.begin(); it != moduleFacts.ports.end();) {
        if (it->second.cls == LocalPortClass::Sync || it->second.cls == LocalPortClass::Async) {
            it = moduleFacts.ports.erase(it);
        } else {
            ++it;
        }
    }

    std::set<std::string> excludedPorts;
    for (const auto& [domainName, clock] : domainFacts.top_inputs->clocks) {
        (void)domainName;
        if (clock.external_source) continue;
        excludedPorts.insert(clock.input_port);
    }
    for (const auto& [resetName, reset] : domainFacts.top_inputs->resets) {
        (void)resetName;
        excludedPorts.insert(reset.signal_name);
    }

    const auto topInputByLeaf = collectTopInputLeaves(module);

    std::map<std::string, TopInputInferenceEvidence> evidenceByPort;
    collectFlopConeEvidence(module, {}, domainFacts, topInputByLeaf, excludedPorts,
                            evidenceByPort);

    std::set<std::string> outputReachablePorts;
    collectBoundarySinkReachability(module, {}, domainFacts, topInputByLeaf,
                                    excludedPorts, evidenceByPort,
                                    outputReachablePorts);

    // Every top input that is not a clock or reset, in a stable order.
    std::set<std::string> topInputs;
    forEachInputNode(module, [&](const ModuleNode& input) {
        if (!excludedPorts.contains(input.name)) topInputs.insert(input.name);
    });

    // `withSynchronizerFlops` is false for the multi-domain case, whose
    // diagnostic reports the conflicting domains rather than synchronizers.
    auto recordAsync = [&](const std::string& portName,
                           TopInputAsyncReason reason,
                           const TopInputInferenceEvidence* ev,
                           bool withSynchronizerFlops = true) {
        moduleFacts.ports[portName] = LocalPortDomainFact{
            .port_name = portName,
            .cls = LocalPortClass::Async,
            .local_domain_name = std::nullopt,
            .edge = std::nullopt,
        };
        domainFacts.top_inputs->async_inputs.insert(portName);
        domainFacts.top_inputs->async_input_facts[portName] = TopAsyncInputFact{
            .port_name = portName,
            .reason = reason,
            .evidence_clock_domains = ev ? ev->clock_domains : std::set<ClockId>{},
            .impossible_clock_domains = ev ? ev->impossible_clock_domains : std::set<ClockId>{},
            .evidence_synchronizer_flops = (ev && withSynchronizerFlops)
                ? ev->synchronizer_flops
                : std::set<std::string>{},
            .impossible_domain_synchronizer_flops =
                ev ? ev->impossible_domain_synchronizer_flops
                   : std::map<ClockId, std::set<std::string>>{},
        };
        emitAsyncDiagnostic(ir, portName, domainFacts.top_inputs->async_input_facts.at(portName));
    };

    auto recordSync = [&](const std::string& portName,
                          ClockId domain,
                          const TopInputInferenceEvidence& ev) {
        auto domainName = resolvedTopClockDomainName(domainFacts, domain);
        if (!domainName) {
            throw CompilerError(std::format(
                "top_io_domains_infer: no top-level clock domain name resolved for ClockId {} "
                "while classifying top input '{}'",
                domain.value, portName));
        }
        moduleFacts.ports[portName] = LocalPortDomainFact{
            .port_name = portName,
            .cls = LocalPortClass::Sync,
            .local_domain_name = *domainName,
            .edge = std::nullopt,
        };
        domainFacts.top_inputs->sync_inputs[portName] = TopSyncInputFact{
            .port_name = portName,
            .clock_domain_name = *domainName,
            .synced_into_domain_synchronizer_flops = ev.impossible_domain_synchronizer_flops,
        };
        emitSyncDiagnostic(ir, portName, domainFacts.top_inputs->sync_inputs.at(portName));
    };

    for (const auto& source : topInputs) {
        auto evidenceIt = evidenceByPort.find(source);
        const TopInputInferenceEvidence* evidence =
            evidenceIt == evidenceByPort.end() ? nullptr : &evidenceIt->second;

        // One rule for every top input:
        //   - reaches flops of exactly one clock domain -> sync to that domain
        //   - anything else (no flop, several domains, only synchronizers) -> async
        if (!evidence ||
                (evidence->clock_domains.empty() && evidence->synchronizer_flops.empty())) {
            recordAsync(source,
                        outputReachablePorts.contains(source)
                            ? TopInputAsyncReason::OutputOnly
                            : TopInputAsyncReason::Unused,
                        nullptr);
            continue;
        }

        const std::set<ClockId>& positiveDomains = evidence->clock_domains;

        // Sampling clocks that share a root (a derived clock and its root, or
        // siblings) are synchronous: one clock domain for this rule. The input
        // is declared on the root's top domain when it has one, else on the
        // first sampling clock that does.
        if (positiveDomains.size() > 1) {
            std::set<ClockId> roots;
            for (ClockId id : positiveDomains) roots.insert(rootClock(ir.clocks, id));
            if (roots.size() == 1) {
                ClockId pick = *positiveDomains.begin();
                if (resolvedTopClockDomainName(domainFacts, *roots.begin())) {
                    pick = *roots.begin();
                } else {
                    for (ClockId id : positiveDomains) {
                        if (resolvedTopClockDomainName(domainFacts, id)) { pick = id; break; }
                    }
                }
                recordSync(source, pick, *evidence);
                continue;
            }
        }

        if (positiveDomains.empty() && !evidence->synchronizer_flops.empty()) {
            recordAsync(source, TopInputAsyncReason::Synchronizer, evidence);
            continue;
        }

        if (positiveDomains.size() == 1) {
            recordSync(source, *positiveDomains.begin(), *evidence);
            continue;
        }

        recordAsync(source, TopInputAsyncReason::Multidomain, evidence,
                    /*withSynchronizerFlops=*/false);
    }
}

} // namespace mate
