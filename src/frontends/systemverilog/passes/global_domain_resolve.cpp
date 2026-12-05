#include "frontends/systemverilog/passes/global_domain_resolve.h"

#include <algorithm>
#include <cstdint>
#include <format>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace mate {

namespace {

struct ClockKey {
    HierSignalRef source;
    edge_t edge;
    auto operator<=>(const ClockKey&) const = default;
};

struct ResetKey {
    HierSignalRef source;
    edge_t active_edge;
    auto operator<=>(const ResetKey&) const = default;
};

std::string pathString(const InstancePath& path) {
    std::string out;
    for (const auto& elem : path.elems) {
        if (!out.empty()) out += ".";
        out += elem;
    }
    return out.empty() ? "<top>" : out;
}

std::string dfgInstancePath(const InstancePath& path) {
    std::string out;
    for (const auto& elem : path.elems) {
        if (!out.empty()) out += ".";
        out += elem;
    }
    return out;
}

std::string displayPath(const HierSignalRef& ref) {
    std::string out;
    for (const auto& elem : ref.instance_path.elems) {
        if (!out.empty()) out += ".";
        out += elem;
    }
    if (!out.empty()) out += ".";
    out += ref.name;
    return out;
}

InstancePath childPath(InstancePath path, const std::string& instanceName) {
    path.elems.push_back(instanceName);
    return path;
}

const DFGNode* findLocalNode(
        const Module& module,
        const std::string& signalName) {
    auto leaf = findModuleNamedLeaf(module, signalName);
    return leaf ? leaf->node : nullptr;
}

struct AliasStep {
    std::optional<std::string> next;
    std::optional<ExternalOutputRef> external_output;
};

// Where a clock/reset alias walk ends: at one of the module's own input ports,
// at an external child instance's output port, or nowhere supported (both
// empty).
struct AliasEnd {
    std::optional<std::string> local_input;
    std::optional<ExternalOutputRef> external_output;
};

// The external child instance of `module` whose output port leaf is `leaf`.
std::optional<ExternalOutputRef> externalOutputOfLeaf(
        const Module& module,
        const DFGNode* leaf) {
    for (const auto& child : module.hierarchyInstantiation) {
        if (!child.external) continue;
        std::optional<ExternalOutputRef> found;
        forEachOutputNode(child, [&](const ModuleNode& output) {
            const auto& leaves = moduleNodeLeaves(output);
            if (leaves.size() == 1 && leaves.front() == leaf) {
                found = ExternalOutputRef{child.instance_name, child.name, output.name};
            }
        });
        if (found) return found;
    }
    return std::nullopt;
}

AliasStep transparentAliasStep(
        const Module& module,
        const InstancePath& path,
        const std::string& signalName) {
    const DFGNode* node = findLocalNode(module, signalName);
    if (!node) return {};
    if (node->kind() != DFGOp::SIGNAL && node->kind() != DFGOp::OUTPUT)
        return {};

    auto driver = node->driver();
    if (!driver || driver->port != 0) return {};

    const DFGNode* source = driver->node;
    if (!source) return {};
    if (source->kind() != DFGOp::INPUT &&
            source->kind() != DFGOp::SIGNAL &&
            source->kind() != DFGOp::OUTPUT) {
        return {};
    }
    if (source->instance_path != dfgInstancePath(path)) {
        std::optional<std::string> inputName;
        forEachInputNode(module, [&](const ModuleNode& input) {
            const auto& leaves = moduleNodeLeaves(input);
            if (leaves.size() == 1 && leaves.front() == source)
                inputName = input.name;
        });
        if (inputName) return AliasStep{.next = inputName, .external_output = std::nullopt};
        return AliasStep{.next = std::nullopt,
                         .external_output = externalOutputOfLeaf(module, source)};
    }
    return AliasStep{.next = source->name, .external_output = std::nullopt};
}

AliasEnd resolveAliasEnd(
        const Module& module,
        const InstancePath& path,
        const std::string& signalName) {
    std::set<std::string> visited;
    std::string current = signalName;
    while (visited.insert(current).second) {
        if (findInputNode(module, current)) return AliasEnd{.local_input = current};
        auto step = transparentAliasStep(module, path, current);
        if (step.external_output) return AliasEnd{.external_output = step.external_output};
        if (!step.next) return {};
        current = *step.next;
    }
    return {};
}

struct LocalPortDemand {
    LocalPortClass cls;
    edge_t edge;
};

struct LocalPortDemandKey {
    std::string signal_name;
    LocalPortClass cls;
    edge_t edge;
    auto operator<=>(const LocalPortDemandKey&) const = default;
};

void addDemand(std::map<LocalPortDemandKey, LocalPortDemand>& demands,
               const std::string& signalName,
               LocalPortClass cls,
               edge_t edge,
               const Module& module,
               const InstancePath& path) {
    for (const auto& [key, demand] : demands) {
        if (key.signal_name != signalName) continue;
        if (demand.cls != cls) {
            throw CompilerError(std::format(
                "global_domain_resolve: conflicting inferred clock/reset role for "
                "signal '{}' in module '{}' at {}",
                signalName, module.name, pathString(path)));
        }
        if (cls == LocalPortClass::Reset && demand.edge != edge) {
            throw CompilerError(std::format(
                "global_domain_resolve: conflicting inferred reset polarity for "
                "signal '{}' in module '{}' at {}",
                signalName, module.name, pathString(path)));
        }
    }

    LocalPortDemandKey key{
        .signal_name = signalName,
        .cls = cls,
        .edge = edge,
    };
    if (demands.contains(key)) return;
    demands[key] = LocalPortDemand{.cls = cls, .edge = edge};
}

bool hasMatchingTopClock(const FrontendDomainFacts& facts,
                         const std::string& signalName,
                         edge_t edge) {
    if (!facts.top_inputs) return false;
    for (const auto& [domainName, clock] : facts.top_inputs->clocks) {
        if (clock.input_port == signalName && clock.edge == edge) return true;
    }
    return false;
}

bool hasMatchingTopReset(const FrontendDomainFacts& facts,
                         const std::string& signalName,
                         edge_t edge) {
    if (!facts.top_inputs) return false;
    for (const auto& [resetName, reset] : facts.top_inputs->resets) {
        if (reset.signal_name == signalName && reset.active_edge == edge) return true;
    }
    return false;
}

bool resolvedPortFactMatches(const LocalPortDomainFact& fact,
                             LocalPortClass cls,
                             edge_t edge) {
    if (fact.cls != cls || !fact.edge) return false;
    if (cls == LocalPortClass::Reset) return *fact.edge == edge;
    return true;
}

std::vector<LocalPortDemandKey> sortedDemandKeys(
        const std::map<LocalPortDemandKey, LocalPortDemand>& demands) {
    std::vector<LocalPortDemandKey> keys;
    for (const auto& [key, demand] : demands)
        keys.push_back(key);
    return keys;
}

std::map<LocalPortDemandKey, LocalPortDemand> collectLocalClockResetDemands(
        const Module& module,
        const InstancePath& path,
        const ModuleDomainFacts& moduleFacts) {
    std::map<LocalPortDemandKey, LocalPortDemand> demands;
    for (const auto& [flopName, flopFact] : moduleFacts.flop_domains) {
        // A clock that ends at an external child's output is not a demand on any
        // of this module's ports: the output is a clock source itself.
        if (!flopFact.clock.external_output) {
            addDemand(demands, flopFact.clock.local_signal_name,
                      LocalPortClass::Clock, flopFact.clock.edge, module, path);
        }
        if (flopFact.reset) {
            addDemand(demands, flopFact.reset->local_signal_name,
                      LocalPortClass::Reset, flopFact.reset->edge, module, path);
        }
    }
    return demands;
}

std::map<LocalPortDemandKey, LocalPortDemand> collectResolvedClockResetDemands(
        const Module& module,
        const InstancePath& path,
        const ModuleDomainFacts& moduleFacts) {
    auto demands = collectLocalClockResetDemands(module, path, moduleFacts);
    for (const auto& [portName, portFact] : moduleFacts.ports) {
        if ((portFact.cls != LocalPortClass::Clock && portFact.cls != LocalPortClass::Reset) ||
                !portFact.edge) {
            continue;
        }
        // A clock-class output port (an external module's clock output) is a
        // source, not a demand: nothing connects to it from the parent.
        if (!findInputNode(module, portName)) continue;
        addDemand(demands, portName, portFact.cls, *portFact.edge, module, path);
    }
    return demands;
}

const ChildInputConnectionFact* findChildInputConnection(
        const ModuleDomainFacts& parentFacts,
        const InstancePath& childInstancePath,
        const Module& child,
        const std::string& childPort) {
    const ChildInputConnectionFact* found = nullptr;
    for (const auto& conn : parentFacts.child_input_connections) {
        if (conn.child_instance_path != childInstancePath ||
                conn.child_module_name != child.name ||
                conn.child_port != childPort) {
            continue;
        }
        if (found) {
            throw CompilerError(std::format(
                "global_domain_resolve: multiple connection facts for inferred "
                "clock/reset port '{}.{}'",
                pathString(childInstancePath), childPort));
        }
        found = &conn;
    }
    return found;
}

// The output port `ext` of an external child of the module at `parentPath` is
// demanded as a clock/reset. The external's sidecar must make it a clock.
void requireExternalOutputClock(FrontendDomainFacts& facts,
                                const Module& parent,
                                const InstancePath& parentPath,
                                const ExternalOutputRef& ext,
                                const LocalPortDemand& demand,
                                const std::optional<SourceLoc>& loc) {
    InstancePath extPath = childPath(parentPath, ext.instance_name);
    if (demand.cls != LocalPortClass::Clock) {
        throw CompilerError(std::format(
            "reset sourced from external module output '{}.{}' is not supported",
            pathString(extPath), ext.port_name), loc);
    }
    auto extFactsIt = facts.modules.find({extPath, ext.module_name});
    if (extFactsIt == facts.modules.end()) {
        throw CompilerError(std::format(
            "global_domain_resolve: missing domain facts for external module '{}' at {}",
            ext.module_name, pathString(extPath)), loc);
    }
    ModuleDomainFacts* extFacts = &extFactsIt->second;
    if (auto it = extFacts->independent_output_clocks.find(ext.port_name);
            it != extFacts->independent_output_clocks.end()) {
        if (!it->second.contains(demand.edge)) {
            throw CompilerError(std::format(
                "global_domain_resolve: external module output '{}.{}' is used as a {} clock, "
                "but the '{}' domains sidecar declares it with the opposite polarity",
                pathString(extPath), ext.port_name,
                demand.edge == POSEDGE ? "posedge" : "negedge", ext.module_name), loc);
        }
        extFacts->used_output_clock_edges[ext.port_name].insert(demand.edge);
        return;
    }
    for (const auto& [domainName, clock] : extFacts->yaml_clocks) {
        if (clock.source_kind != YamlClockSourceKind::Input) continue;
        if (std::ranges::find(clock.outputed_at, ext.port_name) == clock.outputed_at.end())
            continue;
        // The output carries the clock on the input it is wired to: when that
        // is itself an external module's output clock, its polarity applies.
        const Module* extModule = nullptr;
        for (const auto& child : parent.hierarchyInstantiation)
            if (child.instance_name == ext.instance_name) extModule = &child;
        if (!extModule) {
            throw CompilerError(std::format(
                "global_domain_resolve: module '{}' at {} has no instance '{}'",
                parent.name, pathString(parentPath), ext.instance_name), loc);
        }
        const auto* conn = findChildInputConnection(
            *facts.find({parentPath, parent.name}), extPath, *extModule, clock.input_port);
        if (!conn || conn->expr_kind != ConnectionExprKind::SimpleIdentifier ||
                !conn->parent_signal_name) {
            throw CompilerError(std::format(
                "global_domain_resolve: external module output '{}.{}' carries the clock of "
                "input '{}', which is not wired by a plain identifier in '{}'; cannot check "
                "the clock polarity along the chain",
                pathString(extPath), ext.port_name, clock.input_port, parent.name), loc);
        }
        auto end = resolveAliasEnd(parent, parentPath, *conn->parent_signal_name);
        if (end.external_output)
            requireExternalOutputClock(facts, parent, parentPath, *end.external_output,
                                       demand, loc);
        return;
    }
    throw CompilerError(std::format(
        "global_domain_resolve: external module output '{}.{}' is used as a clock, but the "
        "'{}' domains sidecar declares no clock domain that makes it a clock "
        "(needs a clock domain with 'source: {}' or an 'outputed_at' entry)",
        pathString(extPath), ext.port_name, ext.module_name, ext.port_name), loc);
}

std::map<LocalPortDemandKey, LocalPortDemand> inferClockResetPortFacts(
        Module& module,
        const InstancePath& path,
        FrontendDomainFacts& facts) {
    ModuleDomainFacts& moduleFacts = facts.getOrCreate({path, module.name});
    // An external module's clock/reset inputs declared in its sidecar are uses,
    // exactly like a flop's clock: they classify whatever drives them. (A
    // flop-less module's ports carry no facts yet; the sidecar's are loaded.)
    auto demands = module.external
        ? collectResolvedClockResetDemands(module, path, moduleFacts)
        : collectLocalClockResetDemands(module, path, moduleFacts);
    for (const auto& [flopName, flopFact] : moduleFacts.flop_domains) {
        (void)flopName;
        if (flopFact.clock.external_output) {
            requireExternalOutputClock(
                facts, module, path, *flopFact.clock.external_output,
                LocalPortDemand{.cls = LocalPortClass::Clock, .edge = flopFact.clock.edge},
                flopFact.clock.loc);
        }
    }

    for (auto& child : module.hierarchyInstantiation) {
        InstancePath childInstancePath = childPath(path, child.instance_name);
        auto childDemands = inferClockResetPortFacts(child, childInstancePath, facts);
        for (const auto& childDemandKey : sortedDemandKeys(childDemands)) {
            const auto& demand = childDemands.at(childDemandKey);
            const auto* conn = findChildInputConnection(
                moduleFacts, childInstancePath, child, childDemandKey.signal_name);
            if (!conn) {
                throw CompilerError(std::format(
                    "global_domain_resolve: missing connection fact for inferred "
                    "{} port '{}.{}'",
                    demand.cls == LocalPortClass::Clock ? "clock" : "reset",
                    pathString(childInstancePath), childDemandKey.signal_name));
            }
            if (conn->expr_kind != ConnectionExprKind::SimpleIdentifier ||
                    !conn->parent_signal_name) {
                throw CompilerError(std::format(
                    "global_domain_resolve: unsupported clock/reset connection "
                    "expression for {}.{} in parent module '{}' at {}: {}",
                    pathString(childInstancePath), childDemandKey.signal_name, module.name,
                    pathString(path), conn->diagnostic_expr_kind),
                    conn->loc);
            }
            const bool isClock = demand.cls == LocalPortClass::Clock;
            auto end = resolveAliasEnd(module, path, *conn->parent_signal_name);
            if (end.local_input) {
                addDemand(demands, *end.local_input, demand.cls,
                          demand.edge, module, path);
            } else if (end.external_output) {
                requireExternalOutputClock(facts, module, path, *end.external_output, demand,
                                           conn->loc);
            } else {
                throw CompilerError(std::format(
                    "global_domain_resolve: unsupported {} connection for {}.{} in "
                    "parent module '{}' at {}: parent signal '{}' is not a resolved "
                    "{} input alias",
                    isClock ? "clock" : "reset",
                    pathString(childInstancePath), childDemandKey.signal_name,
                    module.name, pathString(path), *conn->parent_signal_name,
                    isClock ? "clock" : "reset"),
                    conn->loc);
            }
        }
    }

    for (const auto& demandKey : sortedDemandKeys(demands)) {
        const auto& demand = demands.at(demandKey);
        const std::string& signalName = demandKey.signal_name;
        auto existing = moduleFacts.ports.find(signalName);
        if (path.elems.empty()) {
            bool yamlMatches = demand.cls == LocalPortClass::Clock
                ? hasMatchingTopClock(facts, signalName, demand.edge)
                : hasMatchingTopReset(facts, signalName, demand.edge);
            if (!yamlMatches) {
                throw CompilerError(std::format(
                    "global_domain_resolve: top-level signal '{}' in module '{}' "
                    "is used as a {} but is not declared with matching edge/polarity "
                    "in the top domains YAML",
                    signalName, module.name,
                    demand.cls == LocalPortClass::Clock ? "clock" : "reset"));
            }
            continue;
        }

        if (!findInputNode(module, signalName)) {
            throw CompilerError(std::format(
                "global_domain_resolve: inferred {} signal '{}' in module '{}' at {} "
                "is not an input port",
                demand.cls == LocalPortClass::Clock ? "clock" : "reset",
                signalName, module.name, pathString(path)));
        }

        if (existing != moduleFacts.ports.end()) {
            if (!resolvedPortFactMatches(existing->second, demand.cls, demand.edge)) {
                throw CompilerError(std::format(
                    "global_domain_resolve: existing domain fact for signal '{}' "
                    "in module '{}' at {} conflicts with inferred clock/reset role",
                    signalName, module.name, pathString(path)));
            }
            continue;
        }

        moduleFacts.ports[signalName] = LocalPortDomainFact{
            .port_name = signalName,
            .cls = demand.cls,
            .local_domain_name = std::nullopt,
            .edge = demand.edge,
        };
    }

    return demands;
}

class GlobalDomainResolver {
public:
    GlobalDomainResolver(MateIR& ir, FrontendDomainFacts& facts)
        : ir_(ir), facts_(facts) {}

