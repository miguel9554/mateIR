#include "sim/runtime_metadata.h"
#include "mateir/type_rules.h"

#include "mateir/debug.h"

#include <algorithm>
#include <format>
#include <functional>
#include <set>
#include <stdexcept>
#include <unordered_set>
#include <utility>

namespace mate {

namespace {

bool isTopInputSource(const HierSignalRef& source) {
    return source.instance_path.elems.empty() && source.ns == SignalNamespace::Input;
}

Type checkedLeafType(const std::string& context,
                     const Type& leaf_type,
                     const DFGNode* node) {
    if (!node) {
        throw CompilerError(std::format(
            "Simulator metadata: '{}' has no bound DFG leaf", context));
    }
    // Type comes from the Module leaf binding, never the DFG node.
    Type type = leaf_type;
    if (type.packedElementWidth() <= 0) {
        throw CompilerError(std::format(
            "Simulator metadata: '{}' has no resolved type width", context));
    }
    return type;
}

std::string childPath(const std::string& parent, const Module& module) {
    const std::string local = module.instance_name.empty() ? module.name : module.instance_name;
    if (parent.empty()) return local;
    if (local.empty()) return parent;
    return parent + "." + local;
}

std::string scopedName(const std::string& module_path, const std::string& leaf_name) {
    if (module_path.empty()) return leaf_name;
    return module_path + "." + leaf_name;
}

std::string observablePath(RuntimeObservableKind kind,
                           const std::string& module_path,
                           const std::string& leaf_name) {
    const char* prefix = "internal";
    switch (kind) {
        case RuntimeObservableKind::Input: prefix = "input"; break;
        case RuntimeObservableKind::Output: prefix = "output"; break;
        case RuntimeObservableKind::Internal: prefix = "internal"; break;
        case RuntimeObservableKind::FlopD: prefix = "flop_d"; break;
        case RuntimeObservableKind::FlopQ: prefix = "flop_q"; break;
    }
    return std::format("{}:{}", prefix, scopedName(module_path, leaf_name));
}

// Physical storage slot for a non-I/O observable: shared by every observable
// with the same (node, kind), so aliased names (e.g. a submodule output port
// and the internal wire it's wired straight through to) get one storage
// write in codegen and one physical slot, while each keeps its own identity
// in the observable list. Input/Output observables never get a slot here —
// they read from the separate input/output storage instead.
std::optional<size_t> assignStorageSlot(MateIRRuntimeMetadata& metadata,
                                        RuntimeObservableKind kind,
                                        const DFGNode* node) {
    if (kind == RuntimeObservableKind::Input || kind == RuntimeObservableKind::Output) {
        return std::nullopt;
    }
    auto existing_it = metadata.observables_by_node.find(node);
    if (existing_it != metadata.observables_by_node.end()) {
        for (RuntimeObservableId existing_id : existing_it->second) {
            const auto& existing = metadata.observables.at(existing_id.value);
            if (existing.kind == kind && existing.storage_slot.has_value()) {
                return existing.storage_slot;
            }
        }
    }
    const size_t slot = metadata.storage_slot_owner.size();
    metadata.storage_slot_owner.push_back(RuntimeObservableId{metadata.observables.size()});
    return slot;
}

void addObservable(MateIRRuntimeMetadata& metadata,
                   RuntimeObservableKind kind,
                   const std::string& module_path,
                   const std::string& leaf_name,
                   const Type& type,
                   const DFGNode* node,
                   const SyncType& sync_type,
                   std::optional<RuntimeInputId> input = std::nullopt,
                   std::optional<RuntimeOutputId> output = std::nullopt,
                   std::optional<RuntimeFlopId> flop = std::nullopt,
                   size_t leaf_index = 0) {
    if (!node) return;

    RuntimeObservableMetadata observable{
        .id = RuntimeObservableId{metadata.observables.size()},
        .kind = kind,
        .full_path = observablePath(kind, module_path, leaf_name),
        .leaf_name = leaf_name,
        .type = type,
        .node = node,
        .sync_type = sync_type,
        .input = input,
        .output = output,
        .flop = flop,
        .leaf_index = leaf_index,
        .storage_slot = assignStorageSlot(metadata, kind, node),
    };

    if (metadata.observable_by_full_path.contains(observable.full_path)) {
        throw CompilerError(std::format(
            "Simulator metadata: duplicate observable path '{}'", observable.full_path));
    }
    metadata.observable_by_full_path[observable.full_path] = observable.id;
    metadata.observables_by_node[node].push_back(observable.id);

    auto leaf_it = metadata.observable_by_unique_leaf_name.find(leaf_name);
    if (metadata.ambiguous_observable_leaf_names.contains(leaf_name)) {
        // Already known ambiguous; keep it out of the unique-name lookup.
    } else if (leaf_it == metadata.observable_by_unique_leaf_name.end()) {
        metadata.observable_by_unique_leaf_name[leaf_name] = observable.id;
    } else {
        metadata.observable_by_unique_leaf_name.erase(leaf_it);
        metadata.ambiguous_observable_leaf_names.insert(leaf_name);
    }

    metadata.observables.push_back(std::move(observable));
}

RuntimeInputKind inputKind(const ModuleNode& input) {
    if (std::holds_alternative<ClockSignal>(input.sync_type)) return RuntimeInputKind::Clock;
    if (std::holds_alternative<ResetSignal>(input.sync_type)) return RuntimeInputKind::Reset;
    if (std::holds_alternative<AsyncSignal>(input.sync_type)) return RuntimeInputKind::Async;
    if (std::holds_alternative<SyncSignal>(input.sync_type)) return RuntimeInputKind::Sync;
    throw CompilerError(std::format(
        "Simulator: top-level input '{}' cannot be static", input.name));
}

// An external (black-box) instance output: {[inst path], Output, port}. Its
// boundary input leaf is registered as "<path>.<port>".
bool isExternalOutputSource(const HierSignalRef& source) {
    return !source.instance_path.elems.empty() && source.ns == SignalNamespace::Output;
}

std::string externalOutputSourceName(const HierSignalRef& source) {
    std::string name;
    for (const auto& elem : source.instance_path.elems) name += elem + ".";
    return name + source.name;
}

// Resolve a clock/reset registry source to the model input leaf that carries it:
// a top input pin, or (clocks only) an external-module output, which is
// indistinguishable from a top clock pin once the wrapper observes its net.
RuntimeInputId resolveTopInputSource(const MateIRRuntimeMetadata& metadata,
                                     const HierSignalRef& source,
                                     const std::string& context,
                                     bool allow_external_output) {
    if (isExternalOutputSource(source)) {
        if (!allow_external_output) {
            throw CompilerError(std::format(
                "Simulator: {} is sourced at external module output '{}', which is not "
                "supported", context, externalOutputSourceName(source)));
        }
        const std::string leaf_name = externalOutputSourceName(source);
        auto ext = metadata.input_by_leaf_name.find(leaf_name);
        if (ext == metadata.input_by_leaf_name.end()) {
            throw CompilerError(std::format(
                "Simulator metadata: {} source '{}' is not a registered external output leaf",
                context, leaf_name));
        }
        if (metadata.input_leaves.at(ext->second.value).kind != RuntimeInputKind::Clock) {
            throw CompilerError(std::format(
                "Simulator metadata: {} source '{}' is not a clock-kind external output",
                context, leaf_name));
        }
        return ext->second;
    }
    if (!isTopInputSource(source)) {
        throw CompilerError(std::format(
            "Simulator: {} has unsupported non-top-input source", context));
    }
    auto by_leaf = metadata.input_by_leaf_name.find(source.name);
    if (by_leaf != metadata.input_by_leaf_name.end()) return by_leaf->second;

    std::optional<RuntimeInputId> single_port_leaf;
    for (const auto& input : metadata.input_leaves) {
        if (input.port_name != source.name) continue;
        if (single_port_leaf.has_value()) {
            throw CompilerError(std::format(
                "Simulator metadata: {} source '{}' resolves to multiple leaves",
                context, source.name));
        }
        single_port_leaf = input.id;
    }
    if (single_port_leaf.has_value()) return *single_port_leaf;

    throw CompilerError(std::format(
        "Simulator metadata: {} source '{}' is not a top-level input leaf",
        context, source.name));
}

void validateClockId(const MateIR& ir, ClockId id, const std::string& context) {
    if (id == InvalidClockId || id.value >= ir.clocks.size() || ir.clocks[id.value].id != id) {
        throw CompilerError(std::format(
            "Simulator metadata: {} references invalid ClockId {}", context, id.value));
    }
}

void validateResetId(const MateIR& ir, ResetId id, const std::string& context) {
    if (id == InvalidResetId || id.value >= ir.resets.size() || ir.resets[id.value].id != id) {
        throw CompilerError(std::format(
            "Simulator metadata: {} references invalid ResetId {}", context, id.value));
    }
}

// Walks only `type`'s unpacked dimensions (recursing per index, matching
// declared subscript order), pairing each with the corresponding element of
// `value`. At the first fully-unpacked-free level, the remaining value --
// scalar bits or a packed struct/array -- becomes one leaf, flattened to a
// single bit pattern if it isn't bits already. This deliberately does NOT
// split packed struct fields into separate leaves (unlike
// collectAggregateLeafPlan, which does, for DFG-leaf-binding purposes) --
// real RTL/Verilator dumps a packed struct as one net, so param leaves must
// match that granularity, not the compiler's internal per-field storage
// granularity. An unpacked struct has no bit pattern, so it splits per member ("name.member").
void collectParamLeaves(const Type& type,
                        const ConstantValue& value,
                        const std::string& base_name,
                        std::vector<std::pair<std::string, ConstantValue>>& out) {
    if (!type.unpackedDimensions().empty()) {
        const auto dim = indexRange(type);
        const Type elem_type = indexedType(type);
        const int step = dim.left <= dim.right ? 1 : -1;
        size_t position = 0;
        for (int i = dim.left; step > 0 ? i <= dim.right : i >= dim.right; i += step, ++position) {
            collectParamLeaves(elem_type, value.element(position),
                               base_name + "[" + std::to_string(i) + "]", out);
        }
        return;
    }
    if (type.isUnpackedStruct()) {
        // An unpacked struct has no single bit pattern: one leaf group per member.
        const auto& fields = type.structInfo().fields;
        for (size_t i = 0; i < fields.size(); ++i) {
            collectParamLeaves(*fields[i].type, value.element(i), base_name + "." + fields[i].name, out);
        }
        return;
    }
    out.emplace_back(base_name, value.isBits() ? value : value.flattenToBits());
}

void collectParams(const std::vector<Param>& params,
                   const std::string& module_path,
                   MateIRRuntimeMetadata& metadata) {
    for (const auto& param : params) {
        std::vector<std::pair<std::string, ConstantValue>> leaves;
        collectParamLeaves(param.type, param.value, param.name, leaves);
        for (auto& [leaf_name, leaf_value] : leaves) {
            if (!leaf_value.isBits()) {
                throw CompilerError(std::format(
                    "Simulator metadata: param '{}' leaf '{}' did not flatten to a bit vector",
                    param.name, leaf_name));
            }
            if (leaf_value.asBits().words.empty()) {
                throw CompilerError(std::format(
                    "Simulator metadata: param '{}' leaf '{}' has no words", param.name, leaf_name));
            }
            metadata.params.push_back(RuntimeParamMetadata{
                .module_path = module_path,
                .leaf_name = leaf_name,
                .type = leaf_value.type(),
                .words = leaf_value.asBits().words,
            });
        }
    }
}

void collectModuleMetadata(const MateIR& ir,
                           const Module& module,
                           const std::string& module_path,
                           MateIRRuntimeMetadata& metadata) {
    collectParams(module.parameters, module_path, metadata);
    collectParams(module.localparams, module_path, metadata);

    forEachInternalNode(module, [&](const ModuleNode& internal) {
        for (const auto& leaf : moduleNodeLeafRefs(internal)) {
            if (!leaf.node) continue;
            Type type = checkedLeafType(
                std::format("internal '{}'", scopedName(module_path, leaf.leaf_name)),
                leaf.leaf_type, leaf.node);
            addObservable(metadata, RuntimeObservableKind::Internal, module_path,
                          leaf.leaf_name, type, leaf.node, internal.sync_type, std::nullopt,
                          std::nullopt, std::nullopt, leaf.leaf_index);
        }
    });

    // Submodule input/output ports are debug-visible signals (the VCD/debug
    // tooling traces them) but are not top-level I/O. Register them as internal
    // observables so every traced module-node leaf resolves to a handle. In
    // real RTL a submodule port is its own net even when it's a pure
    // passthrough of a value driven from higher in the hierarchy (Verilator
    // dumps it as its own $var), so a submodule port is always registered
    // here regardless of whether its DFGNode is shared with some other
    // observable post-inlining -- only the *top* module's own ports are
    // skipped here, since those are already registered as the genuine
    // "input:x"/"output:x" observable above (buildMateIRRuntimeMetadata runs
    // that before recursing into collectModuleMetadata) and a same-scope
    // "internal:x" duplicate of that would be meaningless. A node already
    // registered as Internal/FlopD/FlopQ (e.g. a port aliasing another
    // submodule's internal wire post-inlining) still gets this new name
    // registered — both names must stay independently traceable, sharing one
    // physical storage slot (see assignStorageSlot).
    auto isTopLevelPortObservable = [&](const DFGNode* node) {
        auto it = metadata.observables_by_node.find(node);
        if (it == metadata.observables_by_node.end()) return false;
        for (RuntimeObservableId id : it->second) {
            RuntimeObservableKind kind = metadata.observables.at(id.value).kind;
            if (kind == RuntimeObservableKind::Input || kind == RuntimeObservableKind::Output) {
                return true;
            }
        }
        return false;
    };
    auto registerPortLeaves = [&](const ModuleNode& port) {
        for (const auto& leaf : moduleNodeLeafRefs(port)) {
            if (!leaf.node) continue;
            if (module_path.empty() && isTopLevelPortObservable(leaf.node)) continue;
            Type type = checkedLeafType(
                std::format("port '{}'", scopedName(module_path, leaf.leaf_name)),
                leaf.leaf_type, leaf.node);
            addObservable(metadata, RuntimeObservableKind::Internal, module_path,
                          leaf.leaf_name, type, leaf.node, port.sync_type, std::nullopt,
                          std::nullopt, std::nullopt, leaf.leaf_index);
        }
    };
    forEachInputNode(module, registerPortLeaves);
    forEachOutputNode(module, registerPortLeaves);

    for (const auto& flop : module.flops) {
        if (flop.clock_domain == InvalidClockId) {
            throw CompilerError(std::format(
                "Simulator: flop '{}' has no resolved clock domain", flop.name));
        }
        validateClockId(ir, flop.clock_domain, std::format("flop '{}'", flop.name));
        for (ResetId reset_id : flop.reset_domains.ids) {
            validateResetId(ir, reset_id, std::format("flop '{}'", flop.name));
        }
        if (!flop.reset_domains.empty() && !flop.reset_value.has_value()) {
            throw CompilerError(std::format(
                "Simulator: flop '{}' has reset domains but no reset value", flop.name));
        }

        const auto d_refs = flopDLeafRefs(flop);
        const auto q_refs = flopQLeafRefs(flop);
        if (d_refs.size() != q_refs.size()) {
            throw CompilerError(std::format(
                "Simulator: flop '{}' has mismatched d/q leaf counts ({} vs {})",
                flop.name, d_refs.size(), q_refs.size()));
        }

        RuntimeFlopMetadata runtime_flop{
            .id = RuntimeFlopId{metadata.flops.size()},
            .flop = &flop,
            .name = scopedName(module_path, flop.name),
            .type = flop.type,
            .clock_domain = flop.clock_domain,
            .reset_domains = flop.reset_domains,
            .reset_value = flop.reset_value,
            .leaves = {},
        };

        if (!flop.initial_values.empty() &&
            flop.initial_values.size() != d_refs.size()) {
            throw CompilerError(std::format(
                "Simulator metadata: flop '{}' has {} initial values for {} leaves",
                runtime_flop.name, flop.initial_values.size(), d_refs.size()));
        }
        for (size_t i = 0; i < d_refs.size(); ++i) {
            const auto& d = d_refs[i];
            const auto& q = q_refs[i];
            Type d_type = checkedLeafType(
                std::format("flop '{}' D leaf '{}'", runtime_flop.name, d.leaf_name),
                d.leaf_type, d.node);
            Type q_type = checkedLeafType(
                std::format("flop '{}' Q leaf '{}'", runtime_flop.name, q.leaf_name),
                q.leaf_type, q.node);
            if (d_type.packedElementWidth() != q_type.packedElementWidth()) {
                throw CompilerError(std::format(
                    "Simulator metadata: flop '{}' D/Q leaf '{}' width mismatch ({} vs {})",
                    runtime_flop.name, d.leaf_name, d_type.packedElementWidth(), q_type.packedElementWidth()));
            }
            runtime_flop.leaves.push_back(RuntimeFlopLeafMetadata{
                .leaf_name = flop.binding.aggregate_leaves.empty()
                    ? flop.name
                    : flop.binding.aggregate_leaves.at(i).name,
                .d_leaf_name = d.leaf_name,
                .q_leaf_name = q.leaf_name,
                .leaf_index = i,
                .type = q_type,
                .d_node = d.node,
                .q_node = q.node,
                .initial_value = flop.initial_values.empty()
                    ? std::nullopt
                    : std::optional<BitVectorValue>(flop.initial_values.at(i)),
            });
        }

        for (ResetId reset_id : runtime_flop.reset_domains.ids) {
            metadata.flops_by_reset[reset_id].push_back(runtime_flop.id);
        }
        metadata.flops_by_clock[runtime_flop.clock_domain].push_back(runtime_flop.id);

        RuntimeFlopId flop_id = runtime_flop.id;
        metadata.flops.push_back(std::move(runtime_flop));

        const auto& stored_flop = metadata.flops.back();
        for (const auto& leaf : stored_flop.leaves) {
            const SyncType flop_sync = SyncSignal{stored_flop.clock_domain, stored_flop.reset_domains};
            addObservable(metadata, RuntimeObservableKind::FlopD, module_path,
                          leaf.d_leaf_name, leaf.type, leaf.d_node, flop_sync,
                          std::nullopt, std::nullopt, flop_id, leaf.leaf_index);
            addObservable(metadata, RuntimeObservableKind::FlopQ, module_path,
                          leaf.q_leaf_name, leaf.type, leaf.q_node, flop_sync,
                          std::nullopt, std::nullopt, flop_id, leaf.leaf_index);
        }
    }

    for (const auto& sub : module.hierarchyInstantiation) {
        collectModuleMetadata(ir, sub, childPath(module_path, sub), metadata);
    }
}

} // namespace

const RuntimeInputLeafMetadata* MateIRRuntimeMetadata::findInput(std::string_view leaf_name) const {
    auto it = input_by_leaf_name.find(std::string(leaf_name));
    if (it == input_by_leaf_name.end()) return nullptr;
    return &input_leaves.at(it->second.value);
}

const RuntimeOutputLeafMetadata* MateIRRuntimeMetadata::findOutput(std::string_view leaf_name) const {
    auto it = output_by_leaf_name.find(std::string(leaf_name));
    if (it == output_by_leaf_name.end()) return nullptr;
    return &output_leaves.at(it->second.value);
}

// DFG leaves of every Clock/Reset-kind source net: top-level clock and reset
// input pins AND external-module clock/reset outputs. An external module port
// driven directly by one of these is a pass-through: the generated wrapper
// wires it straight to the real clock/reset net, so it must NOT become a DPI
// model output (an NBA-delayed clock would shift the edge by a delta cycle).
// Twin: collectExternalPorts in dpi_codegen.cpp (keeps the same set).
std::set<const DFGNode*> clockResetLeafNodes(const MateIR& ir) {
    std::set<const DFGNode*> nodes;
    auto add = [&](const ModuleNode& node) {
        if (!std::holds_alternative<ClockSignal>(node.sync_type) &&
                !std::holds_alternative<ResetSignal>(node.sync_type)) {
            return;
        }
        for (const auto* leaf : moduleNodeLeaves(node)) nodes.insert(leaf);
    };
    forEachInputNode(ir.top, add);
    std::function<void(const Module&)> walk = [&](const Module& module) {
        if (module.external) forEachOutputNode(module, add);
        for (const auto& sub : module.hierarchyInstantiation) walk(sub);
    };
    walk(ir.top);
    return nodes;
}

// The single driver of an external module's input-port sink, or nullptr,
// looking through plain named-wire aliases (SIGNAL nodes with one input), so a
// clock routed through an intermediate net is still recognised as a direct wire.
// Twin: sinkDriver in dpi_codegen.cpp collectExternalPorts.
const DFGNode* externalSinkDriver(const DFGNode* sink,
                                   const std::set<const DFGNode*>& clockResetLeaves) {
    const DFGNode* driver = sink;
    std::set<const DFGNode*> visited;
    for (;;) {
        if (clockResetLeaves.contains(driver)) return driver;
        if (!visited.insert(driver).second) {
            throw CompilerError(std::format(
                "Simulator metadata: internal error: alias cycle while resolving the driver of "
                "external sink '{}'", sink->name));
        }
        const DFGNode* next = nullptr;
        size_t count = 0;
        DFGTraversal::forEachInput(driver, [&](size_t, const DFGOutput& input) {
            if (!next) next = input.node;
            ++count;
        });
        if (driver != sink) {
            if (driver->kind() != DFGOp::SIGNAL || count != 1) return driver;
        } else if (count == 0) {
            return nullptr;
        }
        driver = next;
    }
}

// Register the boundary leaves of every external module instance as ordinary
// model I/O, direction-reversed: the instance's output ports are producer-less
// sources, so they are model INPUTS; its input ports are sinks driven by mate,
// so they are model OUTPUTS. Leaf names are scoped by instance path
// ("u_ram.rdata"), which keeps them distinct from top port leaves.
void collectExternalBoundaryMetadata(const MateIR& ir, MateIRRuntimeMetadata& metadata) {
    const std::set<const DFGNode*> clockResetLeaves = clockResetLeafNodes(ir);

    std::function<void(const Module&, const std::string&)> walk =
        [&](const Module& module, const std::string& path) {
            if (module.external) {
                forEachOutputNode(module, [&](const ModuleNode& output) {
                    RuntimeInputKind kind = inputKind(output);
                    std::optional<ClockId> clock_domain;
                    if (const auto* sync = std::get_if<SyncSignal>(&output.sync_type)) {
                        validateClockId(ir, sync->clock_domain,
                                        std::format("external output '{}.{}'", path, output.name));
                        clock_domain = sync->clock_domain;
                    }
                    for (const auto& leaf : moduleNodeLeafRefs(output)) {
                        std::string leaf_name = path + "." + leaf.leaf_name;
                        Type type = checkedLeafType(
                            std::format("external output '{}'", leaf_name), leaf.leaf_type, leaf.node);
                        RuntimeInputLeafMetadata runtime_input{
                            .id = RuntimeInputId{metadata.input_leaves.size()},
                            .port_name = path + "." + output.name,
                            .leaf_name = leaf_name,
                            .leaf_index = leaf.leaf_index,
                            .type = type,
                            .node = leaf.node,
                            .kind = kind,
                            .clock_domain = clock_domain,
                            .reset_domain = std::nullopt,
                        };
                        if (metadata.input_by_leaf_name.contains(leaf_name)) {
                            throw CompilerError(std::format(
                                "Simulator metadata: duplicate external boundary input leaf '{}'",
                                leaf_name));
                        }
                        metadata.input_by_leaf_name[leaf_name] = runtime_input.id;
                        RuntimeInputId input_id = runtime_input.id;
                        metadata.input_leaves.push_back(std::move(runtime_input));
                        addObservable(metadata, RuntimeObservableKind::Input, "", leaf_name,
                                      type, leaf.node, output.sync_type, input_id, std::nullopt, std::nullopt,
                                      leaf.leaf_index);
                    }
                });

                forEachInputNode(module, [&](const ModuleNode& input) {
                    for (const auto& leaf : moduleNodeLeafRefs(input)) {
                        // Pass-through clock/reset ports are wired directly in
                        // the generated wrapper, never driven through the DPI.
                        const DFGNode* sink_driver = externalSinkDriver(leaf.node, clockResetLeaves);
                        if (clockResetLeaves.contains(sink_driver)) continue;
                        if (std::holds_alternative<ClockSignal>(input.sync_type) ||
                                std::holds_alternative<ResetSignal>(input.sync_type)) {
                            throw CompilerError(std::format(
                                "Simulator metadata: internal error: {} input '{}.{}' of external "
                                "instance '{}' is not driven directly by a clock/reset pin or "
                                "external clock/reset output; this should have been rejected by "
                                "domain resolution (driver is {} '{}')",
                                std::holds_alternative<ClockSignal>(input.sync_type) ? "clock"
                                                                                     : "reset",
                                path, input.name, path,
                                sink_driver ? to_string(sink_driver->kind()) : "none",
                                sink_driver ? sink_driver->name : std::string()));
                        }

                        std::string leaf_name = path + "." + leaf.leaf_name;
                        Type type = checkedLeafType(
                            std::format("external input '{}'", leaf_name), leaf.leaf_type, leaf.node);
                        RuntimeOutputLeafMetadata runtime_output{
                            .id = RuntimeOutputId{metadata.output_leaves.size()},
                            .port_name = path + "." + input.name,
                            .leaf_name = leaf_name,
                            .leaf_index = leaf.leaf_index,
                            .type = type,
                            .node = leaf.node,
                            .sync_type = input.sync_type,
                        };
                        if (metadata.output_by_leaf_name.contains(leaf_name)) {
                            throw CompilerError(std::format(
                                "Simulator metadata: duplicate external boundary output leaf '{}'",
                                leaf_name));
                        }
                        metadata.output_by_leaf_name[leaf_name] = runtime_output.id;
                        RuntimeOutputId output_id = runtime_output.id;
                        metadata.output_leaves.push_back(std::move(runtime_output));
                        addObservable(metadata, RuntimeObservableKind::Output, "", leaf_name,
                                      type, leaf.node, input.sync_type, std::nullopt, output_id, std::nullopt,
                                      leaf.leaf_index);
                    }
                });
            }

            for (const auto& sub : module.hierarchyInstantiation) {
                walk(sub, path.empty() ? sub.instance_name
                                       : path + "." + sub.instance_name);
            }
        };

    walk(ir.top, "");
}

MateIRRuntimeMetadata buildMateIRRuntimeMetadata(const MateIR& ir) {
    if (!ir.top.dfg) {
        throw CompilerError("Simulator metadata: module has no DFG");
    }

    MateIRRuntimeMetadata metadata;

    forEachInputNode(ir.top, [&](const ModuleNode& input) {
        RuntimeInputKind kind = inputKind(input);
        std::optional<ClockId> clock_domain;
        std::optional<ResetId> reset_domain;
        if (const auto* clock = std::get_if<ClockSignal>(&input.sync_type)) {
            validateClockId(ir, clock->clock_domain, std::format("input '{}'", input.name));
            clock_domain = clock->clock_domain;
        } else if (const auto* reset = std::get_if<ResetSignal>(&input.sync_type)) {
            validateResetId(ir, reset->reset_domain, std::format("input '{}'", input.name));
            reset_domain = reset->reset_domain;
        } else if (const auto* sync = std::get_if<SyncSignal>(&input.sync_type)) {
            validateClockId(ir, sync->clock_domain, std::format("sync input '{}'", input.name));
            clock_domain = sync->clock_domain;
        }

        for (const auto& leaf : moduleNodeLeafRefs(input)) {
            Type type = checkedLeafType(
                std::format("top input '{}'", leaf.leaf_name), leaf.leaf_type, leaf.node);
            RuntimeInputLeafMetadata runtime_input{
                .id = RuntimeInputId{metadata.input_leaves.size()},
                .port_name = input.name,
                .leaf_name = leaf.leaf_name,
                .leaf_index = leaf.leaf_index,
                .type = type,
                .node = leaf.node,
                .kind = kind,
                .clock_domain = clock_domain,
                .reset_domain = reset_domain,
            };
            if (metadata.input_by_leaf_name.contains(runtime_input.leaf_name)) {
                throw CompilerError(std::format(
                    "Simulator metadata: duplicate top input leaf '{}'",
                    runtime_input.leaf_name));
            }
            metadata.input_by_leaf_name[runtime_input.leaf_name] = runtime_input.id;
            RuntimeInputId input_id = runtime_input.id;
            metadata.input_leaves.push_back(std::move(runtime_input));
            addObservable(metadata, RuntimeObservableKind::Input, "", leaf.leaf_name,
                          type, leaf.node, input.sync_type, input_id, std::nullopt, std::nullopt,
                          leaf.leaf_index);
        }
    });

    forEachOutputNode(ir.top, [&](const ModuleNode& output) {
        for (const auto& leaf : moduleNodeLeafRefs(output)) {
            Type type = checkedLeafType(
                std::format("top output '{}'", leaf.leaf_name), leaf.leaf_type, leaf.node);
            RuntimeOutputLeafMetadata runtime_output{
                .id = RuntimeOutputId{metadata.output_leaves.size()},
                .port_name = output.name,
                .leaf_name = leaf.leaf_name,
                .leaf_index = leaf.leaf_index,
                .type = type,
                .node = leaf.node,
                .sync_type = output.sync_type,
            };
            if (metadata.output_by_leaf_name.contains(runtime_output.leaf_name)) {
                throw CompilerError(std::format(
                    "Simulator metadata: duplicate top output leaf '{}'",
                    runtime_output.leaf_name));
            }
            metadata.output_by_leaf_name[runtime_output.leaf_name] = runtime_output.id;
            RuntimeOutputId output_id = runtime_output.id;
            metadata.output_leaves.push_back(std::move(runtime_output));
            addObservable(metadata, RuntimeObservableKind::Output, "", leaf.leaf_name,
                          type, leaf.node, output.sync_type, std::nullopt, output_id, std::nullopt,
                          leaf.leaf_index);
        }
    });

    // External boundary leaves first: a clock domain may be sourced at an
    // external module's output, which resolves to one of these leaves.
    collectExternalBoundaryMetadata(ir, metadata);

    for (const auto& clock : ir.clocks) {
        if (clock.id == InvalidClockId || clock.id.value >= ir.clocks.size() ||
                ir.clocks[clock.id.value].id != clock.id) {
            throw CompilerError(std::format(
                "Simulator metadata: invalid clock registry entry '{}'", clock.display_name));
        }
        RuntimeInputId source = resolveTopInputSource(
            metadata, clock.source, std::format("clock domain '{}'", clock.display_name),
            /*allow_external_output=*/true);
        RuntimeClockMetadata runtime_clock{
            .id = RuntimeClockId{metadata.clocks.size()},
            .domain_id = clock.id,
            .display_name = clock.display_name,
            .edge = clock.edge,
            .source_input = source,
        };
        metadata.clocks.push_back(std::move(runtime_clock));
    }

    for (const auto& reset : ir.resets) {
        if (reset.id == InvalidResetId || reset.id.value >= ir.resets.size() ||
                ir.resets[reset.id.value].id != reset.id) {
            throw CompilerError(std::format(
                "Simulator metadata: invalid reset registry entry '{}'", reset.display_name));
        }
        RuntimeInputId source = resolveTopInputSource(
            metadata, reset.source, std::format("reset domain '{}'", reset.display_name),
            /*allow_external_output=*/false);
        RuntimeResetMetadata runtime_reset{
            .id = RuntimeResetId{metadata.resets.size()},
            .domain_id = reset.id,
            .display_name = reset.display_name,
            .active_edge = reset.active_edge,
            .source_input = source,
        };
        metadata.resets.push_back(std::move(runtime_reset));
    }

    collectModuleMetadata(ir, ir.top, "", metadata);

    return metadata;
}

} // namespace mate
