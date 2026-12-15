#include "dpi_codegen/dpi_codegen.h"

#include "mateir/dfg_types.h"
#include "mateir/module.h"
#include "sim/runtime_model.h"
#include "util/word_ops.h"
#include "util/source_loc.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <set>
#include <memory>
#include <optional>
#include <queue>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <span>
#include <thread>
#include <utility>
#include <vector>

using namespace mate;

namespace {

struct PortLeaf {
    std::string port_name;
    std::string leaf_name;
    Type type;
    AggregatePath path;
    RuntimeInputKind input_kind = RuntimeInputKind::Async;
    std::optional<ClockId> clock_domain;
    std::optional<ResetId> reset_domain;
    // External-module boundary leaf: not a pin of the generated wrapper but an
    // internal net wired to the external instance the wrapper declares. All SV
    // expressions for it use `net_name` instead of the port path.
    bool external = false;
    std::string net_name;
};

struct Port {
    std::string name;
    Type type;
    std::optional<std::string> sv_type_name;
    std::vector<PortLeaf> leaves;
    RuntimeInputKind input_kind = RuntimeInputKind::Async;
    std::optional<ClockId> clock_domain;
    std::optional<ResetId> reset_domain;
    bool external = false;
};

// One port of an external instance, as the generated wrapper must wire it.
struct ExternalPortNet {
    std::string port_name;   // port on the external module ("clk")
    std::string net_name;    // wrapper net ("u_ram__clk")
    Type type;
    bool is_input = false;   // input port of the external module (mate drives it)
    // Set for clock/reset ports driven straight by a top clock/reset pin. Those
    // are wired with a continuous assign and never routed through the DPI: an
    // NBA-delayed clock would shift the edge by a delta cycle.
    std::optional<std::string> passthrough_source;
    // Set when this leaf is one field of a packed-struct port. The instance
    // port is then connected once, to the packed `bundle_net` of
    // `bundle_width` bits, and this leaf net is assigned to/from its
    // [bundle_high:bundle_low] range.
    std::optional<std::string> bundle_net;
    int bundle_width = 0;
    int bundle_high = 0;
    int bundle_low = 0;
};

struct ExternalInstance {
    std::string instance_name;  // dotted path from the top ("u_ram")
    std::string sv_instance_name;
    std::string module_type;
    std::vector<std::pair<std::string, int64_t>> parameters;
    std::vector<ExternalPortNet> ports;
};

struct LeafIndex {
    size_t port = 0;
    size_t leaf = 0;
};

struct ModelPorts {
    std::vector<Port> inputs;
    std::vector<Port> outputs;
    std::vector<size_t> clocks;
    std::vector<size_t> resets;
    std::vector<LeafIndex> async_inputs;
    std::vector<LeafIndex> sync_inputs;
    std::vector<ExternalInstance> external_instances;
};

using Config = DpiCodegenConfig;

// port name -> externally-referenceable qualified SV type name, read from the
// language-metadata sidecar ("sv.port_type" records emitted by the frontend).
using PortTypeNames = std::map<std::string, std::string>;

PortTypeNames collectPortTypeNames(const RtlRuntimeModel& model) {
    PortTypeNames names;
    for (const auto& record : model.ir().lang_metadata.records) {
        if (record.kind != "sv.port_type") continue;
        names[record.name] = record.attrs.at("type");
    }
    return names;
}

std::string sanitizeIdentifier(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (char ch : text) {
        const unsigned char c = static_cast<unsigned char>(ch);
        out.push_back(std::isalnum(c) ? static_cast<char>(c) : '_');
    }
    if (out.empty() || std::isdigit(static_cast<unsigned char>(out.front()))) {
        out.insert(out.begin(), '_');
    }
    return out;
}

std::string cppString(std::string_view text) {
    std::string out = "\"";
    for (char ch : text) {
        switch (ch) {
            case '\\': out += "\\\\"; break;
            case '"': out += "\\\""; break;
            case '\n': out += "\\n"; break;
            case '\t': out += "\\t"; break;
            default: out.push_back(ch); break;
        }
    }
    out += "\"";
    return out;
}

std::string svRange(const Type& type) {
    if (type.width == 1) return "";
    return std::format("[{}:0] ", type.width - 1);
}

std::string svUnpackedDims(const Type& type) {
    std::ostringstream out;
    for (const auto& dim : type.unpacked_dims) {
        out << " [" << dim.left << ":" << dim.right << "]";
    }
    return out.str();
}

std::string svPackedDims(const Type& type) {
    std::ostringstream out;
    for (const auto& dim : type.packed_dims) {
        out << " [" << dim.left << ":" << dim.right << "]";
    }
    return out.str();
}

std::string svPortDecl(std::string_view direction, const Port& port) {
    if (port.sv_type_name) {
        return std::format("    {} {}{} {}{}", direction, *port.sv_type_name,
                           svPackedDims(port.type), port.name,
                           svUnpackedDims(port.type));
    }
    return std::format("    {} logic {}{}{}", direction, svRange(port.type), port.name,
                       svUnpackedDims(port.type));
}

std::string leafIdentifier(std::string_view leaf_name) {
    return sanitizeIdentifier(leaf_name);
}

// Runtime-metadata leaf name for a DFG node. Top port leaves carry an empty
// instance_path so their bare name is the leaf name; external-module boundary
// leaves are registered under their instance-scoped name ("u_ram.rdata").
const RuntimeInputLeafMetadata* findInputForNode(const MateIRRuntimeMetadata& metadata,
                                                const DFGNode* node) {
    if (!node->instance_path.empty()) {
        if (const auto* scoped =
                metadata.findInput(node->instance_path + "." + node->name)) {
            return scoped;
        }
    }
    return metadata.findInput(node->name);
}

std::string nextOutputLeafName(const PortLeaf& leaf) {
    return "next_" + leafIdentifier(leaf.leaf_name);
}

std::string svPathExpr(std::string_view base, const AggregatePath& path) {
    std::string out(base);
    for (const auto& elem : path) {
        if (elem.kind == AggregatePathElemKind::Field) {
            out += "." + elem.field_name;
        } else if (elem.kind == AggregatePathElemKind::Index) {
            out += std::format("[{}]", elem.index);
        } else {
            throw CompilerError("mate-dpi-codegen: unknown aggregate path element kind");
        }
    }
    return out;
}

// SV net a clock port is observed on: a top clock pin by its port name, an
// external-output clock by its (sanitized) wrapper net.
std::string clockNetName(const Port& port) {
    if (!port.external) return port.name;
    if (port.leaves.size() != 1) {
        throw CompilerError(std::format(
            "mate-dpi-codegen: external clock '{}' must be scalar", port.name));
    }
    return port.leaves.front().net_name;
}

std::string svInputLeafExpr(const PortLeaf& leaf) {
    if (leaf.external) return leaf.net_name;
    return svPathExpr(leaf.port_name, leaf.path);
}

std::string svOutputLeafExpr(const PortLeaf& leaf) {
    if (leaf.external) return leaf.net_name;
    return svPathExpr(leaf.port_name, leaf.path);
}

std::string svImportArg(std::string_view direction, const PortLeaf& leaf, std::string_view name) {
    return std::format("        {} logic {}{}", direction, svRange(leaf.type), name);
}

std::string svDpiInputWireName(const PortLeaf& leaf) {
    return "dpi_" + leafIdentifier(leaf.leaf_name);
}

std::string svDpiInputSignal(const Port& port, const PortLeaf& leaf) {
    if (!port.sv_type_name) return svInputLeafExpr(leaf);
    return svDpiInputWireName(leaf);
}

// Value assigned to an output leaf from `bits` (its lane of the group's packed
// output vector).
std::string svOutputLeafValueExpr(const Port& port, const PortLeaf& leaf, const std::string& bits) {
    if (!port.sv_type_name) return bits;
    // A packed array of enums is one vector of the elements' enum type, which
    // cannot be a cast target; it takes the raw bits.
    if (leaf.path.empty() && port.type.packed_dims.empty()) {
        return std::format("{}'({})", *port.sv_type_name, bits);
    }
    return bits;
}

std::string cppDpiType(const Type& type, bool output) {
    if (type.width == 1) return output ? "svLogic*" : "svLogic";
    return output ? "svLogicVecVal*" : "const svLogicVecVal*";
}

int abiWordCount(const Type& type) {
    return (type.width + 63) / 64;
}

std::string edgeAbiName(edge_t edge) {
    return edge == POSEDGE ? "MATE_EDGE_POSEDGE" : "MATE_EDGE_NEGEDGE";
}

std::string abiInputKindName(RuntimeInputKind kind) {
    switch (kind) {
        case RuntimeInputKind::Async: return "MATE_INPUT_ASYNC";
        case RuntimeInputKind::Sync: return "MATE_INPUT_SYNC";
        case RuntimeInputKind::Clock: return "MATE_INPUT_CLOCK";
        case RuntimeInputKind::Reset: return "MATE_INPUT_RESET";
    }
    throw CompilerError("mate-dpi-codegen: unknown runtime input kind");
}

std::string generatedStorageKindName(RuntimeObservableKind kind) {
    switch (kind) {
        case RuntimeObservableKind::Internal:
            return "mate::abi::GeneratedStorageKind::Temporary";
        case RuntimeObservableKind::FlopD:
            return "mate::abi::GeneratedStorageKind::FlopD";
        case RuntimeObservableKind::FlopQ:
            return "mate::abi::GeneratedStorageKind::FlopQ";
        case RuntimeObservableKind::Input:
        case RuntimeObservableKind::Output:
            throw CompilerError(
                "mate-dpi-codegen: top-level I/O observables are not native storage entries");
    }
    throw CompilerError("mate-dpi-codegen: unknown runtime observable kind");
}

std::string fixedValueType(const Type& type) {
    if (type.width <= 0) {
        throw CompilerError("mate-dpi-codegen: generated FixedValue has invalid width");
    }
    return std::format("mate::FixedValue<{}, {}>",
                       type.width,
                       type.isSigned() ? "true" : "false");
}

// Lowering of a SLICE whose indices are not affine (sliceAffinePattern
// failed). Returns the member call to apply to the source FixedValue.
//
// Indices are split greedily into maximal segments: a repeat (two or more
// equal indices: one source bit replicated, e.g. sign extension or {N{x[k]}})
// or an ascending run (consecutive source bits to consecutive output bits).
// Cost model (number of emitted operations):
// - single-word source and result: gatherTerms, one shift+mask term per
//   repeat segment and per distinct shift (src - dst) over the remaining bits
//   (runs and leftover permutation bits that share a shift share a term).
//   Terms <= output bits, so this always beats the per-bit gatherBits loop.
// - otherwise: gatherSegments costs ~kSegmentCost bit-ops per segment
//   (one wordops copy / fill), gatherBits one per output bit; pick the lower.
std::string sliceGatherCall(const std::vector<int64_t>& indices, int src_width,
                            const DFGNode* node) {
    const int64_t n = static_cast<int64_t>(indices.size());
    if (n == 0) throw CompilerError("mate-dpi-codegen: SLICE with no indices", node);
    for (const int64_t idx : indices) {
        if (idx < 0 || idx >= src_width) {
            throw CompilerError(std::format(
                "mate-dpi-codegen: SLICE reads bit {} outside source width {}", idx, src_width),
                node);
        }
    }
    struct Segment {
        bool repeat;
        int64_t src;
        int64_t dst;
        int64_t len;
    };
    std::vector<Segment> segments;
    for (int64_t j = 0; j < n;) {
        int64_t len = 1;
        const bool repeat = j + 1 < n && indices[j + 1] == indices[j];
        while (j + len < n && indices[j + len] == indices[j] + (repeat ? 0 : len)) ++len;
        segments.push_back(Segment{repeat, indices[j], j, len});
        j += len;
    }

    if (src_width <= 64 && n <= 64) {
        std::vector<std::string> terms;
        std::map<int64_t, uint64_t> shift_masks;  // src - dst -> output bits
        for (const auto& seg : segments) {
            const uint64_t mask = wordops::lowMask(static_cast<int>(seg.len)) << seg.dst;
            if (seg.repeat) {
                terms.push_back(std::format("mate::gatherBroadcast({}, {:#x}ull)", seg.src, mask));
            } else {
                shift_masks[seg.src - seg.dst] |= mask;
            }
        }
        for (const auto& [shift, mask] : shift_masks) {
            terms.push_back(std::format("mate::gatherShift({}, {:#x}ull)", shift, mask));
        }
        std::string list;
        for (const auto& term : terms) list += ", " + term;
        return std::format(".gatherTerms<{}{}>()", n, list);
    }

    constexpr int64_t kSegmentCost = 8;
    if (kSegmentCost * static_cast<int64_t>(segments.size()) <= n) {
        std::string list;
        for (const auto& seg : segments) {
            list += std::format(", mate::{}({}, {}, {})", seg.repeat ? "gatherRepeat" : "gatherRun",
                                seg.src, seg.dst, seg.len);
        }
        return std::format(".gatherSegments<{}{}>()", n, list);
    }
    std::string list;
    for (const int64_t idx : indices) list += std::format(", {}", idx);
    return std::format(".gatherBits<{}{}>()", n, list);
}

std::string fixedValueFromTypeExpr(int64_t value, const Type& type) {
    return std::format("{}::fromI64({})", fixedValueType(type), value);
}

// A CONST's value (at `type`, as DFGNode::constValue returns it). Values up to
// 64 bits keep the fromI64 form; wider ones are built from their words.
std::string fixedValueFromTypeExpr(const BitVectorValue& value, const Type& type) {
    if (value.width() != type.width) {
        throw CompilerError(std::format(
            "mate-dpi-codegen: constant width {} does not match type width {}",
            value.width(), type.width));
    }
    if (type.width <= 64) {
        return fixedValueFromTypeExpr(value.toInt64("mate-dpi-codegen constant"), type);
    }
    const int nwords = (type.width + 63) / 64;
    std::string words;
    for (int i = 0; i < nwords; ++i) {
        const int low = 64 * i;
        const int high = std::min(low + 63, type.width - 1);
        words += std::format("{}0x{:x}ULL", i ? ", " : "", value.slice(high, low).lowU64());
    }
    return std::format("{}::fromWords(std::array<uint64_t, {}>{{{}}}.data(), {})",
                       fixedValueType(type), nwords, words, nwords);
}

std::string boolLiteral(bool value) {
    return value ? "true" : "false";
}

// DFS post-order topological sort. A breadth-first (Kahn) order interleaves
// unrelated logic cones level by level, so contiguous chunking puts a
// producer and its consumer in different chunks almost every time (measured
// on ibex_core: 96k spilled words). Depth-first post-order keeps each cone's
// producer chain contiguous, which is what chunk-locality (and therefore the
// cross-chunk spill count) depends on.
std::vector<const DFGNode*> topoOrder(const DFG& dfg) {
    std::map<const DFGNode*, std::vector<const DFGNode*>> producers;
    for (const auto& node : dfg.nodes) {
        auto& list = producers[node.get()];
        DFGTraversal::forEachInput(node.get(), [&](size_t, const DFGOutput& input) {
            list.push_back(input.node);
        });
    }

    enum class VisitState { Unvisited, OnStack, Done };
    std::map<const DFGNode*, VisitState> state;
    std::vector<const DFGNode*> order;
    order.reserve(dfg.nodes.size());
    std::vector<std::pair<const DFGNode*, size_t>> stack;
    for (const auto& root : dfg.nodes) {
        if (state[root.get()] == VisitState::Done) continue;
        state[root.get()] = VisitState::OnStack;
        stack.emplace_back(root.get(), 0);
        while (!stack.empty()) {
            auto& [node, next_input] = stack.back();
            const auto& inputs = producers.at(node);
            if (next_input < inputs.size()) {
                const DFGNode* producer = inputs[next_input++];
                VisitState& producer_state = state[producer];
                if (producer_state == VisitState::OnStack) {
                    throw CompilerError(
                        "mate-dpi-codegen: topological sort failed for generated model");
                }
                if (producer_state == VisitState::Unvisited) {
                    producer_state = VisitState::OnStack;
                    stack.emplace_back(producer, 0);
                }
            } else {
                state[node] = VisitState::Done;
                order.push_back(node);
                stack.pop_back();
            }
        }
    }
    if (order.size() != dfg.nodes.size()) {
        throw CompilerError("mate-dpi-codegen: topological sort failed for generated model");
    }
    return order;
}

const RuntimeObservableMetadata* observableForNode(const RtlRuntimeModel& model,
                                                   const DFGNode* node,
                                                   RuntimeObservableKind kind) {
    auto it = model.metadata().observables_by_node.find(node);
    if (it == model.metadata().observables_by_node.end()) return nullptr;
    for (RuntimeObservableId id : it->second) {
        const auto& observable = model.metadata().observables.at(id.value);
        if (observable.kind == kind) return &observable;
    }
    return nullptr;
}

// Physical storage slot index for a node's observable of the given kind.
// Multiple observable names can share one (node, kind) pair (aliasing after
// inlining); assignStorageSlot (runtime_metadata.cpp) already dedupes them
// onto one physical slot at metadata-build time, so this is a direct lookup,
// not a scan.
std::optional<size_t> storageIndexForObservable(const RtlRuntimeModel& model,
                                                const DFGNode* node,
                                                RuntimeObservableKind kind) {
    const auto* observable = observableForNode(model, node, kind);
    if (!observable) return std::nullopt;
    if (!observable->storage_slot.has_value()) {
        throw CompilerError(std::format(
            "mate-dpi-codegen: observable '{}' has no assigned storage slot",
            observable->full_path));
    }
    return observable->storage_slot;
}

// Observable seeds: an internal observable bound to a source node (INPUT or
// CONST) is never computed by a node statement, so the evaluator copies its
// source into its storage slot on every run of the seed's region. Only emitted
// with observables on.
bool isSeedObservable(const RuntimeObservableMetadata& observable) {
    if (observable.kind != RuntimeObservableKind::Internal) return false;
    const DFGNode* node = observable.node;
    return node && (node->kind() == DFGOp::INPUT || node->kind() == DFGOp::CONST);
}

// Two-region evaluation (abi_native_internal.h, TWO-REGION EVALUATION). The
// OUTPUT region is the backward closure of every top output leaf node (through
// top inputs and flop Q, which are producer-less INPUT nodes), so it never
// reads a D-region value; the D region is every other node. A seed belongs to
// the OUTPUT region iff its source node does. Per runtime input id, which
// regions read it: the OUTPUT region directly (it is closed under
// predecessors); the D region TRANSITIVELY from its live results only -- its
// FlopD stores, and with observables on its internal observable stores and
// seeds (a D value reading an OUTPUT-region value is stale once an input of
// that value changes; a dead D node, e.g. an unobserved alias of a clock,
// changes nothing anyone reads). Both the evaluator
// (region split) and the glue (which input stores / level stores dirty which
// region) are generated from this one analysis.
struct EvalRegions {
    std::set<const DFGNode*> output_nodes;
    std::vector<bool> input_read_by_outputs;  // by RuntimeInputId
    std::vector<bool> input_read_by_d;
};

EvalRegions computeEvalRegions(const RtlRuntimeModel& model, bool emit_observables) {
    if (!model.top().dfg) {
        throw CompilerError("mate-dpi-codegen: top module has no DFG");
    }
    const auto& rt = model.metadata();
    auto closeBackward = [](std::vector<const DFGNode*> stack, std::set<const DFGNode*>& seen) {
        while (!stack.empty()) {
            const DFGNode* node = stack.back();
            stack.pop_back();
            if (!seen.insert(node).second) continue;
            DFGTraversal::forEachInput(node, [&](size_t, const DFGOutput& input) {
                stack.push_back(input.node);
            });
        }
    };
    EvalRegions regions;
    std::vector<const DFGNode*> roots;
    for (const auto& output : rt.output_leaves) {
        if (!output.node) {
            throw CompilerError(std::format(
                "mate-dpi-codegen: output leaf '{}' has no DFG node", output.leaf_name));
        }
        roots.push_back(output.node);
    }
    closeBackward(std::move(roots), regions.output_nodes);

    // Everything the D region's live results read: its FlopD-bound nodes and,
    // with observables on, its internal-observable-bound nodes (computed or
    // seeds), closed backward (through OUTPUT-region nodes).
    roots.clear();
    for (const auto& node : model.top().dfg->nodes) {
        if (regions.output_nodes.contains(node.get())) continue;
        if (storageIndexForObservable(model, node.get(), RuntimeObservableKind::FlopD) ||
            (emit_observables && storageIndexForObservable(model, node.get(), RuntimeObservableKind::Internal))) {
            roots.push_back(node.get());
        }
    }
    std::set<const DFGNode*> d_reads;
    closeBackward(std::move(roots), d_reads);

    auto markInputs = [&](const std::set<const DFGNode*>& nodes, std::vector<bool>& read) {
        read.assign(rt.input_leaves.size(), false);
        for (const DFGNode* node : nodes) {
            if (node->kind() != DFGOp::INPUT) continue;
            if (const auto* input = findInputForNode(rt, node)) read.at(input->id.value) = true;
        }
    };
    markInputs(regions.output_nodes, regions.input_read_by_outputs);
    markInputs(d_reads, regions.input_read_by_d);
    return regions;
}

void validateDpiSupportedPort(const ModuleNode& node) {
    if (node.binding.aggregate_leaves.empty()) {
        throw CompilerError(std::format(
            "mate-dpi-codegen: top port '{}' has no runtime leaves",
            node.name));
    }
    if (node.type.kind != TypeKind::Integer &&
        node.type.kind != TypeKind::Enum &&
        node.type.kind != TypeKind::Struct) {
        throw CompilerError(std::format(
            "mate-dpi-codegen: top port '{}' has unsupported type", node.name));
    }
    for (const auto& leaf : node.binding.aggregate_leaves) {
        if ((leaf.leaf_type.kind != TypeKind::Integer &&
             leaf.leaf_type.kind != TypeKind::Enum) ||
            leaf.leaf_type.width <= 0 ||
            leaf.leaf_type.isAggregate()) {
            throw CompilerError(std::format(
                "mate-dpi-codegen: top port leaf '{}' has unsupported type",
                leaf.name));
        }
    }
}

std::optional<std::string> svTypeNameForPort(const PortTypeNames& port_type_names, const ModuleNode& node) {
    if (node.type.kind != TypeKind::Enum && node.type.kind != TypeKind::Struct) {
        return std::nullopt;
    }
    auto it = port_type_names.find(node.name);
    if (it == port_type_names.end()) {
        throw CompilerError(std::format(
            "mate-dpi-codegen: top port '{}' has no externally referenceable SystemVerilog type",
            node.name));
    }
    return it->second;
}

// Bit range [high, low] of each leaf of an external packed-struct port. Leaves
// are flattened in declaration order, which in a packed struct is MSB-first,
// so the ranges follow from the leaf widths alone. Scalar and vector ports
// have no ranges (they connect leaf-for-port).
std::vector<std::pair<int, int>> externalPortLeafRanges(const ModuleNode& node,
                                                        const std::string& path) {
    if (!node.type.isStruct()) return {};
    if (!node.type.isPackedStruct()) {
        throw CompilerError(std::format(
            "mate-dpi-codegen: external instance '{}' port '{}' is an unpacked struct",
            path, node.name));
    }
    std::vector<std::pair<int, int>> ranges;
    int high = node.type.width - 1;
    for (const auto& leaf : node.binding.aggregate_leaves) {
        const int width = leaf.leaf_type.width;
        if (width <= 0) {
            throw CompilerError(std::format(
                "mate-dpi-codegen: external instance '{}' port '{}' leaf '{}' has no width",
                path, node.name, leaf.name));
        }
        ranges.emplace_back(high, high - width + 1);
        high -= width;
    }
    if (high != -1) {
        throw CompilerError(std::format(
            "mate-dpi-codegen: external instance '{}' port '{}': leaf widths do not add up "
            "to the port width {}", path, node.name, node.type.width));
    }
    return ranges;
}

// Point a leaf net at its range of the port's packed bundle net.
void bundleExternalNet(ExternalPortNet& net, const ModuleNode& node, const std::string& path,
                       const std::vector<std::pair<int, int>>& ranges, size_t leaf_index) {
    if (ranges.empty()) return;
    net.bundle_net = leafIdentifier(path + "." + node.name);
    net.bundle_width = node.type.width;
    net.bundle_high = ranges[leaf_index].first;
    net.bundle_low = ranges[leaf_index].second;
}

// Append synthetic ports for every external module instance, and record how the
// generated wrapper must instantiate and wire each one.
//
// Direction is reversed relative to the external module's own declaration: its
// output ports are producer-less sources, so they become model INPUTS; its
// input ports are sinks driven by mate, so they become model OUTPUTS. Clock and
// reset ports driven straight by a top pin are excluded from the DPI surface
// entirely and wired with a continuous assign instead.
bool isRuntimeClockSource(const MateIRRuntimeMetadata& metadata, RuntimeInputId id) {
    for (const auto& clock : metadata.clocks) {
        if (clock.source_input == id) return true;
    }
    return false;
}

void collectExternalPorts(const RtlRuntimeModel& model, ModelPorts& ports) {
    const auto& metadata = model.metadata();

    // Top clock/reset input leaves, for pass-through detection.
    std::map<const DFGNode*, std::string> clockResetLeafName;
    for (const auto& input : metadata.input_leaves) {
        if (input.kind == RuntimeInputKind::Clock || input.kind == RuntimeInputKind::Reset) {
            if (input.node) clockResetLeafName[input.node] = input.leaf_name;
        }
    }
    // Looks through plain named-wire aliases; twin of externalSinkDriver in
    // runtime_metadata.cpp.
    auto sinkDriver = [&clockResetLeafName](const DFGNode* sink) -> const DFGNode* {
        const DFGNode* driver = sink;
        std::set<const DFGNode*> visited;
        for (;;) {
            if (clockResetLeafName.contains(driver)) return driver;
            if (!visited.insert(driver).second) {
                throw CompilerError(std::format(
                    "DPI codegen: internal error: alias cycle while resolving the driver of "
                    "external sink '{}'", sink->name));
            }
            const DFGNode* next = nullptr;
            size_t count = 0;
            DFGTraversal::forEachInput(driver, [&](size_t, const DFGOutput& in) {
                if (!next) next = in.node;
                ++count;
            });
            if (driver != sink) {
                if (driver->kind() != DFGOp::SIGNAL || count != 1) return driver;
            } else if (count == 0) {
                return nullptr;
            }
            driver = next;
        }
    };

    std::function<void(const Module&, const std::string&)> walk =
        [&](const Module& module, const std::string& path) {
            if (module.external) {
                ExternalInstance instance{
                    .instance_name = path,
                    .sv_instance_name = sanitizeIdentifier(path),
                    .module_type = module.name,
                    .parameters = {},
                    .ports = {},
                };
                for (const auto& param : module.parameters) {
                    auto value = param.value.asInt64();
                    if (!value) {
                        throw CompilerError(std::format(
                            "mate-dpi-codegen: external instance '{}' parameter '{}' has a "
                            "non-integer value and cannot be re-emitted",
                            path, param.name));
                    }
                    instance.parameters.emplace_back(param.name, *value);
                }

                // Output ports -> model inputs.
                forEachOutputNode(module, [&](const ModuleNode& node) {
                    const size_t index = ports.inputs.size();
                    Port port{
                        .name = path + "." + node.name,
                        .type = node.type,
                        .sv_type_name = std::nullopt,
                        .leaves = {},
                        .input_kind = RuntimeInputKind::Async,
                        .clock_domain = std::nullopt,
                        .reset_domain = std::nullopt,
                        .external = true,
                    };
                    const auto ranges = externalPortLeafRanges(node, path);
                    for (size_t leaf_pos = 0; leaf_pos < node.binding.aggregate_leaves.size();
                         ++leaf_pos) {
                        const auto& leaf = node.binding.aggregate_leaves[leaf_pos];
                        const std::string leaf_name = path + "." + leaf.name;
                        const auto* input = metadata.findInput(leaf_name);
                        if (!input) {
                            throw CompilerError(std::format(
                                "mate-dpi-codegen: runtime metadata is missing external "
                                "boundary input '{}'", leaf_name));
                        }
                        const std::string net_name = leafIdentifier(leaf_name);
                        port.input_kind = input->kind;
                        port.clock_domain = input->clock_domain;
                        port.leaves.push_back(PortLeaf{
                            .port_name = port.name,
                            .leaf_name = leaf_name,
                            .type = leaf.leaf_type,
                            .path = {},
                            .input_kind = input->kind,
                            .clock_domain = input->clock_domain,
                            .reset_domain = std::nullopt,
                            .external = true,
                            .net_name = net_name,
                        });
                        const LeafIndex leaf_index{
                            .port = index, .leaf = port.leaves.size() - 1};
                        if (input->kind == RuntimeInputKind::Clock &&
                                isRuntimeClockSource(metadata, input->id)) {
                            // An external output that sources a clock domain is a
                            // wrapper clock exactly like a top clock pin. A
                            // Clock-kind output sourcing NO domain (an
                            // outputed_at carrier) stays a plain async input:
                            // its flops commit on the input clock.
                            if (node.binding.aggregate_leaves.size() != 1) {
                                throw CompilerError(std::format(
                                    "mate-dpi-codegen: external clock output '{}' must be scalar",
                                    port.name));
                            }
                            ports.clocks.push_back(index);
                        } else if (input->kind == RuntimeInputKind::Sync) {
                            ports.sync_inputs.push_back(leaf_index);
                        } else {
                            ports.async_inputs.push_back(leaf_index);
                        }
                        instance.ports.push_back(ExternalPortNet{
                            .port_name = node.name,
                            .net_name = net_name,
                            .type = leaf.leaf_type,
                            .is_input = false,
                            .passthrough_source = std::nullopt,
                        });
                        bundleExternalNet(instance.ports.back(), node, path, ranges, leaf_pos);
                    }
                    ports.inputs.push_back(std::move(port));
                });

                // Input ports -> model outputs, except pass-through clock/reset.
                forEachInputNode(module, [&](const ModuleNode& node) {
                    Port port{
                        .name = path + "." + node.name,
                        .type = node.type,
                        .sv_type_name = std::nullopt,
                        .leaves = {},
                        .input_kind = RuntimeInputKind::Async,
                        .clock_domain = std::nullopt,
                        .reset_domain = std::nullopt,
                        .external = true,
                    };
                    const auto ranges = externalPortLeafRanges(node, path);
                    for (size_t leaf_pos = 0; leaf_pos < node.binding.aggregate_leaves.size();
                         ++leaf_pos) {
                        const auto& leaf = node.binding.aggregate_leaves[leaf_pos];
                        const std::string leaf_name = path + "." + leaf.name;
                        const std::string net_name = leafIdentifier(leaf_name);

                        auto passthrough = clockResetLeafName.find(sinkDriver(leaf.leaf));
                        if (passthrough != clockResetLeafName.end()) {
                            instance.ports.push_back(ExternalPortNet{
                                .port_name = node.name,
                                .net_name = net_name,
                                .type = leaf.leaf_type,
                                .is_input = true,
                                .passthrough_source = leafIdentifier(passthrough->second),
                            });
                            bundleExternalNet(instance.ports.back(), node, path, ranges,
                                              leaf_pos);
                            continue;
                        }

                        const auto* output = metadata.findOutput(leaf_name);
                        if (!output) {
                            throw CompilerError(std::format(
                                "mate-dpi-codegen: runtime metadata is missing external "
                                "boundary output '{}'", leaf_name));
                        }
                        port.leaves.push_back(PortLeaf{
                            .port_name = port.name,
                            .leaf_name = leaf_name,
                            .type = leaf.leaf_type,
                            .path = {},
                            .input_kind = RuntimeInputKind::Async,
                            .clock_domain = std::nullopt,
                            .reset_domain = std::nullopt,
                            .external = true,
                            .net_name = net_name,
                        });
                        instance.ports.push_back(ExternalPortNet{
                            .port_name = node.name,
                            .net_name = net_name,
                            .type = leaf.leaf_type,
                            .is_input = true,
                            .passthrough_source = std::nullopt,
                        });
                        bundleExternalNet(instance.ports.back(), node, path, ranges, leaf_pos);
                    }
                    if (!port.leaves.empty()) ports.outputs.push_back(std::move(port));
                });

                ports.external_instances.push_back(std::move(instance));
            }

            for (const auto& sub : module.hierarchyInstantiation) {
                walk(sub, path.empty() ? sub.instance_name : path + "." + sub.instance_name);
            }
        };

    walk(model.top(), "");
}

ModelPorts collectPorts(const RtlRuntimeModel& model, const PortTypeNames& port_type_names) {
    ModelPorts ports;
    const auto& top = model.top();
    const auto& metadata = model.metadata();

    forEachInputNode(top, [&](const ModuleNode& node) {
        validateDpiSupportedPort(node);
        const size_t index = ports.inputs.size();
        Port port{
            .name = node.name,
            .type = node.type,
            .sv_type_name = svTypeNameForPort(port_type_names, node),
            .leaves = {},
            .input_kind = RuntimeInputKind::Async,
            .clock_domain = std::nullopt,
            .reset_domain = std::nullopt,
        };
        for (const auto& leaf : node.binding.aggregate_leaves) {
            const auto* input = metadata.findInput(leaf.name);
            if (!input) {
                throw CompilerError(std::format(
                    "mate-dpi-codegen: runtime metadata is missing input '{}'", leaf.name));
            }
            if (input->port_name != node.name || input->leaf_name != leaf.name) {
                throw CompilerError(std::format(
                    "mate-dpi-codegen: input leaf '{}' is not a direct top-level leaf",
                    leaf.name));
            }
            if (input->type.width != leaf.leaf_type.width) {
                throw CompilerError(std::format(
                    "mate-dpi-codegen: input leaf '{}' type width mismatch", leaf.name));
            }
            if (port.leaves.empty()) {
                port.input_kind = input->kind;
                port.clock_domain = input->clock_domain;
                port.reset_domain = input->reset_domain;
            } else if (port.input_kind != input->kind ||
                       port.clock_domain != input->clock_domain ||
                       port.reset_domain != input->reset_domain) {
                throw CompilerError(std::format(
                    "mate-dpi-codegen: input '{}' leaves have inconsistent runtime classification",
                    node.name));
            }
            port.leaves.push_back(PortLeaf{
                .port_name = node.name,
                .leaf_name = leaf.name,
                .type = leaf.leaf_type,
                .path = leaf.path,
                .input_kind = input->kind,
                .clock_domain = input->clock_domain,
                .reset_domain = input->reset_domain,
            });
        }
        ports.inputs.push_back(std::move(port));
        if (ports.inputs.back().input_kind == RuntimeInputKind::Clock) {
            if (ports.inputs.back().leaves.size() != 1) {
                throw CompilerError(std::format(
                    "mate-dpi-codegen: clock input '{}' must be scalar", node.name));
            }
            ports.clocks.push_back(index);
        } else if (ports.inputs.back().input_kind == RuntimeInputKind::Reset) {
            if (ports.inputs.back().leaves.size() != 1) {
                throw CompilerError(std::format(
                    "mate-dpi-codegen: reset input '{}' must be scalar", node.name));
            }
            ports.resets.push_back(index);
        } else {
            for (size_t leaf_index = 0; leaf_index < ports.inputs.back().leaves.size(); ++leaf_index) {
                LeafIndex ref{.port = index, .leaf = leaf_index};
                if (ports.inputs.back().input_kind == RuntimeInputKind::Async)
                    ports.async_inputs.push_back(ref);
                else if (ports.inputs.back().input_kind == RuntimeInputKind::Sync)
                    ports.sync_inputs.push_back(ref);
            }
        }
    });

    forEachOutputNode(top, [&](const ModuleNode& node) {
        validateDpiSupportedPort(node);
        Port port{
            .name = node.name,
            .type = node.type,
            .sv_type_name = svTypeNameForPort(port_type_names, node),
            .leaves = {},
            .input_kind = RuntimeInputKind::Async,
            .clock_domain = std::nullopt,
            .reset_domain = std::nullopt,
        };
        for (const auto& leaf : node.binding.aggregate_leaves) {
            const auto* output = metadata.findOutput(leaf.name);
            if (!output) {
                throw CompilerError(std::format(
                    "mate-dpi-codegen: runtime metadata is missing output '{}'", leaf.name));
            }
            if (output->port_name != node.name || output->leaf_name != leaf.name) {
                throw CompilerError(std::format(
                    "mate-dpi-codegen: output leaf '{}' is not a direct top-level leaf",
                    leaf.name));
            }
            if (output->type.width != leaf.leaf_type.width) {
                throw CompilerError(std::format(
                    "mate-dpi-codegen: output leaf '{}' type width mismatch", leaf.name));
            }
            port.leaves.push_back(PortLeaf{
                .port_name = node.name,
                .leaf_name = leaf.name,
                .type = leaf.leaf_type,
                .path = leaf.path,
                .input_kind = RuntimeInputKind::Async,
                .clock_domain = std::nullopt,
                .reset_domain = std::nullopt,
            });
        }
        ports.outputs.push_back(std::move(port));
    });

    collectExternalPorts(model, ports);

    if (ports.clocks.empty()) {
        throw CompilerError("mate-dpi-codegen: supported DPI shape requires at least one clock input");
    }

    // Every runtime clock must be observed by exactly the wrapper clock whose
    // leaf is its source; a silent miss would leave its flops never committed.
    for (const auto& clock : metadata.clocks) {
        const std::string& source_leaf = metadata.input_leaves.at(clock.source_input.value).leaf_name;
        bool matched = false;
        for (size_t index : ports.clocks) {
            if (ports.inputs[index].leaves.front().leaf_name == source_leaf) matched = true;
        }
        if (!matched) {
            throw CompilerError(std::format(
                "mate-dpi-codegen: clock domain '{}' (source '{}') matches no wrapper clock",
                clock.display_name, source_leaf));
        }
    }
    return ports;
}

const PortLeaf& inputLeaf(const ModelPorts& ports, LeafIndex index) {
    return ports.inputs[index.port].leaves.at(index.leaf);
}

const PortLeaf& outputLeaf(const ModelPorts& ports, LeafIndex index) {
    return ports.outputs[index.port].leaves.at(index.leaf);
}

std::vector<LeafIndex> allInputLeaves(const ModelPorts& ports) {
    std::vector<LeafIndex> result;
    for (size_t port_index = 0; port_index < ports.inputs.size(); ++port_index) {
        for (size_t leaf_index = 0; leaf_index < ports.inputs[port_index].leaves.size(); ++leaf_index) {
            result.push_back(LeafIndex{.port = port_index, .leaf = leaf_index});
        }
    }
    return result;
}

std::vector<LeafIndex> allOutputLeaves(const ModelPorts& ports) {
    std::vector<LeafIndex> result;
    for (size_t port_index = 0; port_index < ports.outputs.size(); ++port_index) {
        for (size_t leaf_index = 0; leaf_index < ports.outputs[port_index].leaves.size(); ++leaf_index) {
            result.push_back(LeafIndex{.port = port_index, .leaf = leaf_index});
        }
    }
    return result;
}

std::string edgeName(edge_t edge) {
    return edge == POSEDGE ? "posedge" : "negedge";
}

std::string clockHandleIdentifier(const MateIRRuntimeMetadata& metadata,
                                  const RuntimeClockMetadata& clock) {
    const auto& source = metadata.input_leaves.at(clock.source_input.value);
    return leafIdentifier(source.leaf_name) + "_" + edgeName(clock.edge);
}

std::vector<const RuntimeClockMetadata*> runtimeClocksForPort(
        const RtlRuntimeModel& model,
        const Port& port) {
    if (port.leaves.size() != 1) {
        throw CompilerError(std::format(
            "mate-dpi-codegen: clock input '{}' must be scalar", port.name));
    }
    const std::string& source_leaf = port.leaves.front().leaf_name;
    std::vector<const RuntimeClockMetadata*> result;
    for (const auto& clock : model.metadata().clocks) {
        const auto& source = model.metadata().input_leaves.at(clock.source_input.value);
        if (source.leaf_name == source_leaf) result.push_back(&clock);
    }
    return result;
}

const RuntimeResetMetadata& runtimeResetForPort(const RtlRuntimeModel& model, const Port& port) {
    const std::string& source_leaf = port.leaves.front().leaf_name;
    for (const auto& reset : model.metadata().resets) {
        const auto& source = model.metadata().input_leaves.at(reset.source_input.value);
        if (source.leaf_name == source_leaf) return reset;
    }
    throw CompilerError(std::format(
        "mate-dpi-codegen: reset '{}' has no runtime reset domain", port.name));
}

// DFG node backing a clock/reset port's source signal, for reachability
// questions about the signal itself (see rejectClockResetReachingOutput).
const DFGNode* clockSourceNode(const RtlRuntimeModel& model, const Port& port) {
    const auto clocks = runtimeClocksForPort(model, port);
    if (clocks.empty()) {
        throw CompilerError(std::format(
            "mate-dpi-codegen: clock '{}' has no runtime clock domain", port.name));
    }
    return model.metadata().input_leaves.at(clocks.front()->source_input.value).node;
}

const DFGNode* resetSourceNode(const RtlRuntimeModel& model, const Port& port) {
    return model.metadata()
        .input_leaves.at(runtimeResetForPort(model, port).source_input.value)
        .node;
}

const RuntimeClockMetadata& runtimeClockForPortEdge(
        const RtlRuntimeModel& model,
        const Port& port,
        edge_t edge) {
    const auto clocks = runtimeClocksForPort(model, port);
    const RuntimeClockMetadata* fallback = nullptr;
    const RuntimeClockMetadata* match = nullptr;
    for (const RuntimeClockMetadata* clock : clocks) {
        if (!fallback) fallback = clock;
        if (clock->edge != edge) continue;
        if (match) {
            throw CompilerError(std::format(
                "mate-dpi-codegen: clock input '{}' has multiple {} domains",
                port.name, edgeName(edge)));
        }
        match = clock;
    }
    if (match) return *match;
    if (fallback) return *fallback;
    throw CompilerError(std::format(
        "mate-dpi-codegen: clock '{}' has no runtime clock domain", port.name));
}

// One wrapper comb process (one always_comb, one DPI call). It is the sole
// writer of every leaf of its output ports and is sensitive to exactly the data
// inputs in `input_leaves` (plus the gen vector and `initialized`). Purely
// registered outputs have no input support: they only change when a deferred
// commit lands, i.e. when a gen counter changes. Flop boundaries need no special casing:
// flop Q sources are producer-less INPUT nodes, so backward reachability from an
// output stops there.
struct WrapperOutputGroup {
    std::vector<size_t> output_ports;      // indices into ModelPorts::outputs
    std::vector<LeafIndex> output_leaves;  // every leaf of those ports
    std::vector<LeafIndex> input_leaves;   // data-input leaves reaching any of them
};

// Output PORTS (never split: an always_comb variable has one writer) grouped by
// identical data-input support. External-instance sink nets are ports too.
struct WrapperCombAnalysis {
    std::vector<WrapperOutputGroup> groups;
};

// Clock/reset source signals are NOT supported on the datapath: the wrapper's
// single output process is woken by the gen counters and the cone (data) inputs only,
// so an output that depended on a clock/reset level would never refresh when
// that signal toggles. The frontend already rejects this; this is the second
// line of defence and throws instead of generating a wrapper that is silently
// wrong.
using DfgUserMap = std::map<const DFGNode*, std::vector<const DFGNode*>>;

DfgUserMap buildDfgUserMap(const RtlRuntimeModel& model) {
    if (!model.top().dfg) {
        throw CompilerError("mate-dpi-codegen: top module has no DFG");
    }
    DfgUserMap users;
    for (const auto& node : model.top().dfg->nodes) {
        DFGTraversal::forEachInput(node.get(), [&](size_t, const DFGOutput& input) {
            users[input.node].push_back(node.get());
        });
    }
    return users;
}

// Every node forward-reachable from `source` (including it).
std::set<const DFGNode*> forwardReachable(const DfgUserMap& users, const DFGNode* source) {
    std::set<const DFGNode*> seen;
    std::vector<const DFGNode*> stack{source};
    while (!stack.empty()) {
        const DFGNode* node = stack.back();
        stack.pop_back();
        if (!seen.insert(node).second) continue;
        if (auto it = users.find(node); it != users.end()) {
            for (const DFGNode* user : it->second) stack.push_back(user);
        }
    }
    return seen;
}

void rejectClockResetReachingOutput(const ModelPorts& ports, const RtlRuntimeModel& model) {
    const auto users = buildDfgUserMap(model);
    auto check = [&](const Port& port, const DFGNode* source, const char* kind) {
        if (!source) return;
        const auto reach = forwardReachable(users, source);
        for (const auto& output : model.metadata().output_leaves) {
            if (output.node && reach.contains(output.node)) {
                throw CompilerError(std::format(
                    "mate-dpi-codegen: {} '{}' reaches output leaf '{}' combinationally; "
                    "clock/reset signals on the datapath are not supported by the DPI wrapper",
                    kind, port.name, output.leaf_name));
            }
        }
    };
    for (size_t index : ports.clocks) {
        check(ports.inputs[index], clockSourceNode(model, ports.inputs[index]), "clock");
    }
    for (size_t index : ports.resets) {
        check(ports.inputs[index], resetSourceNode(model, ports.inputs[index]), "reset");
    }
}

WrapperCombAnalysis analyzeWrapperCombDependence(const ModelPorts& ports,
                                                 const RtlRuntimeModel& model) {
    if (!model.top().dfg) {
        throw CompilerError("mate-dpi-codegen: top module has no DFG");
    }

    std::vector<LeafIndex> data_inputs;
    data_inputs.insert(data_inputs.end(), ports.async_inputs.begin(), ports.async_inputs.end());
    data_inputs.insert(data_inputs.end(), ports.sync_inputs.begin(), ports.sync_inputs.end());
    std::map<const DFGNode*, size_t> data_input_by_node;  // node -> position in data_inputs
    for (size_t pos = 0; pos < data_inputs.size(); ++pos) {
        const auto& leaf = inputLeaf(ports, data_inputs[pos]);
        const auto* input = model.metadata().findInput(leaf.leaf_name);
        if (!input || !input->node) {
            throw CompilerError(std::format(
                "mate-dpi-codegen: data input leaf '{}' has no runtime input node",
                leaf.leaf_name));
        }
        if (!data_input_by_node.emplace(input->node, pos).second) {
            throw CompilerError(std::format(
                "mate-dpi-codegen: data input leaf '{}' shares its runtime input node with "
                "another data input leaf", leaf.leaf_name));
        }
    }

    WrapperCombAnalysis result;
    std::map<std::vector<size_t>, size_t> group_by_support;
    for (size_t port_index = 0; port_index < ports.outputs.size(); ++port_index) {
        const auto& port = ports.outputs[port_index];
        // Backward reachability from every leaf of the port, jointly.
        std::set<size_t> support;
        std::set<const DFGNode*> seen;
        std::vector<const DFGNode*> stack;
        for (const auto& leaf : port.leaves) {
            const auto* output = model.metadata().findOutput(leaf.leaf_name);
            if (!output) {
                throw CompilerError(std::format(
                    "mate-dpi-codegen: output leaf '{}' has no runtime metadata", leaf.leaf_name));
            }
            if (!output->node) {
                throw CompilerError(std::format(
                    "mate-dpi-codegen: output leaf '{}' has no DFG node", leaf.leaf_name));
            }
            stack.push_back(output->node);
        }
        while (!stack.empty()) {
            const DFGNode* node = stack.back();
            stack.pop_back();
            if (!seen.insert(node).second) continue;
            if (auto it = data_input_by_node.find(node); it != data_input_by_node.end()) {
                support.insert(it->second);
            }
            DFGTraversal::forEachInput(node, [&](size_t, const DFGOutput& input) {
                stack.push_back(input.node);
            });
        }
        const std::vector<size_t> key(support.begin(), support.end());
        auto [it, inserted] = group_by_support.try_emplace(key, result.groups.size());
        if (inserted) {
            WrapperOutputGroup group;
            for (size_t pos : key) group.input_leaves.push_back(data_inputs[pos]);
            result.groups.push_back(std::move(group));
        }
        auto& group = result.groups[it->second];
        group.output_ports.push_back(port_index);
        for (size_t leaf = 0; leaf < port.leaves.size(); ++leaf) {
            group.output_leaves.push_back(LeafIndex{.port = port_index, .leaf = leaf});
        }
    }

    // Every output leaf is written by exactly one group.
    std::set<std::pair<size_t, size_t>> assigned;
    for (const auto& group : result.groups) {
        for (LeafIndex leaf : group.output_leaves) {
            if (!assigned.insert({leaf.port, leaf.leaf}).second) {
                throw CompilerError(std::format(
                    "mate-dpi-codegen: output leaf '{}' assigned to two comb groups",
                    outputLeaf(ports, leaf).leaf_name));
            }
        }
    }
    if (assigned.size() != allOutputLeaves(ports).size()) {
        throw CompilerError("mate-dpi-codegen: an output leaf is in no comb group");
    }
    return result;
}

// One wrapper edge process per (clock/reset signal, edge). A process that
// commits (a clock's active edge, a reset's active edge) owns generation
// counter gen_<gen_index>, written only by that process; the others have
// gen_index -1. Both the C glue and the SV wrapper derive the numbering here.
struct EdgeProcess {
    bool is_clock = false;
    size_t port_index = 0;
    edge_t edge = POSEDGE;
    bool commits = false;
    int gen_index = -1;
};

std::vector<EdgeProcess> collectEdgeProcesses(const ModelPorts& ports, const RtlRuntimeModel& model) {
    std::vector<EdgeProcess> result;
    int next_gen = 0;
    for (size_t index : ports.clocks) {
        for (edge_t edge : {POSEDGE, NEGEDGE}) {
            const bool commits = runtimeClockForPortEdge(model, ports.inputs[index], edge).edge == edge;
            result.push_back({true, index, edge, commits, commits ? next_gen++ : -1});
        }
    }
    for (size_t index : ports.resets) {
        const edge_t active_edge = runtimeResetForPort(model, ports.inputs[index]).active_edge;
        for (edge_t edge : {POSEDGE, NEGEDGE}) {
            const bool commits = edge == active_edge;
            result.push_back({false, index, edge, commits, commits ? next_gen++ : -1});
        }
    }
    return result;
}

size_t countGens(const std::vector<EdgeProcess>& processes) {
    size_t n = 0;
    for (const auto& p : processes) n += p.commits ? 1 : 0;
    return n;
}

// Data-input leaves that reach no comb cone (they only feed flop D). Nothing
// applies them between edges, so while tracing the wrapper records them itself.
std::vector<LeafIndex> traceOnlyInputs(const WrapperCombAnalysis& analysis,
                                       const std::vector<LeafIndex>& data_inputs) {
    std::set<std::pair<size_t, size_t>> in_cone;
    for (const auto& group : analysis.groups) {
        for (LeafIndex leaf : group.input_leaves) in_cone.insert({leaf.port, leaf.leaf});
    }
    std::vector<LeafIndex> result;
    for (LeafIndex leaf : data_inputs) {
        if (!in_cone.contains({leaf.port, leaf.leaf})) result.push_back(leaf);
    }
    return result;
}


// Packed-lane layout of a list of leaves crossing DPI as ONE packed vector,
// densely bit-packed: leaf j occupies bits [bit[j], bit[j] + width) (leaf 0 at
// bit 0, no padding), so the vector is exactly total_bits wide and every bit
// belongs to exactly one leaf. Dense packing keeps most groups at <= 64 bits,
// which Verilator passes as a scalar instead of a wide-vector temp copy.
struct LaneLayout {
    std::vector<int> bit;
    int total_bits = 0;
    // 32-bit svBitVecVal / svLogicVecVal words of the vector.
    int dpiWords() const { return (total_bits + 31) / 32; }
};

LaneLayout laneLayout(const std::vector<const PortLeaf*>& leaves) {
    LaneLayout layout;
    for (const PortLeaf* leaf : leaves) {
        if (leaf->type.width <= 0) {
            throw CompilerError(std::format("mate-dpi-codegen: DPI leaf '{}' has invalid width {}",
                                            leaf->leaf_name, leaf->type.width));
        }
        layout.bit.push_back(layout.total_bits);
        layout.total_bits += leaf->type.width;
    }
    return layout;
}

std::vector<const PortLeaf*> inputLeafPtrs(const ModelPorts& ports, const std::vector<LeafIndex>& indices) {
    std::vector<const PortLeaf*> leaves;
    for (LeafIndex index : indices) leaves.push_back(&inputLeaf(ports, index));
    return leaves;
}

std::vector<const PortLeaf*> outputLeafPtrs(const ModelPorts& ports, const std::vector<LeafIndex>& indices) {
    std::vector<const PortLeaf*> leaves;
    for (LeafIndex index : indices) leaves.push_back(&outputLeaf(ports, index));
    return leaves;
}

// Mask of the valid bits of the top 32-bit DPI word of a total_bits-wide vector.
std::string topDpiWordMask(int total_bits) {
    const int used = total_bits % 32;
    if (used == 0) return "0xffffffffU";
    return std::format("0x{:x}U", (uint32_t{1} << used) - 1);
}

// Mask of the low n (1..64) bits of a 64-bit word.
std::string lowBitsMask(int n) {
    if (n >= 64) return "~uint64_t{0}";
    return std::format("0x{:x}ULL", (uint64_t{1} << n) - 1);
}

// SV packed-lane vector for input leaves: one concatenation, MSB lane first,
// densely packed (see LaneLayout).
std::string svLaneConcat(const ModelPorts& ports, const std::vector<LeafIndex>& indices,
                         std::string_view indent) {
    std::string text = "{";
    for (size_t i = indices.size(); i-- > 0;) {
        const auto& port = ports.inputs[indices[i].port];
        const auto& leaf = inputLeaf(ports, indices[i]);
        text += "\n" + std::string(indent) + "    ";
        text += svDpiInputSignal(port, leaf);
        if (i) text += ",";
    }
    return text + "}";
}

// C-side parameters / gen array for the generation counters, which cross DPI
// as separate int unsigned scalars gen_0..gen_{n-1}.
std::string cGensParams(size_t ngens) {
    std::string text;
    for (size_t i = 0; i < ngens; ++i) text += std::format(", unsigned int gen_{}", i);
    return text;
}
std::string cGensArray(size_t ngens) {
    if (!ngens) return "        const uint32_t* const gens = nullptr;\n";
    std::string text = "        const uint32_t gens[kGens] = {";
    for (size_t i = 0; i < ngens; ++i) text += std::format("{}gen_{}", i ? ", " : "", i);
    return text + "};\n";
}
// SV-side: the import's formals and the actual arguments at call sites.
std::string svGensFormals(size_t ngens) {
    std::string text;
    for (size_t i = 0; i < ngens; ++i) text += std::format(",\n        input int unsigned gen_{}", i);
    return text;
}
std::string svGensActuals(size_t ngens) {
    std::string text;
    for (size_t i = 0; i < ngens; ++i) text += std::format(", gen_{}", i);
    return text;
}

// Name stem of the fused per-edge entry point of an edge process.
std::string edgeFunctionStem(const ModelPorts& ports, const EdgeProcess& process) {
    return "edge_" + sanitizeIdentifier(ports.inputs[process.port_index].name) + "_" + edgeName(process.edge);
}

// The per-instance word buffer every generated function addresses at constant
// word offsets off one base pointer `m`: inputs | outputs | storage (observable,
// FlopD and FlopQ slots) | spill. Each region holds its slots in id / slot-index
// order, ceil(width / 64) words each. The ABI lays out the same buffer from the
// runtime metadata widths (mate_instance_create) and throws unless the region
// bases emitted here (metadata.word_layout) match.
struct NativeWordLayout {
    std::vector<size_t> input_offset;    // by RuntimeInputId
    std::vector<size_t> input_words;
    std::vector<size_t> output_offset;   // by RuntimeOutputId
    std::vector<size_t> output_words;
    std::vector<size_t> storage_offset;  // by storage slot index
    std::vector<size_t> storage_words;
    size_t output_base = 0;
    size_t storage_base = 0;
    size_t spill_base = 0;