    void run() {
        ir_.clocks.clear();
        ir_.resets.clear();
        clock_ids_.clear();
        reset_ids_.clear();

        for (auto& [key, moduleFacts] : facts_.modules) {
            moduleFacts.resolved_input_domains.clear();
            moduleFacts.resolved_flop_domains.clear();
        }
        if (facts_.top_inputs) {
            facts_.top_inputs->resolved_clocks.clear();
            facts_.top_inputs->resolved_resets.clear();
        }

        resolveModule(ir_.top, {}, {}, {});
        // An external output declared a clock that nothing uses, at any edge.
        for (auto& [key, moduleFacts] : facts_.modules) {
            if (key.instance_path.elems.empty()) continue;
            for (const auto& [portName, declaredEdges] : moduleFacts.independent_output_clocks) {
                if (moduleFacts.used_output_clock_edges.contains(portName)) continue;
                HierSignalRef source{key.instance_path, SignalNamespace::Output, portName};
                bool first = true;
                for (edge_t edge : declaredEdges) {
                    ClockId id = internClock(source, edge);
                    if (first) {
                        moduleFacts.resolved_input_domains[portName] = ResolvedInputDomainFact{
                            .port_name = portName,
                            .cls = LocalPortClass::Clock,
                            .source = source,
                            .edge = edge,
                            .clock_domain = id,
                            .reset_domain = std::nullopt,
                        };
                        first = false;
                    }
                }
            }
        }
        // A declared top domain sourced at an external output is checked against
        // that external's clock declarations and resolved to the registry clock
        // the output itself resolves to, whether or not anything uses it.
        if (facts_.top_inputs) {
            for (const auto& [domainName, clock] : facts_.top_inputs->clocks) {
                if (clock.external_source) resolveTopExternalClock(domainName, clock);
            }
        }
        linkDerivedClocks();
        validateRegistries();
    }

private:
    using SourceMap = std::map<std::string, HierSignalRef>;
    using ClockIdMap = std::map<LocalPortDemandKey, ClockId>;
    using ResetIdMap = std::map<LocalPortDemandKey, ResetId>;

