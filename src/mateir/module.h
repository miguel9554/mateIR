#pragma once

#include "mateir/dfg.h"
#include "mateir/domains.h"
#include "mateir/types.h"
#include "mateir/constant_value.h"

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <cstdint>
#include <unordered_set>
#include <vector>

namespace mate {

// ============================================================================
// Leaf binding structures
// ============================================================================

enum class AggregatePathElemKind {
    Field,
    Index,
};

struct AggregatePathElem {
    AggregatePathElemKind kind = AggregatePathElemKind::Field;
    std::string field_name;
    int64_t index = 0;
};

using AggregatePath = std::vector<AggregatePathElem>;

struct AggregateLeafBinding {
    DFGNode* leaf = nullptr;
    std::string name;
    AggregatePath path;
    Type leaf_type;
};

// Declaration-order DFG leaves for a module node.
// Scalars and packed vectors have exactly one leaf.
// Unpacked/struct aggregates flatten in declaration order.
struct ModuleNodeBinding {
    std::vector<AggregateLeafBinding> aggregate_leaves;
    std::vector<DFGNode*> leaves;
};

// Per-leaf .d (sink) and .q (source) bindings for a flop named value.
// Scalar flops use the one-leaf case.
struct FlopBinding {
    std::vector<AggregateLeafBinding> aggregate_leaves;
    std::vector<DFGNode*> d_leaves;
    std::vector<DFGNode*> q_leaves;
};

struct ModuleNode;
struct FlopInfo;
struct Module;

struct ModuleNodeLeafRef {
    const ModuleNode* module_node = nullptr;
    DFGNode* node = nullptr;
    std::string leaf_name;
    size_t leaf_index = 0;
    // Declared SV type of this leaf (from the Module binding, not the DFG node).
    // ABI/runtime metadata signedness and width come from here.
    Type leaf_type;
};

struct FlopLeafRef {
    const FlopInfo* flop = nullptr;
    DFGNode* node = nullptr;
    std::string leaf_name;
    size_t leaf_index = 0;
    bool is_q_leaf = false;
    // Declared SV type of this leaf (from the Module binding, not the DFG node).
    Type leaf_type;
};

struct ModuleRootSelection {
    bool parameters = false;
    bool localparams = false;
    bool inputs = false;
    bool outputs = false;
    bool internal_nodes = false;
    bool flop_d = false;
    bool flop_q = false;
    bool recurse_hierarchy = false;
};

// ============================================================================
// Leaf layout helpers
// ============================================================================

// Number of DFG leaves for a type: product of all unpacked dimension sizes.
// Scalars and packed vectors return 1.
size_t unpackedLeafCount(const Type& type);

// Linear leaf index for a multi-dimensional unpacked address.
// indices[i] is the SV index value for dims[i]; declared order (outermost first).
size_t linearUnpackedIndex(const std::vector<Dimension>& dims,
                           const std::vector<int64_t>& indices);

// All declaration-order index suffix strings for a type's unpacked dimensions.
// E.g. type [0:1][0:1] → {"[0][0]", "[0][1]", "[1][0]", "[1][1]"}
// Scalars return {""}.
std::vector<std::string> unpackedIndexSuffixes(const Type& type);
void collectAggregateLeafPlan(const Type& type,
                              const std::string& base_name,
                              const AggregatePath& path,
                              std::vector<AggregateLeafBinding>& out);
size_t aggregateValueLeafCount(const Type& type);

// Return the type with its first unpacked dimension removed.
Type dropFirstUnpackedDim(Type type);

// Return the element type of the first unpacked dimension (same as dropFirstUnpackedDim).
Type unpackedElementType(const Type& type);

// Return the single leaf for a scalar/packed-vector module node (asserts leaf count == 1).
DFGNode* scalarLeaf(const ModuleNodeBinding& binding);

// Return the leaf for a given set of unpacked indices.
DFGNode* leafAt(const ModuleNodeBinding& binding,
                const Type& type,
                const std::vector<int64_t>& indices);

// Authoritative module-node/flop binding accessors.
const std::vector<DFGNode*>& moduleNodeLeaves(const ModuleNode& module_node);
DFGNode* scalarModuleNode(const ModuleNode& module_node);
const std::vector<DFGNode*>& flopDLeaves(const FlopInfo& flop);
const std::vector<DFGNode*>& flopQLeaves(const FlopInfo& flop);
DFGNode* scalarFlopDNode(const FlopInfo& flop);
DFGNode* scalarFlopQNode(const FlopInfo& flop);
std::vector<ModuleNodeLeafRef> moduleNodeLeafRefs(const ModuleNode& module_node);
std::vector<FlopLeafRef> flopDLeafRefs(const FlopInfo& flop);
std::vector<FlopLeafRef> flopQLeafRefs(const FlopInfo& flop);
std::optional<ModuleNodeLeafRef> findModuleDrivenLeaf(
    const Module& module,
    const std::string& leaf_name);
std::optional<ModuleNodeLeafRef> findModuleNamedLeaf(
    const Module& module,
    const std::string& leaf_name);
DFGNode* findModuleDebugLeafNode(Module& module, const std::string& leaf_name);
const DFGNode* findModuleDebugLeafNode(const Module& module, const std::string& leaf_name);
void collectModuleRoots(const Module& module,
                        std::unordered_set<DFGNode*>& roots,
                        const ModuleRootSelection& selection);

SyncKind syncKind(const SyncType& sync_type);
SyncKind syncKind(const ModuleNode& module_node);

enum class ModuleNodeRole { Input, Output, Internal };

// ============================================================================
// ModuleNode and parameter structures
// ============================================================================

struct NamedValueBase {
    std::string name;
    Type type;

