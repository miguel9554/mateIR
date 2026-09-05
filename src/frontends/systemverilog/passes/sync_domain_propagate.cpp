#include "frontends/systemverilog/passes/sync_domain_propagate.h"

#include "util/source_loc.h"

#include <algorithm>
#include <format>
#include <functional>
#include <map>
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
        // The port the clock arrives on, or any port it is driven out of: both
        // carry the clock itself.
        const bool carriesClock =
            clock.input_port == port_node.name ||
            std::find(clock.outputed_at.begin(), clock.outputed_at.end(), port_node.name) !=
                clock.outputed_at.end();
        if (carriesClock) {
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
// Domain of an external module's output source, inferred ONLY from where its
// value sinks, using the same rule as any other signal:
//   - reaches flops of exactly one clock domain -> sync to that domain
//   - anything else (no flop, or several domains) -> async
//
// Nothing is assumed about the black box's internals. In particular, a clock
// wired to the instance says NOTHING about which domain its ports carry: mate
// cannot see whether the module samples a given port on that clock, so guessing
// so would invent knowledge. Unknown means async, and the designer promotes it
// with a sidecar if they know better.
//
// This seeding is required: a producer-less source that reaches
// propagateNodeSyncTypes with no entry is silently typed StaticSignal, i.e.
// treated as a compile-time constant, and every CDC check over it then passes
// vacuously.
void seedExternalSourceSyncTypes(
        Module& top,
        const std::map<const DFGNode*, ClockId>& flopDClockDomain,
        std::map<const DFGNode*, SyncType>& nodeSync) {
    if (!top.dfg) return;

    // Forward edges, so a source can be walked to the flops it feeds.
    std::map<const DFGNode*, std::vector<const DFGNode*>> users;
    for (const auto& node : top.dfg->nodes) {
        DFGTraversal::forEachInput(node.get(), [&](size_t, const DFGOutput& input) {
            users[input.node].push_back(node.get());
        });
    }

    auto domainsReachedFrom = [&](const DFGNode* source) {
        std::set<ClockId> domains;
        std::set<const DFGNode*> seen;
        std::vector<const DFGNode*> stack{source};
        while (!stack.empty()) {
            const DFGNode* node = stack.back();
            stack.pop_back();
            if (!seen.insert(node).second) continue;
            // A flop D leaf is a terminus: it names the domain that samples it.
            if (auto it = flopDClockDomain.find(node); it != flopDClockDomain.end()) {
                domains.insert(it->second);
                continue;
            }
            if (auto it = users.find(node); it != users.end()) {
                for (const DFGNode* user : it->second) stack.push_back(user);
            }
        }
        return domains;
    };

    std::function<void(Module&)> walk = [&](Module& module) {
        if (module.external) {
            forEachOutputNode(module, [&](ModuleNode& out) {
                for (auto* leaf : moduleNodeLeaves(out)) {
                    std::set<ClockId> domains = domainsReachedFrom(leaf);
                    SyncType syncType = domains.size() == 1
                        ? SyncType{SyncSignal{.clock_domain = *domains.begin(),
                                              .reset_domains = {}}}
                        : SyncType{AsyncSignal{}};
                    out.sync_type = syncType;
                    // Assign, do not merge: this is the authoritative domain for
                    // a boundary source and must win over any StaticSignal a
                    // propagation round would otherwise leave here.
                    nodeSync[leaf] = syncType;
                }
            });
        }
        for (auto& sub : module.hierarchyInstantiation) walk(sub);
    };
    walk(top);
}

// Clock domain of every flop D leaf in the hierarchy, for the walk above.
void collectFlopDClockDomains(
        const Module& module,
        std::map<const DFGNode*, ClockId>& flopDClockDomain) {
    for (const auto& flop : module.flops) {
        for (const auto* leaf : flopDLeaves(flop))
            flopDClockDomain[leaf] = flop.clock_domain;
    }
    for (const auto& sub : module.hierarchyInstantiation)
        collectFlopDClockDomains(sub, flopDClockDomain);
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

// Whether two sync types make the same timing claim. Only the domain identity
// is compared: a declared SyncSignal carries no reset domains (the YAML does
// not name them), those are derived from the design, so full equality would
// report a difference that is not one.
bool sameTimingClaim(const SyncType& a, const SyncType& b) {
    if (a.index() != b.index()) return false;
    if (const auto* sync = std::get_if<SyncSignal>(&a))
        return sync->clock_domain == std::get<SyncSignal>(b).clock_domain;
    if (const auto* clock = std::get_if<ClockSignal>(&a))
        return clock->clock_domain == std::get<ClockSignal>(b).clock_domain;
    if (const auto* reset = std::get_if<ResetSignal>(&a))
        return reset->reset_domain == std::get<ResetSignal>(b).reset_domain;
    return true;  // Async and Static name no domain.
}

// The design shows no timing for this node: a purely combinational function of
// inputs, or a compile-time constant. A declaration then has nothing to
// contradict, so the designer's claim stands.
bool carriesNoTiming(const SyncType& sync_type) {
    return std::holds_alternative<AsyncSignal>(sync_type) ||
           std::holds_alternative<StaticSignal>(sync_type);
}

std::string clockLabel(const MateIR& ir, ClockId id) {
    return id.value < ir.clocks.size() ? ir.clocks[id.value].display_name
                                       : std::format("<clock {}>", id.value);
}

std::string resetLabel(const MateIR& ir, ResetId id) {
    return id.value < ir.resets.size() ? ir.resets[id.value].display_name
                                       : std::format("<reset {}>", id.value);
}

std::string syncTypeDescription(const MateIR& ir, const SyncType& sync_type) {
    if (const auto* sync = std::get_if<SyncSignal>(&sync_type))
        return std::format("sync to clock domain '{}'", clockLabel(ir, sync->clock_domain));
    if (const auto* clock = std::get_if<ClockSignal>(&sync_type))
        return std::format("clock domain '{}'", clockLabel(ir, clock->clock_domain));
    if (const auto* reset = std::get_if<ResetSignal>(&sync_type))
        return std::format("reset domain '{}'", resetLabel(ir, reset->reset_domain));
    if (std::holds_alternative<StaticSignal>(sync_type)) return "static";
    return "async";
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
                // The design cannot show this port's domain, so the declaration
                // stands: the designer knows what the design alone does not say.
                module_node.sync_type = std::move(expected);
            } else {
                // At the top the YAML is the complete interface spec, so a
                // declaration the design contradicts is a bug in the spec, not
                // something to discard silently. Ports the design has no timing
                // for are handled above and are never a contradiction.
                if (path.elems.empty() && !carriesNoTiming(propagated) &&
                        !sameTimingClaim(propagated, expected)) {
                    throw CompilerError(std::format(
                        "domains_propagate_and_check: port '{}' of module '{}' is declared {} "
                        "in the domains YAML, but the design makes it {}",
                        module_node.name, module.name,
                        syncTypeDescription(ir, expected),
                        syncTypeDescription(ir, propagated)));
                }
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
    // External boundary sources are inferred from the flop domains they reach,
    // which are already resolved here, so this needs no propagation round and
    // no fixpoint.
    std::map<const DFGNode*, ClockId> flopDClockDomain;
    collectFlopDClockDomains(module, flopDClockDomain);
    seedExternalSourceSyncTypes(module, flopDClockDomain, analysis.node_sync);

    analysis.node_sync = propagateNodeSyncTypes(*module.dfg, std::move(analysis.node_sync));

    assignModuleNodeSyncTypes(module, {}, ir, domainFacts, analysis.node_sync);
    collectFlopDSyncTypes(module, analysis.node_sync, analysis.flop_d_domains);
    return analysis;
}

} // namespace mate
