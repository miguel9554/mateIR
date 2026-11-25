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

// A model-boundary source: a signal whose driver mate cannot see, so its domain
// can only be inferred from where it sinks.
//
// A top input (driven by the outside world) and an external module's output
// (driven by a black box's internals) are the same thing structurally -- the
// instance of an external module is a set of implicit IOs at the model
// boundary, with its port directions reversed -- so both are inferred by the
// one rule here rather than each getting its own.
struct BoundarySource {
    InstancePath path;  // empty for a top input
    std::string port_name;
    auto operator<=>(const BoundarySource&) const = default;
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

Module* moduleAtPath(Module& top, const InstancePath& path) {
    Module* current = &top;
    for (const auto& elem : path.elems) {
        Module* next = nullptr;
        for (auto& sub : current->hierarchyInstantiation) {
            if (sub.instance_name == elem) { next = &sub; break; }
        }
        if (!next) return nullptr;
        current = next;
    }
    return current;
}

std::string pathString(const InstancePath& path) {
    std::string out;
    for (const auto& elem : path.elems) {
        if (!out.empty()) out += ".";
        out += elem;
    }
    return out.empty() ? "<top>" : out;
}

void collectBoundarySourceLeaves(
        Module& module,
        const InstancePath& path,
        std::map<const DFGNode*, BoundarySource>& boundarySourceByLeaf) {
    if (path.elems.empty()) {
        forEachInputNode(module, [&](ModuleNode& input) {
            for (DFGNode* leaf : moduleNodeLeaves(input)) {
                if (leaf) boundarySourceByLeaf[leaf] = BoundarySource{path, input.name};
            }
        });
    } else if (module.external) {
        // Reversed direction at the boundary: an external module's output port
        // leaf is a producer-less source, exactly like a top input's.
        forEachOutputNode(module, [&](ModuleNode& output) {
            for (DFGNode* leaf : moduleNodeLeaves(output)) {
                if (leaf) boundarySourceByLeaf[leaf] = BoundarySource{path, output.name};
            }
        });
    }

    for (auto& sub : module.hierarchyInstantiation)
        collectBoundarySourceLeaves(sub, childPath(path, sub.instance_name), boundarySourceByLeaf);
}

void walkConeForBoundarySources(
        const DFGNode* root,
        const std::map<const DFGNode*, BoundarySource>& boundarySourceByLeaf,
        std::set<BoundarySource>& foundPorts) {
    if (!root) return;

    std::vector<const DFGNode*> stack = {root};
    std::set<const DFGNode*> visited;
    while (!stack.empty()) {
        const DFGNode* node = stack.back();
        stack.pop_back();

        if (!node || !visited.insert(node).second) continue;
        if (node->kind() == DFGOp::CONST) continue;

        if (auto it = boundarySourceByLeaf.find(node); it != boundarySourceByLeaf.end()) {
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
        const std::map<const DFGNode*, BoundarySource>& boundarySourceByLeaf,
        const std::set<BoundarySource>& excludedPorts,
        std::map<BoundarySource, TopInputInferenceEvidence>& evidenceByPort) {
    ModuleOccurrenceKey key{path, module.name};
    const auto* moduleFacts = domainFacts.find(key);
    if (!moduleFacts) {
        throw CompilerError(std::format(
            "top_io_domains_infer: missing domain facts for module '{}' at {}",
            module.name, pathString(path)));
    }

    for (const auto& flop : module.flops) {
        std::set<BoundarySource> conePorts;
        for (DFGNode* leaf : flopDLeaves(flop))
            walkConeForBoundarySources(leaf, boundarySourceByLeaf, conePorts);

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
            boundarySourceByLeaf,
            excludedPorts,
            evidenceByPort);
}

// Boundary sinks are the mirror of boundary sources: a top output leaves the
// design, an external module's input enters a black box. Reaching either one is
// the same evidence -- the value leaves mate's view without being sampled.
void collectBoundarySinkReachability(
        Module& module,
        const InstancePath& path,
        const std::map<const DFGNode*, BoundarySource>& boundarySourceByLeaf,
        const std::set<BoundarySource>& excludedPorts,
        std::set<BoundarySource>& outputReachablePorts) {
    auto walkSink = [&](ModuleNode& sink) {
        std::set<BoundarySource> conePorts;
        for (DFGNode* leaf : moduleNodeLeaves(sink))
            walkConeForBoundarySources(leaf, boundarySourceByLeaf, conePorts);

        for (const auto& portName : conePorts) {
            if (!excludedPorts.contains(portName))
                outputReachablePorts.insert(portName);
        }
    };

    if (path.elems.empty()) {
        forEachOutputNode(module, walkSink);
    } else if (module.external) {
        forEachInputNode(module, walkSink);
    }

    for (auto& sub : module.hierarchyInstantiation)
        collectBoundarySinkReachability(sub, childPath(path, sub.instance_name),
                                        boundarySourceByLeaf, excludedPorts,
                                        outputReachablePorts);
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

    // An external output that clocks something is a top-level clock domain just
    // like a top clock input, sourced at `<inst path>.<port>` and named by its
    // registry display name (with the edge appended when used at both).
    for (const auto& [key, extFacts] : domainFacts.modules) {
        if (key.instance_path.elems.empty()) continue;
        for (const auto& [portName, edges] : extFacts.independent_output_clocks) {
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

    std::set<BoundarySource> excludedPorts;
    for (const auto& [domainName, clock] : domainFacts.top_inputs->clocks) {
        (void)domainName;
        if (clock.external_source) continue;
        excludedPorts.insert(BoundarySource{{}, clock.input_port});
    }
    for (const auto& [resetName, reset] : domainFacts.top_inputs->resets) {
        (void)resetName;
        excludedPorts.insert(BoundarySource{{}, reset.signal_name});
    }

    std::map<const DFGNode*, BoundarySource> boundarySourceByLeaf;
    collectBoundarySourceLeaves(module, {}, boundarySourceByLeaf);

    // An external output that clocks something is a clock source, as a top clock
    // input is: it is classified by clock inference, not as data.
    for (const auto& [leaf, src] : boundarySourceByLeaf) {
        (void)leaf;
        if (src.path.elems.empty()) continue;
        Module* owner = moduleAtPath(module, src.path);
        if (!owner) {
            throw CompilerError(std::format(
                "top_io_domains_infer: no module at instance path {}", pathString(src.path)));
        }
        const auto* extFacts = domainFacts.find({src.path, owner->name});
        if (extFacts && extFacts->independent_output_clocks.contains(src.port_name))
            excludedPorts.insert(src);
    }

    std::map<BoundarySource, TopInputInferenceEvidence> evidenceByPort;
    collectFlopConeEvidence(module, {}, domainFacts, boundarySourceByLeaf, excludedPorts,
                            evidenceByPort);

    std::set<BoundarySource> outputReachablePorts;
    collectBoundarySinkReachability(module, {}, boundarySourceByLeaf, excludedPorts,
                                    outputReachablePorts);

    // Every boundary source, in a stable order: top inputs first, then each
    // external module occurrence's outputs.
    std::vector<BoundarySource> boundarySources;
    forEachInputNode(module, [&](const ModuleNode& input) {
        BoundarySource src{{}, input.name};
        if (!excludedPorts.contains(src)) boundarySources.push_back(std::move(src));
    });
    for (const auto& [leaf, src] : boundarySourceByLeaf) {
        (void)leaf;
        if (!src.path.elems.empty() && !excludedPorts.contains(src)) boundarySources.push_back(src);
    }
    std::sort(boundarySources.begin(), boundarySources.end());
    boundarySources.erase(std::unique(boundarySources.begin(), boundarySources.end()),
                          boundarySources.end());

    // An external module's inferred boundary domains, per module type, so two
    // occurrences that infer different answers can be reported rather than one
    // silently winning: the sidecar that would declare this is per module type,
    // so the inferred result must be a property of the type too.
    std::map<std::string, std::map<std::string, SyncType>> inferredByExternalType;
    std::map<std::string, InstancePath> firstOccurrenceOfType;

    auto recordExternal = [&](const BoundarySource& src, const SyncType& syncType) {
        Module* owner = moduleAtPath(module, src.path);
        if (!owner) {
            throw CompilerError(std::format(
                "top_io_domains_infer: no module at instance path {}", pathString(src.path)));
        }
        // A port that is a clock source on one instance and data on another
        // has no single description in the per-type sidecar.
        for (const auto& [key, otherFacts] : domainFacts.modules) {
            if (key.module_name != owner->name || key.instance_path.elems.empty() ||
                    key.instance_path == src.path ||
                    !otherFacts.independent_output_clocks.contains(src.port_name)) {
                continue;
            }
            throw CompilerError(std::format(
                "top_io_domains_infer: external module '{}' port '{}' is a clock at instance {} "
                "but not at instance {}; a domains sidecar is per module type, so declare "
                "'{}.domains.yaml' instead of relying on inference here",
                owner->name, src.port_name, pathString(key.instance_path),
                pathString(src.path), owner->name));
        }
        auto& perType = inferredByExternalType[owner->name];
        auto existing = perType.find(src.port_name);
        if (existing == perType.end()) {
            perType[src.port_name] = syncType;
            firstOccurrenceOfType.emplace(owner->name, src.path);
        } else if (existing->second != syncType) {
            throw CompilerError(std::format(
                "top_io_domains_infer: external module '{}' infers different domains for port "
                "'{}' at instances {} and {}; a domains sidecar is per module type, so declare "
                "'{}.domains.yaml' instead of relying on inference here",
                owner->name, src.port_name,
                pathString(firstOccurrenceOfType.at(owner->name)), pathString(src.path),
                owner->name));
        }
        domainFacts.getOrCreate({src.path, owner->name})
            .inferred_boundary_ports[src.port_name] = syncType;
    };

    // `withSynchronizerFlops` is false for the multi-domain case, whose
    // diagnostic reports the conflicting domains rather than synchronizers.
    auto recordAsync = [&](const BoundarySource& src,
                           TopInputAsyncReason reason,
                           const TopInputInferenceEvidence* ev,
                           bool withSynchronizerFlops = true) {
        const std::string& portName = src.port_name;
        if (!src.path.elems.empty()) {
            recordExternal(src, AsyncSignal{});
            return;
        }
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

    auto recordSync = [&](const BoundarySource& src,
                          ClockId domain,
                          const TopInputInferenceEvidence& ev) {
        const std::string& portName = src.port_name;
        if (!src.path.elems.empty()) {
            recordExternal(src, SyncSignal{.clock_domain = domain, .reset_domains = {}});
            return;
        }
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

    for (const auto& source : boundarySources) {
        auto evidenceIt = evidenceByPort.find(source);
        const TopInputInferenceEvidence* evidence =
            evidenceIt == evidenceByPort.end() ? nullptr : &evidenceIt->second;

        // One rule for every boundary source, whichever side of the model
        // boundary it sits on:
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