    static std::string ptr(size_t offset) { return std::format("m + {}", offset); }
    std::string inputAt(size_t id) const { return ptr(input_offset.at(id)); }
    std::string outputAt(size_t id) const { return ptr(output_offset.at(id)); }
    std::string storageAt(size_t index) const { return ptr(storage_offset.at(index)); }
    std::string spillAt(size_t offset) const { return ptr(spill_base + offset); }
};

NativeWordLayout nativeWordLayout(const ModelPorts& ports, const RtlRuntimeModel& model) {
    const auto& rt = model.metadata();
    NativeWordLayout layout;
    size_t next = 0;
    auto place = [&](int width, std::vector<size_t>& offsets, std::vector<size_t>& words) {
        if (width <= 0) {
            throw CompilerError(std::format("mate-dpi-codegen: invalid slot width {} in the word layout", width));
        }
        const size_t n = static_cast<size_t>(wordops::wordCount(width));
        offsets.push_back(next);
        words.push_back(n);
        next += n;
    };
    // metadata.inputs / .outputs are emitted in allInputLeaves / allOutputLeaves
    // order while generated code indexes them by runtime id: the two must agree.
    const auto port_inputs = allInputLeaves(ports);
    if (port_inputs.size() != rt.input_leaves.size()) {
        throw CompilerError(std::format("[BUG] mate-dpi-codegen: {} input port leaves vs {} runtime inputs",
                                        port_inputs.size(), rt.input_leaves.size()));
    }
    for (size_t i = 0; i < rt.input_leaves.size(); ++i) {
        const auto& leaf = inputLeaf(ports, port_inputs[i]);
        const auto& input = rt.input_leaves[i];
        if (input.id.value != i || input.leaf_name != leaf.leaf_name || input.type.width != leaf.type.width) {
            throw CompilerError(std::format(
                "[BUG] mate-dpi-codegen: runtime input {} ('{}') does not match input port leaf '{}'",
                i, input.leaf_name, leaf.leaf_name));
        }
        place(input.type.width, layout.input_offset, layout.input_words);
    }
    layout.output_base = next;
    const auto port_outputs = allOutputLeaves(ports);
    if (port_outputs.size() != rt.output_leaves.size()) {
        throw CompilerError(std::format("[BUG] mate-dpi-codegen: {} output port leaves vs {} runtime outputs",
                                        port_outputs.size(), rt.output_leaves.size()));
    }
    for (size_t i = 0; i < rt.output_leaves.size(); ++i) {
        const auto& leaf = outputLeaf(ports, port_outputs[i]);
        const auto& output = rt.output_leaves[i];
        if (output.id.value != i || output.leaf_name != leaf.leaf_name || output.type.width != leaf.type.width) {
            throw CompilerError(std::format(
                "[BUG] mate-dpi-codegen: runtime output {} ('{}') does not match output port leaf '{}'",
                i, output.leaf_name, leaf.leaf_name));
        }
        place(output.type.width, layout.output_offset, layout.output_words);
    }
    layout.storage_base = next;
    for (RuntimeObservableId owner_id : rt.storage_slot_owner) {
        place(rt.observables.at(owner_id.value).type.width, layout.storage_offset, layout.storage_words);
    }
    layout.spill_base = next;
    return layout;
}

std::string makeCpp(const Config& config, const ModelPorts& ports, const RtlRuntimeModel& model) {
    std::ostringstream out;
    const auto edge_processes = collectEdgeProcesses(ports, model);
    const size_t ngens = countGens(edge_processes);
    const auto input_leaves = allInputLeaves(ports);
    const auto output_leaves = allOutputLeaves(ports);
    const WrapperCombAnalysis comb_analysis = analyzeWrapperCombDependence(ports, model);
    const NativeWordLayout word_layout = nativeWordLayout(ports, model);
    const EvalRegions regions = computeEvalRegions(model, config.emit_observables);
    const std::string& prefix = config.function_prefix;
    out << "#include \"abi/abi_native_internal.h\"\n";
    out << "#include \"abi/dpi_recorder.h\"\n";
    out << "#include \"abi/mate_model_abi.h\"\n";
    out << "#include \"svdpi.h\"\n";
    out << "#include \"tracer/tracer.h\"\n";
    out << "#include \"tracer/vcd_backend.h\"\n\n";
    out << "#include <array>\n";
    out << "#include <cstdint>\n";
    out << "#include <cstdio>\n";
    out << "#include <cstring>\n";
    out << "#include <cstdlib>\n";
    out << "#include <exception>\n";
    out << "#include <memory>\n";
    out << "#include <optional>\n";
    out << "#include <type_traits>\n";
    out << "#include <utility>\n\n";
    out << "namespace {\n\n";
    out << "namespace detail = mate::abi::detail;\n\n";
    for (size_t i = 0; i < input_leaves.size(); ++i) {
        const auto& leaf = inputLeaf(ports, input_leaves[i]);
        out << "constexpr size_t kInput_" << leafIdentifier(leaf.leaf_name)
            << " = " << i << ";\n";
    }
    for (size_t i = 0; i < output_leaves.size(); ++i) {
        const auto& leaf = outputLeaf(ports, output_leaves[i]);
        out << "constexpr size_t kOutput_" << leafIdentifier(leaf.leaf_name)
            << " = " << i << ";\n";
    }
    // Word offsets of the input / output leaves in the instance word buffer
    // (NativeWordLayout), checked against the instance at context creation.
    for (LeafIndex index : input_leaves) {
        const auto& leaf = inputLeaf(ports, index);
        const auto* input = model.metadata().findInput(leaf.leaf_name);
        if (!input) throw CompilerError(std::format("mate-dpi-codegen: no runtime input '{}'", leaf.leaf_name));
        out << "constexpr size_t kInputWord_" << leafIdentifier(leaf.leaf_name)
            << " = " << word_layout.input_offset.at(input->id.value) << ";\n";
    }
    for (LeafIndex index : output_leaves) {
        const auto& leaf = outputLeaf(ports, index);
        const auto* output = model.metadata().findOutput(leaf.leaf_name);
        if (!output) throw CompilerError(std::format("mate-dpi-codegen: no runtime output '{}'", leaf.leaf_name));
        out << "constexpr size_t kOutputWord_" << leafIdentifier(leaf.leaf_name)
            << " = " << word_layout.output_offset.at(output->id.value) << ";\n";
    }
    for (const auto& clock : model.metadata().clocks) {
        out << "constexpr size_t kClock_" << clockHandleIdentifier(model.metadata(), clock)
            << " = " << clock.id.value << ";\n";
    }
    for (size_t i = 0; i < ports.resets.size(); ++i) {
        const auto& reset = ports.inputs[ports.resets[i]];
        out << "constexpr size_t kReset_" << leafIdentifier(reset.leaves.front().leaf_name)
            << " = " << i << ";\n";
    }
    out << "constexpr size_t kGens = " << ngens << ";\n";
    out << "constexpr std::array<const char*, " << input_leaves.size() << "> kInputName = {";
    for (size_t i = 0; i < input_leaves.size(); ++i) {
        out << (i ? ", " : "") << cppString(inputLeaf(ports, input_leaves[i]).leaf_name);
    }
    out << "};\n";
    out << "\n";
    out << "[[noreturn]] void failDpiCall(const char* function_name, const char* message) {\n";
    out << "    std::fprintf(stderr, \"Mate DPI fatal in %s: %s\\n\", function_name, message ? message : \"unknown error\");\n";
    out << "    std::fflush(stderr);\n";
    out << "    mate::abi::Recorder::flushAll();\n";
    out << "    std::abort();\n";
    out << "}\n\n";
    out << "void check(MateStatusCode code, const MateStatus& status, const char* function_name) {\n";
    out << "    if (code != MATE_STATUS_OK) failDpiCall(function_name, status.message);\n";
    out << "}\n\n";
    out << "int32_t checkedHandle(int32_t id, const char* kind, const char* name) {\n";
    out << "    if (id >= 0) return id;\n";
    out << "    std::fprintf(stderr, \"Mate DPI fatal: %s '%s' was not found\\n\", kind, name);\n";
    out << "    std::fflush(stderr);\n";
    out << "    std::abort();\n";
    out << "}\n\n";
    // Per-leaf packing: only init_values (once per simulation) uses it.
    out << "uint64_t packScalarInput(const char* name, svLogic value) {\n";
    out << "    if (value == sv_0) return 0;\n";
    out << "    if (value == sv_1) return 1;\n";
    out << "    std::fprintf(stderr, \"Mate DPI fatal: input '%s' received unsupported 4-state scalar value %d\\n\", name, static_cast<int>(value));\n";
    out << "    std::fflush(stderr);\n";
    out << "    std::abort();\n";
    out << "}\n\n";
    out << "template <int Width>\n";
    out << "void packVectorInput(const char* name, const svLogicVecVal* value, std::array<uint64_t, (Width + 63) / 64>& out) {\n";
    out << "    if (!value) failDpiCall(\"packVectorInput\", \"null input vector pointer\");\n";
    out << "    out.fill(0);\n";
    out << "    constexpr int kSvWords = (Width + 31) / 32;\n";
    out << "    for (int word = 0; word < kSvWords; ++word) {\n";
    out << "        if (value[word].bval != 0) {\n";
    out << "            std::fprintf(stderr, \"Mate DPI fatal: input '%s' received unsupported 4-state bits in word %d\\n\", name, word);\n";
    out << "            std::fflush(stderr);\n";
    out << "            std::abort();\n";
    out << "        }\n";
    out << "        const uint32_t aval = value[word].aval;\n";
    out << "        for (int bit = 0; bit < 32; ++bit) {\n";
    out << "            const int global_bit = word * 32 + bit;\n";
    out << "            if (global_bit >= Width) break;\n";
    out << "            if (((aval >> bit) & 1U) != 0) out[global_bit / 64] |= uint64_t{1} << (global_bit % 64);\n";
    out << "        }\n";
    out << "    }\n";
    out << "}\n\n";
    // Packed-lane marshalling (see LaneLayout in the generator): every packed
    // DPI vector is densely bit-packed, one lane per leaf. Per vector the glue
    // gets straight-line generated code with compile-time bit offsets (apply_*
    // for inputs, gather_* for outputs) built on the helpers below, plus a Lane
    // table (leaf, first bit, width) that only the cold 4-state check reads.
    out << R"MATE(struct Lane {
    uint32_t leaf;
    uint32_t bit;
    uint32_t width;
};

inline uint32_t dpiWord(const svBitVecVal* v, unsigned i) { return v[i]; }
inline uint32_t dpiWord(const svLogicVecVal* v, unsigned i) { return v[i].aval; }
inline void putDpiWord(svBitVecVal* v, unsigned i, uint32_t x) { v[i] = x; }
inline void putDpiWord(svLogicVecVal* v, unsigned i, uint32_t x) {
    v[i].aval = x;
    v[i].bval = 0;
}

// Bits [Lo, Lo + N) (1 <= N <= 64) of a packed DPI vector, zero-extended.
template <unsigned Lo, unsigned N, typename Vec>
inline uint64_t dpiBits(const Vec* v) {
    static_assert(N >= 1 && N <= 64);
    constexpr unsigned w = Lo / 32;
    constexpr unsigned s = Lo % 32;
    uint64_t x = uint64_t{dpiWord(v, w)} >> s;
    if constexpr (s + N > 32) x |= uint64_t{dpiWord(v, w + 1)} << (32 - s);
    if constexpr (s + N > 64) x |= uint64_t{dpiWord(v, w + 2)} << (64 - s);
    if constexpr (N < 64) x &= (uint64_t{1} << N) - 1;
    return x;
}

// 4-state inputs (non-Verilator simulators, debug path): one OR over every
// bval word (top word masked to the vector width); the cold path names the
// first offending leaf and aborts (never X -> 0).
template <size_t N>
void checkKnownLanes(const svLogicVecVal* v, unsigned nwords, uint32_t top_mask, const Lane (&lanes)[N],
                     const char* function_name) {
    uint32_t any = 0;
    for (unsigned i = 0; i + 1 < nwords; ++i) any |= v[i].bval;
    any |= v[nwords - 1].bval & top_mask;
    if (any == 0) return;
    for (const Lane& lane : lanes) {
        for (uint32_t b = lane.bit; b < lane.bit + lane.width; ++b) {
            if (((v[b / 32].bval >> (b % 32)) & 1U) == 0) continue;
            std::fprintf(stderr, "Mate DPI fatal in %s: input '%s' received unsupported 4-state (X/Z) bits\n",
                         function_name, kInputName[lane.leaf]);
            std::fflush(stderr);
            std::abort();
        }
    }
    std::fprintf(stderr, "Mate DPI fatal in %s: 4-state bits outside every input lane\n", function_name);
    std::fflush(stderr);
    std::abort();
}

)MATE";

    // Sync data inputs: the only leaves EDGE records report (async data inputs are recorded as
    // ASYNC by the wrapper's change block, clocks/resets by their edge calls).
    std::set<std::string> rec_sync_leaf_names;
    for (LeafIndex index : ports.sync_inputs) rec_sync_leaf_names.insert(inputLeaf(ports, index).leaf_name);
    // Per packed input vector: the Lane table (cold 4-state check), its DPI word
    // count / top-word mask, and apply_<name>: stores every leaf's storage words
    // from constant bit offsets and returns the detail::kDirty* bits of the
    // evaluation regions that read a leaf whose stored words changed (a leaf no
    // region reads is stored without dirtying anything).
    auto emitInputLanes = [&](const std::string& name, const std::vector<const PortLeaf*>& leaves) {
        const LaneLayout layout = laneLayout(leaves);
        out << "constexpr Lane " << name << "[] = {\n";
        for (size_t j = 0; j < leaves.size(); ++j) {
            out << "    {kInput_" << leafIdentifier(leaves[j]->leaf_name) << ", " << layout.bit[j] << ", "
                << leaves[j]->type.width << "},\n";
        }
        out << "};\n";
        out << "constexpr unsigned " << name << "Words = " << layout.dpiWords() << ";\n";
        out << "constexpr uint32_t " << name << "TopMask = " << topDpiWordMask(layout.total_bits) << ";\n";
        for (bool rec : {false, true}) {
            out << "template <typename Vec>\n";
            out << "inline unsigned apply_" << name << (rec ? "_rec" : "") << "(uint64_t* m, const Vec* v"
                << (rec ? ", uint64_t* chg" : "") << ") {\n";
            out << "    uint64_t diff_out = 0;\n";
            out << "    uint64_t diff_d = 0;\n";
            for (size_t j = 0; j < leaves.size(); ++j) {
                const int width = leaves[j]->type.width;
                const auto* input = model.metadata().findInput(leaves[j]->leaf_name);
                if (!input) {
                    throw CompilerError(std::format("mate-dpi-codegen: no runtime input '{}'", leaves[j]->leaf_name));
                }
                const bool read_out = regions.input_read_by_outputs.at(input->id.value);
                const bool read_d = regions.input_read_by_d.at(input->id.value);
                const std::string ident = leafIdentifier(leaves[j]->leaf_name);
                out << "    {\n";
                out << "        uint64_t* d = m + kInputWord_" << ident << ";\n";
                // Recording variant: the same XORs also say whether the leaf changed since it
                // was last stored; that bit (per ABI input id) is what EDGE records report.
                const bool mark = rec && rec_sync_leaf_names.contains(leaves[j]->leaf_name);
                if (mark) out << "        uint64_t changed = 0;\n";
                for (int k = 0; 64 * k < width; ++k) {
                    out << "        const uint64_t x" << k << " = dpiBits<" << layout.bit[j] + 64 * k << ", "
                        << std::min(64, width - 64 * k) << ">(v);\n";
                    if (read_out) out << "        diff_out |= d[" << k << "] ^ x" << k << ";\n";
                    if (read_d) out << "        diff_d |= d[" << k << "] ^ x" << k << ";\n";
                    if (mark) out << "        changed |= d[" << k << "] ^ x" << k << ";\n";
                    out << "        d[" << k << "] = x" << k << ";\n";
                }
                if (mark) {
                    out << "        chg[kInput_" << ident << " >> 6] |= uint64_t{changed != 0} << (kInput_" << ident
                        << " & 63);\n";
                }
                out << "    }\n";
            }
            out << "    return (diff_out != 0 ? detail::kDirtyOutputs : 0U) | (diff_d != 0 ? detail::kDirtyD : 0U);\n";
            out << "}\n";
        }
    };
    // Per packed output vector: gather_<name> writes EVERY DPI word of the
    // vector (bval 0 for logic vectors), each the OR of the masked leaf storage
    // words overlapping it, from constant offsets.
    auto emitOutputLanes = [&](const std::string& name, const std::vector<const PortLeaf*>& leaves) {
        const LaneLayout layout = laneLayout(leaves);
        struct Piece {
            std::string var;
            int lo;
            int n;
        };
        std::vector<Piece> pieces;
        out << "template <typename Vec>\n";
        out << "inline void gather_" << name << "(const uint64_t* m, Vec* v) {\n";
        for (size_t j = 0; j < leaves.size(); ++j) {
            const int width = leaves[j]->type.width;
            for (int k = 0; 64 * k < width; ++k) {
                const int n = std::min(64, width - 64 * k);
                const std::string var = std::format("s{}", pieces.size());
                out << "    const uint64_t " << var << " = m[kOutputWord_" << leafIdentifier(leaves[j]->leaf_name)
                    << " + " << k << "] & " << lowBitsMask(n) << ";\n";
                pieces.push_back({var, layout.bit[j] + 64 * k, n});
            }
        }
        for (int w = 0; w < layout.dpiWords(); ++w) {
            std::string expr;
            for (const Piece& piece : pieces) {
                if (piece.lo >= 32 * (w + 1) || piece.lo + piece.n <= 32 * w) continue;
                if (!expr.empty()) expr += " | ";
                if (piece.lo >= 32 * w) {
                    expr += std::format("({} << {})", piece.var, piece.lo - 32 * w);
                } else {
                    expr += std::format("({} >> {})", piece.var, 32 * w - piece.lo);
                }
            }
            if (expr.empty()) {
                throw CompilerError(
                    std::format("mate-dpi-codegen: output lane word {} of {} has no leaf bits", w, name));
            }
            out << "    putDpiWord(v, " << w << ", static_cast<uint32_t>(" << expr << "));\n";
        }
        out << "}\n";
    };
    std::vector<LeafIndex> data_inputs;
    data_inputs.reserve(ports.async_inputs.size() + ports.sync_inputs.size());
    data_inputs.insert(data_inputs.end(), ports.async_inputs.begin(), ports.async_inputs.end());
    data_inputs.insert(data_inputs.end(), ports.sync_inputs.begin(), ports.sync_inputs.end());
    const std::vector<LeafIndex> trace_only_inputs = traceOnlyInputs(comb_analysis, data_inputs);
    for (size_t group_index = 0; group_index < comb_analysis.groups.size(); ++group_index) {
        const auto& group = comb_analysis.groups[group_index];
        if (!group.input_leaves.empty()) {
            emitInputLanes(std::format("kCone{}In", group_index), inputLeafPtrs(ports, group.input_leaves));
        }
        emitOutputLanes(std::format("kCone{}Out", group_index), outputLeafPtrs(ports, group.output_leaves));
    }
    if (!data_inputs.empty()) emitInputLanes("kDataIn", inputLeafPtrs(ports, data_inputs));
    if (!trace_only_inputs.empty()) emitInputLanes("kTraceOnlyIn", inputLeafPtrs(ports, trace_only_inputs));
    // Recording: async data inputs are recorded as ASYNC(t, signal, value) when their
    // value changes; the wrapper's record-mode change block passes their lanes, and the
    // recorder's shadow (last recorded value) is what they are diffed against.
    if (!ports.async_inputs.empty()) {
        const auto async_leaves = inputLeafPtrs(ports, ports.async_inputs);
        const LaneLayout layout = laneLayout(async_leaves);
        out << "template <typename Vec>\n";
        out << "inline void recordAsync_kAsyncIn(mate::abi::Recorder& rec, uint64_t time_ns, const Vec* v) {\n";
        for (size_t j = 0; j < async_leaves.size(); ++j) {
            const int width = async_leaves[j]->type.width;
            const std::string ident = leafIdentifier(async_leaves[j]->leaf_name);
            out << "    {\n";
            out << "        uint64_t* s = rec.asyncShadow(kInput_" << ident << ");\n";
            out << "        uint64_t changed = 0;\n";
            for (int k = 0; 64 * k < width; ++k) {
                out << "        const uint64_t x" << k << " = dpiBits<" << layout.bit[j] + 64 * k << ", "
                    << std::min(64, width - 64 * k) << ">(v);\n";
                out << "        changed |= s[" << k << "] ^ x" << k << ";\n";
                out << "        s[" << k << "] = x" << k << ";\n";
            }
            out << "        if (changed != 0) rec.writeAsyncValue(time_ns, kInput_" << ident << ", s);\n";
            out << "    }\n";
        }
        out << "}\n";
    }
    out << "\n";

    // No static mutable state: everything per instance lives here (several
    // wrapper instances may coexist).
    out << "struct Context {\n";
    out << "    const MateModel* model = nullptr;\n";
    out << "    MateInstance* instance = nullptr;\n";
    out << "    std::array<int32_t, " << input_leaves.size() << "> inputs{};\n";
    out << "    // The instance word buffer; the hot path addresses input / output leaves at\n";
    out << "    // the constant kInputWord_ / kOutputWord_ offsets (checked at context creation).\n";
    out << "    uint64_t* words = nullptr;\n";
    out << "    std::array<int32_t, " << model.metadata().clocks.size() << "> clocks{};\n";
    out << "    std::array<int32_t, " << ports.resets.size() << "> resets{};\n";
    out << "    // Null unless " << prefix << "_enable_trace was called; "
        << prefix << "_trace_dump no-ops until then.\n";
    out << "    std::unique_ptr<mate::tracer::Tracer> tracer;\n";
    out << "    // +MATE_DPI_RECORD: the recorder (created by " << prefix << "_enable_record; the instance's\n";
    out << "    // rec pointer is set from the INIT record on).\n";
    out << "    std::unique_ptr<mate::abi::Recorder> rec;\n";
    out << "    // Simulation instant whose input changes have been applied (by record\n";
    out << "    // calls or a cone call) but not yet traced. Flushed when a\n";
    out << "    // later instant arrives, or on destruction for the final instant.\n";
    out << "    std::optional<uint64_t> pending_trace_time;\n";
    out << "    // Eval log (+MATE_DPI_EVAL_LOG). Null stream unless enabled.\n";
    out << "    // Deliberately dumb: one line per evaluation, no aggregation, no\n";
    out << "    // instant bookkeeping. Only the DPI layer knows simulation time and\n";
    out << "    // only the instance counts evaluations, so this pairs the two and writes\n";
    out << "    // the raw event stream; everything else is a parsing question.\n";
    out << "    std::FILE* eval_log = nullptr;\n";
    out << "    bool eval_log_owned = false;\n";
    out << "    // Per-region eval counts as of the last lines written, so the next\n";
    out << "    // check knows how many evaluations of each region to emit.\n";
    out << "    uint64_t eval_log_reported_outputs = 0;\n";
    out << "    uint64_t eval_log_reported_d = 0;\n";
    out << "\n";
    out << "    ~Context() {\n";
    out << "        MateStatus status{};\n";
    out << "        // Final settle flush: the last recorded instant never sees a\n";
    out << "        // \"time advanced\" signal, so trace it here, while the instance\n";
    out << "        // is still alive. Errors are swallowed: this is a destructor and\n";
    out << "        // the trace is best-effort at teardown.\n";
    out << "        if (tracer && pending_trace_time && instance) {\n";
    out << "            try {\n";
    out << "                detail::settleAll(*instance);\n";
    out << "                tracer->dump(*pending_trace_time);\n";
    out << "            } catch (...) {}\n";
    out << "        }\n";
    out << "        if (rec) {\n";
    out << "            if (instance) instance->rec = nullptr;\n";
    out << "            rec->finish();\n";
    out << "        }\n";
    out << "        if (eval_log) {\n";
    out << "            std::fflush(eval_log);\n";
    out << "            if (eval_log_owned) std::fclose(eval_log);\n";
    out << "        }\n";
    out << "        if (instance) (void)mate_instance_destroy(instance, &status);\n";
    out << "        if (model) (void)mate_model_destroy(model, &status);\n";
    out << "    }\n";
    out << "};\n\n";
    // Called right after anything that can evaluate, with the simulation time
    // that call belongs to. Emits one line per evaluation that has happened
    // since the previous call. A single DPI call never spans simulation
    // instants, so every evaluation it triggered carries this same timestamp --
    // repeated lines are the point, not a bug: the log stays a raw event stream
    // and all counting happens at parse time. Only the _full (debug) entry
    // points call it; the wrapper uses them whenever the log is on.
    // Line format: "<time>: eval <site> <region>", region "out" (OUTPUT
    // region) or "d" (D region); within one call the OUTPUT-region lines come
    // first (the order a settle runs them in).
    out << "void logEvals(Context& context, uint64_t time_ns, const char* site) {\n";
    out << "    if (!context.eval_log) return;\n";
    out << "    const MateInstance& m = *context.instance;\n";
    out << "    for (uint64_t i = context.eval_log_reported_outputs; i < m.evaluate_outputs_count; ++i) {\n";
    out << "        std::fprintf(context.eval_log, \"%llu: eval %s out\\n\",\n";
    out << "                     (unsigned long long)time_ns, site);\n";
    out << "    }\n";
    out << "    for (uint64_t i = context.eval_log_reported_d; i < m.evaluate_d_count; ++i) {\n";
    out << "        std::fprintf(context.eval_log, \"%llu: eval %s d\\n\",\n";
    out << "                     (unsigned long long)time_ns, site);\n";
    out << "    }\n";
    out << "    context.eval_log_reported_outputs = m.evaluate_outputs_count;\n";
    out << "    context.eval_log_reported_d = m.evaluate_d_count;\n";
    out << "}\n\n";
    out << "Context& checkedContext(void* raw) {\n";
    out << "    if (!raw) failDpiCall(\"checkedContext\", " << cppString(config.module_name + " DPI received null context handle") << ");\n";
    out << "    return *static_cast<Context*>(raw);\n";
    out << "}\n\n";
    out << "mate::abi::Recorder& recorderOf(Context& context, const char* function_name) {\n";
    out << "    if (!context.rec || !context.instance->rec) failDpiCall(function_name, \"recording is not active\");\n";
    out << "    return *context.rec;\n";
    out << "}\n\n";
    // Per-instant trace batching. Every call that stores new input values calls
    // this FIRST (before applying them) and then sets pending_trace_time: a
    // call arriving with a later time means the pending instant is complete, so
    // evaluate once with its settled inputs (still in storage) and trace it at
    // its own timestamp. Only dirty regions are evaluated: every source of a
    // stale observable word (input, FlopQ, clock/reset level) marks its readers.
    out << "void flushPendingTraceInstant(Context& context, uint64_t time_ns, const char* function_name) {\n";
    out << "    if (!context.tracer || !context.pending_trace_time) return;\n";
    out << "    if (time_ns < *context.pending_trace_time) {\n";
    out << "        failDpiCall(function_name, \"input recording time went backwards\");\n";
    out << "    }\n";
    out << "    if (time_ns == *context.pending_trace_time) return;\n";
    out << "    detail::settleAll(*context.instance);\n";
    out << "    // This settle eval belongs to the instant being flushed, not to the one now arriving.\n";
    out << "    logEvals(context, *context.pending_trace_time, \"settle-flush\");\n";
    out << "    try {\n";
    out << "        context.tracer->dump(*context.pending_trace_time);\n";
    out << "    } catch (const std::exception& e) {\n";
    out << "        failDpiCall(function_name, e.what());\n";
    out << "    }\n";
    out << "}\n\n";
    out << "} // namespace\n\n";
    out << "extern \"C\" {\n\n";
    out << "void* " << prefix << "_create_context() {\n";
    out << "    MateStatus status{};\n";
    out << "    auto context = std::make_unique<Context>();\n";
    out << "    check(mate_model_create(&context->model, &status), status, \"" << prefix << "_create_context\");\n";
    out << "    check(mate_instance_create(context->model, " << cppString(config.module_name)
        << ", &context->instance, &status), status, \"" << prefix << "_create_context\");\n";
    out << "    try {\n";
    out << "        MateInstance& m = *context->instance;\n";
    out << "        context->words = detail::instanceWords(m);\n";
    for (LeafIndex index : input_leaves) {
        const auto& input = inputLeaf(ports, index);
        const std::string ident = leafIdentifier(input.leaf_name);
        out << "        context->inputs[kInput_" << ident << "] = checkedHandle(mate_input_id(context->model, "
            << cppString(input.leaf_name) << "), \"input\", " << cppString(input.leaf_name) << ");\n";
        out << "        if (detail::inputWords(m, context->inputs[kInput_" << ident << "], " << input.type.width
            << ") != context->words + kInputWord_" << ident << ") failDpiCall(\"" << prefix
            << "_create_context\", " << cppString("word layout mismatch for input '" + input.leaf_name + "'") << ");\n";
    }
    for (LeafIndex index : output_leaves) {
        const auto& output = outputLeaf(ports, index);
        const std::string ident = leafIdentifier(output.leaf_name);
        out << "        if (detail::outputWords(m, checkedHandle(mate_output_id(context->model, "
            << cppString(output.leaf_name) << "), \"output\", " << cppString(output.leaf_name) << "), "
            << output.type.width << ") != context->words + kOutputWord_" << ident << ") failDpiCall(\"" << prefix
            << "_create_context\", " << cppString("word layout mismatch for output '" + output.leaf_name + "'") << ");\n";
    }
    for (const auto& clock : model.metadata().clocks) {
        out << "        context->clocks[kClock_" << clockHandleIdentifier(model.metadata(), clock)
            << "] = " << clock.id.value << ";\n";
    }
    for (size_t i = 0; i < ports.resets.size(); ++i) {
        const auto& reset = ports.inputs[ports.resets[i]];
        const auto& leaf = reset.leaves.front();
        const std::string ident = leafIdentifier(leaf.leaf_name);
        out << "        context->resets[kReset_" << ident << "] = checkedHandle(mate_reset_id(context->model, "
            << cppString(leaf.leaf_name) << "), \"reset\", " << cppString(leaf.leaf_name) << ");\n";
    }
    out << "        for (int32_t id : context->clocks) {\n";
    out << "            if (id < 0 || static_cast<size_t>(id) >= m.model->clocks.size()) {\n";
    out << "                failDpiCall(\"" << prefix << "_create_context\", \"clock handle out of range\");\n";
    out << "            }\n";
    out << "        }\n";
    out << "    } catch (const std::exception& e) {\n";
    out << "        failDpiCall(\"" << prefix << "_create_context\", e.what());\n";
    out << "    }\n";
    out << "    return context.release();\n";
    out << "}\n\n";
    out << "void " << prefix << "_destroy(void* context_handle) {\n";
    out << "    delete static_cast<Context*>(context_handle);\n";
    out << "}\n\n";
    out << "void " << prefix
        << "_enable_trace(void* context_handle, const char* path, svBit flat_hierarchy) {\n";
    out << "    Context& context = checkedContext(context_handle);\n";
    out << "    try {\n";
    out << "        auto backend = std::make_unique<mate::tracer::VcdBackend>(path, "
        << cppString(config.module_name) << ", flat_hierarchy != 0);\n";
    out << "        context.tracer = std::make_unique<mate::tracer::Tracer>(\n";
    out << "            context.model, context.instance, std::move(backend));\n";
    out << "    } catch (const std::exception& e) {\n";
    out << "        failDpiCall(\"" << prefix << "_enable_trace\", e.what());\n";
    out << "    }\n";
    out << "}\n\n";
    out << "void " << prefix
        << "_enable_eval_log(void* context_handle, const char* path) {\n";
    out << "    Context& context = checkedContext(context_handle);\n";
    out << "    if (context.eval_log) failDpiCall(\"" << prefix
        << "_enable_eval_log\", \"eval log already enabled\");\n";
    out << "    if (!path || path[0] == '\\0') failDpiCall(\"" << prefix
        << "_enable_eval_log\", \"eval log path is empty\");\n";
    out << "    if (std::strcmp(path, \"-\") == 0) {\n";
    out << "        context.eval_log = stdout;\n";
    out << "        context.eval_log_owned = false;\n";
    out << "    } else {\n";
    out << "        context.eval_log = std::fopen(path, \"w\");\n";
    out << "        if (!context.eval_log) failDpiCall(\"" << prefix
        << "_enable_eval_log\", \"could not open eval log for writing\");\n";
    out << "        context.eval_log_owned = true;\n";
    out << "    }\n";
    out << "}\n\n";
    out << "void " << prefix
        << "_enable_record(void* context_handle, const char* path, int32_t time_unit, int32_t time_precision) {\n";
    out << "    Context& context = checkedContext(context_handle);\n";
    out << "    if (context.rec) failDpiCall(\"" << prefix << "_enable_record\", \"recording already enabled\");\n";
    out << "    if (!path || path[0] == '\\0') failDpiCall(\"" << prefix << "_enable_record\", \"record path is empty\");\n";
    out << "    try {\n";
    out << "        mate::abi::RecorderOptions options;\n";
    out << "        options.path = path;\n";
    out << "        options.top = " << cppString(config.top_module) << ";\n";
    out << "        options.top_params = " << cppString(config.top_params) << ";\n";
    out << "        options.mate_version = " << cppString(config.mate_version) << ";\n";
    out << "        options.ir_hash = " << cppString(config.ir_hash) << ";\n";
    out << "        options.time_unit_exp = time_unit;\n";
    out << "        options.time_precision_exp = time_precision;\n";
    out << "        options.observables_enabled = " << boolLiteral(config.emit_observables) << ";\n";
    out << "        options.flops_initial_mode = MATE_FLOPS_INITIAL_ZERO;\n";
    out << "        options.use_initial_values = true;\n";
    out << "        options.strict_flop_init = " << config.strict_flop_init << ";\n";
    out << "        context.rec = mate::abi::Recorder::open(*context.model, *context.instance, options);\n";
    out << "    } catch (const std::exception& e) {\n";
    out << "        failDpiCall(\"" << prefix << "_enable_record\", e.what());\n";
    out << "    }\n";
    out << "}\n\n";
    out << "void " << prefix << "_trace_dump(void* context_handle, uint64_t time_ns" << cGensParams(ngens) << ") {\n";
    out << "    Context& context = checkedContext(context_handle);\n";
    out << "    if (!context.tracer) return;\n";
    out << "    // Make the dump order-independent against the output processes: release\n";
    out << "    // deferred commits that are due under these gens, then settle both\n";
    out << "    // regions (dirty only: a clock/reset level store dirties the regions that\n";
    out << "    // read it, aliased observable seeds included). Same sync / settle\n";
    out << "    // helpers as the hot entry points.\n";
    out << cGensArray(ngens);
    out << "    detail::sync(*context.instance, gens, kGens);\n";
    out << "    detail::settleAll(*context.instance);\n";
    out << "    logEvals(context, time_ns, \"trace\");\n";
    out << "    if (context.pending_trace_time) {\n";
    out << "        // The wrapper's edge block starts with a record of the current\n";
    out << "        // instant, so by the time a dump runs, any older pending\n";
    out << "        // instant has already been flushed and the pending instant must be\n";
    out << "        // this one. This dump supersedes the pending settle observation:\n";
    out << "        // the caller just settled at this same instant.\n";
    out << "        if (*context.pending_trace_time != time_ns) {\n";
    out << "            failDpiCall(\"" << prefix << "_trace_dump\",\n";
    out << "                        \"pending recorded instant was never flushed (wrapper event-ordering bug)\");\n";
    out << "        }\n";
    out << "        context.pending_trace_time.reset();\n";
    out << "    }\n";
    out << "    try {\n";
    out << "        context.tracer->dump(time_ns);\n";
    out << "    } catch (const std::exception& e) {\n";
    out << "        failDpiCall(\"" << prefix << "_trace_dump\", e.what());\n";
    out << "    }\n";
    out << "}\n\n";

    auto emitPackLeaf = [&](const PortLeaf& input, std::string_view argument) {
        const std::string ident = leafIdentifier(input.leaf_name);
        out << "        std::array<uint64_t, " << abiWordCount(input.type) << "> words_" << ident << "{};\n";
        if (input.type.width == 1) {
            out << "        words_" << ident << "[0] = packScalarInput("
                << cppString(input.leaf_name) << ", " << argument << ");\n";
        } else {
            out << "        packVectorInput<" << input.type.width << ">("
                << cppString(input.leaf_name) << ", " << argument << ", words_" << ident << ");\n";
        }
    };

    auto emitUpdateArrayWithCount = [&](std::string_view name, const std::vector<LeafIndex>& indices) {
        if (indices.empty()) {
            out << "        const MateInputUpdate* " << name << " = nullptr;\n";
            out << "        const int32_t " << name << "_count = 0;\n";
            return;
        }
        for (LeafIndex index : indices) {
            const auto& input = inputLeaf(ports, index);
            emitPackLeaf(input, leafIdentifier(input.leaf_name));
        }
        out << "        MateInputUpdate " << name << "[] = {\n";
        for (LeafIndex index : indices) {
            const auto& input = inputLeaf(ports, index);
            const std::string ident = leafIdentifier(input.leaf_name);
            out << "            MateInputUpdate{context.inputs[kInput_" << ident
                << "], words_" << ident << ".data(), static_cast<int32_t>(words_" << ident << ".size())},\n";
        }
        out << "        };\n";
        out << "        const int32_t " << name << "_count = static_cast<int32_t>(sizeof(" << name << ") / sizeof(" << name << "[0]));\n";
    };

    // Initial values (once, before 'initialized' rises): per-leaf arguments
    // through the generic checked mate_instance_init.
    out << "void " << prefix << "_init_values(void* context_handle,\n                           uint64_t time_ns";
    for (LeafIndex index : input_leaves) {
        const auto& input = inputLeaf(ports, index);
        out << ",\n                           " << cppDpiType(input.type, false) << " "
            << leafIdentifier(input.leaf_name);
    }
    out << ") {\n";
    out << "        auto& context = checkedContext(context_handle);\n";
    out << "        MateStatus status{};\n";
    std::vector<LeafIndex> init_async_inputs;
    for (size_t index : ports.clocks) {
        init_async_inputs.push_back(LeafIndex{.port = index, .leaf = 0});
    }
    for (size_t index : ports.resets) {
        init_async_inputs.push_back(LeafIndex{.port = index, .leaf = 0});
    }
    for (LeafIndex index : ports.async_inputs) {
        init_async_inputs.push_back(index);
    }
    emitUpdateArrayWithCount("async_updates", init_async_inputs);
    emitUpdateArrayWithCount("sync_updates", ports.sync_inputs);
    out << "        check(mate_instance_init(context.instance, MATE_FLOPS_INITIAL_ZERO, 1, 0, async_updates, async_updates_count, sync_updates, sync_updates_count, &status), status, \"" << prefix << "_init_values\");\n";
    out << "        if (context.rec) {\n";
    out << "            try {\n";
    out << "                context.rec->writeInit(time_ns, 0, MATE_FLOPS_INITIAL_ZERO, true);\n";
    out << "            } catch (const std::exception& e) {\n";
    out << "                failDpiCall(\"" << prefix << "_init_values\", e.what());\n";
    out << "            }\n";
    out << "            context.instance->rec = context.rec.get();\n";
    out << "        }\n";
    out << "        logEvals(context, time_ns, \"init\");\n";
    out << "}\n\n";

    // Every hot entry point below has two variants sharing the same detail::
    // helpers (one state machine on the instance):
    //   <name>       bit-typed packed vectors, no time: the Verilator wrapper's
    //                path while neither tracing nor the eval log is on;
    //   <name>_full  logic-typed vectors (bval checked) plus the simulation
    //                time, with trace batching and eval logging: used by the
    //                wrapper under tracing / eval log, and always by
    //                non-Verilator (4-state) simulators.
    // Both are wrapped so an exception from the model (an invariant the codegen
    // cannot guarantee) aborts loudly instead of unwinding into the simulator.

    // One entry point per comb group (see WrapperOutputGroup): each is the only
    // writer of its group's outputs and is called whenever a gen counter, one of
    // the group's input leaves or 'initialized' changes. Before the DPI model
    // exists (time 0, 'initialized' still 0, ctx possibly null) there is nothing
    // to evaluate: every output lane is 0 (the 2-state "reset" value; the real
    // value is written as soon as 'initialized' rises, in the same time step).
    // After init it stores the group's input lanes (dirtying the regions that
    // read a changed word), releases due deferred commits (sync: a no-op
    // while the gens are unchanged) and evaluates the OUTPUT region only if it
    // is dirty (the D region is left dirty for the next edge / trace). Outputs
    // are ALWAYS gathered from the instance output storage (the simulator may
    // pass an uninitialised output buffer).
    for (size_t group_index = 0; group_index < comb_analysis.groups.size(); ++group_index) {
        const auto& group = comb_analysis.groups[group_index];
        const bool has_inputs = !group.input_leaves.empty();
        const int out_words = laneLayout(outputLeafPtrs(ports, group.output_leaves)).dpiWords();
        for (bool full : {false, true}) {
            const std::string name = std::format("{}_cone_{}{}", prefix, group_index, full ? "_full" : "");
            const char* vec = full ? "svLogicVecVal" : "svBitVecVal";
            out << "void " << name << "(void* context_handle"
                << (full ? ", uint64_t time_ns" : "") << ", svBit initialized" << cGensParams(ngens);
            if (has_inputs) out << ", const " << vec << "* in";
            out << ", " << vec << "* out) {\n";
            out << "    if (!initialized || !context_handle) {\n";
            out << "        std::memset(out, 0, sizeof(" << vec << ") * " << out_words << ");\n";
            out << "        return;\n";
            out << "    }\n";
            out << "    Context& context = *static_cast<Context*>(context_handle);\n";
            out << "    MateInstance& m = *context.instance;\n";
            out << "    try {\n";
            out << cGensArray(ngens);
            if (has_inputs) {
                if (full) {
                    out << "        checkKnownLanes(in, kCone" << group_index << "InWords, kCone" << group_index
                        << "InTopMask, kCone" << group_index << "In, \"" << name << "\");\n";
                    out << "        flushPendingTraceInstant(context, time_ns, \"" << name << "\");\n";
                }
                out << "        detail::markDirty(m, apply_kCone" << group_index << "In(context.words, in));\n";
            }
            out << "        detail::sync(m, gens, kGens);\n";
            out << "        detail::settleOutputs(m);\n";
            if (full) {
                if (has_inputs) out << "        if (context.tracer) context.pending_trace_time = time_ns;\n";
                out << "        logEvals(context, time_ns, \"eval-cone\");\n";
            }
            out << "        gather_kCone" << group_index << "Out(context.words, out);\n";
            out << "    } catch (const std::exception& e) {\n";
            out << "        failDpiCall(\"" << name << "\", e.what());\n";
            out << "    }\n";
            out << "}\n\n";
        }
    }

    // One fused entry point per edge process (see EdgeProcess). It records
    // EVERY data input (cone and D-only: same-instant input+clock race, and a
    // CDC input classified in domain A is sampled by domain B's synchronizer
    // flops from instance storage). A committing edge then releases due
    // deferred commits, settles both regions if dirty (the pre-edge D snapshot
    // must see settled state), takes the gen-keyed snapshot and commits its
    // domain into the pending buffer owned by its gen counter (visible after
    // the wrapper's gen_k <= gen_k + 1). A non-committing edge only stores the
    // signal level, and evaluates nothing. Either way, when the clock/reset
    // level is read as data, the regions reading it are marked dirty (settled
    // before the next edge snapshot or trace read). Writes no outputs: the comb
    // processes are their only writers.
    for (const auto& process : edge_processes) {
        const auto& port = ports.inputs[process.port_index];
        const size_t level_input = process.is_clock
            ? runtimeClockForPortEdge(model, port, process.edge).source_input.value
            : runtimeResetForPort(model, port).source_input.value;
        std::string level_dirty;
        if (regions.input_read_by_outputs.at(level_input)) level_dirty += " | detail::kDirtyOutputs";
        if (regions.input_read_by_d.at(level_input)) level_dirty += " | detail::kDirtyD";
        std::string commit_call;
        if (process.is_clock) {
            const auto& runtime_clock = runtimeClockForPortEdge(model, port, process.edge);
            commit_call = std::format("detail::clockEdge(m, static_cast<size_t>(context.clocks[kClock_{}]), {}, {});",
                                      clockHandleIdentifier(model.metadata(), runtime_clock),
                                      edgeAbiName(process.edge), process.gen_index);
        } else {
            commit_call = std::format("detail::resetEdge(m, static_cast<size_t>(context.resets[kReset_{}]), {}, {});",
                                      leafIdentifier(port.leaves.front().leaf_name),
                                      edgeAbiName(process.edge), process.gen_index);
        }
        for (bool full : {false, true}) {
            const std::string name = prefix + "_" + edgeFunctionStem(ports, process) + (full ? "_full" : "");
            const char* vec = full ? "svLogicVecVal" : "svBitVecVal";
            out << "void " << name << "(void* context_handle" << (full ? ", uint64_t time_ns" : "");
            if (process.commits) out << cGensParams(ngens);
            if (!data_inputs.empty()) out << ", const " << vec << "* in";
            out << ") {\n";
            out << "    Context& context = checkedContext(context_handle);\n";
            out << "    MateInstance& m = *context.instance;\n";
            out << "    try {\n";
            if (!data_inputs.empty()) {
                if (full) {
                    out << "        checkKnownLanes(in, kDataInWords, kDataInTopMask, kDataIn, \"" << name << "\");\n";
                    out << "        flushPendingTraceInstant(context, time_ns, \"" << name << "\");\n";
                }
                out << "        detail::markDirty(m, apply_kDataIn(context.words, in));\n";
                if (full) out << "        if (context.tracer) context.pending_trace_time = time_ns;\n";
            }
            if (process.commits) {
                out << cGensArray(ngens);
                out << "        detail::sync(m, gens, kGens);\n";
                out << "        detail::settleAll(m);\n";
                if (full) out << "        logEvals(context, time_ns, \"pre-edge-settle\");\n";
                out << "        detail::beginEdges(m, gens, kGens);\n";
            }
            out << "        " << commit_call << "\n";
            if (!level_dirty.empty()) {
                out << "        detail::markDirty(m, 0U" << level_dirty << ");\n";
            }
            out << "    } catch (const std::exception& e) {\n";
            out << "        failDpiCall(\"" << name << "\", e.what());\n";
            out << "    }\n";
            out << "}\n\n";
        }
    }

    // Recording variants (+MATE_DPI_RECORD, Verilator only; see src/abi/dpi_recording_format.md).
    // Same state machine as the fast variants, with the recorder hooks: the input stores
    // note which leaves changed (apply_*_rec), applies go through syncRec (COMMIT / RESET
    // records stamped with the creating edge's time), and the edge calls write EDGE
    // (pre-edge state, before the commit is pended) and ASYNC (the clock / reset level).
    // A pending is applied (and its COMMIT written) by whichever call syncs first: the cone
    // calls, the next edge call, or the wrapper's rec_sync process on every gen change.
    for (size_t group_index = 0; group_index < comb_analysis.groups.size(); ++group_index) {
        const auto& group = comb_analysis.groups[group_index];
        const bool has_inputs = !group.input_leaves.empty();
        const int out_words = laneLayout(outputLeafPtrs(ports, group.output_leaves)).dpiWords();
        const std::string name = std::format("{}_cone_{}_rec", prefix, group_index);
        out << "void " << name << "(void* context_handle, svBit initialized" << cGensParams(ngens);
        if (has_inputs) out << ", const svBitVecVal* in";
        out << ", svBitVecVal* out) {\n";
        out << "    if (!initialized || !context_handle) {\n";
        out << "        std::memset(out, 0, sizeof(svBitVecVal) * " << out_words << ");\n";
        out << "        return;\n";
        out << "    }\n";
        out << "    Context& context = *static_cast<Context*>(context_handle);\n";
        out << "    MateInstance& m = *context.instance;\n";
        out << "    try {\n";
        out << cGensArray(ngens);
        out << "        mate::abi::Recorder& rec = recorderOf(context, \"" << name << "\");\n";
        out << "        (void)rec;\n";
        if (has_inputs) {
            out << "        detail::markDirty(m, apply_kCone" << group_index << "In_rec(context.words, in, rec.inputChanged()));\n";
        }
        out << "        detail::syncRec(m, gens, kGens);\n";
        out << "        detail::settleOutputs(m);\n";
        out << "        gather_kCone" << group_index << "Out(context.words, out);\n";
        out << "    } catch (const std::exception& e) {\n";
        out << "        failDpiCall(\"" << name << "\", e.what());\n";
        out << "    }\n";
        out << "}\n\n";
    }
    for (const auto& process : edge_processes) {
        const auto& port = ports.inputs[process.port_index];
        const std::string name = prefix + "_" + edgeFunctionStem(ports, process) + "_rec";
        std::string level_leaf;
        std::string commit_call;
        std::string level_dirty;
        size_t level_input = 0;
        if (process.is_clock) {
            const auto& runtime_clock = runtimeClockForPortEdge(model, port, process.edge);
            level_input = runtime_clock.source_input.value;
            level_leaf = leafIdentifier(model.metadata().input_leaves.at(level_input).leaf_name);
            commit_call = std::format(
                "detail::clockEdgeRec(m, static_cast<size_t>(context.clocks[kClock_{}]), {}, {}, time_ns);",
                clockHandleIdentifier(model.metadata(), runtime_clock), edgeAbiName(process.edge),
                process.gen_index);
        } else {
            level_input = runtimeResetForPort(model, port).source_input.value;
            level_leaf = leafIdentifier(port.leaves.front().leaf_name);
            commit_call = std::format(
                "detail::resetEdgeRec(m, static_cast<size_t>(context.resets[kReset_{}]), {}, {}, time_ns);",
                leafIdentifier(port.leaves.front().leaf_name), edgeAbiName(process.edge), process.gen_index);
        }
        if (regions.input_read_by_outputs.at(level_input)) level_dirty += " | detail::kDirtyOutputs";
        if (regions.input_read_by_d.at(level_input)) level_dirty += " | detail::kDirtyD";
        out << "void " << name << "(void* context_handle, uint64_t time_ns";
        if (process.commits) out << cGensParams(ngens);
        if (!data_inputs.empty()) out << ", const svBitVecVal* in";
        out << ") {\n";
        out << "    Context& context = checkedContext(context_handle);\n";
        out << "    MateInstance& m = *context.instance;\n";
        out << "    try {\n";
        out << "        mate::abi::Recorder& rec = recorderOf(context, \"" << name << "\");\n";
        if (process.commits) {
            out << cGensArray(ngens);
            // Release due pendings first so their COMMIT records precede this edge's EDGE.
            out << "        detail::syncRec(m, gens, kGens);\n";
        }
        if (!data_inputs.empty()) {
            out << "        detail::markDirty(m, apply_kDataIn_rec(context.words, in, rec.inputChanged()));\n";
        }
        if (process.commits) {
            out << "        detail::settleAll(m);\n";
            out << "        detail::beginEdges(m, gens, kGens);\n";
            if (process.is_clock) {
                const auto& runtime_clock = runtimeClockForPortEdge(model, port, process.edge);
                out << "        rec.writeEdge(time_ns, static_cast<uint32_t>(context.clocks[kClock_"
                    << clockHandleIdentifier(model.metadata(), runtime_clock) << "]));\n";
            }
        }
        out << "        " << commit_call << "\n";
        out << "        rec.writeAsyncLevel(time_ns, kInput_" << level_leaf << ", "
            << (process.edge == POSEDGE ? "true" : "false") << ");\n";
        if (!level_dirty.empty()) out << "        detail::markDirty(m, 0U" << level_dirty << ");\n";
        out << "    } catch (const std::exception& e) {\n";
        out << "        failDpiCall(\"" << name << "\", e.what());\n";
        out << "    }\n";
        out << "}\n\n";
    }
    // Releases due pendings on every gen change (their COMMIT / RESET records are then
    // written at the NBA of the edge's own timestep, whatever else is or is not called).
    // (Only without output groups: every cone call syncs, and its always_comb wakes on every gen
    // change, so with a group the pending is already applied at the edge's own NBA.)
    if (ngens && comb_analysis.groups.empty()) {
        const std::string name = prefix + "_rec_sync";
        out << "void " << name << "(void* context_handle" << cGensParams(ngens) << ") {\n";
        out << "    Context& context = checkedContext(context_handle);\n";
        out << "    try {\n";
        out << cGensArray(ngens);
        out << "        recorderOf(context, \"" << name << "\");\n";
        out << "        detail::syncRec(*context.instance, gens, kGens);\n";
        out << "    } catch (const std::exception& e) {\n";
        out << "        failDpiCall(\"" << name << "\", e.what());\n";
        out << "    }\n";
        out << "}\n\n";
    }
    if (!ports.async_inputs.empty()) {
        const std::string name = prefix + "_rec_async";
        out << "void " << name << "(void* context_handle, uint64_t time_ns, const svBitVecVal* in) {\n";
        out << "    Context& context = checkedContext(context_handle);\n";
        out << "    try {\n";
        out << "        recordAsync_kAsyncIn(recorderOf(context, \"" << name << "\"), time_ns, in);\n";
        out << "    } catch (const std::exception& e) {\n";
        out << "        failDpiCall(\"" << name << "\", e.what());\n";
        out << "    }\n";
        out << "}\n\n";
    }

    // Inputs that reach no comb cone (they only feed flop D) are not applied
    // between edges; only the DPI-side trace cares, so the wrapper calls this
    // (cold, tracing only) whenever one changes. Same lane store and trace
    // batching as the _full entry points.
    if (!trace_only_inputs.empty()) {
        const std::string name = prefix + "_record_trace_inputs";
        out << "void " << name << "(void* context_handle, uint64_t time_ns, const svLogicVecVal* in) {\n";
        out << "    Context& context = checkedContext(context_handle);\n";
        out << "    checkKnownLanes(in, kTraceOnlyInWords, kTraceOnlyInTopMask, kTraceOnlyIn, \"" << name << "\");\n";
        out << "    flushPendingTraceInstant(context, time_ns, \"" << name << "\");\n";
        out << "    detail::markDirty(*context.instance, apply_kTraceOnlyIn(context.words, in));\n";
        out << "    if (context.tracer) context.pending_trace_time = time_ns;\n";
        out << "}\n\n";
    }

    out << "} // extern \"C\"\n";
    return out.str();
}

