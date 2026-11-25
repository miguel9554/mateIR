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

// What a clock domain's `source` names in the domains YAML. Input is a usable
// clock source, and so is Output on an external module's sidecar (an independent
// clock). Source-less and Internal are parsed and stored so a later step can
// wire them up, and anything that would USE them throws.
// ExternalOutput (top module only) is an external instance's output port,
// written `<inst path>.<port>`; it is a usable clock source too.
enum class YamlClockSourceKind { None, Input, Output, Internal, ExternalOutput };

struct YamlClockDomainFact {
    std::string domain_name;
    // The clock input port when source_kind == Input, otherwise empty.
    std::string input_port;
    YamlClockSourceKind source_kind = YamlClockSourceKind::None;
    std::string source;  // the YAML `source` as written; empty when absent
    edge_t edge;
    std::vector<std::string> matched_ports;
    // Output ports that carry this domain's clock (external modules only).
    std::vector<std::string> outputed_at;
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
    // The top input the clock arrives on; empty when `external_source` is set.
    std::string input_port;
    edge_t edge;
    // Set instead of `input_port` when the clock is an external instance's
    // output: {instance path, Output, port}, the registry clock's source.
    std::optional<HierSignalRef> external_source;
    // The top domains YAML the domain was loaded from; empty in infer mode.
    std::string yaml_path;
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

// An output port of an external (black-box) child instance of a module.
struct ExternalOutputRef {
    std::string instance_name;
    std::string module_name;
    std::string port_name;
};

struct EventTriggerFact {
    edge_t edge;
    // The signal named in the event control. flop_resolve rewrites it to the
    // module input it is a transparent alias of, so downstream it is that input
    // exactly as if the input had been written; when the alias ends at an
    // external child's output instead, it keeps the written name and
    // `external_output` says where it ends.
    std::string local_signal_name;
    std::optional<ExternalOutputRef> external_output;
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
    // External module only: output ports that are an independent clock source,
    // with the edges they are used at. Declared by `source: <output port>` in
    // the sidecar (yaml mode) or inferred from the parent's clock demands
    // (infer mode). Each instance is its own source.
    std::map<std::string, std::set<edge_t>> independent_output_clocks;
    // The subset of those edges something actually uses (a flop, a child clock
    // port, an `outputed_at` chain), recorded by the pre-pass in
    // global_domain_resolve. Only used edges become registry clocks.
    std::map<std::string, std::set<edge_t>> used_output_clock_edges;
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