    // Top domain `domainName` is sourced at external output `clock.external_source`.
    // Its clock is exactly the registry clock that output resolves to: its own
    // for an independent output, the carried input's clock for an `outputed_at`
    // output. The external's sidecar must declare the port a clock at that edge.
    void resolveTopExternalClock(const std::string& domainName, const TopClockInputFact& clock) {
        const HierSignalRef& src = *clock.external_source;
        auto fail = [&](const std::string& why) {
            return CompilerError(std::format(
                "global_domain_resolve: top domains YAML{}: clock domain '{}' has source "
                "'{}.{}', but {}",
                clock.yaml_path.empty() ? std::string() : " '" + clock.yaml_path + "'",
                domainName, pathString(src.instance_path), src.name, why));
        };
        const ModuleDomainFacts* extFacts = nullptr;
        std::string extModuleName;
        for (const auto& [key, moduleFacts] : facts_.modules) {
            if (key.instance_path == src.instance_path) {
                extFacts = &moduleFacts;
                extModuleName = key.module_name;
            }
        }
        if (!extFacts) throw fail("no domain facts exist for that external instance");
        const char* edgeName = clock.edge == POSEDGE ? "posedge" : "negedge";
        if (auto it = extFacts->independent_output_clocks.find(src.name);
                it != extFacts->independent_output_clocks.end()) {
            if (!it->second.contains(clock.edge)) {
                throw fail(std::format(
                    "the '{}' domains sidecar declares that output with the opposite polarity "
                    "(the top domain is {})", extModuleName, edgeName));
            }
            internClock(src, clock.edge);  // also records the resolved top domain
            return;
        }
        for (const auto& [name, yamlClock] : extFacts->yaml_clocks) {
            if (yamlClock.source_kind != YamlClockSourceKind::Input) continue;
            if (std::ranges::find(yamlClock.outputed_at, src.name) == yamlClock.outputed_at.end())
                continue;
            auto inIt = extFacts->resolved_input_domains.find(src.name);
            if (inIt == extFacts->resolved_input_domains.end() || !inIt->second.clock_domain) {
                throw fail(std::format(
                    "the clock it carries on input '{}' of '{}' is not resolved",
                    yamlClock.input_port, extModuleName));
            }
            const ClockDomain& carried = ir_.clocks[inIt->second.clock_domain->value];
            if (yamlClock.edge != clock.edge || carried.edge != clock.edge) {
                throw fail(std::format(
                    "the '{}' domains sidecar says that output carries the {} clock of input "
                    "'{}' (resolved edge {}), but the top domain is {}",
                    extModuleName, yamlClock.edge == POSEDGE ? "posedge" : "negedge",
                    yamlClock.input_port, carried.edge == POSEDGE ? "posedge" : "negedge",
                    edgeName));
            }
            facts_.top_inputs->resolved_clocks[domainName] = ResolvedTopClockDomainFact{
                .domain_name = domainName,
                .clock_domain = carried.id,
                .source = carried.source,
                .edge = carried.edge,
            };
            return;
        }
        throw fail(std::format(
            "the '{}' domains sidecar does not declare that port a clock (it needs a clock "
            "domain with 'source: {}' or an 'outputed_at' entry)", extModuleName, src.name));
    }