void emitSvImportArgs(std::ostringstream& out,
                      const std::vector<LeafIndex>& inputs,
                      const std::vector<LeafIndex>& outputs,
                      const ModelPorts& ports) {
    bool first = true;
    auto comma = [&]() {
        if (!first) out << ",\n";
        first = false;
    };
    comma();
    out << "        input chandle ctx";
    comma();
    out << "        input longint unsigned time_ns";
    for (LeafIndex index : inputs) {
        const auto& input = inputLeaf(ports, index);
        comma();
        out << svImportArg("input", input, leafIdentifier(input.leaf_name));
    }
    for (LeafIndex index : outputs) {
        const auto& output = outputLeaf(ports, index);
        comma();
        out << svImportArg("output", output, nextOutputLeafName(output));
    }
    out << "\n";
}

void emitSvCallArgs(std::ostringstream& out,
                    const std::vector<LeafIndex>& inputs,
                    const std::vector<LeafIndex>& outputs,
                    const ModelPorts& ports) {
    out << "                        ctx";
    out << ",\n                        $time";
    for (LeafIndex index : inputs) {
        const auto& port = ports.inputs[index.port];
        const auto& leaf = inputLeaf(ports, index);
        out << ",\n                        " << svDpiInputSignal(port, leaf);
    }
    for (LeafIndex index : outputs) {
        const auto& output = outputLeaf(ports, index);
        out << ",\n                        " << nextOutputLeafName(output);
    }
    out << "\n";
}

