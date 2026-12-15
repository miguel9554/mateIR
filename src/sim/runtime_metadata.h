#pragma once

#include "mateir/mateir.h"
#include "util/bit_vector_value.h"

#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace mate {

struct RuntimeInputId {
    size_t value = 0;
    auto operator<=>(const RuntimeInputId&) const = default;
};

struct RuntimeOutputId {
    size_t value = 0;
    auto operator<=>(const RuntimeOutputId&) const = default;
};

struct RuntimeClockId {
    size_t value = 0;
    auto operator<=>(const RuntimeClockId&) const = default;
};

struct RuntimeResetId {
    size_t value = 0;
    auto operator<=>(const RuntimeResetId&) const = default;
};

struct RuntimeFlopId {
    size_t value = 0;
    auto operator<=>(const RuntimeFlopId&) const = default;
};

struct RuntimeObservableId {
    size_t value = 0;
    auto operator<=>(const RuntimeObservableId&) const = default;
};

enum class RuntimeInputKind {
    Async,
    Sync,
    Clock,
    Reset,
};

enum class RuntimeObservableKind {
    Input,
    Output,
    Internal,
    FlopD,
    FlopQ,
};

struct RuntimeInputUpdate {
    RuntimeInputId input;
    BitVectorValue value;
};

struct RuntimeInputLeafMetadata {
    RuntimeInputId id;
    std::string port_name;
    std::string leaf_name;
    size_t leaf_index = 0;
    Type type;
    const DFGNode* node = nullptr;
    RuntimeInputKind kind = RuntimeInputKind::Async;
    std::optional<ClockId> clock_domain;
    std::optional<ResetId> reset_domain;
};

struct RuntimeOutputLeafMetadata {
    RuntimeOutputId id;
    std::string port_name;
    std::string leaf_name;
    size_t leaf_index = 0;
    Type type;
    const DFGNode* node = nullptr;
    // Domain of the output's module node (replay: which edge's evaluation shows it).
    SyncType sync_type = AsyncSignal{};
};

struct RuntimeClockMetadata {
    RuntimeClockId id;
    ClockId domain_id = InvalidClockId;
    std::string display_name;
    edge_t edge = POSEDGE;
    RuntimeInputId source_input;
};

struct RuntimeResetMetadata {
    RuntimeResetId id;
    ResetId domain_id = InvalidResetId;
    std::string display_name;
    edge_t active_edge = POSEDGE;
    RuntimeInputId source_input;
};

struct RuntimeFlopLeafMetadata {
    std::string leaf_name;
    std::string d_leaf_name;
    std::string q_leaf_name;
    size_t leaf_index = 0;
    Type type;
    const DFGNode* d_node = nullptr;
    const DFGNode* q_node = nullptr;
    // Declaration initializer value, applied at time 0 when the runtime
    // enables initial values (instead of the flops-initial policy).
    std::optional<BitVectorValue> initial_value;
};

struct RuntimeFlopMetadata {
    RuntimeFlopId id;
    const FlopInfo* flop = nullptr;
    std::string name;
    Type type;
    ClockId clock_domain = InvalidClockId;
    ResetDomains reset_domains;
    std::optional<BitVectorValue> reset_value;
    std::vector<RuntimeFlopLeafMetadata> leaves;
};

// A compile-time-constant parameter/localparam leaf, for debug/waveform
// tooling only -- unlike RuntimeObservableMetadata, this is never wired
// through the runtime snapshot/diffing pipeline (its value can never
// change), so it carries its value directly rather than a DFGNode/storage
// slot. Only unpacked array dimensions are expanded into separate leaves
// (module_path/leaf_name gets a "[i]" suffix per index, matching how real
// RTL/Verilator dumps one $var per array element); a packed struct stays one
// leaf with its flattened bit pattern, matching how Verilator dumps it.
struct RuntimeParamMetadata {
    std::string module_path;
    std::string leaf_name;
    Type type;
    std::vector<uint64_t> words;
};

struct RuntimeObservableMetadata {
    RuntimeObservableId id;
    RuntimeObservableKind kind = RuntimeObservableKind::Internal;
    std::string full_path;
    std::string leaf_name;
    Type type;
    const DFGNode* node = nullptr;
    // Domain of the module node (or flop) this observable names; replay uses it to decide
    // which edge's evaluation shows the signal.
    SyncType sync_type = AsyncSignal{};
    std::optional<RuntimeInputId> input;
    std::optional<RuntimeOutputId> output;
    std::optional<RuntimeFlopId> flop;
    size_t leaf_index = 0;
    // Physical storage slot this observable's value lives in, shared by
    // every observable with the same (node, kind) — e.g. a submodule output
    // port and the internal wire it's wired straight through to. Only
    // meaningful for Internal/FlopD/FlopQ kinds (Input/Output observables
    // read from the separate input/output storage instead). Index into
    // MateIRRuntimeMetadata::storage_slot_owner.
    std::optional<size_t> storage_slot;
};

struct MateIRRuntimeMetadata {
    std::vector<RuntimeInputLeafMetadata> input_leaves;
    std::vector<RuntimeOutputLeafMetadata> output_leaves;
    std::vector<RuntimeClockMetadata> clocks;
    std::vector<RuntimeResetMetadata> resets;
    std::vector<RuntimeFlopMetadata> flops;
    std::vector<RuntimeObservableMetadata> observables;
    std::vector<RuntimeParamMetadata> params;

    std::unordered_map<std::string, RuntimeInputId> input_by_leaf_name;
    std::unordered_map<std::string, RuntimeOutputId> output_by_leaf_name;
    std::unordered_map<std::string, RuntimeObservableId> observable_by_full_path;
    std::unordered_map<std::string, RuntimeObservableId> observable_by_unique_leaf_name;
    std::unordered_set<std::string> ambiguous_observable_leaf_names;
    std::map<const DFGNode*, std::vector<RuntimeObservableId>> observables_by_node;
    // Physical storage slots for non-I/O observables, in assignment order.
    // storage_slot_owner[i] is the id of the first-registered observable
    // naming physical slot i; every observable sharing that (node, kind)
    // carries storage_slot == i. This is the list codegen uses to allocate
    // and emit exactly one storage entry per distinct traced value, even
    // when multiple names alias it.
    std::vector<RuntimeObservableId> storage_slot_owner;
    std::map<ClockId, std::vector<RuntimeFlopId>> flops_by_clock;
    std::map<ResetId, std::vector<RuntimeFlopId>> flops_by_reset;

    const RuntimeInputLeafMetadata* findInput(std::string_view leaf_name) const;
    const RuntimeOutputLeafMetadata* findOutput(std::string_view leaf_name) const;
};

MateIRRuntimeMetadata buildMateIRRuntimeMetadata(const MateIR& ir);

} // namespace mate