    // Sets `derived_from` on every registry clock that is the output of an
    // external instance whose sidecar declares it `derived_from: <domain>`. The
    // root is the clock that domain resolves to in the parent: an input-sourced
    // domain resolves to the clock driving that input (as resolved above), an
    // output-sourced one to its own registry clock at {instance, Output, port}
    // and its declared edge. Runs after every clock is interned; interning a
    // chain's root may append to the registry, so this indexes by position.
    void linkDerivedClocks() {
        for (size_t i = 0; i < ir_.clocks.size(); ++i) {
            const HierSignalRef src = ir_.clocks[i].source;
            const edge_t edge = ir_.clocks[i].edge;
            if (src.ns != SignalNamespace::Output || src.instance_path.elems.empty()) continue;

            const ModuleDomainFacts* extFacts = nullptr;
            for (const auto& [key, moduleFacts] : facts_.modules) {
                if (key.instance_path == src.instance_path) extFacts = &moduleFacts;
            }
            if (!extFacts) {
                throw CompilerError(std::format(
                    "global_domain_resolve: clock '{}' has no domain facts for its external "
                    "instance", displayPath(src)));
            }

            std::optional<std::string> derivedFrom;
            bool declared = false;
            for (const auto& [domainName, yamlClock] : extFacts->yaml_clocks) {
                if (yamlClock.source_kind != YamlClockSourceKind::Output ||
                        yamlClock.source != src.name || yamlClock.edge != edge) {
                    continue;
                }
                const std::optional<std::string> mine =
                    yamlClock.derived_from.empty()
                        ? std::nullopt : std::optional<std::string>(yamlClock.derived_from);
                if (declared && mine != derivedFrom) {
                    throw CompilerError(std::format(
                        "global_domain_resolve: external output clock '{}' is declared by several "
                        "sidecar domains that disagree on 'derived_from'", displayPath(src)));
                }
                declared = true;
                derivedFrom = mine;
            }
            if (!derivedFrom) continue;

            auto rootIt = extFacts->yaml_clocks.find(*derivedFrom);
            if (rootIt == extFacts->yaml_clocks.end()) {
                throw CompilerError(std::format(
                    "global_domain_resolve: clock '{}': derived_from '{}' is not a clock domain "
                    "of the external module's sidecar", displayPath(src), *derivedFrom));
            }
            const YamlClockDomainFact& root = rootIt->second;
            ClockId rootId = InvalidClockId;
            if (root.source_kind == YamlClockSourceKind::Input) {
                auto inIt = extFacts->resolved_input_domains.find(root.input_port);
                if (inIt == extFacts->resolved_input_domains.end() ||
                        !inIt->second.clock_domain) {
                    throw CompilerError(std::format(
                        "global_domain_resolve: clock '{}' is derived from domain '{}' (input "
                        "'{}'), which resolved to no clock", displayPath(src), *derivedFrom,
                        root.input_port));
                }
                rootId = *inIt->second.clock_domain;
                if (ir_.clocks[rootId.value].edge != root.edge) {
                    throw CompilerError(std::format(
                        "global_domain_resolve: clock '{}' is derived from domain '{}', declared "
                        "at a different edge than the clock driving input '{}'",
                        displayPath(src), *derivedFrom, root.input_port));
                }
            } else if (root.source_kind == YamlClockSourceKind::Output) {
                rootId = internClock(
                    HierSignalRef{src.instance_path, SignalNamespace::Output, root.source},
                    root.edge);
            } else {
                throw CompilerError(std::format(
                    "global_domain_resolve: clock '{}': derived_from '{}' has no input or output "
                    "source", displayPath(src), *derivedFrom));
            }
            if (rootId.value == i) {
                throw CompilerError(std::format(
                    "global_domain_resolve: clock '{}' is derived from itself", displayPath(src)));
            }
            ir_.clocks[i].derived_from = rootId;
        }
    }

