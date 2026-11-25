#pragma once

#include "mateir/domains.h"
#include "mateir/module.h"
#include "util/source_loc.h"

#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace mate {

struct ModuleOccurrenceKey {
    InstancePath instance_path;
    std::string module_name;
    auto operator<=>(const ModuleOccurrenceKey&) const = default;
};

enum class LocalPortClass { Clock, Reset, Sync, Async };

// What a clock domain's `source` names in the domains YAML. Only Input is a
// usable clock source today; the others are parsed and stored so a later step
// can wire them up, and anything that would USE them throws.
enum class YamlClockSourceKind { None, Input, Output, Internal };

struct YamlClockDomainFact {
    std::string domain_name;
    // The clock input port when source_kind == Input, otherwise empty.
    std::string input_port;
    YamlClockSourceKind source_kind = YamlClockSourceKind::None;
    std::string source;  // the YAML `source` as written; empty when absent
    edge_t edge;
    std::vector<std::string> matched_ports;
};

struct YamlResetDomainFact {
    std::string reset_name;
    std::string signal_name;
    edge_t active_edge;
};

struct LocalPortDomainFact {
    std::string port_name;
    LocalPortClass cls;
    std::optional<std::string> local_domain_name;
    std::optional<edge_t> edge;
    // Set when the port belongs to a YAML clock domain whose source is not an
    // input port (output, internal or absent). Using such a domain is not yet
    // supported; holds the reason for the error.
    std::optional<std::string> unsupported_clock_source = std::nullopt;
};

struct TopClockInputFact {
    std::string domain_name;
    std::string input_port;
    edge_t edge;
    // Output ports on which this clock leaves the module. These ports ARE the
    // clock, not data synchronous to it.
    std::vector<std::string> outputed_at;
};

struct TopResetInputFact {
    std::string reset_name;
    std::string signal_name;
    edge_t active_edge;
};

struct TopSyncInputFact {
    std::string port_name;
    std::string clock_domain_name;
    std::map<ClockId, std::set<std::string>> synced_into_domain_synchronizer_flops;
};

enum class TopInputAsyncReason {
    Unused,
    OutputOnly,
    Multidomain,
    Synchronizer,
};

struct TopAsyncInputFact {
    std::string port_name;
    TopInputAsyncReason reason;
    std::set<ClockId> evidence_clock_domains;
    std::set<ClockId> impossible_clock_domains;
    std::set<std::string> evidence_synchronizer_flops;
    std::map<ClockId, std::set<std::string>> impossible_domain_synchronizer_flops;
};

struct ResolvedTopClockDomainFact {
    std::string domain_name;
    ClockId clock_domain;
    HierSignalRef source;
    edge_t edge;
};

struct ResolvedTopResetDomainFact {
    std::string reset_name;
    ResetId reset_domain;
    HierSignalRef source;
    edge_t active_edge;
};

struct TopInputDomainFacts {
    std::map<std::string, TopClockInputFact> clocks;
    std::map<std::string, TopResetInputFact> resets;
    std::map<std::string, TopSyncInputFact> sync_inputs;
    std::set<std::string> async_inputs;
    std::map<std::string, TopAsyncInputFact> async_input_facts;
    std::map<std::string, ResolvedTopClockDomainFact> resolved_clocks;
    std::map<std::string, ResolvedTopResetDomainFact> resolved_resets;
};

struct EventTriggerFact {
    edge_t edge;
    std::string local_signal_name;
    std::optional<SourceLoc> loc;
};

struct FlopTriggerFact {
    std::string flop_name;
    std::vector<EventTriggerFact> triggers;
    std::optional<SourceLoc> assignment_loc;
};

struct FlopDomainFact {
    std::string flop_name;
    EventTriggerFact clock;
    std::optional<EventTriggerFact> reset;
    std::optional<BitVectorValue> reset_value;
};

enum class ConnectionExprKind { SimpleIdentifier, UnsupportedExpression };

struct ChildInputConnectionFact {
    InstancePath child_instance_path;
    std::string child_module_name;
    std::string child_port;
    ConnectionExprKind expr_kind;
    std::optional<std::string> parent_signal_name;
    std::string diagnostic_expr_kind;
    std::optional<SourceLoc> loc;
};

struct ResolvedInputDomainFact {
    std::string port_name;
    LocalPortClass cls;
    HierSignalRef source;
    edge_t edge;
    std::optional<ClockId> clock_domain;
    std::optional<ResetId> reset_domain;
};

struct ResolvedFlopDomainFact {
    std::string flop_name;
    ClockId clock_domain;
    ResetDomains reset_domains;
};

struct ModuleCdcFacts {
    std::set<std::string> synchronizer_flops;
};

struct ModuleDomainFacts {
    std::map<std::string, LocalPortDomainFact> ports;
    // Boundary port domains inferred in --infer-top-domains mode for an
    // external module, whose ports are model-boundary IOs just like the top's.
    // Held as resolved SyncTypes rather than as `ports` entries because there is
    // no local clock-domain name for them to be resolved through later: the
    // inference already works in global ClockIds. Empty in YAML mode, where the
    // module's own domains sidecar is authoritative.
    std::map<std::string, SyncType> inferred_boundary_ports;
    std::map<std::string, YamlClockDomainFact> yaml_clocks;
    std::map<std::string, YamlResetDomainFact> yaml_resets;
    std::map<std::string, FlopTriggerFact> flop_triggers;
    std::map<std::string, FlopDomainFact> flop_domains;
    std::vector<ChildInputConnectionFact> child_input_connections;
    std::map<std::string, ResolvedInputDomainFact> resolved_input_domains;
    std::map<std::string, ResolvedFlopDomainFact> resolved_flop_domains;
    ModuleCdcFacts cdc;
};

struct FrontendDomainFacts {
    std::map<ModuleOccurrenceKey, ModuleDomainFacts> modules;
    std::optional<TopInputDomainFacts> top_inputs;

    ModuleDomainFacts& getOrCreate(const ModuleOccurrenceKey& key);
    const ModuleDomainFacts* find(const ModuleOccurrenceKey& key) const;
};

void validateFrontendDomainFacts(const Module& top, const FrontendDomainFacts& facts);

} // namespace mate
