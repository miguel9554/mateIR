#include "frontends/systemverilog/passes/sync_domain_propagate.h"

#include "util/source_loc.h"

#include <format>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace mate {

namespace {

InstancePath childPath(InstancePath path, const std::string& instanceName) {
    path.elems.push_back(instanceName);
    return path;
}

std::string dfgInstancePath(const InstancePath& path) {
    std::string out;
    for (const auto& elem : path.elems) {
        if (!out.empty()) out += ".";
        out += elem;
    }
    return out;
}

std::string pathString(const InstancePath& path) {
    std::string out = dfgInstancePath(path);
    return out.empty() ? "<top>" : out;
}

const ModuleDomainFacts& requireFacts(
        const Module& module,
        const InstancePath& path,
        const FrontendDomainFacts& facts) {
    ModuleOccurrenceKey key{path, module.name};
    const auto* moduleFacts = facts.find(key);
    if (!moduleFacts) {
        throw CompilerError(std::format(
            "domains_propagate_and_check: missing domain facts for module '{}' at {}",
            module.name, pathString(path)));
    }
    return *moduleFacts;
}

ClockId requireClockDomainForLocalClock(
        const Module& module,
        const InstancePath& path,
        const MateIR& ir,
        const ModuleDomainFacts& moduleFacts,
        const std::string& localClockName,
        const std::string& signalName) {
    auto it = moduleFacts.resolved_input_domains.find(localClockName);
    if (it == moduleFacts.resolved_input_domains.end() || !it->second.clock_domain) {
        throw CompilerError(std::format(
            "domains_propagate_and_check: signal '{}' in module '{}' at {} "
            "references unresolved clock domain '{}'",
            signalName, module.name, pathString(path), localClockName));
    }

    ClockId id = *it->second.clock_domain;
    if (id == InvalidClockId || id.value >= ir.clocks.size() ||
            ir.clocks[id.value].id != id) {
        throw CompilerError(std::format(
            "domains_propagate_and_check: signal '{}' in module '{}' at {} "
            "references invalid ClockId {}",
            signalName, module.name, pathString(path), id.value));
    }
    return id;
}

ResetId requireResetDomainForLocalReset(
        const Module& module,
        const InstancePath& path,
        const MateIR& ir,
        const ModuleDomainFacts& moduleFacts,
        const std::string& localResetName,
        const std::string& signalName) {
    auto it = moduleFacts.resolved_input_domains.find(localResetName);
    if (it == moduleFacts.resolved_input_domains.end() || !it->second.reset_domain) {
        throw CompilerError(std::format(
            "domains_propagate_and_check: signal '{}' in module '{}' at {} "
            "references unresolved reset domain '{}'",
            signalName, module.name, pathString(path), localResetName));
    }

    ResetId id = *it->second.reset_domain;
    if (id == InvalidResetId || id.value >= ir.resets.size() ||
            ir.resets[id.value].id != id) {
        throw CompilerError(std::format(
            "domains_propagate_and_check: signal '{}' in module '{}' at {} "
            "references invalid ResetId {}",
            signalName, module.name, pathString(path), id.value));
    }
    return id;
}

bool resetDomainsSortedUnique(const ResetDomains& domains) {
    for (size_t i = 1; i < domains.ids.size(); ++i) {
        if (!(domains.ids[i - 1] < domains.ids[i])) return false;
    }
    return true;
}

void validateSyncTypeIds(
        const MateIR& ir,
        const SyncType& syncType,
        const Module& module,
        const InstancePath& path,
        const std::string& signalName) {
    if (const auto* sync = std::get_if<SyncSignal>(&syncType)) {
        ClockId id = sync->clock_domain;
        if (id == InvalidClockId || id.value >= ir.clocks.size() ||
                ir.clocks[id.value].id != id) {
            throw CompilerError(std::format(
                "domains_propagate_and_check: signal '{}' in module '{}' at {} "
                "has invalid SyncSignal ClockId {}",
                signalName, module.name, pathString(path), id.value));
        }
        if (!resetDomainsSortedUnique(sync->reset_domains)) {
            throw CompilerError(std::format(
                "domains_propagate_and_check: signal '{}' in module '{}' at {} "
                "has unsorted or duplicate reset domains",
                signalName, module.name, pathString(path)));
        }
        for (ResetId resetId : sync->reset_domains.ids) {
            if (resetId == InvalidResetId || resetId.value >= ir.resets.size() ||
                    ir.resets[resetId.value].id != resetId) {
                throw CompilerError(std::format(
                    "domains_propagate_and_check: signal '{}' in module '{}' at {} "
                    "has invalid SyncSignal ResetId {}",
                    signalName, module.name, pathString(path), resetId.value));
            }
        }
        return;
    }

    if (const auto* clock = std::get_if<ClockSignal>(&syncType)) {
        ClockId id = clock->clock_domain;
        if (id == InvalidClockId || id.value >= ir.clocks.size() ||
                ir.clocks[id.value].id != id) {
            throw CompilerError(std::format(
                "domains_propagate_and_check: signal '{}' in module '{}' at {} "
                "has invalid ClockSignal ClockId {}",
                signalName, module.name, pathString(path), id.value));
        }
        return;
    }

    if (const auto* reset = std::get_if<ResetSignal>(&syncType)) {
        ResetId id = reset->reset_domain;
        if (id == InvalidResetId || id.value >= ir.resets.size() ||
                ir.resets[id.value].id != id) {
            throw CompilerError(std::format(
                "domains_propagate_and_check: signal '{}' in module '{}' at {} "
                "has invalid ResetSignal ResetId {}",
                signalName, module.name, pathString(path), id.value));
        }
    }
}

ClockId requireResolvedTopClock(
        const MateIR& ir,
        const FrontendDomainFacts& facts,
        const std::string& domainName,
        const std::string& signalName) {
    if (!facts.top_inputs) {
        throw CompilerError(
            "domains_propagate_and_check: top input domain facts are missing");
    }
    auto it = facts.top_inputs->resolved_clocks.find(domainName);
    if (it == facts.top_inputs->resolved_clocks.end()) {
        throw CompilerError(std::format(
            "domains_propagate_and_check: top-level signal '{}' references "
            "unresolved clock domain '{}'",
            signalName, domainName));
    }
    ClockId id = it->second.clock_domain;
    if (id == InvalidClockId || id.value >= ir.clocks.size() ||
            ir.clocks[id.value].id != id) {
        throw CompilerError(std::format(
            "domains_propagate_and_check: top-level signal '{}' references "
            "invalid ClockId {}",
            signalName, id.value));
    }
    return id;
}

ResetId requireResolvedTopReset(
        const MateIR& ir,
        const FrontendDomainFacts& facts,
        const std::string& resetName,
        const std::string& signalName) {
    if (!facts.top_inputs) {
        throw CompilerError(
            "domains_propagate_and_check: top input domain facts are missing");
    }
    auto it = facts.top_inputs->resolved_resets.find(resetName);
    if (it == facts.top_inputs->resolved_resets.end()) {
        throw CompilerError(std::format(
            "domains_propagate_and_check: top-level signal '{}' references "
            "unresolved reset domain '{}'",
            signalName, resetName));
    }
    ResetId id = it->second.reset_domain;
    if (id == InvalidResetId || id.value >= ir.resets.size() ||
            ir.resets[id.value].id != id) {
        throw CompilerError(std::format(
            "domains_propagate_and_check: top-level signal '{}' references "
            "invalid ResetId {}",
            signalName, id.value));
    }
    return id;
}

std::optional<SyncType> topPortSyncType(
        const MateIR& ir,
        const FrontendDomainFacts& facts,
        const ModuleNode& port_node) {
    if (!facts.top_inputs) return std::nullopt;

    for (const auto& [domainName, clock] : facts.top_inputs->clocks) {
        if (clock.input_port == port_node.name) {
            return ClockSignal{
                requireResolvedTopClock(ir, facts, domainName, port_node.name),
            };
        }
    }
    for (const auto& [resetName, reset] : facts.top_inputs->resets) {
        if (reset.signal_name == port_node.name) {
            return ResetSignal{
                requireResolvedTopReset(ir, facts, resetName, port_node.name),
            };
        }
    }
    if (auto syncIt = facts.top_inputs->sync_inputs.find(port_node.name);
            syncIt != facts.top_inputs->sync_inputs.end()) {
        return SyncSignal{
            .clock_domain = requireResolvedTopClock(
                ir, facts, syncIt->second.clock_domain_name, port_node.name),
            .reset_domains = {},
        };
    }
    if (facts.top_inputs->async_inputs.contains(port_node.name)) {
        return AsyncSignal{};
    }
    return std::nullopt;
}

SyncType expectedPortSyncType(
        const Module& module,
        const InstancePath& path,
        const MateIR& ir,
        const FrontendDomainFacts& facts,
        const ModuleDomainFacts& moduleFacts,
        const ModuleNode& port_node) {
    if (path.elems.empty()) {
        auto topType = topPortSyncType(ir, facts, port_node);
        if (!topType) {
            throw CompilerError(std::format(
                "domains_propagate_and_check: missing top-level input domain for '{}' "
                "in module '{}'",
                port_node.name, module.name));
        }
        return *topType;
    }

    auto it = moduleFacts.ports.find(port_node.name);
    if (it == moduleFacts.ports.end()) {
        throw CompilerError(std::format(
            "domains_propagate_and_check: missing port domain fact for '{}' "
            "in module '{}' at {}",
            port_node.name, module.name, pathString(path)));
    }

    const LocalPortDomainFact& portFact = it->second;
    switch (portFact.cls) {
        case LocalPortClass::Clock:
            return ClockSignal{
                requireClockDomainForLocalClock(
                    module, path, ir, moduleFacts, port_node.name, port_node.name),
            };
        case LocalPortClass::Reset:
            return ResetSignal{
                requireResetDomainForLocalReset(
                    module, path, ir, moduleFacts, port_node.name, port_node.name),
            };
        case LocalPortClass::Async:
            return AsyncSignal{};
        case LocalPortClass::Sync:
            if (!portFact.local_domain_name) {
                throw CompilerError(std::format(
                    "domains_propagate_and_check: sync port '{}' in module '{}' at {} "
                    "has no local clock domain fact",
                    port_node.name, module.name, pathString(path)));
            }
            return SyncSignal{
                .clock_domain = requireClockDomainForLocalClock(
                    module, path, ir, moduleFacts, *portFact.local_domain_name, port_node.name),
                .reset_domains = {},
            };
    }
    return AsyncSignal{};
}

SyncType mergeSyncTypes(const std::vector<SyncType>& inputs) {
    std::optional<ClockId> clock;
    ResetDomains resets;
    bool sawSync = false;
    bool sawStatic = false;

    for (const SyncType& input : inputs) {
        if (std::holds_alternative<StaticSignal>(input)) {
            sawStatic = true;
            continue;
        }
        if (std::holds_alternative<AsyncSignal>(input) ||
                std::holds_alternative<ClockSignal>(input) ||
                std::holds_alternative<ResetSignal>(input)) {
            return AsyncSignal{};
        }

        const auto* sync = std::get_if<SyncSignal>(&input);
        if (!sync) continue;
        if (!clock) {
            clock = sync->clock_domain;
        } else if (*clock != sync->clock_domain) {
            return AsyncSignal{};
        }
        for (ResetId resetId : sync->reset_domains.ids)
            resets.insert(resetId);
        sawSync = true;
    }

    if (!sawSync || !clock) {
        return sawStatic ? SyncType{StaticSignal{}} : SyncType{AsyncSignal{}};
    }
    return SyncSignal{.clock_domain = *clock, .reset_domains = std::move(resets)};
}

void setNodeSync(
        std::map<const DFGNode*, SyncType>& nodeSync,
        const DFGNode* node,
        const SyncType& syncType) {
    if (!node) return;
    auto it = nodeSync.find(node);
    if (it == nodeSync.end()) {
        nodeSync[node] = syncType;
    } else if (it->second == syncType) {
        return;
    } else {
        it->second = mergeSyncTypes({it->second, syncType});
    }
}

std::optional<SyncType> nodeSyncType(
        const std::map<const DFGNode*, SyncType>& nodeSync,
        const DFGNode* node) {
    if (!node) return std::nullopt;
    if (node->kind() == DFGOp::CONST) return std::nullopt;
    auto it = nodeSync.find(node);
    if (it == nodeSync.end()) return std::nullopt;
    return it->second;
}

void seedDeclaredInputSyncTypes(
        Module& module,
        const InstancePath& path,
        const MateIR& ir,
        const FrontendDomainFacts& facts,
        std::map<const DFGNode*, SyncType>& nodeSync) {
    const ModuleDomainFacts& moduleFacts = requireFacts(module, path, facts);

    forEachInputNode(module, [&](ModuleNode& input) {
        if (!path.elems.empty()) return;

        input.sync_type = expectedPortSyncType(module, path, ir, facts, moduleFacts, input);
        validateSyncTypeIds(ir, input.sync_type, module, path, input.name);
        for (auto* leaf : moduleNodeLeaves(input))
            setNodeSync(nodeSync, leaf, input.sync_type);
    });

    for (auto& sub : module.hierarchyInstantiation)
        seedDeclaredInputSyncTypes(sub, childPath(path, sub.instance_name), ir, facts, nodeSync);
}

// Seed the producer-less boundary sources of external modules -- their output
// port leaves -- from the domains already resolved on their input port sinks.
//
// Without this the sources reach propagateNodeSyncTypes with no inputs and no
// entry and are silently typed StaticSignal, i.e. treated as compile-time
// constants: they would then contribute nothing to any downstream flop's D cone
// and every CDC check over them would pass vacuously.
//
// Sink domains are only known after a propagation round, so the caller runs
// this in a fixpoint with propagateNodeSyncTypes. Returns true if it seeded
// anything this round; each external instance seeds at most once, so the loop
// is bounded by the number of external instances.
bool seedExternalSourceSyncTypes(
        Module& module,
        const InstancePath& path,
        std::map<const DFGNode*, SyncType>& nodeSync,
        std::set<const Module*>& seededInstances) {
    bool seeded = false;

    if (module.external && !seededInstances.contains(&module)) {
        // Classify the instance's input sinks by the domain of whatever DRIVES
        // them, not by the sink's own propagated type: merging any clock or
        // reset input collapses to Async, so a sink fed by a clock reads Async.
        std::set<ClockId> clocks;
        ResetDomains resets;
        std::vector<SyncType> dataSinkTypes;
        bool sinkUnresolved = false;

        forEachInputNode(module, [&](const ModuleNode& in) {
            for (const auto* leaf : moduleNodeLeaves(in)) {
                DFGTraversal::forEachInput(leaf, [&](size_t, const DFGOutput& driver) {
                    auto syncType = nodeSyncType(nodeSync, driver.node);
                    if (!syncType) {
                        if (driver.node->kind() != DFGOp::CONST) sinkUnresolved = true;
                        return;
                    }
                    if (const auto* clk = std::get_if<ClockSignal>(&*syncType)) {
                        clocks.insert(clk->clock_domain);
                    } else if (const auto* rst = std::get_if<ResetSignal>(&*syncType)) {
                        resets.insert(rst->reset_domain);
                    } else {
                        dataSinkTypes.push_back(*syncType);
                    }
                });
            }
        });

        // A sink whose driver has no domain yet: retry on a later round.
        if (sinkUnresolved) return false;

        if (clocks.size() > 1) {
            throw CompilerError(std::format(
                "External module '{}' instance '{}' is driven by {} distinct clock "
                "domains; multi-clock external modules are not supported",
                module.name, pathString(path), clocks.size()));
        }

        SyncType sourceSync = [&]() -> SyncType {
            if (clocks.size() == 1)
                return SyncSignal{.clock_domain = *clocks.begin(), .reset_domains = resets};
            // No clock port: the black box is combinational, so its outputs
            // carry whatever domain its data inputs carry.
            return mergeSyncTypes(dataSinkTypes);
        }();

        if (std::holds_alternative<StaticSignal>(sourceSync)) {
            throw CompilerError(std::format(
                "External module '{}' instance '{}': cannot determine the domain of its "
                "outputs -- it has no clock input and no domain-carrying data input. "
                "Declare its domains in a '{}.domains.yaml' sidecar",
                module.name, pathString(path), module.name));
        }

        forEachOutputNode(module, [&](ModuleNode& out) {
            out.sync_type = sourceSync;
            // Assign, do not merge: an earlier propagation round will have
            // typed these producer-less sources StaticSignal, and this seed is
            // the authoritative domain for a boundary source.
            for (auto* leaf : moduleNodeLeaves(out))
                nodeSync[leaf] = sourceSync;
        });
        seededInstances.insert(&module);
        seeded = true;
    }

    for (auto& sub : module.hierarchyInstantiation) {
        seeded |= seedExternalSourceSyncTypes(
            sub, childPath(path, sub.instance_name), nodeSync, seededInstances);
    }
    return seeded;
}

// Every external instance must have been seeded once the fixpoint settles.
// One that never resolved would otherwise keep the StaticSignal the first
// propagation round gave it and silently behave as a constant -- which happens
// if external instances form a dependency cycle, each waiting on the other.
void validateExternalSourcesSeeded(
        const Module& module,
        const InstancePath& path,
        const std::set<const Module*>& seededInstances) {
    if (module.external && !seededInstances.contains(&module)) {
        throw CompilerError(std::format(
            "External module '{}' instance '{}': could not resolve the domain of its "
            "outputs. Its inputs depend on another external module's outputs, so "
            "neither can be resolved; break the cycle or declare the domains in a "
            "'{}.domains.yaml' sidecar",
            module.name, pathString(path), module.name));
    }
    for (const auto& sub : module.hierarchyInstantiation)
        validateExternalSourcesSeeded(sub, childPath(path, sub.instance_name), seededInstances);
}

void seedFlopSyncTypes(
        const Module& module,
        std::map<const DFGNode*, SyncType>& nodeSync) {
    for (const auto& flop : module.flops) {
        SyncType syncType = SyncSignal{
            .clock_domain = flop.clock_domain,
            .reset_domains = flop.reset_domains,
        };
        for (auto* leaf : flopQLeaves(flop))
            setNodeSync(nodeSync, leaf, syncType);
    }
    for (const auto& sub : module.hierarchyInstantiation)
        seedFlopSyncTypes(sub, nodeSync);
}

std::map<const DFGNode*, SyncType> propagateNodeSyncTypes(
        const DFG& dfg,
        std::map<const DFGNode*, SyncType> nodeSync) {
    bool changed;
    do {
        changed = false;
        for (const auto& nodePtr : dfg.nodes) {
            const DFGNode* node = nodePtr.get();

            std::vector<SyncType> inputs;
            bool hasNonConstInput = false;
            bool missingInput = false;
            DFGTraversal::forEachInput(node, [&](size_t, const DFGOutput& input) {
                if (input.node->kind() == DFGOp::CONST) return;
                hasNonConstInput = true;
                auto syncType = nodeSyncType(nodeSync, input.node);
                if (!syncType) {
                    missingInput = true;
                    return;
                }
                inputs.push_back(*syncType);
            });

            if (missingInput) continue;
            if (!hasNonConstInput && nodeSync.contains(node)) continue;
            SyncType computed = hasNonConstInput ? mergeSyncTypes(inputs) : StaticSignal{};

            auto it = nodeSync.find(node);
            if (it == nodeSync.end() || it->second != computed) {
                nodeSync[node] = std::move(computed);
                changed = true;
            }
        }
    } while (changed);

    return nodeSync;
}

SyncType syncTypeForLeaves(
        const std::vector<DFGNode*>& leaves,
        const std::map<const DFGNode*, SyncType>& nodeSync) {
    std::vector<SyncType> leafSyncTypes;
    for (auto* leaf : leaves) {
        auto syncType = nodeSyncType(nodeSync, leaf);
        if (syncType) leafSyncTypes.push_back(*syncType);
    }
    return mergeSyncTypes(leafSyncTypes);
}

bool hasNonConstFanin(const DFGNode* node, std::set<const DFGNode*>& visited) {
    if (!node || !visited.insert(node).second) return false;
    if (node->kind() == DFGOp::CONST) return false;

    bool found = false;
    bool hasInput = false;
    DFGTraversal::forEachInput(node, [&](size_t, const DFGOutput& input) {
        hasInput = true;
        if (found) return;
        if (hasNonConstFanin(input.node, visited)) found = true;
    });
    if (!hasInput) return node->kind() == DFGOp::INPUT;
    return found;
}

bool hasNonConstFanin(const std::vector<DFGNode*>& leaves) {
    for (auto* leaf : leaves) {
        std::set<const DFGNode*> visited;
        if (hasNonConstFanin(leaf, visited)) return true;
    }
    return false;
}

std::optional<SyncType> computeSyncTypeFromFanin(
        const DFGNode* node,
        const std::map<const DFGNode*, SyncType>& nodeSync,
        std::map<const DFGNode*, std::optional<SyncType>>& memo) {
    if (!node || node->kind() == DFGOp::CONST) return std::nullopt;
    if (auto it = memo.find(node); it != memo.end()) return it->second;

    bool hasInput = false;
    std::vector<SyncType> inputs;
    DFGTraversal::forEachInput(node, [&](size_t, const DFGOutput& input) {
        if (input.node->kind() == DFGOp::CONST) return;
        hasInput = true;
        auto inputSync = computeSyncTypeFromFanin(input.node, nodeSync, memo);
        if (inputSync) inputs.push_back(*inputSync);
    });

    std::optional<SyncType> result;
    if (!hasInput) {
        if (node->kind() != DFGOp::INPUT) {
            result = std::nullopt;
        } else if (auto seed = nodeSync.find(node); seed != nodeSync.end()) {
            result = seed->second;
        } else {
            result = StaticSignal{};
        }
    } else if (inputs.empty()) {
        result = std::nullopt;
    } else {
        result = mergeSyncTypes(inputs);
    }
    memo[node] = result;
    return result;
}

std::optional<SyncType> computeSyncTypeFromFanin(
        const std::vector<DFGNode*>& leaves,
        const std::map<const DFGNode*, SyncType>& nodeSync) {
    std::map<const DFGNode*, std::optional<SyncType>> memo;
    std::vector<SyncType> leafSyncTypes;
    for (const auto* leaf : leaves) {
        auto syncType = computeSyncTypeFromFanin(leaf, nodeSync, memo);
        if (syncType) leafSyncTypes.push_back(*syncType);
    }
    if (leafSyncTypes.empty()) return std::nullopt;
    return mergeSyncTypes(leafSyncTypes);
}

FlopDInputDomain flopDInputDomainForLeaves(
        const std::vector<DFGNode*>& leaves,
        const std::map<const DFGNode*, SyncType>& nodeSync) {
    if (!hasNonConstFanin(leaves)) {
        return FlopDInputDomain{
            .sync_type = StaticSignal{},
        };
    }

    auto syncType = computeSyncTypeFromFanin(leaves, nodeSync);
    if (syncType) {
        return FlopDInputDomain{
            .sync_type = *syncType,
        };
    }
    return FlopDInputDomain{
        .sync_type = std::nullopt,
    };
}

SyncType syncTypeForModuleNodeLeaves(
        const ModuleNode& module_node,
        const std::map<const DFGNode*, SyncType>& nodeSync) {
    return syncTypeForLeaves(moduleNodeLeaves(module_node), nodeSync);
}

void assignModuleNodeSyncTypes(
        Module& module,
        const InstancePath& path,
        const MateIR& ir,
        const FrontendDomainFacts& facts,
        const std::map<const DFGNode*, SyncType>& nodeSync) {
    const ModuleDomainFacts& moduleFacts = requireFacts(module, path, facts);

    auto assignInput = [&](ModuleNode& input) {
        bool useDeclared = path.elems.empty();
        if (!useDeclared) {
            auto portIt = moduleFacts.ports.find(input.name);
            useDeclared = portIt != moduleFacts.ports.end() &&
                (portIt->second.cls == LocalPortClass::Clock ||
                 portIt->second.cls == LocalPortClass::Reset);
        }
        if (useDeclared) {
            input.sync_type = expectedPortSyncType(module, path, ir, facts, moduleFacts, input);
        } else {
            input.sync_type = syncTypeForModuleNodeLeaves(input, nodeSync);
        }
        validateSyncTypeIds(ir, input.sync_type, module, path, input.name);
    };

    auto assignDrivenModuleNode = [&](ModuleNode& module_node) {
        SyncType propagated = syncTypeForModuleNodeLeaves(module_node, nodeSync);
        if (moduleFacts.ports.contains(module_node.name)) {
            SyncType expected = expectedPortSyncType(
                module, path, ir, facts, moduleFacts, module_node);
            if (std::holds_alternative<AsyncSignal>(propagated) &&
                    !std::holds_alternative<AsyncSignal>(expected)) {
                module_node.sync_type = std::move(expected);
            } else {
                module_node.sync_type = std::move(propagated);
            }
        } else {
            module_node.sync_type = std::move(propagated);
        }
        validateSyncTypeIds(ir, module_node.sync_type, module, path, module_node.name);
    };

    forEachInputNode(module, assignInput);
    forEachDrivenNode(module, assignDrivenModuleNode);

    for (auto& sub : module.hierarchyInstantiation)
        assignModuleNodeSyncTypes(sub, childPath(path, sub.instance_name), ir, facts, nodeSync);
}

void collectFlopDSyncTypes(
        const Module& module,
        const std::map<const DFGNode*, SyncType>& nodeSync,
        std::map<const FlopInfo*, FlopDInputDomain>& flopDSync) {
    for (const auto& flop : module.flops)
        flopDSync[&flop] = flopDInputDomainForLeaves(flopDLeaves(flop), nodeSync);

    for (const auto& sub : module.hierarchyInstantiation)
        collectFlopDSyncTypes(sub, nodeSync, flopDSync);
}

} // anonymous namespace

SyncDomainAnalysis propagateSyncDomains(
        MateIR& ir,
        const FrontendDomainFacts& domainFacts) {
    SyncDomainAnalysis analysis;
    Module& module = ir.top;
    if (!module.dfg) return analysis;

    seedDeclaredInputSyncTypes(module, {}, ir, domainFacts, analysis.node_sync);
    seedFlopSyncTypes(module, analysis.node_sync);
    // External boundary sources can only be seeded once their instance's input
    // sinks have a domain, which takes a propagation round; iterate until no
    // further instance can be seeded.
    std::set<const Module*> seededExternals;
    do {
        analysis.node_sync = propagateNodeSyncTypes(*module.dfg, std::move(analysis.node_sync));
    } while (seedExternalSourceSyncTypes(module, {}, analysis.node_sync, seededExternals));
    validateExternalSourcesSeeded(module, {}, seededExternals);

    assignModuleNodeSyncTypes(module, {}, ir, domainFacts, analysis.node_sync);
    collectFlopDSyncTypes(module, analysis.node_sync, analysis.flop_d_domains);
    return analysis;
}

} // namespace mate