    // A top domain declared with an external instance's output as its source
    // resolves to the registry clock of that output and edge.
    void recordTopExternalClock(const HierSignalRef& source, edge_t edge, ClockId id) {
        if (!facts_.top_inputs) return;
        for (const auto& [domainName, clock] : facts_.top_inputs->clocks) {
            if (!clock.external_source || *clock.external_source != source ||
                    clock.edge != edge) {
                continue;
            }
            facts_.top_inputs->resolved_clocks[domainName] = ResolvedTopClockDomainFact{
                .domain_name = domainName,
                .clock_domain = id,
                .source = source,
                .edge = edge,
            };
        }
    }

    ClockId internClock(HierSignalRef source, edge_t edge) {
        ClockKey key{source, edge};
        if (auto it = clock_ids_.find(key); it != clock_ids_.end()) {
            if (source.ns == SignalNamespace::Output) recordTopExternalClock(source, edge, it->second);
            return it->second;
        }

        ClockId id{static_cast<uint32_t>(ir_.clocks.size())};
        ir_.clocks.push_back(ClockDomain{
            .id = id,
            .display_name = displayPath(source),
            .edge = edge,
            .source = std::move(source),
        });
        clock_ids_[key] = id;
        if (ir_.clocks.back().source.ns == SignalNamespace::Output)
            recordTopExternalClock(ir_.clocks.back().source, edge, id);
        return id;
    }

    ResetId internReset(HierSignalRef source, edge_t activeEdge) {
        ResetKey key{source, activeEdge};
        if (auto it = reset_ids_.find(key); it != reset_ids_.end()) {
            return it->second;
        }

        ResetId id{static_cast<uint32_t>(ir_.resets.size())};
        ir_.resets.push_back(ResetDomain{
            .id = id,
            .display_name = displayPath(source),
            .active_edge = activeEdge,
            .source = std::move(source),
        });
        reset_ids_[key] = id;
        return id;
    }

    ModuleDomainFacts& requireFacts(const Module& module, const InstancePath& path) {
        ModuleOccurrenceKey key{path, module.name};
        auto it = facts_.modules.find(key);
        if (it == facts_.modules.end()) {
            throw CompilerError(std::format(
                "global_domain_resolve: missing domain facts for module '{}' at {}",
                module.name, pathString(path)));
        }
        return it->second;
    }

    const ModuleDomainFacts& requireFacts(const Module& module, const InstancePath& path) const {
        ModuleOccurrenceKey key{path, module.name};
        const auto* moduleFacts = facts_.find(key);
        if (!moduleFacts) {
            throw CompilerError(std::format(
                "global_domain_resolve: missing domain facts for module '{}' at {}",
                module.name, pathString(path)));
        }
        return *moduleFacts;
    }

    HierSignalRef sourceForInput(const Module& module,
                                 const InstancePath& path,
                                 const SourceMap& incomingSources,
                                 const std::string& portName,
                                 LocalPortClass cls) const {
        if (path.elems.empty()) {
            return HierSignalRef{
                .instance_path = {},
                .ns = SignalNamespace::Input,
                .name = portName,
            };
        }

        auto it = incomingSources.find(portName);
        if (it == incomingSources.end()) {
            throw CompilerError(std::format(
                "global_domain_resolve: module '{}' at {} has {} port '{}' "
                "without a supported parent input alias",
                module.name, pathString(path),
                cls == LocalPortClass::Clock ? "clock" : "reset",
                portName));
        }
        return it->second;
    }

