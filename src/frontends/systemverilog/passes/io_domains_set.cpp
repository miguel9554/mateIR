#include "frontends/systemverilog/passes/io_domains_set.h"

#include <format>
#include <map>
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
        std::string input_port; // actual clock input port name
        std::string polarity;   // "posedge" or "negedge"
        std::vector<std::string> matched_ports;
        std::vector<std::string> outputed_at;  // output ports carrying this clock
    };
    std::map<std::string, ClockDomainInfo> clockDomains;

    if (clockDomainsNode && clockDomainsNode.IsMap()) {
        for (auto it = clockDomainsNode.begin(); it != clockDomainsNode.end(); ++it) {
            std::string domainName = it->first.as<std::string>();
            auto domainNode = it->second;

            ClockDomainInfo info;
            info.input_port = domainNode["input_name"]
                ? domainNode["input_name"].as<std::string>()
                : domainName;
            info.polarity = domainNode["polarity"].as<std::string>();
            edge_t clockEdge = (info.polarity == "posedge") ? POSEDGE : NEGEDGE;

            // Classify the clock input itself
            if (auto existing = portClassMap.find(info.input_port);
                    existing != portClassMap.end() && existing->second.cls != PortClass::Clock) {
                throw CompilerError(std::format(
                    "io_domains_set: module '{}': port '{}' classified in multiple domains",
                    module.name, info.input_port));
            }
            portClassMap[info.input_port] = {PortClass::Clock, domainName};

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

            clockDomains[domainName] = std::move(info);
            const auto& stored = clockDomains.at(domainName);
            privateFacts.yaml_clocks[domainName] = YamlClockDomainFact{
                .domain_name = domainName,
                .input_port = stored.input_port,
                .edge = clockEdge,
                .matched_ports = stored.matched_ports,
            };
            if (topInputs) topInputs->clocks[domainName] = TopClockInputFact{
                .domain_name = domainName,
                .input_port = stored.input_port,
                .edge = clockEdge,
                .outputed_at = stored.outputed_at,
            };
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

    // Clock input ports must be inputs
    for (const auto& [domainName, info] : clockDomains) {
        if (!findInputNode(module, info.input_port)) {
            throw CompilerError(std::format(
                "io_domains_set: module '{}': clock '{}' (port '{}') is not a module input",
                module.name, domainName, info.input_port));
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
                ? std::optional<std::string>(cls.clock_name)
                : std::nullopt,
            .edge = std::nullopt,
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