    void print(std::ostream& os) const;
};

struct ModuleNode : NamedValueBase {
    ModuleNodeRole role = ModuleNodeRole::Internal;
    SyncType sync_type = AsyncSignal{};
    // Leaf bindings in declaration order. This is the authoritative source.
    ModuleNodeBinding binding;
    // Declaration site (declarator), set by elaboration for module-level internal signals.
    std::optional<SourceLoc> loc;
    void print(std::ostream& os) const;
};

struct Param : NamedValueBase {
    ConstantValue value;
    DFGNode* dfg_node = nullptr;  // direct pointer to the corresponding CONST node
    std::optional<SourceLoc> loc = std::nullopt;
    void print(std::ostream& os) const {
        NamedValueBase::print(os);
        os << " value=" << value.debugString();
    }
};

typedef enum {
    FLOP_D
} flopType_t;

// Where a flop's synchronizer annotation came from.
enum class SynchronizerOrigin { CdcYaml, Inferred };

// The source declaration an (already split) flop leaf came from. flop_resolve
// splits an aggregate flop (struct, unpacked array, array of structs, nested)
// into one FlopInfo per leaf ("reg_s.data", "reg_s.valid") and the leaf type
// no longer says what was declared; this record keeps it.
//   name: declared base name, qualified like FlopInfo::name (e.g. "reg_s",
//         "g_gen.reg_s"); each leaf's name is name + the path's suffixes.
//   type: the full declared type (struct fields incl. is_packed, packed and
//         unpacked dims), exactly the type the unsplit flop had.
// One record is shared (shared_ptr) by every leaf of the declaration.
struct FlopDeclaration {
    std::string name;
    Type type;
};

struct FlopInfo {
    std::string name;
    // Declaration site. Always set for a non-external flop after elaboration.
    std::optional<SourceLoc> loc;
    // Set when the flop is a CDC synchronizer flop (cdc.yaml or inferred).
    std::optional<SynchronizerOrigin> synchronizer;
    Type type;
    flopType_t flop_type;
    std::optional<BitVectorValue> reset_value;
    // FPGA-style declaration initializer (e.g. `logic q = 1'b0;`). Distinct
    // from reset_value: applied once at time 0 when the runtime enables
    // initial values, never on reset. One value per aggregate leaf in
    // declaration order (empty = no initializer).
    std::vector<BitVectorValue> initial_values;
    ClockId clock_domain = InvalidClockId;
    ResetDomains reset_domains;
    // Leaf bindings in declaration order.
    FlopBinding binding;
    // Declaration this flop is a leaf of. Set by flop_resolve for EVERY flop,
    // scalars and vectors included: a scalar/vector flop is the one-leaf case
    // (declaration->name == name, declaration->type == type, empty path).
    // The leaf's path inside declaration->type is binding.aggregate_leaves[0].path
    // (flop_resolve leaves exactly one aggregate leaf per flop): Field and Index
    // elements stay distinct. Null only before flop_resolve;
    // validateFlopDeclarations throws on a null declaration afterwards.
    std::shared_ptr<const FlopDeclaration> declaration;