    void resolveModule(Module& module,
                       const InstancePath& path,
                       const SourceMap& incomingClockSources,
                       const SourceMap& incomingResetSources) {
        auto& moduleFacts = requireFacts(module, path);

        SourceMap localClockSources;
        SourceMap localResetSources;
        ClockIdMap localClockIds;
        ResetIdMap localResetIds;

        auto localDemands = collectResolvedClockResetDemands(module, path, moduleFacts);
        if (path.elems.empty() && facts_.top_inputs) {
            for (const auto& [domainName, clock] : facts_.top_inputs->clocks) {
                // A clock sourced at an external output demands nothing of the
                // top's inputs.
                if (clock.external_source) continue;
                addDemand(localDemands, clock.input_port, LocalPortClass::Clock,
                          clock.edge, module, path);
            }
            for (const auto& [resetName, reset] : facts_.top_inputs->resets) {
                addDemand(localDemands, reset.signal_name, LocalPortClass::Reset,
                          reset.active_edge, module, path);
            }
        }
        for (const auto& demandKey : sortedDemandKeys(localDemands)) {
            const auto& demand = localDemands.at(demandKey);
            const std::string& portName = demandKey.signal_name;
            if (demand.cls == LocalPortClass::Clock) {
                auto source = sourceForInput(
                    module, path, incomingClockSources, portName, demand.cls);
                ClockId id = internClock(source, demand.edge);
                localClockSources[portName] = source;
                localClockIds[demandKey] = id;
                moduleFacts.resolved_input_domains[portName] = ResolvedInputDomainFact{
                    .port_name = portName,
                    .cls = LocalPortClass::Clock,
                    .source = source,
                    .edge = demand.edge,
                    .clock_domain = id,
                    .reset_domain = std::nullopt,
                };
                recordTopClockDomain(portName, source, demand.edge, id);
            } else {
                auto source = sourceForInput(
                    module, path, incomingResetSources, portName, demand.cls);
                ResetId id = internReset(source, demand.edge);
                localResetSources[portName] = source;
                localResetIds[demandKey] = id;
                moduleFacts.resolved_input_domains[portName] = ResolvedInputDomainFact{
                    .port_name = portName,
                    .cls = LocalPortClass::Reset,
                    .source = source,
                    .edge = demand.edge,
                    .clock_domain = std::nullopt,
                    .reset_domain = id,
                };
                recordTopResetDomain(portName, source, demand.edge, id);
            }
        }

        if (module.external) resolveExternalOutputClocks(module, path, moduleFacts);

        resolveFlopDomains(module, path, moduleFacts, localClockIds, localResetIds,
                           localClockSources);

        for (auto& child : module.hierarchyInstantiation) {
            InstancePath childInstancePath = childPath(path, child.instance_name);
            const auto& childFacts = requireFacts(child, childInstancePath);

            SourceMap childClockSources;
            SourceMap childResetSources;
            auto childDemands = collectResolvedClockResetDemands(child, childInstancePath, childFacts);
            for (const auto& childDemandKey : sortedDemandKeys(childDemands)) {
                const auto& childDemand = childDemands.at(childDemandKey);
                const std::string& childPortName = childDemandKey.signal_name;
                const auto& parentSourceMap = childDemand.cls == LocalPortClass::Clock
                    ? localClockSources
                    : localResetSources;
                auto source = resolveChildInputSource(
                    module, path, moduleFacts, child, childInstancePath,
                    childPortName, childDemand.cls, parentSourceMap);
                if (childDemand.cls == LocalPortClass::Clock) {
                    childClockSources[childPortName] = source;
                } else {
                    childResetSources[childPortName] = source;
                }
            }

            resolveModule(child, childInstancePath, childClockSources, childResetSources);
        }
    }

    void recordTopClockDomain(const std::string& topPort,
                              const HierSignalRef& source,
                              edge_t edge,
                              ClockId id) {
        // A clock sourced from an external module's output is matched against the
        // top's external-source domains when it is interned.
        if (source.ns == SignalNamespace::Output) return;
        if (source.ns != SignalNamespace::Input) {
            throw CompilerError(std::format(
                "global_domain_resolve: clock '{}' has unsupported source namespace for '{}'",
                displayPath(source), topPort));
        }
        if (!facts_.top_inputs || !source.instance_path.elems.empty()) return;
        // Match on the top input the clock comes from, not on the local port
        // name it reaches the module under.
        for (const auto& [domainName, clock] : facts_.top_inputs->clocks) {
            if (clock.input_port != source.name || clock.edge != edge) continue;
            facts_.top_inputs->resolved_clocks[domainName] = ResolvedTopClockDomainFact{
                .domain_name = domainName,
                .clock_domain = id,
                .source = source,
                .edge = edge,
            };
        }
    }

    void recordTopResetDomain(const std::string& topPort,
                              const HierSignalRef& source,
                              edge_t activeEdge,
                              ResetId id) {
        if (!source.instance_path.elems.empty() || source.ns != SignalNamespace::Input) {
            throw CompilerError(std::format(
                "global_domain_resolve: reset '{}' for top port '{}' has a non-top-input "
                "source; resets sourced at instance outputs must be rejected upstream",
                source.name, topPort));
        }
        if (!facts_.top_inputs) return;
        for (const auto& [resetName, reset] : facts_.top_inputs->resets) {
            if (reset.signal_name != topPort || reset.active_edge != activeEdge) continue;
            facts_.top_inputs->resolved_resets[resetName] = ResolvedTopResetDomainFact{
                .reset_name = resetName,
                .reset_domain = id,
                .source = source,
                .active_edge = activeEdge,
            };
        }
    }

    HierSignalRef resolveChildInputSource(const Module& parent,
                                          const InstancePath& parentPath,
                                          const ModuleDomainFacts& parentFacts,
                                          const Module& child,
                                          const InstancePath& childInstancePath,
                                          const std::string& childPortName,
                                          LocalPortClass cls,
                                          const SourceMap& parentSourceMap) const {
        std::optional<ChildInputConnectionFact> match;
        for (const auto& conn : parentFacts.child_input_connections) {
            if (conn.child_instance_path == childInstancePath &&
                    conn.child_module_name == child.name &&
                    conn.child_port == childPortName) {
                if (match) {
                    throw CompilerError(std::format(
                        "global_domain_resolve: multiple connection facts for {} port '{}' "
                        "of child module '{}' at {}",
                        cls == LocalPortClass::Clock ? "clock" : "reset",
                        childPortName, child.name, pathString(childInstancePath)));
                }
                match = conn;
            }
        }

        if (!match) {
            throw CompilerError(std::format(
                "global_domain_resolve: missing connection fact for {} port '{}' "
                "of child module '{}' at {}",
                cls == LocalPortClass::Clock ? "clock" : "reset",
                childPortName, child.name, pathString(childInstancePath)));
        }

        if (match->expr_kind != ConnectionExprKind::SimpleIdentifier ||
                !match->parent_signal_name) {
            throw CompilerError(std::format(
                "global_domain_resolve: unsupported clock/reset connection expression "
                "for {}.{} in parent module '{}' at {}: {}",
                pathString(childInstancePath), childPortName, parent.name,
                pathString(parentPath), match->diagnostic_expr_kind),
                match->loc);
        }

        auto parentSourceIt = parentSourceMap.find(*match->parent_signal_name);
        if (parentSourceIt != parentSourceMap.end()) {
            return parentSourceIt->second;
        }

        auto aliasSource = resolveAliasSource(
            parent, parentPath, parentFacts, *match->parent_signal_name, cls,
            parentSourceMap, match->loc);
        if (!aliasSource) {
            throw CompilerError(std::format(
                "global_domain_resolve: unsupported {} connection for {}.{} in "
                "parent module '{}' at {}: parent signal '{}' is not a resolved "
                "{} input alias",
                cls == LocalPortClass::Clock ? "clock" : "reset",
                pathString(childInstancePath), childPortName, parent.name,
                pathString(parentPath), *match->parent_signal_name,
                cls == LocalPortClass::Clock ? "clock" : "reset"),
                match->loc);
        }
        return *aliasSource;
    }