std::string makeSvPkg(const Config& config, const ModelPorts& ports, const RtlRuntimeModel& model) {
    std::ostringstream out;
    const auto input_leaves = allInputLeaves(ports);
    const auto output_leaves = allOutputLeaves(ports);
    const std::string pkg_name = config.module_name + "_pkg";
    const auto sv_edge_processes = collectEdgeProcesses(ports, model);
    const size_t sv_ngens = countGens(sv_edge_processes);
    out << "package " << pkg_name << ";\n";
    out << "    import \"DPI-C\" function chandle " << config.function_prefix << "_create_context();\n";
    out << "    import \"DPI-C\" function void " << config.function_prefix << "_destroy(input chandle ctx);\n\n";

    // Waveform tracing of the DPI model itself: opt-in only (enable_trace is
    // called once, gated behind a plusarg in the wrapper's initial block),
    // trace_dump is called at every settle point below and no-ops when
    // tracing was never enabled.
    out << "    import \"DPI-C\" function void " << config.function_prefix
        << "_enable_trace(input chandle ctx, input string path, input bit flat_hierarchy);\n";
    out << "    import \"DPI-C\" function void " << config.function_prefix
        << "_enable_eval_log(input chandle ctx, input string path);\n";
    out << "    import \"DPI-C\" function void " << config.function_prefix
        << "_trace_dump(\n        input chandle ctx,\n        input longint unsigned time_ns"
        << svGensFormals(sv_ngens) << "\n    );\n\n";

    out << "    import \"DPI-C\" function void " << config.function_prefix
        << "_enable_record(input chandle ctx, input string path, input int time_unit, input int time_precision);\n\n";

    out << "    import \"DPI-C\" function void " << config.function_prefix << "_init_values(\n";
    emitSvImportArgs(out, input_leaves, {}, ports);
    out << "    );\n\n";

    std::vector<LeafIndex> data_inputs;
    data_inputs.insert(data_inputs.end(), ports.async_inputs.begin(), ports.async_inputs.end());
    data_inputs.insert(data_inputs.end(), ports.sync_inputs.begin(), ports.sync_inputs.end());
    const int data_bits = laneLayout(inputLeafPtrs(ports, data_inputs)).total_bits;
    // Every hot entry point comes in two variants (see makeCpp): <name> with
    // bit-typed packed vectors and no time, imported only for Verilator (a
    // 2-state simulator), and <name>_full with logic-typed vectors (bval checked
    // on the C side) plus the time, used by the wrapper while tracing / eval
    // logging and always by other simulators.
    auto emitImport = [&](const std::string& name, bool full, const std::string& middle_formals,
                          const std::string& lane_formals) {
        out << "    import \"DPI-C\" function void " << config.function_prefix << "_" << name
            << (full ? "_full" : "") << "(\n";
        out << "        input chandle ctx";
        if (full) out << ",\n        input longint unsigned time_ns";
        out << middle_formals;
        std::string lanes = lane_formals;
        const std::string type_token = "@TYPE@";
        for (size_t pos; (pos = lanes.find(type_token)) != std::string::npos;) {
            lanes.replace(pos, type_token.size(), full ? "logic" : "bit");
        }
        out << lanes << "\n    );\n";
    };
    auto emitImportPair = [&](const std::string& name, const std::string& middle_formals,
                              const std::string& lane_formals) {
        out << "`ifdef VERILATOR\n";
        emitImport(name, false, middle_formals, lane_formals);
        out << "`endif\n";
        emitImport(name, true, middle_formals, lane_formals);
        out << "\n";
    };
    // One output-writer entry point per comb group: ctx, [time,] initialized,
    // the gens, the group's input lanes (if any) and its output lanes.
    const WrapperCombAnalysis import_analysis = analyzeWrapperCombDependence(ports, model);
    for (size_t group_index = 0; group_index < import_analysis.groups.size(); ++group_index) {
        const auto& group = import_analysis.groups[group_index];
        std::string lanes;
        if (!group.input_leaves.empty()) {
            lanes += std::format(",\n        input @TYPE@ [{}:0] in_lanes",
                                 laneLayout(inputLeafPtrs(ports, group.input_leaves)).total_bits - 1);
        }
        lanes += std::format(",\n        output @TYPE@ [{}:0] out_lanes",
                             laneLayout(outputLeafPtrs(ports, group.output_leaves)).total_bits - 1);
        emitImportPair(std::format("cone_{}", group_index),
                       ",\n        input bit initialized" + svGensFormals(sv_ngens), lanes);
    }
    // One fused entry point per edge process: ctx, [time,] the gens (committing
    // edges only) and every data input's lane.
    const std::string data_lanes =
        data_inputs.empty() ? "" : std::format(",\n        input @TYPE@ [{}:0] in_lanes", data_bits - 1);
    for (const auto& process : sv_edge_processes) {
        emitImportPair(edgeFunctionStem(ports, process), process.commits ? svGensFormals(sv_ngens) : "",
                       data_lanes);
    }
    // Recording variants (+MATE_DPI_RECORD): Verilator only, bit-typed like the fast
    // variants; the edge ones carry the time.
    out << "`ifdef VERILATOR\n";
    for (size_t group_index = 0; group_index < import_analysis.groups.size(); ++group_index) {
        const auto& group = import_analysis.groups[group_index];
        out << "    import \"DPI-C\" function void " << config.function_prefix << "_cone_" << group_index
            << "_rec(\n        input chandle ctx,\n        input bit initialized" << svGensFormals(sv_ngens);
        if (!group.input_leaves.empty()) {
            out << std::format(",\n        input bit [{}:0] in_lanes",
                               laneLayout(inputLeafPtrs(ports, group.input_leaves)).total_bits - 1);
        }
        out << std::format(",\n        output bit [{}:0] out_lanes\n    );\n",
                           laneLayout(outputLeafPtrs(ports, group.output_leaves)).total_bits - 1);
    }
    for (const auto& process : sv_edge_processes) {
        out << "    import \"DPI-C\" function void " << config.function_prefix << "_"
            << edgeFunctionStem(ports, process) << "_rec(\n        input chandle ctx,\n        input longint unsigned time_ns"
            << (process.commits ? svGensFormals(sv_ngens) : "");
        if (!data_inputs.empty()) out << std::format(",\n        input bit [{}:0] in_lanes", data_bits - 1);
        out << "\n    );\n";
    }
    if (sv_ngens && import_analysis.groups.empty()) {
        out << "    import \"DPI-C\" function void " << config.function_prefix << "_rec_sync(\n        input chandle ctx"
            << svGensFormals(sv_ngens) << "\n    );\n";
    }
    if (!ports.async_inputs.empty()) {
        out << "    import \"DPI-C\" function void " << config.function_prefix
            << "_rec_async(\n        input chandle ctx,\n        input longint unsigned time_ns,\n        input bit ["
            << laneLayout(inputLeafPtrs(ports, ports.async_inputs)).total_bits - 1 << ":0] in_lanes\n    );\n";
    }
    out << "`endif\n\n";
    const auto sv_trace_only = traceOnlyInputs(import_analysis, data_inputs);
    if (!sv_trace_only.empty()) {
        out << "    import \"DPI-C\" function void " << config.function_prefix << "_record_trace_inputs(\n";
        out << "        input chandle ctx,\n";
        out << "        input longint unsigned time_ns,\n";
        out << "        input logic [" << laneLayout(inputLeafPtrs(ports, sv_trace_only)).total_bits - 1
            << ":0] in_lanes\n";
        out << "    );\n\n";
    }

    out << "endpackage\n";
    return out.str();
}

