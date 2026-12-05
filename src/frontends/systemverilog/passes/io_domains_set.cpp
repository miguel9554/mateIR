#include "frontends/systemverilog/passes/io_domains_set.h"

#include <format>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "yaml-cpp/yaml.h"

namespace mate {

namespace {

// Classification of a port in the YAML
enum class PortClass { Clock, Reset, Sync, Async };

struct PortClassification {
    PortClass cls;
    std::string clock_name;        // only for Sync
};

std::string parseSignalRef(const YAML::Node& entry) {
    if (entry.IsScalar()) {
        return entry.as<std::string>();
    }
    if (entry.IsMap()) {
        throw CompilerError(
            "io_domains_set: synchronized_into is no longer supported in domains YAML; "
            "use <module_name>.cdc.yaml synchronizer_flops instead");
    }
    throw CompilerError("io_domains_set: invalid signal entry format (expected string)");
}

// Expand a wildcard pattern (e.g. "s_axis_*") against a set of port names.
// Returns matched names. Pattern without '*' is an exact match.
std::vector<std::string> expandPattern(
        const std::string& pattern,
        const std::set<std::string>& portNames) {
    std::vector<std::string> matches;
    if (pattern.back() == '*') {
        std::string prefix = pattern.substr(0, pattern.size() - 1);
        for (const auto& name : portNames) {
            if (name.starts_with(prefix)) {
                matches.push_back(name);
            }
        }
    } else {
        if (portNames.contains(pattern)) {
            matches.push_back(pattern);
        }
    }
    return matches;
}

// The external instance output a top module's `source: <inst path>.<port>` names,
// as the registry clock's source ref. The instance path is the one the registry
// displays (the instance names joined with '.', which may themselves contain
// dots for generate scopes), so the port is what follows the last '.'.
HierSignalRef resolveExternalOutputSource(const Module& top,
                                          const std::string& moduleName,
                                          const std::string& domainName,
                                          const std::string& yamlPath,
                                          const std::string& source) {
    auto fail = [&](const std::string& why) {
        return CompilerError(std::format(
            "io_domains_set: module '{}': clock domain '{}' in '{}': source '{}' {}",
            moduleName, domainName, yamlPath, source, why));
    };
    const auto dot = source.rfind('.');
    if (dot == std::string::npos || dot == 0 || dot + 1 == source.size()) {
        throw fail("is neither an input port of the top module nor an external instance "
                   "output written '<instance path>.<port>'");
    }
    const std::string instDisplay = source.substr(0, dot);
    const std::string portName = source.substr(dot + 1);

    struct Found { InstancePath path; const Module* module; };
    std::optional<Found> found;
    auto walk = [&](auto&& self, const Module& module, const InstancePath& path) -> void {
        for (const auto& child : module.hierarchyInstantiation) {
            InstancePath childPath = path;
            childPath.elems.push_back(child.instance_name);
            std::string display;
            for (const auto& elem : childPath.elems) {
                if (!display.empty()) display += ".";
                display += elem;
            }
            if (display == instDisplay) found = Found{childPath, &child};
            self(self, child, childPath);
        }
    };
    walk(walk, top, {});
    if (!found) {
        throw fail(std::format("names instance '{}', which does not exist in module '{}'",
                               instDisplay, top.name));
    }
    if (!found->module->external) {
        throw fail(std::format(
            "names instance '{}' (module '{}'), which is not an external module instance; "
            "only an external instance's output can be a clock source",
            instDisplay, found->module->name));
    }
    if (!findOutputNode(*found->module, portName)) {
        throw fail(std::format(
            "names port '{}', which is not an output port of external module '{}'",
            portName, found->module->name));
    }
    return HierSignalRef{
        .instance_path = found->path,
        .ns = SignalNamespace::Output,
        .name = portName,
    };
}

} // anonymous namespace

// Shared loader for both callers below. `topInputs` is null when the module is
// not the top: an external module's ports are internal nets of its parent, so
// they are classified into the module's own facts but are not top-level IO.
static void loadModuleIODomains(Module& module,
                                const std::string& yamlPath,
                                const InstancePath& path,
                                FrontendDomainFacts& domainFacts,
                                TopInputDomainFacts* topInputs) {
    ModuleDomainFacts& privateFacts = domainFacts.getOrCreate({path, module.name});
    privateFacts.ports.clear();
    privateFacts.yaml_clocks.clear();
    privateFacts.yaml_resets.clear();
    privateFacts.independent_output_clocks.clear();
    privateFacts.resolved_input_domains.clear();

    // 3a. Load & parse YAML
    YAML::Node config = YAML::LoadFile(yamlPath);

    std::string yamlModuleName = config["module_name"].as<std::string>();
    auto clockDomainsNode = config["clock_domains"];
    auto resetsNode = config["resets"];
    auto asyncNode = config["async_domain"];

    // 3b. Validate module_name
    if (yamlModuleName != module.name) {
        throw CompilerError(std::format(
            "io_domains_set: YAML module_name '{}' does not match module '{}'",
            yamlModuleName, module.name));
    }

    // The domains YAML is the timing half of the module's interface spec, so it
    // classifies every port -- inputs and outputs alike.
    std::set<std::string> inputPortNames;
    std::set<std::string> outputPortNames;
    std::set<std::string> allPortNames;
    forEachInputNode(module, [&](const ModuleNode& sig) { inputPortNames.insert(sig.name); });
    forEachOutputNode(module, [&](const ModuleNode& sig) { outputPortNames.insert(sig.name); });
    allPortNames.insert(inputPortNames.begin(), inputPortNames.end());
    allPortNames.insert(outputPortNames.begin(), outputPortNames.end());

    // 3c. Build port classification
    std::map<std::string, PortClassification> portClassMap;

    // Process clock domains
    struct ClockDomainInfo {
        std::string input_port; // clock input port name; empty unless source is an input
        std::string source;     // YAML `source`, empty when absent
        YamlClockSourceKind source_kind = YamlClockSourceKind::None;
        std::optional<HierSignalRef> external_source;  // set for ExternalOutput
        std::string polarity;   // "posedge" or "negedge"
        std::vector<std::string> matched_ports;
        std::vector<std::string> outputed_at;  // output ports carrying this clock
        std::string derived_from;  // clock domain this one is derived from (external only)
    };
    std::map<std::string, ClockDomainInfo> clockDomains;

    if (clockDomainsNode && clockDomainsNode.IsMap()) {
        for (auto it = clockDomainsNode.begin(); it != clockDomainsNode.end(); ++it) {
            std::string domainName = it->first.as<std::string>();
            auto domainNode = it->second;

            ClockDomainInfo info;
            if (domainNode["input_name"]) {
                throw CompilerError(std::format(
                    "io_domains_set: module '{}': clock domain '{}' in '{}' uses 'input_name', "
                    "which was replaced by 'source'",
                    module.name, domainName, yamlPath));
            }
            info.polarity = domainNode["polarity"].as<std::string>();
            edge_t clockEdge = (info.polarity == "posedge") ? POSEDGE : NEGEDGE;

            if (domainNode["derived_from"]) {
                if (topInputs) {
                    throw CompilerError(std::format(
                        "io_domains_set: module '{}': clock domain '{}' in '{}' has key "
                        "'derived_from': derived_from is only supported in external module sidecars",
                        module.name, domainName, yamlPath));
                }
                info.derived_from = domainNode["derived_from"].as<std::string>();
            }

            // The domain name is only a name. `source` says where the clock
            // comes from: an input, an output, or an internal signal.
            if (domainNode["source"]) {
                info.source = domainNode["source"].as<std::string>();
                if (inputPortNames.contains(info.source)) {
                    info.source_kind = YamlClockSourceKind::Input;
                    info.input_port = info.source;
                } else if (outputPortNames.contains(info.source)) {
                    info.source_kind = YamlClockSourceKind::Output;
                } else if (topInputs && info.source.find('.') != std::string::npos) {
                    // A top domain may be clocked by an external instance's output.
                    info.source_kind = YamlClockSourceKind::ExternalOutput;
                    info.external_source = resolveExternalOutputSource(
                        module, module.name, domainName, yamlPath, info.source);
                } else {
                    // Generated clocks are not supported, so an internal signal
                    // is never resolved: the name is informational only.
                    info.source_kind = YamlClockSourceKind::Internal;
                }
            } else if (topInputs) {
                throw CompilerError(std::format(
                    "io_domains_set: module '{}': clock domain '{}' in '{}' has no 'source'; "
                    "a top module's clock domain must name its clock input with 'source'",
                    module.name, domainName, yamlPath));
            }
            // (A missing source is valid only for an external module's sidecar.)
            if (!info.derived_from.empty() && info.source_kind != YamlClockSourceKind::Output) {
                throw CompilerError(std::format(
                    "io_domains_set: module '{}': clock domain '{}' in '{}' has key 'derived_from', "
                    "so its 'source' must be an output port of the module ({})",
                    module.name, domainName, yamlPath,
                    info.source.empty() ? std::string("'source' is missing")
                                        : std::format("'source: {}' is not an output port",
                                                      info.source)));
            }
            // Classify the clock source port itself
            if (info.source_kind == YamlClockSourceKind::Input ||
                    info.source_kind == YamlClockSourceKind::Output) {
                if (auto existing = portClassMap.find(info.source);
                        existing != portClassMap.end() && existing->second.cls != PortClass::Clock) {
                    throw CompilerError(std::format(
                        "io_domains_set: module '{}': port '{}' classified in multiple domains",
                        module.name, info.source));
                }
                portClassMap[info.source] = {PortClass::Clock, domainName};
            }

            // Ports on which this clock leaves the module. These ARE the clock,
            // not data synchronous to it, so they are classified Clock.
            auto outputedAt = domainNode["outputed_at"];
            if (outputedAt && outputedAt.IsSequence()) {
                for (const auto& entry : outputedAt) {
                    auto ref = parseSignalRef(entry);
                    auto matches = expandPattern(ref, outputPortNames);
                    if (matches.empty()) {
                        throw CompilerError(std::format(
                            "io_domains_set: '{}' in outputed_at of clock domain '{}' matches no "
                            "output port in module '{}'",
                            ref, domainName, module.name));
                    }
                    for (const auto& name : matches) {
                        if (portClassMap.contains(name)) {
                            throw CompilerError(std::format(
                                "io_domains_set: module '{}': port '{}' classified in multiple domains",
                                module.name, name));
                        }
                        portClassMap[name] = {PortClass::Clock, domainName};
                        info.outputed_at.push_back(name);
                    }
                }
            }

            // An output-sourced clock is an independent clock: the sidecar does
            // not say how it relates to any input, so no other output can be
            // declared to carry "the same" clock.
            if (info.source_kind == YamlClockSourceKind::Output && !info.outputed_at.empty()) {
                throw CompilerError(std::format(
                    "io_domains_set: module '{}': clock domain '{}' in '{}' has output-sourced "
                    "'source: {}' and 'outputed_at'; outputed_at is only supported on a domain "
                    "whose source is an input port",
                    module.name, domainName, yamlPath, info.source));
            }

            // Expand inputs_outputs entries
            auto ioList = domainNode["inputs_outputs"];
            if (ioList && ioList.IsSequence()) {
                for (const auto& entry : ioList) {
                    auto ref = parseSignalRef(entry);
                    auto matches = expandPattern(ref, allPortNames);
                    if (matches.empty()) {
                        throw CompilerError(std::format(
                            "io_domains_set: '{}' in clock domain '{}' "
                            "matches no port in module '{}'",
                            ref, domainName, module.name));
                    }
                    for (const auto& name : matches) {
                        if (portClassMap.contains(name)) {
                            throw CompilerError(std::format(
                                "io_domains_set: module '{}': port '{}' classified in multiple domains",
                                module.name, name));
                        }
                        portClassMap[name] = {PortClass::Sync, domainName};
                        info.matched_ports.push_back(name);
                    }
                }
            }

            // Any input port in this domain's data ports means the domain has an
            // input clock: it must say which one.
            for (const auto& name : info.matched_ports) {
                if (!inputPortNames.contains(name)) continue;
                if (info.source_kind != YamlClockSourceKind::Input &&
                        info.source_kind != YamlClockSourceKind::ExternalOutput) {
                    throw CompilerError(std::format(
                        "io_domains_set: module '{}': clock domain '{}' in '{}' lists input port "
                        "'{}' in inputs_outputs, so its 'source' must be an input port of the "
                        "module{} ({})",
                        module.name, domainName, yamlPath, name,
                        topInputs ? " or an external instance output '<instance path>.<port>'"
                                  : "",
                        info.source.empty() ? std::string("'source' is missing")
                                            : std::format("'source: {}' is not an input port",
                                                          info.source)));
                }
            }

            if (topInputs && info.source_kind != YamlClockSourceKind::Input &&
                    info.source_kind != YamlClockSourceKind::ExternalOutput) {
                throw CompilerError(std::format(
                    "io_domains_set: module '{}': clock domain '{}' in '{}': source '{}' is not "
                    "an input port of the top module; non-input clock sources are not yet "
                    "supported on the top module",
                    module.name, domainName, yamlPath, info.source));
            }

            clockDomains[domainName] = std::move(info);
            const auto& stored = clockDomains.at(domainName);
            privateFacts.yaml_clocks[domainName] = YamlClockDomainFact{
                .domain_name = domainName,
                .input_port = stored.input_port,
                .source_kind = stored.source_kind,
                .source = stored.source,
                .edge = clockEdge,
                .matched_ports = stored.matched_ports,
                .outputed_at = stored.outputed_at,
                .derived_from = stored.derived_from,
            };
            if (stored.source_kind == YamlClockSourceKind::Output)
                privateFacts.independent_output_clocks[stored.source].insert(clockEdge);
            if (topInputs) topInputs->clocks[domainName] = TopClockInputFact{
                .domain_name = domainName,
                .input_port = stored.input_port,
                .edge = clockEdge,
                .external_source = stored.external_source,
                .yaml_path = yamlPath,
                .outputed_at = stored.outputed_at,
            };
        }
    }

    // derived_from: the referenced domain must be another clock domain of this
    // sidecar with a usable (input or output) source, and the chain must end.
    for (const auto& [domainName, info] : clockDomains) {
        if (info.derived_from.empty()) continue;
        std::set<std::string> chain{domainName};
        std::string current = domainName;
        while (!clockDomains.at(current).derived_from.empty()) {
            const std::string& ref = clockDomains.at(current).derived_from;
            auto refIt = clockDomains.find(ref);
            if (refIt == clockDomains.end()) {
                throw CompilerError(std::format(
                    "io_domains_set: module '{}': clock domain '{}' in '{}': 'derived_from: {}' "
                    "names no clock domain of this sidecar",
                    module.name, current, yamlPath, ref));
            }
            if (refIt->second.polarity != clockDomains.at(current).polarity) {
                throw CompilerError(std::format(
                    "io_domains_set: module '{}': clock domain '{}' ({}) in '{}': 'derived_from: {}' "
                    "is a {} clock; a derived clock must have the same polarity as its root "
                    "(its edges must be a subset of the root's)",
                    module.name, current, clockDomains.at(current).polarity, yamlPath, ref,
                    refIt->second.polarity));
            }
            if (ref == current) {
                throw CompilerError(std::format(
                    "io_domains_set: module '{}': clock domain '{}' in '{}': 'derived_from' "
                    "names the domain itself",
                    module.name, current, yamlPath));
            }
            if (!chain.insert(ref).second) {
                throw CompilerError(std::format(
                    "io_domains_set: module '{}': clock domain '{}' in '{}': 'derived_from: {}' "
                    "forms a cycle",
                    module.name, current, yamlPath, ref));
            }
            const auto kind = refIt->second.source_kind;
            if (kind != YamlClockSourceKind::Input && kind != YamlClockSourceKind::Output) {
                throw CompilerError(std::format(
                    "io_domains_set: module '{}': clock domain '{}' in '{}': 'derived_from: {}' "
                    "names a domain whose 'source' is not an input or output port",
                    module.name, current, yamlPath, ref));
            }
            current = ref;
        }
    }

    // Process resets
    struct ResetInfo {
        std::string signal_name; // actual reset port name
        std::string polarity;    // "positive" or "negative"
    };
    std::map<std::string, ResetInfo> resets;

    if (resetsNode && resetsNode.IsMap()) {
        for (auto it = resetsNode.begin(); it != resetsNode.end(); ++it) {
            std::string resetName = it->first.as<std::string>();
            auto resetNode = it->second;

            ResetInfo info;
            info.signal_name = resetNode["signal_name"]
                ? resetNode["signal_name"].as<std::string>()
                : resetName;
            info.polarity = resetNode["polarity"].as<std::string>();
            edge_t resetEdge = (info.polarity == "positive") ? POSEDGE : NEGEDGE;

            if (portClassMap.contains(info.signal_name)) {
                throw CompilerError(std::format(
                    "io_domains_set: module '{}': port '{}' classified in multiple domains",
                    module.name, info.signal_name));
            }
            portClassMap[info.signal_name] = {PortClass::Reset, ""};

            resets[resetName] = std::move(info);
            const auto& stored = resets.at(resetName);
            privateFacts.yaml_resets[resetName] = YamlResetDomainFact{
                .reset_name = resetName,
                .signal_name = stored.signal_name,
                .active_edge = resetEdge,
            };
            if (topInputs) topInputs->resets[resetName] = TopResetInputFact{
                .reset_name = resetName,
                .signal_name = stored.signal_name,
                .active_edge = resetEdge,
            };
        }
    }

    // Process async_domain
    if (asyncNode && asyncNode.IsSequence()) {
        for (const auto& entry : asyncNode) {
            auto ref = parseSignalRef(entry);
            auto matches = expandPattern(ref, allPortNames);
            if (matches.empty()) {
                throw CompilerError(std::format(
                    "io_domains_set: '{}' in async_domain matches no port in module '{}'",
                    ref, module.name));
            }
            for (const auto& name : matches) {
                if (portClassMap.contains(name)) {
                    throw CompilerError(std::format(
                        "io_domains_set: module '{}': port '{}' classified in multiple domains",
                        module.name, name));
                }
                portClassMap[name] = {PortClass::Async, ""};
                if (topInputs) topInputs->async_inputs.insert(name);
            }
        }
    }

    // 3d. Structural validation

    // Every classified name must be an actual port of the module.
    for (const auto& [portName, cls] : portClassMap) {
        if (!allPortNames.contains(portName)) {
            throw CompilerError(std::format(
                "io_domains_set: classified port '{}' is not a port of module '{}'",
                portName, module.name));
        }
    }

    // Reset input ports must be inputs
    for (const auto& [resetName, info] : resets) {
        if (!findInputNode(module, info.signal_name)) {
            throw CompilerError(std::format(
                "io_domains_set: module '{}': reset '{}' (port '{}') is not a module input",
                module.name, resetName, info.signal_name));
        }
    }

    // Every port must be classified: the file specifies the whole interface.
    for (const auto& portName : allPortNames) {
        if (!portClassMap.contains(portName)) {
            throw CompilerError(std::format(
                "io_domains_set: port '{}' in module '{}' is not classified in any clock "
                "domain, reset, async_domain, or outputed_at",
                portName, module.name));
        }
    }

    // Store frontend-private local classification facts. Final public IR sync state
    // is assigned later by domains_propagate_and_check after global domains resolve.
    // Domains whose clock is neither an input port nor (on an external module)
    // an output port cannot be used yet.
    std::map<std::string, std::string> unsupportedByDomain;
    // Non-top modules look their clock up by its source port, not the domain name.
    std::map<std::string, std::string> localNameByDomain;
    for (const auto& [domainName, info] : clockDomains) {
        if (info.source_kind == YamlClockSourceKind::Input) {
            localNameByDomain[domainName] = info.input_port;
            continue;
        }
        if (info.source_kind == YamlClockSourceKind::Output) {
            // Only reachable for an external module (the top throws at load).
            localNameByDomain[domainName] = info.source;
            continue;
        }
        // A top domain clocked by an external output: supported, and the domain
        // name is kept as the ports' local domain name.
        if (info.source_kind == YamlClockSourceKind::ExternalOutput) continue;
        unsupportedByDomain[domainName] = std::format(
            "clock domain '{}' has {}", domainName,
            info.source.empty() ? std::string("no 'source'")
                                : std::format("non-input source '{}'", info.source));
    }
    for (const auto& [portName, cls] : portClassMap) {
        LocalPortClass factClass = LocalPortClass::Sync;
        switch (cls.cls) {
            case PortClass::Clock: factClass = LocalPortClass::Clock; break;
            case PortClass::Reset: factClass = LocalPortClass::Reset; break;
            case PortClass::Async: factClass = LocalPortClass::Async; break;
            case PortClass::Sync: factClass = LocalPortClass::Sync; break;
        }
        privateFacts.ports[portName] = LocalPortDomainFact{
            .port_name = portName,
            .cls = factClass,
            .local_domain_name = cls.cls == PortClass::Sync
                ? std::optional<std::string>(
                      (!topInputs && localNameByDomain.contains(cls.clock_name))
                          ? localNameByDomain.at(cls.clock_name)
                          : cls.clock_name)
                : std::nullopt,
            .edge = std::nullopt,
            .unsupported_clock_source =
                (cls.cls == PortClass::Sync || cls.cls == PortClass::Clock) &&
                        unsupportedByDomain.contains(cls.clock_name)
                    ? std::optional<std::string>(unsupportedByDomain.at(cls.clock_name))
                    : std::nullopt,
        };
        if (cls.cls == PortClass::Sync) {
            if (topInputs) topInputs->sync_inputs[portName] = TopSyncInputFact{
                .port_name = portName,
                .clock_domain_name = cls.clock_name,
                .synced_into_domain_synchronizer_flops = {},
            };
        }
    }

    // Store each clock's expected edge in frontend-private facts so later passes can
    // validate polarity without re-parsing YAML.
    for (const auto& [domainName, info] : clockDomains) {
        edge_t edge = (info.polarity == "posedge") ? POSEDGE : NEGEDGE;

        for (const auto& portName : info.matched_ports) {
            auto portIt = privateFacts.ports.find(portName);
            if (portIt != privateFacts.ports.end()) portIt->second.edge = edge;
        }
        // An output-sourced clock is demanded by whatever the parent clocks with
        // it, not by the module's own ports, so only its edge is recorded here.
        if (info.source_kind == YamlClockSourceKind::Output) {
            auto outIt = privateFacts.ports.find(info.source);
            if (outIt != privateFacts.ports.end()) outIt->second.edge = edge;
            continue;
        }
        // Clock-class ports of an unsupported domain get no edge, so they raise
        // no clock demand; using them throws in domains_propagate_and_check.
        if (info.source_kind == YamlClockSourceKind::ExternalOutput) {
            for (const auto& portName : info.outputed_at) {
                auto outIt = privateFacts.ports.find(portName);
                if (outIt != privateFacts.ports.end()) outIt->second.edge = edge;
            }
            continue;
        }
        if (info.source_kind != YamlClockSourceKind::Input) continue;
        for (const auto& portName : info.outputed_at) {
            auto outIt = privateFacts.ports.find(portName);
            if (outIt != privateFacts.ports.end()) outIt->second.edge = edge;
        }
        auto portIt = privateFacts.ports.find(info.input_port);
        if (portIt != privateFacts.ports.end()) portIt->second.edge = edge;
    }

    // Store each reset's expected polarity in frontend-private facts.
    for (const auto& [resetName, info] : resets) {
        edge_t edge = (info.polarity == "positive") ? POSEDGE : NEGEDGE;
        auto portIt = privateFacts.ports.find(info.signal_name);
        if (portIt != privateFacts.ports.end()) portIt->second.edge = edge;
    }
}

void loadTopIODomains(Module& module,
                      const std::string& yamlPath,
                      FrontendDomainFacts& domainFacts) {
    domainFacts.top_inputs = TopInputDomainFacts{};
    loadModuleIODomains(module, yamlPath, {}, domainFacts, &*domainFacts.top_inputs);
}

void loadExternalIODomains(Module& module,
                           const InstancePath& path,
                           const std::string& yamlPath,
                           FrontendDomainFacts& domainFacts) {
    loadModuleIODomains(module, yamlPath, path, domainFacts, nullptr);
}

} // namespace mate