    std::optional<HierSignalRef> resolveAliasSource(
            const Module& module,
            const InstancePath& path,
            const ModuleDomainFacts& moduleFacts,
            const std::string& signalName,
            LocalPortClass cls,
            const SourceMap& sourceMap,
            const std::optional<SourceLoc>& loc) const {
        std::set<std::string> visited;
        std::string current = signalName;

        while (visited.insert(current).second) {
            if (auto it = sourceMap.find(current); it != sourceMap.end())
                return it->second;

            auto step = transparentAliasStep(module, path, current);
            if (step.external_output) {
                return resolveExternalOutputSource(
                    module, path, moduleFacts, *step.external_output, cls, sourceMap, loc);
            }
            if (!step.next) return std::nullopt;
            current = *step.next;
        }

        return std::nullopt;
    }

    // The clock source of external child output `ext`: an independent clock of
    // that instance, or, for an output the sidecar says carries one of the
    // external's input clocks (`outputed_at`), whatever the parent connects to
    // that input.
    HierSignalRef resolveExternalOutputSource(
            const Module& parent,
            const InstancePath& parentPath,
            const ModuleDomainFacts& parentFacts,
            const ExternalOutputRef& ext,
            LocalPortClass cls,
            const SourceMap& parentSourceMap,
            const std::optional<SourceLoc>& loc) const {
        InstancePath extPath = childPath(parentPath, ext.instance_name);
        if (cls != LocalPortClass::Clock) {
            throw CompilerError(std::format(
                "reset sourced from external module output '{}.{}' is not supported",
                pathString(extPath), ext.port_name), loc);
        }
        const auto& extFacts = requireFacts(
            *findChild(parent, ext.instance_name, loc), extPath);
        if (extFacts.independent_output_clocks.contains(ext.port_name)) {
            return HierSignalRef{
                .instance_path = extPath,
                .ns = SignalNamespace::Output,
                .name = ext.port_name,
            };
        }
        for (const auto& [domainName, clock] : extFacts.yaml_clocks) {
            if (clock.source_kind != YamlClockSourceKind::Input) continue;
            if (std::ranges::find(clock.outputed_at, ext.port_name) == clock.outputed_at.end())
                continue;
            return resolveChildInputSource(
                parent, parentPath, parentFacts, *findChild(parent, ext.instance_name, loc),
                extPath, clock.input_port, LocalPortClass::Clock, parentSourceMap);
        }
        throw CompilerError(std::format(
            "global_domain_resolve: external module output '{}.{}' is used as a clock, but the "
            "'{}' domains sidecar declares no clock domain that makes it a clock",
            pathString(extPath), ext.port_name, ext.module_name), loc);
    }

    static const Module* findChild(const Module& parent, const std::string& instanceName,
                                   const std::optional<SourceLoc>& loc) {
        for (const auto& child : parent.hierarchyInstantiation) {
            if (child.instance_name == instanceName) return &child;
        }
        throw CompilerError(std::format(
            "global_domain_resolve: module '{}' has no instance '{}'", parent.name, instanceName),
            loc);
    }

    // An external module's output clocks, once its input clocks are resolved:
    // an independent output is its own source per instance; an `outputed_at`
    // output is the same clock as the input it carries.
    void resolveExternalOutputClocks(const Module& module,
                                     const InstancePath& path,
                                     ModuleDomainFacts& moduleFacts) {
        for (const auto& [portName, declaredEdges] : moduleFacts.independent_output_clocks) {
            (void)declaredEdges;
            if (!findOutputNode(module, portName)) {
                throw CompilerError(std::format(
                    "global_domain_resolve: external module '{}' at {} declares output clock "
                    "'{}' which is not an output port",
                    module.name, pathString(path), portName));
            }
            HierSignalRef source{
                .instance_path = path,
                .ns = SignalNamespace::Output,
                .name = portName,
            };
            // Only the edges something uses become registry clocks, so a sidecar
            // declaring both edges does not add unused domains.
            // (An output declared a clock that nothing uses at all is interned at
            // the end of the run, since its port and the data ports synchronous to
            // it still need a domain.)
            auto usedIt = moduleFacts.used_output_clock_edges.find(portName);
            if (usedIt == moduleFacts.used_output_clock_edges.end()) continue;
            bool first = true;
            for (edge_t edge : usedIt->second) {
                ClockId id = internClock(source, edge);
                // The port's ClockSignal names one domain; with both edges in
                // use that is the first (posedge).
                if (first) {
                    moduleFacts.resolved_input_domains[portName] = ResolvedInputDomainFact{
                        .port_name = portName,
                        .cls = LocalPortClass::Clock,
                        .source = source,
                        .edge = edge,
                        .clock_domain = id,
                        .reset_domain = std::nullopt,
                    };
                    first = false;
                }
            }
        }
        for (const auto& [domainName, clock] : moduleFacts.yaml_clocks) {
            if (clock.source_kind != YamlClockSourceKind::Input) continue;
            for (const auto& outName : clock.outputed_at) {
                auto inIt = moduleFacts.resolved_input_domains.find(clock.input_port);
                if (inIt == moduleFacts.resolved_input_domains.end()) {
                    throw CompilerError(std::format(
                        "global_domain_resolve: external module '{}' at {}: clock input '{}' "
                        "carried out on '{}' is not resolved",
                        module.name, pathString(path), clock.input_port, outName));
                }
                ResolvedInputDomainFact carried = inIt->second;
                carried.port_name = outName;
                moduleFacts.resolved_input_domains[outName] = std::move(carried);
            }
        }
    }