// A top-level interface port of the original module, recovered from the
// language-metadata sidecar: the wrapper re-emits it as `<iface>.<modport>
// <name>`, referencing the original interface definition by name (the
// interface sources are compiled alongside the wrapper; it is never
// redeclared or monomorphized here).
struct IfacePortGroup {
    std::string port_name;
    std::string interface_name;
    std::string modport_name;
    // Full member node names ("bus.data") — these appear as individual
    // entries in ModelPorts and must not become wrapper ports themselves.
    std::set<std::string> member_ports;
    // Monomorphized interface parameter values for the elaboration-time guard.
    std::vector<std::pair<std::string, int64_t>> params;
};

std::vector<IfacePortGroup> collectTopIfacePortGroups(const RtlRuntimeModel& model) {
    std::vector<IfacePortGroup> groups;
    const Module& top = model.top();
    for (const auto& record : model.ir().lang_metadata.records) {
        if (record.kind != "sv.interface_port") continue;
        if (record.bindings.empty()) continue;
        // Only interface ports of the top module become wrapper ports.
        if (!record.bindings.front().anchor.module_path.empty()) continue;

        IfacePortGroup group;
        group.port_name = record.name;
        group.interface_name = record.attrs.at("interface");
        group.modport_name = record.attrs.at("modport");
        for (const auto& binding : record.bindings) {
            if (binding.role.starts_with("member:")) {
                group.member_ports.insert(binding.anchor.name);
            } else if (binding.role.starts_with("param:")) {
                const std::string param_name = binding.role.substr(6);
                const Param* param = nullptr;
                for (const auto& p : top.parameters) {
                    if (p.name == binding.anchor.name) { param = &p; break; }
                }
                if (!param) {
                    throw CompilerError(std::format(
                        "mate-dpi-codegen: interface parameter anchor '{}' not "
                        "found in top module parameters", binding.anchor.name));
                }
                auto value = param->value.asInt64();
                if (!value) {
                    throw CompilerError(std::format(
                        "mate-dpi-codegen: interface parameter '{}' has a "
                        "non-integer value", binding.anchor.name));
                }
                group.params.emplace_back(param_name, *value);
            }
        }
        groups.push_back(std::move(group));
    }
    return groups;
}

std::string makeSv(const Config& config, const ModelPorts& ports, const RtlRuntimeModel& model) {
    std::ostringstream out;
    const auto edge_processes = collectEdgeProcesses(ports, model);
    const size_t ngens = countGens(edge_processes);
    const auto input_leaves = allInputLeaves(ports);
    const auto output_leaves = allOutputLeaves(ports);
    const auto iface_groups = collectTopIfacePortGroups(model);
    std::set<std::string> iface_member_ports;
    for (const auto& group : iface_groups) {
        iface_member_ports.insert(group.member_ports.begin(), group.member_ports.end());
    }

    out << "module " << config.module_name << "\n";
    out << "    import " << config.module_name << "_pkg::*;\n";
    out << "(\n";
    std::vector<std::string> port_decls;
    for (const auto& port : ports.inputs) {
        if (iface_member_ports.contains(port.name)) continue;
        // External boundary nets are internal to the wrapper, never pins: the
        // wrapper must stay pin-compatible with the real top module.
        if (port.external) continue;
        port_decls.push_back(svPortDecl("input ", port));
    }
    for (const auto& port : ports.outputs) {
        if (iface_member_ports.contains(port.name)) continue;
        if (port.external) continue;
        port_decls.push_back(svPortDecl("output", port));
    }
    for (const auto& group : iface_groups) {
        // The original interface definition is referenced by name; its
        // members are accessed hierarchically through this port below.
        port_decls.push_back(std::format(
            "    {}.{} {}", group.interface_name, group.modport_name,
            group.port_name));
    }
    for (size_t i = 0; i < port_decls.size(); ++i) {
        out << port_decls[i] << (i + 1 == port_decls.size() ? "\n" : ",\n");
    }
    out << ");\n\n";
    const WrapperCombAnalysis comb_analysis = analyzeWrapperCombDependence(ports, model);
    // Per comb group: the packed output-lane vector its DPI call writes (see
    // LaneLayout); the group's process unpacks it per leaf with part-selects.
    for (size_t group_index = 0; group_index < comb_analysis.groups.size(); ++group_index) {
        const int bits = laneLayout(outputLeafPtrs(ports, comb_analysis.groups[group_index].output_leaves)).total_bits;
        out << "    logic [" << bits - 1 << ":0] mate_cone_" << group_index << "_out;\n";
    }
    for (LeafIndex index : input_leaves) {
        const auto& input = ports.inputs[index.port];
        const auto& leaf = inputLeaf(ports, index);
        if (!input.sv_type_name) continue;
        out << "    logic " << svRange(leaf.type) << svDpiInputWireName(leaf) << ";\n";
        out << "    assign " << svDpiInputWireName(leaf) << " = " << svInputLeafExpr(leaf) << ";\n";
    }
    out << "\n";

    // External module instances. The simulator has the real RTL, so the wrapper
    // instantiates it and wires it to the model boundary: sinks are driven from
    // the DPI, sources feed back in, and clock/reset pass through untouched.
    for (const auto& instance : ports.external_instances) {
        for (const auto& net : instance.ports) {
            out << "    logic " << svRange(net.type) << net.net_name << ";\n";
        }
        // Packed-struct ports: one packed net per port, connected to the
        // instance; each field leaf net maps to its bit range.
        std::set<std::string> declared_bundles;
        for (const auto& net : instance.ports) {
            if (!net.bundle_net || !declared_bundles.insert(*net.bundle_net).second) continue;
            out << "    logic [" << (net.bundle_width - 1) << ":0] " << *net.bundle_net << ";\n";
        }
        for (const auto& net : instance.ports) {
            if (!net.passthrough_source) continue;
            out << "    assign " << net.net_name << " = " << *net.passthrough_source << ";\n";
        }
        for (const auto& net : instance.ports) {
            if (!net.bundle_net) continue;
            const std::string range =
                std::format("{}[{}:{}]", *net.bundle_net, net.bundle_high, net.bundle_low);
            if (net.is_input) {
                out << "    assign " << range << " = " << net.net_name << ";\n";
            } else {
                out << "    assign " << net.net_name << " = " << range << ";\n";
            }
        }
        // One connection per instance port: leaf nets for scalar/vector
        // ports, the bundle net once for a packed-struct port.
        std::vector<std::pair<std::string, std::string>> connections;
        std::set<std::string> connected_bundles;
        for (const auto& net : instance.ports) {
            if (!net.bundle_net) {
                connections.emplace_back(net.port_name, net.net_name);
            } else if (connected_bundles.insert(*net.bundle_net).second) {
                connections.emplace_back(net.port_name, *net.bundle_net);
            }
        }
        out << "    " << instance.module_type;
        if (!instance.parameters.empty()) {
            out << " #(\n";
            for (size_t i = 0; i < instance.parameters.size(); ++i) {
                out << "        ." << instance.parameters[i].first << "("
                    << instance.parameters[i].second << ")"
                    << (i + 1 == instance.parameters.size() ? "\n" : ",\n");
            }
            out << "    )";
        }
        out << " " << instance.sv_instance_name << " (\n";
        for (size_t i = 0; i < connections.size(); ++i) {
            out << "        ." << connections[i].first << "(" << connections[i].second << ")"
                << (i + 1 == connections.size() ? "\n" : ",\n");
        }
        out << "    );\n\n";
    }

    out << "    chandle ctx;\n";
    out << "    logic initialized;\n";
    // One generation counter per committing edge process, written (non-blocking)
    // only by that process, so it is bumped in the NBA region of its edge. The
    // ABI sees the whole vector; see mate_model_abi.h.
    for (size_t i = 0; i < ngens; ++i) {
        out << "    int unsigned gen_" << i << " = 0;\n";
    }
    // Set when +MATE_DPI_TRACE enabled the tracer. An edge that commits nothing
    // still has to settle while tracing: a clock/reset signal is re-registered
    // as its own internal observable in every submodule scope it enters, and
    // those alias slots are only refreshed by an evaluation, so skipping the
    // settle would leave them stale in the waveform even though no simulation
    // state depends on them.
    out << "    logic trace_active;\n";
    // Bit 0 is set when tracing or the eval log is on: the wrapper then calls the _full
    // (time-stamped, 4-state) variant of every hot entry point; see makeCpp. Bit 1 is set by
    // +MATE_DPI_RECORD (Verilator only): the wrapper then calls the _rec variant of every hot
    // entry point (bit-typed like the fast path, plus the time on edge calls).
    out << "    logic [1:0] mate_dbg;\n";

    out << "\n";
    out << "    initial begin\n";
    for (const auto& group : iface_groups) {
        for (const auto& [param_name, value] : group.params) {
            // The compiled model is monomorphized for these parameter values;
            // connecting a differently-parameterized interface instance must
            // fail loudly instead of silently mis-wiring.
            out << "        if (" << group.port_name << "." << param_name
                << " != " << value << ") begin\n";
            out << "            $fatal(1, \"" << config.module_name
                << ": interface port '" << group.port_name
                << "' expects " << group.interface_name << " parameter "
                << param_name << " == " << value << "\");\n";
            out << "        end\n";
        }
    }
    out << "        ctx = " << config.function_prefix << "_create_context();\n";
    out << "        trace_active = 1'b0;\n";
    out << "        mate_dbg = 2'b00;\n";
    out << "        begin\n";
    out << "            string mate_dpi_trace_path;\n";
    out << "            if ($value$plusargs(\"MATE_DPI_TRACE=%s\", mate_dpi_trace_path)) begin\n";
    out << "                " << config.function_prefix
        << "_enable_trace(ctx, mate_dpi_trace_path, $test$plusargs(\"MATE_DPI_TRACE_FLAT\"));\n";
    out << "                trace_active = 1'b1;\n";
    out << "                mate_dbg[0] = 1'b1;\n";
    out << "            end\n";
    out << "        end\n";
    out << "        begin\n";
    out << "            string mate_dpi_eval_log_path;\n";
    out << "            if ($value$plusargs(\"MATE_DPI_EVAL_LOG=%s\", mate_dpi_eval_log_path)) begin\n";
    out << "                " << config.function_prefix
        << "_enable_eval_log(ctx, mate_dpi_eval_log_path);\n";
    out << "                mate_dbg[0] = 1'b1;\n";
    out << "            end\n";
    out << "        end\n";
    out << "        begin\n";
    out << "            string mate_dpi_record_path;\n";
    out << "            if ($value$plusargs(\"MATE_DPI_RECORD=%s\", mate_dpi_record_path)) begin\n";
    out << "`ifdef VERILATOR\n";
    out << "                if (mate_dbg[0]) $fatal(1, \"" << config.module_name
        << ": +MATE_DPI_RECORD cannot be combined with +MATE_DPI_TRACE or +MATE_DPI_EVAL_LOG\");\n";
    out << "                " << config.function_prefix
        << "_enable_record(ctx, mate_dpi_record_path, $timeunit, $timeprecision);\n";
    out << "                mate_dbg[1] = 1'b1;\n";
    out << "`else\n";
    out << "                $fatal(1, \"" << config.module_name << ": +MATE_DPI_RECORD requires Verilator\");\n";
    out << "`endif\n";
    out << "            end\n";
    out << "        end\n";
    out << "        initialized = 1'b0;\n";
    out << "        #0;\n";
    out << "        " << config.function_prefix << "_init_values(\n";
    emitSvCallArgs(out, input_leaves, {}, ports);
    out << "        );\n";
    // No output writes here: the output process below is their only writer; it
    // wakes on `initialized` rising and publishes the post-init values.
    out << "        " << config.function_prefix << "_trace_dump(ctx, $time" << svGensActuals(ngens) << ");\n";
    out << "        initialized = 1'b1;\n";
    out << "    end\n\n";
    out << "    final begin\n";
    out << "        if (ctx != null) begin\n";
    out << "            " << config.function_prefix << "_destroy(ctx);\n";
    out << "        end\n";
    out << "    end\n\n";
    std::vector<LeafIndex> data_inputs;
    data_inputs.reserve(ports.async_inputs.size() + ports.sync_inputs.size());
    data_inputs.insert(data_inputs.end(), ports.async_inputs.begin(), ports.async_inputs.end());
    data_inputs.insert(data_inputs.end(), ports.sync_inputs.begin(), ports.sync_inputs.end());
    auto uniquePortNames = [&](const std::vector<LeafIndex>& indices,
                               const std::set<std::string>* filter) {
        std::vector<std::string> names;
        for (LeafIndex index : indices) {
            const auto& port = ports.inputs[index.port];
            // Filtering keys off the port name (what the comb analysis reports),
            // but an external boundary leaf is sensed through its wrapper net,
            // not through its dotted instance path.
            if (filter && !filter->contains(port.name)) continue;
            const std::string name =
                port.external ? inputLeaf(ports, index).net_name : port.name;
            if (std::find(names.begin(), names.end(), name) == names.end()) {
                names.push_back(name);
            }
        }
        return names;
    };
    auto emitSensitivityList = [&](const std::vector<std::string>& names) {
        if (names.empty()) {
            throw CompilerError("mate-dpi-codegen: always block has an empty sensitivity list");
        }
        for (size_t i = 0; i < names.size(); ++i) {
            if (i) out << " or ";
            out << names.at(i);
        }
    };

    // Output processes: one per comb group (see WrapperOutputGroup), each the ONLY
    // writer of its ports' leaves (and external sink nets); no process reads an
    // input that cannot reach a port it writes, so the wrapper adds no comb loop
    // between groups. Woken by the gen counters (deferred flop commits become visible once
    // the NBA region of an edge's timestep has run), by any input that reaches
    // an output combinationally, and by `initialized` (the model is created in
    // the `initial` block; before that the call just assigns 0 to every output).
    // It is a plain eval_cone call, so a no-op wake-up costs no evaluation.
    //
    // always_comb rather than an explicit @(...) list: the sensitivity is then
    // exactly the variables read here (ctx, initialized, gens, cone inputs),
    // it needs no hand-kept list that could drift from the call arguments, and
    // Verilator schedules it as combinational logic after the NBA region that
    // bumped a gen counter. Consequence: blocking assigns only (Verilator rejects
    // <= in always_comb as COMBDLY), including external sink nets; those are
    // therefore written after the edge's NBA region, so the external module's
    // own always_ff, triggered in the Active region of the edge, still samples
    // their pre-edge value.
    // Each process calls the bit-typed hot variant under Verilator unless
    // mate_dbg (tracing / eval log) is set, and the logic-typed _full variant
    // otherwise (4-state simulators always; see makeCpp).
    auto emitDpiCall = [&](std::string_view indent, const std::string& name, const std::string& middle_args,
                           const std::string& lane_args, bool rec_with_time) {
        const std::string fn = config.function_prefix + "_" + name;
        out << "`ifdef VERILATOR\n";
        // One flag test on the hot path, as before recording existed: mate_dbg is nonzero when
        // tracing / eval log (bit 0) or recording (bit 1) is on.
        out << indent << "if (mate_dbg != 2'b00) begin\n";
        out << indent << "    if (mate_dbg[0]) " << fn << "_full(ctx, $time" << middle_args << lane_args << ");\n";
        out << indent << "    else " << fn << "_rec(ctx" << (rec_with_time ? ", $time" : "")
            << middle_args << lane_args << ");\n";
        out << indent << "end else " << fn << "(ctx" << middle_args << lane_args << ");\n";
        out << "`else\n";
        out << indent << fn << "_full(ctx, $time" << middle_args << lane_args << ");\n";
        out << "`endif\n";
    };
    for (size_t group_index = 0; group_index < comb_analysis.groups.size(); ++group_index) {
        const auto& group = comb_analysis.groups[group_index];
        const std::string out_vec = std::format("mate_cone_{}_out", group_index);
        std::string lane_args;
        if (!group.input_leaves.empty()) lane_args += ", " + svLaneConcat(ports, group.input_leaves, "            ");
        lane_args += ", " + out_vec;
        out << "    always_comb begin\n";
        emitDpiCall("        ", std::format("cone_{}", group_index), ", initialized" + svGensActuals(ngens), lane_args, false);
        const LaneLayout out_layout = laneLayout(outputLeafPtrs(ports, group.output_leaves));
        for (size_t j = 0; j < group.output_leaves.size(); ++j) {
            const LeafIndex index = group.output_leaves[j];
            const auto& port = ports.outputs[index.port];
            const auto& output = outputLeaf(ports, index);
            const int low = out_layout.bit[j];
            const std::string lane = std::format("{}[{}:{}]", out_vec, low + output.type.width - 1, low);
            out << "        " << svOutputLeafExpr(output) << " = "
                << svOutputLeafValueExpr(port, output, lane) << ";\n";
        }
        out << "    end\n\n";
    }

    // Each edge process stores every data input at its edge (see makeCpp) and
    // the comb cones apply their own support inputs, so there is no
    // record-only block. Inputs that reach no cone (they only feed flop D) are
    // not applied between edges; they matter only to the DPI-side trace, whose
    // internal observables should follow them. While tracing, this process
    // records them (and does the per-instant trace batching); it writes no
    // outputs and does nothing when tracing is off.
    const auto trace_only_inputs = traceOnlyInputs(comb_analysis, data_inputs);
    if (!trace_only_inputs.empty()) {
        out << "    always @(";
        emitSensitivityList(uniquePortNames(trace_only_inputs, nullptr));
        out << ") begin\n";
        out << "        if (initialized && trace_active) begin\n";
        out << "            " << config.function_prefix << "_record_trace_inputs(ctx, $time, "
            << svLaneConcat(ports, trace_only_inputs, "                ") << ");\n";
        out << "        end\n";
        out << "    end\n\n";
    }
    // Recording (+MATE_DPI_RECORD): async data inputs are recorded when they change
    // (ASYNC records carry their own $time). An unknown (X/Z) value is fatal, like on the
    // _full path.
    if (!ports.async_inputs.empty()) {
        out << "`ifdef VERILATOR\n";
        out << "    always @(";
        emitSensitivityList(uniquePortNames(ports.async_inputs, nullptr));
        out << ") begin\n";
        out << "        if (initialized && mate_dbg[1]) begin\n";
        out << "            if ($isunknown(" << svLaneConcat(ports, ports.async_inputs, "                ")
            << ")) $fatal(1, \"" << config.module_name << " only accepts 2-state async data inputs while recording\");\n";
        out << "            " << config.function_prefix << "_rec_async(ctx, $time, "
            << svLaneConcat(ports, ports.async_inputs, "                ") << ");\n";
        out << "        end\n";
        out << "    end\n";
        out << "`endif\n\n";
    }
    // Edge processes: one per (clock/reset signal, edge). They write NO outputs.
    // Each makes ONE fused DPI call (see makeCpp): it stores every data input;
    // an edge that commits (a clock's active edge, a reset's active edge) also
    // settles any due deferred commit, snapshots pre-edge D (keyed by the gen
    // vector) and fills the domain's pending buffer, then the process bumps its
    // OWN generation counter with a non-blocking assign, so the commit becomes
    // visible exactly after the NBA region. Plain 'always' (not always_ff): it
    // calls DPI. The other edge of each signal commits nothing but still has to
    // publish the signal's level (async-reset priority reads it; clock-as-data
    // reaches D), so it only stores the level and, when tracing, dumps.
    // Edge detection is the event itself (no last_* state); the level is
    // re-checked to be 2-state.
    const std::string data_lane_args =
        data_inputs.empty() ? "" : ", " + svLaneConcat(ports, data_inputs, "                ");
    auto emitEdgeProcess = [&](const std::string& net, const EdgeProcess& process) {
        const edge_t edge = process.edge;
        const char* level = edge == POSEDGE ? "1" : "0";
        out << "    always @(" << (edge == POSEDGE ? "posedge " : "negedge ") << net << ") begin\n";
        out << "        if (initialized) begin\n";
        out << "            if (" << net << " !== 1'b" << level << ") begin\n";
        out << "                $fatal(1, \"" << config.module_name
            << " only accepts 2-state " << net << " values\");\n";
        out << "            end\n";
        emitDpiCall("            ", edgeFunctionStem(ports, process),
                    process.commits ? svGensActuals(ngens) : "", data_lane_args, true);
        if (process.commits) {
            out << "            gen_" << process.gen_index << " <= gen_" << process.gen_index << " + 1;\n";
        } else {
            out << "            if (trace_active) " << config.function_prefix
                << "_trace_dump(ctx, $time" << svGensActuals(ngens) << ");\n";
        }
        out << "        end\n";
        out << "    end\n\n";
    };
    for (const auto& process : edge_processes) {
        const auto& port = ports.inputs[process.port_index];
        emitEdgeProcess(process.is_clock ? clockNetName(port) : port.name, process);
    }

    // Trace process (writes no outputs): dumps once the NBA region of an edge
    // has made its commits visible, i.e. when any generation counter changed.
    // trace_dump itself syncs and evaluates, so it does not depend on running
    // after the output processes.
    if (ngens) {
        out << "    always @(";
        for (size_t i = 0; i < ngens; ++i) out << (i ? " or " : "") << "gen_" << i;
        out << ") begin\n";
        out << "        if (initialized && trace_active) " << config.function_prefix
            << "_trace_dump(ctx, $time" << svGensActuals(ngens) << ");\n";
        // Recording: release due pendings at the NBA of the edge's own timestep, so their
        // COMMIT / RESET records are written even when no other call happens.
        if (comb_analysis.groups.empty()) {
            out << "`ifdef VERILATOR\n";
            out << "        if (initialized && mate_dbg[1]) " << config.function_prefix << "_rec_sync(ctx"
                << svGensActuals(ngens) << ");\n";
            out << "`endif\n";
        }
        out << "    end\n\n";
    }
    out << "endmodule\n";
    return out.str();
}