    void print(std::ostream& os, int indent = 0) const;
};

struct ModuleInstanceInputBinding {
    std::string port_name;
    std::string leaf_name;
    AggregatePath path;
    DFGOutput driver;
};

struct ModuleInstanceOutputBinding {
    std::string port_name;
    std::string leaf_name;
    AggregatePath path;
    DFGNode* placeholder = nullptr;
};

struct ModuleInstanceBinding {
    std::string instance_name;
    std::string module_type;
    std::vector<ModuleInstanceInputBinding> inputs;
    std::vector<ModuleInstanceOutputBinding> output_bindings;
    std::optional<SourceLoc> loc;
};

// ============================================================================
// mateir module
// ============================================================================

struct Module {
    std::string name;           // module type name
    std::string instance_name;  // instance name (empty for the top module)
    // Declared external by a `<module>.external.yaml` sidecar: the body is
    // never elaborated, so this Module holds only parameters and port nodes.
    // Its port DFG nodes are direction-reversed relative to a normal module --
    // an input port leaf is an OUTPUT sink driven by the parent, an output port
    // leaf is a producer-less INPUT source -- so the instance behaves as a set
    // of implicit IOs at the model boundary, shaped exactly like a flop's
    // .d/.q pair and surviving dfg_inline the same way.
    bool external = false;
    // Instantiation site of this module instance (nullopt for the top).
    std::optional<SourceLoc> instance_loc;
    std::vector<Param> parameters;
    // Module-level localparams plus generate-local localparams qualified with
    // their generate instance path (for example `g_lane[0].Cnt`).
    std::vector<Param> localparams;
    std::map<std::string, Type> named_types;
    std::map<std::string, ModuleNode> nodes;
    std::vector<FlopInfo> flops;

    // TODO a list of instantiated modules.
    std::vector<Module> hierarchyInstantiation;
    std::vector<ModuleInstanceBinding> instance_bindings;

    // Single DFG containing this module's logic.
    std::unique_ptr<DFG> dfg;