    void resolveFlopDomains(Module& module,
                            const InstancePath& path,
                            ModuleDomainFacts& moduleFacts,
                            const ClockIdMap& localClockIds,
                            const ResetIdMap& localResetIds,
                            const SourceMap& localClockSources) {
        for (const auto& [flopName, flopFact] : moduleFacts.flop_domains) {
            LocalPortDemandKey clockKey{
                .signal_name = flopFact.clock.local_signal_name,
                .cls = LocalPortClass::Clock,
                .edge = flopFact.clock.edge,
            };
            std::optional<ClockId> externalClock;
            if (flopFact.clock.external_output) {
                // Clocked by an external child's output: the same source a child
                // port wired to that output would get.
                auto source = resolveExternalOutputSource(
                    module, path, moduleFacts, *flopFact.clock.external_output,
                    LocalPortClass::Clock, localClockSources, flopFact.clock.loc);
                externalClock = internClock(source, flopFact.clock.edge);
            }
            auto clockIt = localClockIds.find(clockKey);
            if (!externalClock && clockIt == localClockIds.end()) {
                throw CompilerError(std::format(
                    "global_domain_resolve: flop '{}' in module '{}' at {} "
                    "uses clock '{}' which is not a resolved clock input",
                    flopName, module.name, pathString(path),
                    flopFact.clock.local_signal_name),
                    flopFact.clock.loc);
            }

            ResetDomains resetDomains;
            if (flopFact.reset) {
                LocalPortDemandKey resetKey{
                    .signal_name = flopFact.reset->local_signal_name,
                    .cls = LocalPortClass::Reset,
                    .edge = flopFact.reset->edge,
                };
                auto resetIt = localResetIds.find(resetKey);
                if (resetIt == localResetIds.end()) {
                    throw CompilerError(std::format(
                        "global_domain_resolve: flop '{}' in module '{}' at {} "
                        "uses reset '{}' which is not a resolved reset input",
                        flopName, module.name, pathString(path),
                        flopFact.reset->local_signal_name),
                        flopFact.reset->loc);
                }
                resetDomains.insert(resetIt->second);
            }

            ResolvedFlopDomainFact resolved{
                .flop_name = flopName,
                .clock_domain = externalClock ? *externalClock : clockIt->second,
                .reset_domains = std::move(resetDomains),
            };
            moduleFacts.resolved_flop_domains[flopName] = resolved;

            auto flopIt = std::ranges::find_if(module.flops, [&](const FlopInfo& flop) {
                return flop.name == flopName;
            });
            if (flopIt == module.flops.end()) {
                throw CompilerError(std::format(
                    "global_domain_resolve: resolved flop '{}' missing public FlopInfo "
                    "in module '{}' at {}",
                    flopName, module.name, pathString(path)));
            }
            flopIt->clock_domain = resolved.clock_domain;
            flopIt->reset_domains = std::move(resolved.reset_domains);
        }
    }

    void validateRegistries() const {
        for (const auto& clock : ir_.clocks) {
            if (clock.id.value >= ir_.clocks.size() ||
                    ir_.clocks[clock.id.value].id != clock.id) {
                throw CompilerError(std::format(
                    "global_domain_resolve: invalid ClockId {}", clock.id.value));
            }
            if (clock.derived_from) {
                if (clock.derived_from->value >= ir_.clocks.size()) {
                    throw CompilerError(std::format(
                        "global_domain_resolve: clock {} has invalid derived_from {}",
                        clock.id.value, clock.derived_from->value));
                }
                (void)rootClock(ir_.clocks, clock.id);  // throws on a cycle
            }
        }
        for (const auto& reset : ir_.resets) {
            if (reset.id.value >= ir_.resets.size() ||
                    ir_.resets[reset.id.value].id != reset.id) {
                throw CompilerError(std::format(
                    "global_domain_resolve: invalid ResetId {}", reset.id.value));
            }
        }
        for (const auto& [key, moduleFacts] : facts_.modules) {
            for (const auto& [portName, inputFact] : moduleFacts.resolved_input_domains) {
                if (inputFact.clock_domain) {
                    ClockId id = *inputFact.clock_domain;
                    if (id.value >= ir_.clocks.size() || ir_.clocks[id.value].id != id) {
                        throw CompilerError(std::format(
                            "global_domain_resolve: invalid ClockId {} for port '{}' "
                            "in module '{}' at {}",
                            id.value, portName, key.module_name,
                            pathString(key.instance_path)));
                    }
                }
                if (inputFact.reset_domain) {
                    ResetId id = *inputFact.reset_domain;
                    if (id.value >= ir_.resets.size() || ir_.resets[id.value].id != id) {
                        throw CompilerError(std::format(
                            "global_domain_resolve: invalid ResetId {} for port '{}' "
                            "in module '{}' at {}",
                            id.value, portName, key.module_name,
                            pathString(key.instance_path)));
                    }
                }
            }
            for (const auto& [flopName, flopFact] : moduleFacts.resolved_flop_domains) {
                ClockId clockId = flopFact.clock_domain;
                if (clockId.value >= ir_.clocks.size() ||
                        ir_.clocks[clockId.value].id != clockId) {
                    throw CompilerError(std::format(
                        "global_domain_resolve: invalid ClockId {} for flop '{}' "
                        "in module '{}' at {}",
                        clockId.value, flopName, key.module_name,
                        pathString(key.instance_path)));
                }
                for (ResetId resetId : flopFact.reset_domains.ids) {
                    if (resetId.value >= ir_.resets.size() ||
                            ir_.resets[resetId.value].id != resetId) {
                        throw CompilerError(std::format(
                            "global_domain_resolve: invalid ResetId {} for flop '{}' "
                            "in module '{}' at {}",
                            resetId.value, flopName, key.module_name,
                            pathString(key.instance_path)));
                    }
                }
            }
        }
    }

    MateIR& ir_;
    FrontendDomainFacts& facts_;
    std::map<ClockKey, ClockId> clock_ids_;
    std::map<ResetKey, ResetId> reset_ids_;
};

} // namespace

void scanClockResetUses(MateIR& ir, FrontendDomainFacts& domainFacts) {
    inferClockResetPortFacts(ir.top, {}, domainFacts);
}

void resolveGlobalDomains(MateIR& ir, FrontendDomainFacts& domainFacts) {
    GlobalDomainResolver resolver(ir, domainFacts);
    resolver.run();
}

} // namespace mate
