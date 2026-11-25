#include "frontends/systemverilog/passes/clock_reset_demands.h"

#include <format>
#include <set>

namespace mate {

namespace {

std::string dfgInstancePath(const InstancePath& path) {
    std::string out;
    for (const auto& elem : path.elems) {
        if (!out.empty()) out += ".";
        out += elem;
    }
    return out;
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

} // namespace

std::string domainFactsPathString(const InstancePath& path) {
    std::string out;
    for (const auto& elem : path.elems) {
        if (!out.empty()) out += ".";
        out += elem;
    }
    return out.empty() ? "<top>" : out;
}

InstancePath appendChildPath(InstancePath path, const std::string& instanceName) {
    path.elems.push_back(instanceName);
    return path;
}

void addClockResetDemand(std::map<LocalPortDemandKey, LocalPortDemand>& demands,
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
                signalName, module.name, domainFactsPathString(path)));
        }
        if (cls == LocalPortClass::Reset && demand.edge != edge) {
            throw CompilerError(std::format(
                "global_domain_resolve: conflicting inferred reset polarity for "
                "signal '{}' in module '{}' at {}",
                signalName, module.name, domainFactsPathString(path)));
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

std::vector<LocalPortDemandKey> sortedDemandKeys(
        const std::map<LocalPortDemandKey, LocalPortDemand>& demands) {
    std::vector<LocalPortDemandKey> keys;
    for (const auto& [key, demand] : demands)
        keys.push_back(key);
    return keys;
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
                domainFactsPathString(childInstancePath), childPort));
        }
        found = &conn;
    }
    return found;
}

std::map<LocalPortDemandKey, LocalPortDemand> collectLocalClockResetDemands(
        const Module& module,
        const InstancePath& path,
        const ModuleDomainFacts& moduleFacts) {
    std::map<LocalPortDemandKey, LocalPortDemand> demands;
    for (const auto& [flopName, flopFact] : moduleFacts.flop_domains) {
        (void)flopName;
        // A clock that ends at an external child's output is not a demand on any
        // of this module's ports: the output is a clock source itself.
        if (!flopFact.clock.external_output) {
            addClockResetDemand(demands, flopFact.clock.local_signal_name,
                                LocalPortClass::Clock, flopFact.clock.edge, module, path);
        }
        if (flopFact.reset) {
            addClockResetDemand(demands, flopFact.reset->local_signal_name,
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
        addClockResetDemand(demands, portName, portFact.cls, *portFact.edge, module, path);
    }
    return demands;
}

// The output port `ext` of an external child of the module at `path` is used as
// a clock or reset (by a flop or a child's port). A clock makes the output an
// independent clock source of that instance, not tied to any of the external's
// input clocks (that is the designer's call, in yaml mode); a reset is not
// supported.
static void recordInferredExternalOutputClock(FrontendDomainFacts& facts,
                                       const Module& module,
                                       const InstancePath& path,
                                       const ExternalOutputRef& ext,
                                       const LocalPortDemand& demand,
                                       const std::optional<SourceLoc>& loc) {
    InstancePath extPath = appendChildPath(path, ext.instance_name);
    auto& extFacts = facts.getOrCreate({extPath, ext.module_name});
    if (demand.cls != LocalPortClass::Clock) {
        if (extFacts.independent_output_clocks.contains(ext.port_name)) {
            throw CompilerError(std::format(
                "infer_top_clock_reset_domains: conflicting inferred clock/reset role for "
                "external module output '{}.{}' in module '{}' at {}",
                domainFactsPathString(extPath), ext.port_name, module.name,
                domainFactsPathString(path)),
                loc);
        }
        throw CompilerError(std::format(
            "reset sourced from external module output '{}.{}' is not supported",
            domainFactsPathString(extPath), ext.port_name),
            loc);
    }
    extFacts.independent_output_clocks[ext.port_name].insert(demand.edge);
    if (!extFacts.ports.contains(ext.port_name)) {
        extFacts.ports[ext.port_name] = LocalPortDomainFact{
            .port_name = ext.port_name,
            .cls = LocalPortClass::Clock,
            .local_domain_name = std::nullopt,
            .edge = demand.edge,
        };
    }
}

std::map<LocalPortDemandKey, LocalPortDemand> collectInferredClockResetDemands(
        Module& module,
        const InstancePath& path,
        FrontendDomainFacts& facts) {
    ModuleDomainFacts& moduleFacts = facts.getOrCreate({path, module.name});
    auto demands = collectLocalClockResetDemands(module, path, moduleFacts);
    for (const auto& [flopName, flopFact] : moduleFacts.flop_domains) {
        (void)flopName;
        if (flopFact.clock.external_output) {
            recordInferredExternalOutputClock(
                facts, module, path, *flopFact.clock.external_output,
                LocalPortDemand{.cls = LocalPortClass::Clock, .edge = flopFact.clock.edge},
                flopFact.clock.loc);
        }
    }

    for (auto& child : module.hierarchyInstantiation) {
        InstancePath childInstancePath = appendChildPath(path, child.instance_name);
        auto childDemands = collectInferredClockResetDemands(child, childInstancePath, facts);
        for (const auto& childDemandKey : sortedDemandKeys(childDemands)) {
            const auto& demand = childDemands.at(childDemandKey);
            const auto* conn = findChildInputConnection(
                moduleFacts, childInstancePath, child, childDemandKey.signal_name);
            if (!conn) {
                throw CompilerError(std::format(
                    "global_domain_resolve: missing connection fact for inferred "
                    "{} port '{}.{}'",
                    demand.cls == LocalPortClass::Clock ? "clock" : "reset",
                    domainFactsPathString(childInstancePath), childDemandKey.signal_name));
            }
            if (conn->expr_kind != ConnectionExprKind::SimpleIdentifier ||
                    !conn->parent_signal_name) {
                throw CompilerError(std::format(
                    "global_domain_resolve: unsupported clock/reset connection "
                    "expression for {}.{} in parent module '{}' at {}: {}",
                    domainFactsPathString(childInstancePath), childDemandKey.signal_name, module.name,
                    domainFactsPathString(path), conn->diagnostic_expr_kind),
                    conn->loc);
            }
            const bool isClock = demand.cls == LocalPortClass::Clock;
            auto end = resolveAliasEnd(module, path, *conn->parent_signal_name);
            if (end.local_input) {
                addClockResetDemand(demands, *end.local_input, demand.cls,
                                    demand.edge, module, path);
            } else if (end.external_output) {
                recordInferredExternalOutputClock(facts, module, path, *end.external_output,
                                                  demand, conn->loc);
            } else {
                throw CompilerError(std::format(
                    "infer_top_clock_reset_domains: unsupported {} connection for {}.{} in "
                    "parent module '{}' at {}: parent signal '{}' is not a resolved "
                    "{} input alias",
                    isClock ? "clock" : "reset",
                    domainFactsPathString(childInstancePath), childDemandKey.signal_name,
                    module.name, domainFactsPathString(path), *conn->parent_signal_name,
                    isClock ? "clock" : "reset"),
                    conn->loc);
            }
        }
    }

    return demands;
}

} // namespace mate