int generatedClockIdForDomain(const RtlRuntimeModel& model, ClockId domain) {
    for (size_t i = 0; i < model.metadata().clocks.size(); ++i) {
        if (model.metadata().clocks[i].domain_id == domain) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

// Replay domain of a signal (generated_model_metadata.h kGeneratedDomain*): the ABI clock id of a
// synchronous signal, -1 async (data, clock, reset), -2 static,
// -3 (kGeneratedDomainNoClock) synchronous to a domain with no ABI clock: only replay needs the clock, so
// builds that never replay must not fail on it (replay throws on such a signal).
int generatedDomainForSync(const RtlRuntimeModel& model, const SyncType& sync_type) {
    if (const auto* sync = std::get_if<SyncSignal>(&sync_type)) {
        const int id = generatedClockIdForDomain(model, sync->clock_domain);
        return id < 0 ? -3 : id;
    }
    if (std::holds_alternative<StaticSignal>(sync_type)) return -2;
    return -1;
}

int generatedResetIdForDomain(const RtlRuntimeModel& model, ResetId domain) {
    for (size_t i = 0; i < model.metadata().resets.size(); ++i) {
        if (model.metadata().resets[i].domain_id == domain) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

// One per output translation unit holding a subset of the design's
// evaluateCombinationalChunkN functions, so they can be compiled by separate
// compiler processes in parallel (see dpi_lib_link.h). `file_index` becomes
// part of the generated file name.
struct NativeCombinationalChunkFile {
    size_t file_index = 0;
    std::string cpp_text;
};

struct NativeCombinationalCode {
    // Self-contained translation units, each holding a subset of the
    // evaluateCombinationalChunkN function bodies (external linkage, so the
    // dispatcher below can call them across files).
    std::vector<NativeCombinationalChunkFile> chunk_files;
    // extern prototypes for every evaluateCombinationalChunkN, to embed in
    // the main model.cpp so the dispatcher can call them.
    std::string chunk_declarations;
    // The small evaluateOutputs() / evaluateD() dispatchers to embed in model.cpp.
    std::string dispatcher_text;
    // Total word count of the contiguous cross-chunk spill buffer; per-value
    // offsets are baked into the generated chunk code as constants.
    size_t spill_words_count = 0;
};

// Splitting the topo order into cost-bounded chunks keeps each generated
// function's statement count bounded. A single flat function over a large
// design's full node count (hundreds of thousands of statements/locals) makes
// C++ compiler register allocation and instruction scheduling blow up.
//
// Chunk boundaries are chosen by accumulated *cost*, not raw node count: an
// ordinary node costs 1 (one generated statement), but a MUX node's own
// codegen emits one `case` body per distinct arm value plus the non-default
// labels (see muxEmissionPlan / combinationalNodeCost below), so a single MUX
// can still be worth many "cost-1" nodes despite being one DFG node. Node-count-only chunking let a run of topologically
// adjacent giant MUXes (e.g. several sibling decoder outputs computed from
// the same selector) land in the same function purely by coincidence of
// order, producing one 90k+ line outlier function no per-file parallelism
// could subdivide. Accumulating cost instead means a single oversized node
// can blow past the budget by itself and immediately close its own
// (appropriately tiny) chunk, rather than sharing a function with 22 other
// equally oversized siblings.
//
// The budget also controls how many values cross chunk boundaries: every
// crossing value is spilled to the cross-chunk word buffer and reloaded at
// each remote use, so undersized chunks turn the "locals in registers"
// codegen back into a memory-indexed temporaries array (the budget-50 first
// cut spilled 98k of ibex_core's ~300k nodes). Measured on ibex_core
// (July 2026, -O1): budget 4000 gives a 96s clean verilator-DPI build;
// budget 16000 gives 609s with identical sim speed and a near-identical
// spill count (spill count is bounded by topo-order locality, not budget),
// so bigger chunks only buy superlinear per-function compile cost.
constexpr size_t kCombinationalChunkCostBudget = 4000;

// MUX arms sharing a data value share one generated `case` body. With no MUX
// default the keys cover every selector value (DFG invariant), so the largest
// group (most keys) becomes the switch `default:` (first on ties, groups in
// first-appearance order); with a MUX default every group's keys are
// emitted and the default data is the `default:`. Wide decode muxes (e.g. a
// 4096-arm CSR read mux with ~130 distinct values) therefore emit — and cost
// — per distinct value, not per arm. Arms group by value identity: CONSTs by
// (value, width, sign), anything else by data node. Exact keys are labels of
// one `switch (selector)`; masked keys get one `switch (selector & M)` per
// distinct mask M (keys are disjoint, so the switches' order is free).
struct MuxEmissionGroup {
    size_t representative_arm = 0;
    std::vector<DFGMuxKey> keys;
};

struct MuxEmissionPlan {
    std::vector<MuxEmissionGroup> groups;
    // Index into groups emitted as `default:` when the MUX has no default.
    std::optional<size_t> default_group;
    // The MUX's own default data, emitted as `default:`.
    const DFGNode* default_data = nullptr;

    size_t generatedLineCount() const {
        size_t labels = 0;
        std::set<std::string> masks;
        for (size_t i = 0; i < groups.size(); ++i) {
            if (default_group && *default_group == i) continue;
            labels += groups[i].keys.size();
            for (const DFGMuxKey& key : groups[i].keys) {
                if (!key.isExact()) masks.insert(key.mask.toHexString());
            }
        }
        return labels + groups.size() + masks.size() + (default_data ? 1 : 0);
    }
};

MuxEmissionPlan muxEmissionPlan(const DFGNode* node) {
    using ArmKey = std::tuple<const DFGNode*, std::string, int>;
    MuxEmissionPlan plan;
    std::map<ArmKey, size_t> group_for_key;
    for (size_t i = 0; i < node->muxArmCount(); ++i) {
        const DFGNode* data = node->muxArmData(i).node;
        ArmKey key = data->kind() == DFGOp::CONST
            ? ArmKey{nullptr, data->constValue().toHexString(),
                     data->type ? data->type->width : -1}
            : ArmKey{data, std::string(), 0};
        auto [it, inserted] = group_for_key.try_emplace(key, plan.groups.size());
        if (inserted) plan.groups.push_back({i, {}});
        const auto& keys = node->muxArmKeys(i);
        auto& group_keys = plan.groups[it->second].keys;
        group_keys.insert(group_keys.end(), keys.begin(), keys.end());
    }

    plan.default_data = node->muxDefault();
    if (!plan.default_data) {
        size_t largest = 0;
        for (size_t i = 1; i < plan.groups.size(); ++i) {
            if (plan.groups[i].keys.size() > plan.groups[largest].keys.size()) largest = i;
        }
        plan.default_group = largest;
    }
    return plan;
}

size_t combinationalNodeCost(const DFGNode* node) {
    if (node->kind() == DFGOp::MUX) {
        return std::max<size_t>(1, muxEmissionPlan(node).generatedLineCount());
    }
    return 1;
}

// Chunk *functions* (kCombinationalChunkCostBudget above) bound per-function
// compiler blowup; chunk *files* bound wall-clock compile time by letting
// independent functions compile on separate cores. Aim for roughly twice the
// available hardware threads: enough to keep every core fed even when a few
// files finish early, without so many tiny files that process-spawn overhead
// dominates.
size_t nativeCombinationalFileCount(size_t chunk_count) {
    if (chunk_count == 0) return 0;
    const size_t hardware_threads = std::max<size_t>(1, std::thread::hardware_concurrency());
    return std::max<size_t>(1, std::min(chunk_count, hardware_threads * 2));
}

NativeCombinationalCode makeNativeCombinationalCpp(const RtlRuntimeModel& model,
                                                   bool emit_observables,
                                                   const NativeWordLayout& layout) {
    if (!model.top().dfg) {
        throw CompilerError("mate-dpi-codegen: top module has no DFG");
    }

    // OUTPUT region first, then the D region, each in DFS topo order. The
    // concatenation is a valid topo order: the OUTPUT region is closed under
    // predecessors. Values crossing regions are spilled like any value crossing
    // chunks (chunks never span the region boundary).
    const EvalRegions regions = computeEvalRegions(model, emit_observables);
    std::vector<const DFGNode*> order;
    size_t output_region_size = 0;
    {
        const auto dfs_order = topoOrder(*model.top().dfg);
        order.reserve(dfs_order.size());
        for (const DFGNode* node : dfs_order) {
            if (regions.output_nodes.contains(node)) order.push_back(node);
        }
        output_region_size = order.size();
        for (const DFGNode* node : dfs_order) {
            if (!regions.output_nodes.contains(node)) order.push_back(node);
        }
    }

    auto checkedType = [&](const DFGNode* node) -> const Type& {
        if (!node || !node->type || node->type->width <= 0) {
            throw CompilerError(std::format(
                "mate-dpi-codegen: DFG node '{}' has no resolved type",
                node ? node->str() : "<null>"));
        }
        // Node types are width-only: every generated value is a FixedValue<W, false>.
        if (const std::string why = dfgNodeTypeShapeViolation(*node->type); !why.empty()) {
            throw CompilerError(std::format(
                "[BUG] mate-dpi-codegen: DFG node '{}' has a non-width-only type ({})",
                node->str(), why));
        }
        return *node->type;
    };

    // The instance word buffer (NativeWordLayout): every input, output, storage
    // and spill access is a constant offset off `m`.
    constexpr std::string_view kChunkParams = "uint64_t* m";

    // Chunk boundaries: walk the topo order accumulating combinationalNodeCost,
    // closing a chunk once accumulated cost reaches the budget. A single node
    // whose own cost already meets or exceeds the budget (e.g. a wide MUX)
    // gets a chunk of its own rather than sharing one with whatever else
    // happens to be topologically adjacent.
    //
    // Contiguous slicing over the DFS post-order beat greedy cone clustering
    // ("join your deepest producer's chunk if under budget") when measured on
    // ibex_core: clustering produced slightly *more* cross-chunk spills
    // (94.8k vs 91.6k words) and slower compiles, because crossings are
    // dominated by high-fanout values no assignment can localize, while
    // pulling nodes into older chunks breaks up the contiguous cone runs the
    // DFS order provides. Revisit only with a real (multilevel, cut-
    // minimizing, acyclic) partitioner, and only after DFG re-vectorization
    // changes the graph's granularity.
    // Each region is chunked on its own: chunks [0, output_chunk_count) are the
    // OUTPUT region, the rest the D region.
    std::vector<std::pair<size_t, size_t>> chunk_ranges;
    std::array<size_t, 2> region_cost{};
    std::array<size_t, 2> region_computed{};
    auto chunkRegion = [&](size_t region_begin, size_t region_end, size_t region) {
        size_t begin = region_begin;
        size_t running_cost = 0;
        for (size_t i = region_begin; i < region_end; ++i) {
            const size_t cost = combinationalNodeCost(order[i]);
            const DFGOp kind = order[i]->kind();
            if (kind != DFGOp::INPUT && kind != DFGOp::CONST && kind != DFGOp::X) {
                region_cost[region] += cost;
                ++region_computed[region];
            }
            running_cost += cost;
            if (running_cost >= kCombinationalChunkCostBudget) {
                chunk_ranges.emplace_back(begin, i + 1);
                begin = i + 1;
                running_cost = 0;
            }
        }
        if (begin < region_end) {
            chunk_ranges.emplace_back(begin, region_end);
        }
    };
    chunkRegion(0, output_region_size, 0);
    const size_t output_chunk_count = chunk_ranges.size();
    chunkRegion(output_region_size, order.size(), 1);
    const size_t chunk_count = chunk_ranges.size();
    auto chunkFnName = [](size_t chunk_index) {
        return std::format("evaluateCombinationalChunk{}", chunk_index);
    };

    std::map<const DFGNode*, size_t> topo_index_for_node;
    std::map<const DFGNode*, size_t> chunk_index_for_node;
    for (size_t chunk_index = 0; chunk_index < chunk_ranges.size(); ++chunk_index) {
        const auto [begin, end] = chunk_ranges[chunk_index];
        for (size_t i = begin; i < end; ++i) {
            topo_index_for_node[order[i]] = i;
            chunk_index_for_node[order[i]] = chunk_index;
        }
    }

    std::map<const DFGNode*, std::vector<const DFGNode*>> users;
    for (const auto& node : model.top().dfg->nodes) {
        DFGTraversal::forEachInput(node.get(), [&](size_t, const DFGOutput& input) {
            users[input.node].push_back(node.get());
        });
    }

    std::map<const DFGNode*, std::vector<size_t>> output_indices_for_node;
    for (const auto& output : model.metadata().output_leaves) {
        output_indices_for_node[output.node].push_back(output.id.value);
    }

    // Values crossing a chunk boundary spill to one contiguous word buffer.
    // Each spilled node gets a static word offset; the runtime only needs the
    // buffer's total word count (no per-value slot metadata).
    std::map<const DFGNode*, size_t> spill_offset_for_node;
    size_t spill_words_count = 0;
    auto needs_spill = [&](const DFGNode* node) {
        const DFGOp kind = node->kind();
        if (kind == DFGOp::INPUT || kind == DFGOp::CONST || kind == DFGOp::X) return false;
        const size_t node_chunk = chunk_index_for_node.at(node);
        for (const DFGNode* user : users[node]) {
            if (chunk_index_for_node.at(user) != node_chunk) return true;
        }
        return false;
    };
    for (const DFGNode* node : order) {
        if (!needs_spill(node)) continue;
        spill_offset_for_node[node] = spill_words_count;
        spill_words_count += wordops::wordCount(checkedType(node).width);
    }

    auto localName = [&](const DFGNode* node) {
        return std::format("t{}", topo_index_for_node.at(node));
    };

    // `expr` is the value of `src`, used where a value of `type` is required. The widths
    // must already be equal (the DFG equal-width contract); nothing is extended or relabelled.
    auto sameWidthExpr = [&](const std::string& expr, const DFGNode* src, const Type& type,
                             const DFGNode* user) {
        const Type& src_type = checkedType(src);
        if (src_type.width != type.width) {
            throw CompilerError(std::format(
                "[BUG] mate-dpi-codegen: {} reads {} ({} bits) where {} bits are required",
                user->str(), src->str(), src_type.width, type.width));
        }
        return expr;
    };

    auto inputLoadExpr = [&](size_t input_id, const Type& type) {
        return std::format("{}::fromWords({}, {})", fixedValueType(type), layout.inputAt(input_id),
                           layout.input_words.at(input_id));
    };
    auto storageLoadExpr = [&](size_t index, const Type& type) {
        return std::format("{}::fromWords({}, {})", fixedValueType(type), layout.storageAt(index),
                           layout.storage_words.at(index));
    };
    auto storageStore = [&](size_t index) {
        return std::format(".copyToWords({}, {});\n", layout.storageAt(index), layout.storage_words.at(index));
    };

    auto spillLoadExpr = [&](size_t offset, const Type& type) {
        return std::format("{}::fromWords({}, {})",
                           fixedValueType(type),
                           layout.spillAt(offset),
                           wordops::wordCount(type.width));
    };

    const size_t file_count = nativeCombinationalFileCount(chunk_count);
    // Chunk *files* still need their own size-based bin-packing on top of the
    // cost-aware chunk boundaries above: even with cost-bounded chunks, wildly
    // different chunk sizes can still coexist (a chunk holding one huge MUX vs.
    // a chunk holding 50 trivial nodes), so generate each chunk's text into
    // its own buffer first, then bin-pack by text size (largest-first onto
    // the currently smallest file) rather than assigning contiguous
    // chunk-index ranges to files.
    std::vector<std::string> chunk_texts(chunk_count);
    std::ostringstream declarations_out;

    for (size_t chunk_index = 0; chunk_index < chunk_count; ++chunk_index) {
        const auto [begin, end] = chunk_ranges[chunk_index];
        std::ostringstream out;
        std::map<const DFGNode*, std::string> local_value_expr;

        auto nodeValue = [&](const DFGNode* node) -> std::string {
            auto local_it = local_value_expr.find(node);
            if (local_it != local_value_expr.end()) return local_it->second;

            const auto& type = checkedType(node);
            if (node->kind() == DFGOp::INPUT) {
                if (const auto* input = findInputForNode(model.metadata(), node)) {
                    return inputLoadExpr(input->id.value, type);
                }
                if (auto storage_index = storageIndexForObservable(
                        model, node, RuntimeObservableKind::FlopQ)) {
                    return storageLoadExpr(*storage_index, type);
                }
            }
            if (node->kind() == DFGOp::CONST) {
                return fixedValueFromTypeExpr(node->constValue(), type);
            }
            if (node->kind() == DFGOp::X) {
                return std::format("{}::zero()", fixedValueType(type));
            }
            if (auto spill_it = spill_offset_for_node.find(node); spill_it != spill_offset_for_node.end()) {
                return spillLoadExpr(spill_it->second, type);
            }
            throw CompilerError(std::format(
                "mate-dpi-codegen: generated value for node '{}' is not available in chunk {}",
                node->str(), chunk_index));
        };

        auto binaryExpr = [&](const DFGNode* node, std::string_view op_name) {
            auto inputs = node->binaryInputs();
            return std::format("{}.{}({})",
                               nodeValue(inputs.lhs.node),
                               op_name,
                               nodeValue(inputs.rhs.node));
        };

        declarations_out << "extern void " << chunkFnName(chunk_index) << "(" << kChunkParams << ");\n";
        out << "void " << chunkFnName(chunk_index) << "(" << kChunkParams << ") {\n";

        for (size_t topo_index = begin; topo_index < end; ++topo_index) {
            const DFGNode* node = order[topo_index];
            const DFGOp kind = node->kind();
            const auto& type = checkedType(node);

            if (kind == DFGOp::INPUT || kind == DFGOp::CONST || kind == DFGOp::X) {
                continue;
            }

            // Per-op lowering must match the reference semantics in
            // mateir/dfg_eval.cpp, which compile-time rewrites
            // (constant_fold) evaluate through.
            std::string expr;
            {
                // Equal-width contract (dfg_types checkDfgOperandContracts): the
                // producer made the widths equal; nothing is extended here.
                auto requireWidth = [&](const DFGNode* operand, int want) {
                    if (checkedType(operand).width != want) {
                        throw CompilerError(std::format(
                            "[BUG] mate-dpi-codegen: {} operand {} is {} bits, expected {}",
                            node->str(), operand->str(), checkedType(operand).width, want));
                    }
                };
                switch (kind) {
                    case DFGOp::ADD: case DFGOp::SUB: case DFGOp::MUL:
                    case DFGOp::BITWISE_AND: case DFGOp::BITWISE_OR:
                    case DFGOp::BITWISE_XOR: case DFGOp::BITWISE_XNOR: {
                        auto in = node->binaryInputs();
                        requireWidth(in.lhs.node, type.width);
                        requireWidth(in.rhs.node, type.width);
                        break;
                    }
                    case DFGOp::EQ: case DFGOp::LT: case DFGOp::LE: case DFGOp::GT:
                    case DFGOp::GE: case DFGOp::SLT: case DFGOp::SLE: case DFGOp::SGT:
                    case DFGOp::SGE: {
                        auto in = node->binaryInputs();
                        requireWidth(in.rhs.node, checkedType(in.lhs.node).width);
                        requireWidth(node, 1);
                        break;
                    }
                    case DFGOp::SHL: case DFGOp::SHR: case DFGOp::ASR:
                        requireWidth(node->binaryInputs().lhs.node, type.width);
                        break;
                    case DFGOp::UNARY_NEGATE: case DFGOp::BITWISE_NOT:
                        requireWidth(node->unaryInputs().operand.node, type.width);
                        break;
                    case DFGOp::SIGNAL: case DFGOp::OUTPUT:
                        if (auto driver = node->driver()) requireWidth(driver->node, type.width);
                        break;
                    case DFGOp::MUX:
                        for (size_t i = 0; i < node->muxArmCount(); ++i) {
                            requireWidth(node->muxArmData(i).node, type.width);
                        }
                        if (node->muxDefault()) requireWidth(node->muxDefault(), type.width);
                        break;
                    default:
                        break;
                }
            }
            switch (kind) {
                case DFGOp::SIGNAL:
                case DFGOp::OUTPUT:
                    if (auto driver = node->driver()) {
                        expr = nodeValue(driver->node);
                    } else {
                        throw CompilerError(std::format(
                            "mate-dpi-codegen: driven node '{}' has no driver", node->str()));
                    }
                    break;

                case DFGOp::ADD:
                case DFGOp::SUB:
                case DFGOp::MUL: {
                    auto inputs = node->binaryInputs();
                    const char* op =
                        kind == DFGOp::ADD ? "add" : (kind == DFGOp::SUB ? "sub" : "mul");
                    expr = std::format("{}.{}({})",
                                       nodeValue(inputs.lhs.node),
                                       op,
                                       nodeValue(inputs.rhs.node));
                    break;
                }

                case DFGOp::EQ:
                    expr = std::format("mate::FixedValue<1, false>::fromU64({} ? 1 : 0)",
                                       binaryExpr(node, "eq"));
                    break;
                case DFGOp::LT:
                case DFGOp::LE:
                case DFGOp::GT:
                case DFGOp::GE:
                case DFGOp::SLT:
                case DFGOp::SLE:
                case DFGOp::SGT:
                case DFGOp::SGE: {
                    auto inputs = node->binaryInputs();
                    // The op alone picks the reading; operand node signs are not consulted.
                    const bool is_signed = kind == DFGOp::SLT || kind == DFGOp::SLE ||
                                           kind == DFGOp::SGT || kind == DFGOp::SGE;
                    const std::string less = is_signed
                        ? std::format("{}.signedLt({})",
                                      nodeValue(inputs.lhs.node),
                                      nodeValue(inputs.rhs.node))
                        : std::format("{}.unsignedLt({})",
                                      nodeValue(inputs.lhs.node),
                                      nodeValue(inputs.rhs.node));
                    const std::string reverse_less = is_signed
                        ? std::format("{}.signedLt({})",
                                      nodeValue(inputs.rhs.node),
                                      nodeValue(inputs.lhs.node))
                        : std::format("{}.unsignedLt({})",
                                      nodeValue(inputs.rhs.node),
                                      nodeValue(inputs.lhs.node));
                    if (kind == DFGOp::LT || kind == DFGOp::SLT) {
                        expr = std::format("mate::FixedValue<1, false>::fromU64(({}) ? 1 : 0)", less);
                    } else if (kind == DFGOp::LE || kind == DFGOp::SLE) {
                        expr = std::format("mate::FixedValue<1, false>::fromU64((({}) || {}.eq({})) ? 1 : 0)",
                                           less,
                                           nodeValue(inputs.lhs.node),
                                           nodeValue(inputs.rhs.node));
                    } else if (kind == DFGOp::GT || kind == DFGOp::SGT) {
                        expr = std::format("mate::FixedValue<1, false>::fromU64(({}) ? 1 : 0)", reverse_less);
                    } else {
                        expr = std::format("mate::FixedValue<1, false>::fromU64(!({}) ? 1 : 0)", less);
                    }
                    break;
                }

                case DFGOp::SHL:
                    expr = std::format("{}.shl({}.lowU64())",
                                       nodeValue(node->binaryInputs().lhs.node),
                                       nodeValue(node->binaryInputs().rhs.node));
                    break;
                case DFGOp::SHR:
                    expr = std::format("{}.shr({}.lowU64(), false)",
                                       nodeValue(node->binaryInputs().lhs.node),
                                       nodeValue(node->binaryInputs().rhs.node));
                    break;
                case DFGOp::ASR:
                    expr = std::format("{}.shr({}.lowU64(), true)",
                                       nodeValue(node->binaryInputs().lhs.node),
                                       nodeValue(node->binaryInputs().rhs.node));
                    break;

                case DFGOp::MUX: {
                    const auto plan = muxEmissionPlan(node);
                    const int key_width = node->muxKeyWidth();
                    const DFGNode* default_data = plan.default_data
                        ? plan.default_data
                        : node->muxArmData(plan.groups.at(*plan.default_group).representative_arm).node;
                    auto groupData = [&](const MuxEmissionGroup& group) {
                        const DFGNode* arm = node->muxArmData(group.representative_arm).node;
                        return sameWidthExpr(nodeValue(arm), arm, type, node);
                    };
                    auto emitted = [&](size_t g) { return !(plan.default_group && *plan.default_group == g); };
                    // Two-way MUX: one emitted group of exact keys (a few labels) plus the
                    // default -> FixedValue::select on an equality test, no lambda/switch.
                    // Exact-key equality on the zero-extended selector word is the same
                    // whatever the label signedness (the switch path's int64/uint64 choice).
                    if (key_width <= 64) {
                        std::optional<size_t> only_group;
                        size_t emitted_groups = 0;
                        for (size_t g = 0; g < plan.groups.size(); ++g) {
                            if (!emitted(g)) continue;
                            ++emitted_groups;
                            only_group = g;
                        }
                        constexpr size_t kMaxTwoWayKeys = 4;
                        if (emitted_groups == 1) {
                            const auto& keys = plan.groups[*only_group].keys;
                            bool all_exact = !keys.empty() && keys.size() <= kMaxTwoWayKeys;
                            for (const DFGMuxKey& key : keys) all_exact &= key.isExact();
                            if (all_exact) {
                                const std::string sel = nodeValue(node->muxSelector().node);
                                std::string cond;
                                for (const DFGMuxKey& key : keys) {
                                    if (!cond.empty()) cond += " | ";
                                    cond += std::format("({}.lowU64() == 0x{:x}ULL)", sel, key.value.lowU64());
                                }
                                expr = std::format("{}::select({}, {}, {})", fixedValueType(type), cond,
                                                   groupData(plan.groups[*only_group]),
                                                   sameWidthExpr(nodeValue(default_data), default_data, type, node));
                                break;
                            }
                        }
                    }
                    expr = std::format("[&]() -> {} {{\n", fixedValueType(type));
                    if (key_width <= 64) {
                        // Masks in first-appearance order; labels >= 2^63 need an unsigned switch.
                        std::vector<std::string> masks;
                        std::map<std::string, uint64_t> mask_bits;
                        bool unsigned_labels = false;
                        for (size_t g = 0; g < plan.groups.size(); ++g) {
                            if (!emitted(g)) continue;
                            for (const DFGMuxKey& key : plan.groups[g].keys) {
                                unsigned_labels |= (key.value.lowU64() >> 63) != 0 ||
                                                   (!key.isExact() && (key.mask.lowU64() >> 63) != 0);
                                if (key.isExact()) continue;
                                const std::string m = key.mask.toHexString();
                                if (mask_bits.try_emplace(m, key.mask.lowU64()).second) masks.push_back(m);
                            }
                        }
                        const std::string ctype = unsigned_labels ? "uint64_t" : "int64_t";
                        auto label = [&](uint64_t v) {
                            return unsigned_labels ? std::format("{}ULL", v)
                                                   : std::format("{}", static_cast<int64_t>(v));
                        };
                        expr += std::format("        const {} selector = static_cast<{}>({}.lowU64());\n",
                                            ctype, ctype, nodeValue(node->muxSelector().node));
                        for (const std::string& m : masks) {
                            expr += std::format("        switch (selector & {}) {{\n", label(mask_bits.at(m)));
                            for (size_t g = 0; g < plan.groups.size(); ++g) {
                                if (!emitted(g)) continue;
                                std::string labels;
                                for (const DFGMuxKey& key : plan.groups[g].keys) {
                                    if (key.isExact() || key.mask.toHexString() != m) continue;
                                    labels += std::format(" case {}:", label(key.value.lowU64()));
                                }
                                if (labels.empty()) continue;
                                expr += std::format("           {} return {};\n", labels, groupData(plan.groups[g]));
                            }
                            expr += "            default: break;\n";
                            expr += "        }\n";
                        }
                        bool any_exact = false;
                        for (size_t g = 0; g < plan.groups.size(); ++g) {
                            if (!emitted(g)) continue;
                            for (const DFGMuxKey& key : plan.groups[g].keys) any_exact |= key.isExact();
                        }
                        if (masks.empty() || any_exact) {
                            expr += "        switch (selector) {\n";
                            for (size_t g = 0; g < plan.groups.size(); ++g) {
                                if (!emitted(g)) continue;
                                std::string labels;
                                for (const DFGMuxKey& key : plan.groups[g].keys) {
                                    if (key.isExact()) labels += std::format(" case {}:", label(key.value.lowU64()));
                                }
                                if (labels.empty()) continue;
                                expr += std::format("           {} return {};\n", labels, groupData(plan.groups[g]));
                            }
                            expr += std::format("            default: return {};\n",
                                                sameWidthExpr(nodeValue(default_data), default_data, type, node));
                            expr += "        }\n";
                        } else {
                            expr += std::format("        return {};\n", sameWidthExpr(nodeValue(default_data), default_data, type, node));
                        }
                    } else {
                        // Wider than 64 bits: a key whose mask fits one 64-bit window compares
                        // that window; any other key compares the whole selector.
                        const Type key_type = Type::makeInteger(key_width, false);
                        expr += std::format("        const auto selector = {};\n",
                                            sameWidthExpr(nodeValue(node->muxSelector().node), node->muxSelector().node, key_type, node));
                        for (size_t g = 0; g < plan.groups.size(); ++g) {
                            if (!emitted(g)) continue;
                            for (const DFGMuxKey& key : plan.groups[g].keys) {
                                int lo = 0;
                                while (lo < key_width && !key.mask.getBit(lo)) ++lo;
                                int hi = key_width - 1;
                                while (hi > lo && !key.mask.getBit(hi)) --hi;
                                std::string test;
                                if (lo == key_width) {
                                    test = "true";
                                } else if (hi - lo < 64 && !key.isExact()) {
                                    test = std::format("(selector.shr({}, false).lowU64() & 0x{:x}ULL) == 0x{:x}ULL",
                                                       lo, key.mask.slice(hi, lo).lowU64(),
                                                       key.value.slice(hi, lo).lowU64());
                                } else if (key.isExact()) {
                                    test = std::format("selector.eq({})", fixedValueFromTypeExpr(key.value, key_type));
                                } else {
                                    test = std::format("selector.bitwiseAnd({}).eq({})",
                                                       fixedValueFromTypeExpr(key.mask, key_type),
                                                       fixedValueFromTypeExpr(key.value, key_type));
                                }
                                expr += std::format("        if ({}) return {};\n", test, groupData(plan.groups[g]));
                            }
                        }
                        expr += std::format("        return {};\n", sameWidthExpr(nodeValue(default_data), default_data, type, node));
                    }
                    expr += "    }()";
                    break;
                }

                case DFGOp::UNARY_NEGATE:
                    expr = std::format("{}.negated()", nodeValue(node->unaryInputs().operand.node));
                    break;
                case DFGOp::BITWISE_NOT:
                    expr = std::format("{}.bitwiseNot()", nodeValue(node->unaryInputs().operand.node));
                    break;
                case DFGOp::BITWISE_AND:
                    expr = binaryExpr(node, "bitwiseAnd");
                    break;
                case DFGOp::BITWISE_OR:
                    expr = binaryExpr(node, "bitwiseOr");
                    break;
                case DFGOp::BITWISE_XOR:
                    expr = binaryExpr(node, "bitwiseXor");
                    break;
                case DFGOp::BITWISE_XNOR:
                    expr = binaryExpr(node, "bitwiseXnor");
                    break;
                case DFGOp::REDUCTION_AND:
                    expr = std::format("mate::FixedValue<1, false>::fromU64({}.reductionAnd() ? 1 : 0)",
                                       nodeValue(node->unaryInputs().operand.node));
                    break;
                case DFGOp::REDUCTION_NAND:
                    expr = std::format("mate::FixedValue<1, false>::fromU64(!{}.reductionAnd() ? 1 : 0)",
                                       nodeValue(node->unaryInputs().operand.node));
                    break;
                case DFGOp::REDUCTION_OR:
                    expr = std::format("mate::FixedValue<1, false>::fromU64({}.reductionOr() ? 1 : 0)",
                                       nodeValue(node->unaryInputs().operand.node));
                    break;
                case DFGOp::REDUCTION_NOR:
                    expr = std::format("mate::FixedValue<1, false>::fromU64(!{}.reductionOr() ? 1 : 0)",
                                       nodeValue(node->unaryInputs().operand.node));
                    break;
                case DFGOp::REDUCTION_XOR:
                    expr = std::format("mate::FixedValue<1, false>::fromU64({}.reductionXor() ? 1 : 0)",
                                       nodeValue(node->unaryInputs().operand.node));
                    break;
                case DFGOp::REDUCTION_XNOR:
                    expr = std::format("mate::FixedValue<1, false>::fromU64(!{}.reductionXor() ? 1 : 0)",
                                       nodeValue(node->unaryInputs().operand.node));
                    break;

                case DFGOp::SLICE: {
                    const auto& indices = node->sliceIndices();
                    const auto pattern = sliceAffinePattern(indices);
                    if (pattern && pattern->lane_count == 1) {
                        expr = std::format("{}.slice<{}, {}>()",
                                           nodeValue(node->sliceSource().node),
                                           pattern->offset + pattern->lane_width - 1,
                                           pattern->offset);
                    } else if (pattern) {
                        expr = std::format("{}.gatherAffine<{}, {}, {}, {}>()",
                                           nodeValue(node->sliceSource().node),
                                           pattern->offset,
                                           pattern->stride,
                                           pattern->lane_width,
                                           pattern->lane_count);
                    } else {
                        const DFGNode* source = node->sliceSource().node;
                        expr = nodeValue(source) +
                               sliceGatherCall(indices, checkedType(source).width, node);
                    }
                    break;
                }

                case DFGOp::CONCAT: {
                    if (type.width <= 64) {
                        // Single word: one OR of the part words at generator-computed shifts.
                        // Every FixedValue is zero above its width (fromWords/fromU64 mask,
                        // op fast paths preserve it), so the parts need no masking.
                        int total = 0;
                        for (const auto& part : node->concatParts()) total += checkedType(part.node).width;
                        if (total != type.width) {
                            throw CompilerError(std::format(
                                "[BUG] mate-dpi-codegen: {} parts total {} bits, expected {}",
                                node->str(), total, type.width));
                        }
                        std::string words;
                        int dst = total;
                        for (const auto& part : node->concatParts()) {
                            dst -= checkedType(part.node).width;
                            if (!words.empty()) words += " | ";
                            words += dst == 0 ? std::format("{}.lowU64()", nodeValue(part.node))
                                              : std::format("({}.lowU64() << {})", nodeValue(part.node), dst);
                        }
                        expr = std::format("mate::FixedValue<{}, false>::fromU64({})", type.width, words);
                        break;
                    }
                    std::vector<std::string> parts;
                    for (const auto& part : node->concatParts()) {
                        parts.push_back(nodeValue(part.node));
                    }
                    std::string args;
                    for (size_t i = 0; i < parts.size(); ++i) {
                        if (i) args += ", ";
                        args += parts[i];
                    }
                    expr = std::format("mate::FixedValue<{}, false>::concat({})", type.width, args);
                    break;
                }

                case DFGOp::INPUT:
                case DFGOp::CONST:
                case DFGOp::X:
                    throw CompilerError("mate-dpi-codegen: source node reached expression switch");
            }

            const std::string var = localName(node);
            // The explicit type is the width contract: a mismatched expression does not compile.
            out << "    const " << fixedValueType(type) << " " << var << " = " << expr << ";\n";
            local_value_expr[node] = var;

            // Internal observables are write-only as far as compute goes:
            // nodeValue() only ever loads back inputs, spills and flop Q, so
            // these copies exist purely to keep the tracer / mate_get_observable
            // readable. They are the single largest class of stores in a
            // generated model, hence the opt-out.
            if (emit_observables) {
                if (auto storage_index = storageIndexForObservable(
                        model, node, RuntimeObservableKind::Internal)) {
                    out << "    " << var << storageStore(*storage_index);
                }
            }
            // FlopD, by contrast, is load-bearing: the generated clock-commit
            // functions read D out of storage to write Q, so this one stays
            // regardless of observability.
            if (auto storage_index = storageIndexForObservable(
                    model, node, RuntimeObservableKind::FlopD)) {
                out << "    " << var << storageStore(*storage_index);
            }
            if (auto output_it = output_indices_for_node.find(node);
                output_it != output_indices_for_node.end()) {
                for (size_t output_index : output_it->second) {
                    out << "    " << var << ".copyToWords(" << layout.outputAt(output_index) << ", "
                        << layout.output_words.at(output_index) << ");\n";
                }
            }
            if (auto spill_it = spill_offset_for_node.find(node); spill_it != spill_offset_for_node.end()) {
                out << "    " << var << ".copyToWords(" << layout.spillAt(spill_it->second)
                    << ", " << wordops::wordCount(type.width) << ");\n";
            }
        }

        out << "}\n\n";
        chunk_texts[chunk_index] = out.str();
    }

    // Bin-pack chunks onto files by text size, largest-first onto whichever
    // file currently has the least text (the "longest processing time"
    // heuristic) — see comment above chunk_texts for why contiguous
    // chunk-index ranges aren't good enough.
    std::vector<std::ostringstream> file_streams(std::max<size_t>(file_count, 1));
    for (auto& stream : file_streams) {
        stream << "#include \"abi/generated_model_metadata.h\"\n";
        stream << "#include \"sim/fixed_value.h\"\n";
        stream << "#include <span>\n";
        stream << "#include <stdexcept>\n\n";
    }
    std::vector<size_t> file_sizes(file_streams.size(), 0);
    std::vector<size_t> chunk_by_size(chunk_count);
    for (size_t i = 0; i < chunk_count; ++i) chunk_by_size[i] = i;
    std::sort(chunk_by_size.begin(), chunk_by_size.end(), [&](size_t a, size_t b) {
        return chunk_texts[a].size() > chunk_texts[b].size();
    });
    for (size_t chunk_index : chunk_by_size) {
        const size_t lightest_file =
            std::min_element(file_sizes.begin(), file_sizes.end()) - file_sizes.begin();
        file_streams[lightest_file] << chunk_texts[chunk_index];
        file_sizes[lightest_file] += chunk_texts[chunk_index].size();
    }

    // Internal/FlopD observables can end up bound to a *source* node (INPUT
    // or CONST) rather than a computed one -- e.g. a submodule port that's a
    // pure passthrough of a parent signal (its DFGNode is literally the
    // parent's INPUT node after inlining), or a tied-off constant. Source
    // nodes are `continue`'d out of the per-chunk topo loop above -- their
    // value is only ever read on demand via nodeValue(), never written
    // anywhere -- so any storage slot backed by one would otherwise stay
    // permanently unwritten (garbage/zero-initialized). Seed those slots
    // explicitly, once per run of the seed's region (the underlying
    // input can change every call), independent of chunk boundaries.
    // Skipped entirely when observables are off -- these slots are only ever
    // read by the tracer / mate_get_observable, which a compute-only model
    // refuses to serve.
    // Each seed runs in its source node's region (see computeEvalRegions).
    std::array<std::ostringstream, 2> seed_out;
    for (RuntimeObservableId owner_id : model.metadata().storage_slot_owner) {
        if (!emit_observables) break;
        const auto& observable = model.metadata().observables.at(owner_id.value);
        if (!isSeedObservable(observable)) continue;
        const DFGNode* node = observable.node;
        if (!observable.storage_slot.has_value()) {
            throw CompilerError(std::format(
                "mate-dpi-codegen: observable '{}' has no assigned storage slot",
                observable.full_path));
        }
        const auto& type = checkedType(node);
        std::string value_expr;
        if (node->kind() == DFGOp::INPUT) {
            if (const auto* input = findInputForNode(model.metadata(), node)) {
                value_expr = inputLoadExpr(input->id.value, type);
            } else if (auto q_index = storageIndexForObservable(
                           model, node, RuntimeObservableKind::FlopQ)) {
                value_expr = storageLoadExpr(*q_index, type);
            } else {
                throw CompilerError(std::format(
                    "mate-dpi-codegen: internal observable '{}' is bound to INPUT node '{}' "
                    "that is not a top-level input leaf or flop Q",
                    observable.full_path, node->name));
            }
        } else {
            value_expr = fixedValueFromTypeExpr(node->constValue(), type);
        }
        seed_out[regions.output_nodes.contains(node) ? 0 : 1]
            << "    " << value_expr << storageStore(*observable.storage_slot);
    }

    std::ostringstream dispatcher_out;
    dispatcher_out << std::format(
        "// Eval regions: OUTPUT {} computed nodes (cost {}, {} chunks), D {} computed nodes "
        "(cost {}, {} chunks); {} spill words.\n",
        region_computed[0], region_cost[0], output_chunk_count, region_computed[1], region_cost[1],
        chunk_count - output_chunk_count, spill_words_count);
    dispatcher_out << "namespace {\n\n";
    auto emitRegionDispatcher = [&](const char* name, size_t region, size_t chunk_begin, size_t chunk_end) {
        dispatcher_out << "void " << name << "(" << kChunkParams << ") {\n";
        dispatcher_out << "    (void)m;\n";
        dispatcher_out << seed_out[region].str();
        for (size_t chunk_index = chunk_begin; chunk_index < chunk_end; ++chunk_index) {
            dispatcher_out << "    " << chunkFnName(chunk_index) << "(m);\n";
        }
        dispatcher_out << "}\n\n";
    };
    emitRegionDispatcher("evaluateOutputs", 0, 0, output_chunk_count);
    emitRegionDispatcher("evaluateD", 1, output_chunk_count, chunk_count);
    dispatcher_out << "} // namespace\n\n";

    NativeCombinationalCode result;
    result.chunk_declarations = declarations_out.str();
    result.dispatcher_text = dispatcher_out.str();
    result.spill_words_count = spill_words_count;
    for (size_t i = 0; i < file_streams.size(); ++i) {
        result.chunk_files.push_back(NativeCombinationalChunkFile{i, file_streams[i].str()});
    }
    return result;
}

struct NativeFlopCommitCode {
    std::string cpp_text;
    // Parallel to model.metadata().resets / .clocks, one generated function
    // name per domain.
    std::vector<std::string> reset_apply_fn_names;
    std::vector<std::string> clock_pend_fn_names;
    std::vector<std::string> clock_apply_fn_names;
    std::string flops_init_fn_name;
    std::string flopd_snapshot_fn_name;
    // FlopD storage slots in snapshot-buffer order, and the buffer's word count.
    std::vector<size_t> flopd_storage_indices;
    size_t flopd_snapshot_words = 0;
    // Parallel to reset_apply_fn_names: FlopQ storage slots each reset writes.
    std::vector<std::vector<size_t>> reset_written_storage_indices;
    // Parallel to clock_pend_fn_names: the FlopQ storage slots of the domain's
    // pending block, in block order, and the block's word count.
    std::vector<std::vector<size_t>> clock_pending_storage_indices;
    std::vector<size_t> clock_pending_words;
    // Recording (+MATE_DPI_RECORD): the recorded FlopQ slots (recording id =
    // position) and the recording variants of the apply functions.
    std::vector<size_t> rec_q_storage_indices;
    std::vector<std::string> reset_apply_rec_fn_names;
    std::vector<std::string> clock_apply_rec_fn_names;
};

// Emits, per reset domain, a native reset-apply function (writes the reset
// value of every flop the reset owns into live FlopQ and returns whether any
// Q word changed), and per clock domain a
// pend / apply pair over the domain's PENDING BLOCK (the domain's FlopQ slots
// only, contiguous, constant offsets):
// - pendClockDomainN fills every block entry: the pre-edge FlopD snapshot
//   value when the flop's guard passes (none of its async resets reads at its
//   active level, read live from `inputs`), else the live Q value. Each
//   distinct guard is evaluated once per call (flops grouped by guard).
// - applyClockDomainN copies the whole block into the domain's Q slots and
//   returns whether any Q word changed (compare-and-copy, branch-free).
// Also emits snapshotFlopD, copying every FlopD slot into the contiguous
// snapshot buffer the pend functions read.
NativeFlopCommitCode makeNativeFlopCommitCpp(const RtlRuntimeModel& model, const NativeWordLayout& layout) {
    const auto& rt = model.metadata();
    std::ostringstream out;
    NativeFlopCommitCode result;

    auto flopQStorageIndex = [&](const DFGNode* node) {
        auto index = storageIndexForObservable(model, node, RuntimeObservableKind::FlopQ);
        if (!index) {
            throw CompilerError(std::format(
                "mate-dpi-codegen: flop Q leaf '{}' has no FlopQ storage slot", node->str()));
        }
        return *index;
    };
    auto flopDStorageIndex = [&](const DFGNode* node) {
        auto index = storageIndexForObservable(model, node, RuntimeObservableKind::FlopD);
        if (!index) {
            throw CompilerError(std::format(
                "mate-dpi-codegen: flop D leaf '{}' has no FlopD storage slot", node->str()));
        }
        return *index;
    };
    auto resetMetadataForDomain = [&](ResetId id) -> const RuntimeResetMetadata& {
        for (const auto& reset : rt.resets) {
            if (reset.domain_id == id) return reset;
        }
        throw CompilerError(std::format(
            "mate-dpi-codegen: reset domain {} has no runtime metadata", id.value));
    };

    auto storageSlotWidth = [&](size_t storage_index) -> int {
        const RuntimeObservableId owner = rt.storage_slot_owner.at(storage_index);
        return rt.observables.at(owner.value).type.width;
    };
    auto wordsForWidth = [](int width) -> size_t {
        if (width <= 0) {
            throw CompilerError(std::format("mate-dpi-codegen: invalid storage width {}", width));
        }
        return static_cast<size_t>((width + 63) / 64);
    };
    auto storageStore = [&](size_t index) {
        return std::format(".copyToWords({}, {});\n", layout.storageAt(index), layout.storage_words.at(index));
    };
    auto topMaskLiteral = [](int width) {
        return std::format("0x{:x}ULL", (uint64_t{1} << (width % 64)) - 1);
    };

    // FlopD snapshot buffer: every FlopD slot, ascending, at a constant offset.
    std::map<size_t, size_t> flopd_offset;
    {
        std::set<size_t> flopd_indices;
        for (const auto& flop : rt.flops) {
            for (const auto& leaf : flop.leaves) flopd_indices.insert(flopDStorageIndex(leaf.d_node));
        }
        result.flopd_storage_indices.assign(flopd_indices.begin(), flopd_indices.end());
        for (size_t idx : result.flopd_storage_indices) {
            flopd_offset[idx] = result.flopd_snapshot_words;
            result.flopd_snapshot_words += wordsForWidth(storageSlotWidth(idx));
        }
    }

    out << "namespace {\n\n";
    std::ostringstream rec_text;
    std::map<size_t, size_t> rec_qid;

    result.flopd_snapshot_fn_name = "snapshotFlopD";
    out << "void " << result.flopd_snapshot_fn_name
        << "(const uint64_t* m, uint64_t* snapshot) {\n";
    for (size_t idx : result.flopd_storage_indices) {
        const size_t n = wordsForWidth(storageSlotWidth(idx));
        out << "    std::memcpy(snapshot + " << flopd_offset.at(idx) << ", " << layout.storageAt(idx)
            << ", " << n * 8 << ");\n";
    }
    out << "}\n\n";

    for (size_t reset_index = 0; reset_index < rt.resets.size(); ++reset_index) {
        const auto& reset_meta = rt.resets[reset_index];
        const std::string fn_name = std::format("applyResetDomain{}", reset_index);
        result.reset_apply_fn_names.push_back(fn_name);
        std::set<size_t> written_slots;
        out << "bool " << fn_name << "(uint64_t* m) {\n";
        out << "    uint64_t diff = 0;\n";
        // Recording variant: the same stores; each slot whose words changed is reported
        // (recording ids are patched in once every slot has one, see below).
        const std::string rec_fn_name = fn_name + "Rec";
        result.reset_apply_rec_fn_names.push_back(rec_fn_name);
        rec_text << "bool " << rec_fn_name << "(uint64_t* m, mate::abi::Recorder& rec) {\n";
        rec_text << "    uint64_t diff = 0;\n";
        auto flop_it = rt.flops_by_reset.find(reset_meta.domain_id);
        if (flop_it != rt.flops_by_reset.end()) {
            for (RuntimeFlopId flop_id : flop_it->second) {
                const auto& flop = rt.flops.at(flop_id.value);
                if (!flop.reset_value.has_value()) continue;
                const auto& reset_value = flop.reset_value.value();
                for (const auto& leaf : flop.leaves) {
                    // Extend (by the value's own signedness) or truncate to the
                    // leaf, as fromI64 of the former int64 reset value did.
                    const auto leaf_reset = reset_value
                        .resized(leaf.type.width, reset_value.isSigned())
                        .resized(leaf.type.width, leaf.type.isSigned());
                    const size_t q = flopQStorageIndex(leaf.q_node);
                    written_slots.insert(q);
                    // Constant words (top word masked to the leaf width; storage
                    // words past the leaf's are zero, as copyToWords wrote them),
                    // compared against live Q before the store.
                    const size_t leaf_words = wordsForWidth(leaf.type.width);
                    rec_text << "    {\n        uint64_t slot_diff = 0;\n";
                    for (size_t i = 0; i < layout.storage_words.at(q); ++i) {
                        uint64_t word = 0;
                        if (i < leaf_words) {
                            const int low = static_cast<int>(64 * i);
                            const int high = std::min(low + 63, leaf.type.width - 1);
                            word = leaf_reset.slice(high, low).lowU64();
                        }
                        const size_t at = layout.storage_offset.at(q) + i;
                        out << "    diff |= m[" << at << "] ^ 0x" << std::format("{:x}", word) << "ULL;\n";
                        out << "    m[" << at << "] = 0x" << std::format("{:x}", word) << "ULL;\n";
                        rec_text << "        slot_diff |= m[" << at << "] ^ 0x" << std::format("{:x}", word) << "ULL;\n";
                        rec_text << "        m[" << at << "] = 0x" << std::format("{:x}", word) << "ULL;\n";
                    }
                    rec_text << "        if (slot_diff != 0) rec.commitSlot(@Q" << q << "@, m + "
                             << layout.storage_offset.at(q) << ");\n";
                    rec_text << "        diff |= slot_diff;\n    }\n";
                }
            }
        }
        out << "    return diff != 0;\n";
        out << "}\n\n";
        rec_text << "    return diff != 0;\n";
        rec_text << "}\n\n";
        result.reset_written_storage_indices.emplace_back(written_slots.begin(), written_slots.end());
    }

    // Clock domains own disjoint FlopQ slots: a pending block is applied
    // unconditionally, so a slot in two blocks would let one domain's commit
    // clobber the other's.
    std::set<size_t> clock_owned_q;
    for (size_t clock_index = 0; clock_index < rt.clocks.size(); ++clock_index) {
        const auto& clock_meta = rt.clocks[clock_index];
        const std::string pend_name = std::format("pendClockDomain{}", clock_index);
        const std::string apply_name = std::format("applyClockDomain{}", clock_index);
        result.clock_pend_fn_names.push_back(pend_name);
        result.clock_apply_fn_names.push_back(apply_name);

        // Block layout: the domain's Q slots, ascending, at constant offsets.
        std::map<size_t, size_t> q_offset;
        auto flop_it = rt.flops_by_clock.find(clock_meta.domain_id);
        if (flop_it != rt.flops_by_clock.end()) {
            for (RuntimeFlopId flop_id : flop_it->second) {
                const auto& flop = rt.flops.at(flop_id.value);
                for (const auto& leaf : flop.leaves) {
                    const size_t q = flopQStorageIndex(leaf.q_node);
                    if (!clock_owned_q.insert(q).second) {
                        throw CompilerError(std::format(
                            "mate-dpi-codegen: flop Q slot {} ('{}') is written by more than one "
                            "clock-domain leaf; clock-domain pending blocks must be disjoint",
                            q, leaf.q_node->str()));
                    }
                    if (storageSlotWidth(q) != leaf.type.width) {
                        throw CompilerError(std::format(
                            "mate-dpi-codegen: flop Q leaf '{}' has width {} but its storage slot "
                            "has width {}", leaf.q_node->str(), leaf.type.width, storageSlotWidth(q)));
                    }
                    q_offset[q] = 0;
                }
            }
        }
        size_t block_words = 0;
        std::vector<size_t> block_indices;
        for (auto& [q, offset] : q_offset) {
            offset = block_words;
            block_words += wordsForWidth(storageSlotWidth(q));
            block_indices.push_back(q);
        }
        result.clock_pending_storage_indices.push_back(block_indices);
        result.clock_pending_words.push_back(block_words);

        out << "void " << pend_name
            << "(const uint64_t* m, const uint64_t* flopd, uint64_t* pending) {\n";
        // Flops grouped by their async-reset guard (the set of (reset level
        // input, active level) pairs they are held by): each distinct guard is
        // evaluated once per call, then straight-line copies per group. The
        // pending entries are disjoint, so emission order is irrelevant.
        using GuardKey = std::set<std::pair<size_t, bool>>;
        std::map<GuardKey, std::vector<const RuntimeFlopMetadata*>> flops_by_guard;
        if (flop_it != rt.flops_by_clock.end()) {
            for (RuntimeFlopId flop_id : flop_it->second) {
                const auto& flop = rt.flops.at(flop_id.value);
                GuardKey key;
                for (ResetId reset_id : flop.reset_domains.ids) {
                    const auto& reset_meta = resetMetadataForDomain(reset_id);
                    key.insert({reset_meta.source_input.value, reset_meta.active_edge == POSEDGE});
                }
                flops_by_guard[key].push_back(&flop);
            }
        }
        size_t guard_index = 0;
        for (const auto& [key, flops] : flops_by_guard) {
            std::string guard_expr;
            for (const auto& [input, active_level_is_one] : key) {
                const std::string term = std::format(
                    "(((m[{}] & 1ULL) != 0) == {})",
                    layout.input_offset.at(input), active_level_is_one ? "true" : "false");
                guard_expr += guard_expr.empty() ? term : (" || " + term);
            }
            std::string indent = "    ";
            if (!guard_expr.empty()) {
                const std::string held = std::format("held{}", guard_index++);
                out << "    const bool " << held << " = " << guard_expr << ";\n";
                out << "    if (!" << held << ") {\n";
                indent = "        ";
            }
            for (const RuntimeFlopMetadata* flop : flops) {
                for (const auto& leaf : flop->leaves) {
                    const size_t q = flopQStorageIndex(leaf.q_node);
                    const size_t d = flopDStorageIndex(leaf.d_node);
                    const size_t n = wordsForWidth(leaf.type.width);
                    const size_t qo = q_offset.at(q);
                    const size_t dof = flopd_offset.at(d);
                    if (storageSlotWidth(d) == leaf.type.width) {
                        // Whole words, the top word masked to the leaf width (as
                        // copyBits of `width` bits into a clean entry).
                        const size_t full = leaf.type.width % 64 == 0 ? n : n - 1;
                        if (full > 0) {
                            out << indent << "std::memcpy(pending + " << qo << ", flopd + " << dof
                                << ", " << full * 8 << ");\n";
                        }
                        if (full < n) {
                            out << indent << "pending[" << qo + n - 1 << "] = flopd[" << dof + n - 1
                                << "] & " << topMaskLiteral(leaf.type.width) << ";\n";
                        }
                    } else {
                        out << indent << "mate::wordops::copyBits(pending + " << qo << ", " << n << ", "
                            << leaf.type.width << ", 0, flopd + " << dof << ", "
                            << wordsForWidth(storageSlotWidth(d)) << ", " << leaf.type.width
                            << ", 0, " << leaf.type.width << ");\n";
                    }
                }
            }
            if (!guard_expr.empty()) {
                // Held by an active async reset: the entries keep live Q.
                out << "    } else {\n";
                for (const RuntimeFlopMetadata* flop : flops) {
                    for (const auto& leaf : flop->leaves) {
                        const size_t q = flopQStorageIndex(leaf.q_node);
                        out << "        std::memcpy(pending + " << q_offset.at(q) << ", " << layout.storageAt(q)
                            << ", " << wordsForWidth(leaf.type.width) * 8 << ");\n";
                    }
                }
                out << "    }\n";
            }
        }
        out << "}\n\n";

        out << "bool " << apply_name
            << "(uint64_t* m, const uint64_t* pending) {\n";
        out << "    uint64_t diff = 0;\n";
        for (const auto& [q, offset] : q_offset) {
            const size_t n = wordsForWidth(storageSlotWidth(q));
            const size_t at = layout.storage_offset.at(q);
            if (n == 1) {
                out << "    diff |= m[" << at << "] ^ pending[" << offset << "];\n";
                out << "    m[" << at << "] = pending[" << offset << "];\n";
            } else {
                out << "    for (size_t i = 0; i < " << n << "; ++i) {\n";
                out << "        diff |= m[" << at << " + i] ^ pending[" << offset << " + i];\n";
                out << "        m[" << at << " + i] = pending[" << offset << " + i];\n";
                out << "    }\n";
            }
        }
        out << "    return diff != 0;\n";
        out << "}\n\n";

        // Recording variant of the apply: the same copy; a slot whose words changed is
        // reported with its recording id.
        const std::string apply_rec_name = apply_name + "Rec";
        result.clock_apply_rec_fn_names.push_back(apply_rec_name);
        out << "bool " << apply_rec_name
            << "(uint64_t* m, const uint64_t* pending, mate::abi::Recorder& rec) {\n";
        out << "    uint64_t diff = 0;\n";
        // Changed slots are written straight into the recorder's buffer through a local
        // cursor (the id varint and the value size are compile-time constants).
        out << "    uint8_t* d = rec.slotCursor();\n";
        for (const auto& [q, offset] : q_offset) {
            const size_t n = wordsForWidth(storageSlotWidth(q));
            const size_t at = layout.storage_offset.at(q);
            const size_t qid = result.rec_q_storage_indices.size();
            rec_qid[q] = qid;
            result.rec_q_storage_indices.push_back(q);
            out << "    {\n        uint64_t slot_diff = 0;\n";
            if (n == 1) {
                out << "        slot_diff = m[" << at << "] ^ pending[" << offset << "];\n";
                out << "        m[" << at << "] = pending[" << offset << "];\n";
            } else {
                out << "        for (size_t i = 0; i < " << n << "; ++i) {\n";
                out << "            slot_diff |= m[" << at << " + i] ^ pending[" << offset << " + i];\n";
                out << "            m[" << at << " + i] = pending[" << offset << " + i];\n";
                out << "        }\n";
            }
            {
                std::string emit;
                size_t idlen = 0;
                for (size_t v = qid;; v >>= 7) {
                    const unsigned byte = (v & 0x7f) | (v >= 0x80 ? 0x80 : 0);
                    emit += std::format("d[{}] = 0x{:x}; ", idlen++, byte);
                    if (v < 0x80) break;
                }
                const size_t nbytes = (static_cast<size_t>(storageSlotWidth(q)) + 7) / 8;
                if (nbytes <= 8) {
                    emit += std::format("{{ const uint64_t v = pending[{}]; std::memcpy(d + {}, &v, 8); }} ", offset, idlen);
                } else {
                    emit += std::format("std::memcpy(d + {}, pending + {}, {}); ", idlen, offset, nbytes);
                }
                emit += std::format("d += {};", idlen + nbytes);
                out << "        if (slot_diff != 0) { " << emit << " }\n";
            }
            out << "        diff |= slot_diff;\n    }\n";
        }
        out << "    rec.setSlotCursor(d);\n";
        out << "    return diff != 0;\n";
        out << "}\n\n";
    }

    // Reset-written slots outside every clock block (none in practice) still need a
    // recording id; then the reset recording variants get their ids patched in.
    for (const auto& slots : result.reset_written_storage_indices) {
        for (size_t q : slots) {
            if (rec_qid.contains(q)) continue;
            rec_qid[q] = result.rec_q_storage_indices.size();
            result.rec_q_storage_indices.push_back(q);
        }
    }
    {
        std::string text = rec_text.str();
        for (size_t at = text.find("@Q"); at != std::string::npos; at = text.find("@Q", at)) {
            const size_t end = text.find('@', at + 1);
            const size_t q = std::stoull(text.substr(at + 2, end - at - 2));
            text.replace(at, end - at + 1, std::to_string(rec_qid.at(q)));
        }
        out << text;
    }

    // Applies FlopsInitial to every flop Q leaf in declaration order. Flops
    // with a declaration initializer are then overwritten with it when
    // use_initial_values is set.
    result.flops_init_fn_name = "initFlops";
    out << "void " << result.flops_init_fn_name
        << "(uint64_t* m, MateFlopsInitial mode, bool use_initial_values, std::mt19937_64& rng) {\n";
    out << "    switch (mode) {\n";
    out << "        case MATE_FLOPS_INITIAL_RANDOM:\n";
    for (const auto& flop : rt.flops) {
        for (const auto& leaf : flop.leaves) {
            const size_t q = flopQStorageIndex(leaf.q_node);
            out << "            for (size_t i = 0; i < " << layout.storage_words.at(q) << "; ++i) m["
                << layout.storage_offset.at(q) << " + i] = rng();\n";
            out << "            mate::wordops::maskTopWord(" << layout.storageAt(q) << ", "
                << layout.storage_words.at(q) << ", " << leaf.type.width << ");\n";
        }
    }
    out << "            break;\n";
    out << "        case MATE_FLOPS_INITIAL_ZERO:\n";
    for (const auto& flop : rt.flops) {
        for (const auto& leaf : flop.leaves) {
            const size_t q = flopQStorageIndex(leaf.q_node);
            out << "            mate::wordops::clear(" << layout.storageAt(q) << ", "
                << layout.storage_words.at(q) << ");\n";
        }
    }
    out << "            break;\n";
    out << "        case MATE_FLOPS_INITIAL_ONE:\n";
    for (const auto& flop : rt.flops) {
        for (const auto& leaf : flop.leaves) {
            const size_t q = flopQStorageIndex(leaf.q_node);
            out << "            mate::wordops::fillOnes(" << layout.storageAt(q) << ", "
                << layout.storage_words.at(q) << ", " << leaf.type.width << ");\n";
        }
    }
    out << "            break;\n";
    out << "    }\n";
    bool any_initial_value = false;
    for (const auto& flop : rt.flops) {
        for (const auto& leaf : flop.leaves) {
            if (leaf.initial_value.has_value()) { any_initial_value = true; break; }
        }
        if (any_initial_value) break;
    }
    if (any_initial_value) {
        out << "    if (use_initial_values) {\n";
        for (const auto& flop : rt.flops) {
            for (const auto& leaf : flop.leaves) {
                if (!leaf.initial_value.has_value()) continue;
                // Extend (by the value's own signedness) or truncate to the leaf, as the
                // reset value is.
                const auto& initial = leaf.initial_value.value();
                const auto leaf_initial = initial.resized(leaf.type.width, initial.isSigned())
                                              .resized(leaf.type.width, leaf.type.isSigned());
                out << "        " << fixedValueFromTypeExpr(leaf_initial, leaf.type)
                    << storageStore(flopQStorageIndex(leaf.q_node));
            }
        }
        out << "    }\n";
    } else {
        out << "    (void)use_initial_values;\n";
    }
    out << "}\n\n";

    out << "} // namespace\n\n";
    result.cpp_text = out.str();
    return result;
}

struct NativeModelCode {
    std::string main_cpp_text;
    std::vector<NativeCombinationalChunkFile> chunk_files;
};

NativeModelCode makeNativeModelCpp(const Config& config,
                                   const ModelPorts& ports,
                                   const RtlRuntimeModel& model) {
    std::ostringstream out;
    out << "#include \"abi/abi_native.h\"\n";
    out << "#include \"abi/dpi_recorder.h\"\n\n";
    out << "#include \"sim/fixed_value.h\"\n";
    out << "#include \"util/word_ops.h\"\n\n";
    out << "#include <cstring>\n";
    out << "#include <random>\n";
    out << "#include <span>\n";
    out << "#include <stdexcept>\n";
    out << "#include <vector>\n\n";
    const NativeWordLayout word_layout = nativeWordLayout(ports, model);
    const NativeCombinationalCode native_code =
        makeNativeCombinationalCpp(model, config.emit_observables, word_layout);
    out << native_code.chunk_declarations;
    out << "\n";
    out << native_code.dispatcher_text;
    const NativeFlopCommitCode flop_commit_code = makeNativeFlopCommitCpp(model, word_layout);
    out << flop_commit_code.cpp_text;
    out << "extern \"C\" MateStatusCode mate_model_create(const MateModel** out_model, MateStatus* status) {\n";
    out << "    mate::abi::GeneratedModelMetadata metadata;\n";
    out << "    metadata.record_info = {" << cppString(config.module_name) << ", " << cppString(config.top_module)
        << ", " << cppString(config.top_params) << ", " << cppString(config.mate_version) << ", "
        << cppString(config.ir_hash) << ", " << config.strict_flop_init << "};\n";
    out << "    metadata.inputs = {\n";
    for (LeafIndex index : allInputLeaves(ports)) {
        const auto& input = inputLeaf(ports, index);
        const int clock_id = input.clock_domain
            ? generatedClockIdForDomain(model, *input.clock_domain)
            : -1;
        const int reset_id = input.reset_domain
            ? generatedResetIdForDomain(model, *input.reset_domain)
            : -1;
        out << "        mate::abi::GeneratedInputMetadata{"
            << cppString(input.leaf_name) << ", "
            << input.type.width << ", "
            << (input.type.isSigned() ? "true" : "false") << ", "
            << abiInputKindName(input.input_kind) << ", "
            << clock_id << ", "
            << reset_id << "},\n";
    }
    out << "    };\n";
    out << "    metadata.outputs = {\n";
    for (LeafIndex index : allOutputLeaves(ports)) {
        const auto& output = outputLeaf(ports, index);
        out << "        mate::abi::GeneratedOutputMetadata{"
            << cppString(output.leaf_name) << ", "
            << output.type.width << ", "
            << (output.type.isSigned() ? "true" : "false") << ", "
            << generatedDomainForSync(model, model.metadata().findOutput(output.leaf_name)->sync_type) << "},\n";
    }
    out << "    };\n";
    out << "    metadata.clocks = {\n";
    for (const auto& clock : model.metadata().clocks) {
        const auto& source = model.metadata().input_leaves.at(clock.source_input.value);
        out << "        mate::abi::GeneratedClockMetadata{"
            << cppString(clock.display_name) << ", "
            << cppString(source.leaf_name) << ", "
            << edgeAbiName(clock.edge) << "},\n";
    }
    out << "    };\n";
    out << "    metadata.resets = {\n";
    for (const auto& reset : model.metadata().resets) {
        const auto& source = model.metadata().input_leaves.at(reset.source_input.value);
        out << "        mate::abi::GeneratedResetMetadata{"
            << cppString(reset.display_name) << ", "
            << cppString(source.leaf_name) << ", "
            << edgeAbiName(reset.active_edge) << "},\n";
    }
    out << "    };\n";
    // One physical slot per distinct (node, kind) — this is what codegen
    // writes to and what the ABI allocates. Named by its first-registered
    // observable; aliases sharing the slot are emitted separately below.
    out << "    metadata.storage = {\n";
    for (RuntimeObservableId owner_id : model.metadata().storage_slot_owner) {
        const auto& observable = model.metadata().observables.at(owner_id.value);
        out << "        mate::abi::GeneratedStorageMetadata{"
            << generatedStorageKindName(observable.kind) << ", "
            << cppString(observable.full_path) << ", "
            << cppString(observable.leaf_name) << ", "
            << observable.type.width << ", "
            << (observable.type.isSigned() ? "true" : "false") << "},\n";
    }
    out << "    };\n";
    // Every observable name (aliases included), each pointing at the
    // physical slot its (node, kind) resolved to above.
    out << "    metadata.observable_names = {\n";
    for (const auto& observable : model.metadata().observables) {
        if (observable.kind == RuntimeObservableKind::Input ||
            observable.kind == RuntimeObservableKind::Output) {
            continue;
        }
        if (!observable.storage_slot.has_value()) {
            throw CompilerError(std::format(
                "mate-dpi-codegen: observable '{}' has no assigned storage slot",
                observable.full_path));
        }
        out << "        mate::abi::GeneratedObservableMetadata{"
            << generatedStorageKindName(observable.kind) << ", "
            << cppString(observable.full_path) << ", "
            << cppString(observable.leaf_name) << ", "
            << observable.type.width << ", "
            << (observable.type.isSigned() ? "true" : "false") << ", "
            << *observable.storage_slot << ", "
            << generatedDomainForSync(model, observable.sync_type) << "},\n";
    }
    out << "    };\n";
    // Compile-time-constant params/localparams: each gets its own static
    // word array (function-local static, so the GeneratedParamMetadata's
    // std::span into it stays valid for the model's lifetime) -- unlike
    // observables, these never touch runtime storage.
    for (size_t i = 0; i < model.metadata().params.size(); ++i) {
        const auto& param = model.metadata().params[i];
        out << "    static constexpr uint64_t kParamWords" << i << "[] = {";
        for (size_t w = 0; w < param.words.size(); ++w) {
            if (w) out << ", ";
            out << param.words[w] << "ULL";
        }
        out << "};\n";
    }
    out << "    metadata.params = {\n";
    for (size_t i = 0; i < model.metadata().params.size(); ++i) {
        const auto& param = model.metadata().params[i];
        out << "        mate::abi::GeneratedParamMetadata{"
            << cppString(param.module_path) << ", "
            << cppString(param.leaf_name) << ", "
            << param.type.width << ", "
            << (param.type.isSigned() ? "true" : "false") << ", "
            << "std::span<const uint64_t>(kParamWords" << i << ")},\n";
    }
    out << "    };\n";
    out << "    metadata.observables_enabled = " << boolLiteral(config.emit_observables) << ";\n";
    out << "    metadata.spill_words_count = " << native_code.spill_words_count << ";\n";
    out << "    metadata.word_layout = mate::abi::GeneratedWordLayout{" << word_layout.output_base << ", "
        << word_layout.storage_base << ", " << word_layout.spill_base << ", "
        << word_layout.spill_base + native_code.spill_words_count << "};\n";
    out << "    metadata.evaluate_outputs = &evaluateOutputs;\n";
    out << "    metadata.evaluate_d = &evaluateD;\n";
    out << "    metadata.reset_apply = {";
    for (size_t i = 0; i < flop_commit_code.reset_apply_fn_names.size(); ++i) {
        if (i) out << ", ";
        out << "&" << flop_commit_code.reset_apply_fn_names[i];
    }
    out << "};\n";
    out << "    metadata.reset_written_storage_indices = {";
    for (size_t i = 0; i < flop_commit_code.reset_written_storage_indices.size(); ++i) {
        if (i) out << ", ";
        out << "{";
        const auto& slots = flop_commit_code.reset_written_storage_indices[i];
        for (size_t j = 0; j < slots.size(); ++j) {
            if (j) out << ", ";
            out << slots[j];
        }
        out << "}";
    }
    out << "};\n";
    auto emitFnList = [&](const char* field, const std::vector<std::string>& names) {
        out << "    metadata." << field << " = {";
        for (size_t i = 0; i < names.size(); ++i) {
            if (i) out << ", ";
            out << "&" << names[i];
        }
        out << "};\n";
    };
    auto emitIndexList = [&](const std::vector<size_t>& values) {
        out << "{";
        for (size_t i = 0; i < values.size(); ++i) {
            if (i) out << ", ";
            out << values[i];
        }
        out << "}";
    };
    emitFnList("clock_pend", flop_commit_code.clock_pend_fn_names);
    emitFnList("clock_apply", flop_commit_code.clock_apply_fn_names);
    emitFnList("clock_apply_rec", flop_commit_code.clock_apply_rec_fn_names);
    emitFnList("reset_apply_rec", flop_commit_code.reset_apply_rec_fn_names);
    out << "    metadata.rec_q_storage_indices = ";
    emitIndexList(flop_commit_code.rec_q_storage_indices);
    out << ";\n";
    out << "    metadata.clock_pending_storage_indices = {";
    for (size_t i = 0; i < flop_commit_code.clock_pending_storage_indices.size(); ++i) {
        if (i) out << ", ";
        emitIndexList(flop_commit_code.clock_pending_storage_indices[i]);
    }
    out << "};\n";
    out << "    metadata.clock_pending_words = ";
    emitIndexList(flop_commit_code.clock_pending_words);
    out << ";\n";
    out << "    metadata.flops_init = &" << flop_commit_code.flops_init_fn_name << ";\n";
    out << "    metadata.flopd_storage_indices = ";
    emitIndexList(flop_commit_code.flopd_storage_indices);
    out << ";\n";
    out << "    metadata.flopd_snapshot_words = " << flop_commit_code.flopd_snapshot_words << ";\n";
    out << "    metadata.flopd_snapshot = &" << flop_commit_code.flopd_snapshot_fn_name << ";\n";
    out << "\n";
    out << "    return mate::abi::createNativeModel(metadata, out_model, status);\n";
    out << "}\n";
    return NativeModelCode{out.str(), native_code.chunk_files};
}

void writeFile(const std::filesystem::path& path, const std::string& text) {
    std::ofstream file(path);
    if (!file) {
        throw CompilerError(std::format(
            "mate-dpi-codegen: failed to open '{}' for writing", path.string()));
    }
    file << text;
}

} // namespace

namespace mate {

DpiCodegenOutput generateDpiCodegen(const DpiCodegenConfig& config, const RtlRuntimeModel& model) {
    ModelPorts ports = collectPorts(model, collectPortTypeNames(model));
    rejectClockResetReachingOutput(ports, model);

    std::filesystem::create_directories(config.out_dir);

    DpiCodegenOutput output;
    output.dpi_cpp = config.out_dir / (config.module_name + ".cpp");
    writeFile(output.dpi_cpp, makeCpp(config, ports, model));

    const NativeModelCode native_model_code = makeNativeModelCpp(config, ports, model);
    const std::filesystem::path model_cpp_path = config.out_dir / (config.top_module + "_model.cpp");
    writeFile(model_cpp_path, native_model_code.main_cpp_text);
    output.model_cpps.push_back(model_cpp_path);
    for (const auto& chunk_file : native_model_code.chunk_files) {
        const std::filesystem::path chunk_path = config.out_dir /
            std::format("{}_model_chunk_{}.cpp", config.top_module, chunk_file.file_index);
        writeFile(chunk_path, chunk_file.cpp_text);
        output.model_cpps.push_back(chunk_path);
    }

    writeFile(config.out_dir / (config.module_name + "_pkg.sv"), makeSvPkg(config, ports, model));
    writeFile(config.out_dir / (config.module_name + ".sv"), makeSv(config, ports, model));
    return output;
}

} // namespace mate