    void print(int indent = 0) const;
};

bool isInputNode(const ModuleNode& node);
bool isOutputNode(const ModuleNode& node);
bool isInternalNode(const ModuleNode& node);
bool isPortNode(const ModuleNode& node);
bool isDrivenNode(const ModuleNode& node);

const ModuleNode* findNode(const Module& module, const std::string& name);
ModuleNode* findNode(Module& module, const std::string& name);
const ModuleNode* findPort(const Module& module, const std::string& name);
ModuleNode* findPort(Module& module, const std::string& name);
const ModuleNode* findInputNode(const Module& module, const std::string& name);
ModuleNode* findInputNode(Module& module, const std::string& name);
const ModuleNode* findOutputNode(const Module& module, const std::string& name);
ModuleNode* findOutputNode(Module& module, const std::string& name);
const ModuleNode* findInternalNode(const Module& module, const std::string& name);
ModuleNode* findInternalNode(Module& module, const std::string& name);

template<typename Fn>
void forEachNodeIf(const Module& module, Fn&& fn) {
    for (const auto& [_, node] : module.nodes) {
        if (fn(node)) break;
    }
}

template<typename Fn>
void forEachNodeIf(Module& module, Fn&& fn) {
    for (auto& [_, node] : module.nodes) {
        if (fn(node)) break;
    }
}

template<typename Fn>
void forEachInputNode(const Module& module, Fn&& fn) {
    forEachNodeIf(module, [&](const ModuleNode& node) {
        if (isInputNode(node)) fn(node);
        return false;
    });
}

template<typename Fn>
void forEachInputNode(Module& module, Fn&& fn) {
    forEachNodeIf(module, [&](ModuleNode& node) {
        if (!isInputNode(node)) return false;
        fn(node);
        return false;
    });
}

template<typename Fn>
void forEachOutputNode(const Module& module, Fn&& fn) {
    forEachNodeIf(module, [&](const ModuleNode& node) {
        if (isOutputNode(node)) fn(node);
        return false;
    });
}

template<typename Fn>
void forEachOutputNode(Module& module, Fn&& fn) {
    forEachNodeIf(module, [&](ModuleNode& node) {
        if (!isOutputNode(node)) return false;
        fn(node);
        return false;
    });
}

template<typename Fn>
void forEachInternalNode(const Module& module, Fn&& fn) {
    forEachNodeIf(module, [&](const ModuleNode& node) {
        if (isInternalNode(node)) fn(node);
        return false;
    });
}

template<typename Fn>
void forEachInternalNode(Module& module, Fn&& fn) {
    forEachNodeIf(module, [&](ModuleNode& node) {
        if (!isInternalNode(node)) return false;
        fn(node);
        return false;
    });
}

template<typename Fn>
void forEachDrivenNode(const Module& module, Fn&& fn) {
    forEachOutputNode(module, fn);
    forEachInternalNode(module, fn);
}

template<typename Fn>
void forEachDrivenNode(Module& module, Fn&& fn) {
    forEachOutputNode(module, fn);
    forEachInternalNode(module, fn);
}

template<typename Fn>
void forEachNamedValueNode(const Module& module, Fn&& fn) {
    forEachNodeIf(module, [&](const ModuleNode& node) {
        fn(node);
        return false;
    });
}

template<typename Fn>
void forEachNamedValueNode(Module& module, Fn&& fn) {
    forEachNodeIf(module, [&](ModuleNode& node) {
        fn(node);
        return false;
    });
}

void validateModuleNodeNamespace(const Module& module);
ModuleNode& addModuleNode(Module& module, const ModuleNode& node);
ModuleNode& addInputNode(Module& module, const ModuleNode& node);
ModuleNode& addOutputNode(Module& module, const ModuleNode& node);
ModuleNode& addInternalNode(Module& module, const ModuleNode& node);
void rebuildModuleNodeIndex(Module& module);
void rebuildModuleNodeIndexRecursively(Module& module);

// ============================================================================
// Parameter context for resolution
// ============================================================================

struct ParameterContext {
    // Map from parameter name to its value
    std::map<std::string, ConstantValue> values;
};

// Validate that no combinational loops exist in the DFG.
// Throws CompilerError listing the nodes involved in any detected cycle.
void validateNoCombLoops(const Module& module);

// IR invariants (docs/mateq_spec.md): no DFG node is bound by two module-node/flop leaves
// anywhere in the hierarchy, and every port leaf of a non-top, non-external instance is its own
// named SIGNAL (instance_path = the instance path, name = the leaf name). Throws CompilerError
// naming both refs.
void validateBoundLeafInvariants(const Module& top);

// Post-flop_resolve check, per module of the hierarchy: every flop has a
// declaration and exactly one aggregate leaf; the leaf's path resolves inside
// the declared type (collectAggregateLeafPlan), its name and type match; each
// declaration is present once per module and all of its leaves exist exactly
// once. Throws CompilerError otherwise.
void validateFlopDeclarations(const Module& top);

} // namespace mate
