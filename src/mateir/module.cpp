#include "mateir/mateir.h"
#include "mateir/type_rules.h"
#include "util/debug.h"

#include <algorithm>
#include <format>
#include <fstream>
#include <iostream>
#include <map>
#include <queue>
#include <set>
#include <sstream>
#include <unordered_map>

namespace mate {

namespace {

const char* moduleNodeRoleName(ModuleNodeRole role) {
    switch (role) {
        case ModuleNodeRole::Input: return "input";
        case ModuleNodeRole::Output: return "output";
        case ModuleNodeRole::Internal: return "internal";
    }
    return "internal";
}

Type scalarLeafType(Type type) {
    return type.withoutUnpackedDimensions();
}

bool typeContainsStruct(const Type& type) {
    if (type.hasStructBase()) return true;
    if (!type.unpackedDimensions().empty()) {
        return typeContainsStruct(type.arrayElementType());
    }
    return false;
}

// A flop reset value as a decimal integer. Up to 64 bits this is toInt64 (a
// signed value is sign-extended); wider values print their unsigned value.
std::string resetValueToString(const BitVectorValue& value) {
    if (value.width() <= 64) {
        return std::to_string(value.toInt64("flop reset value"));
    }
    std::vector<uint32_t> limbs;  // little-endian base-2^32 digits
    for (int low = 0; low < value.width(); low += 32) {
        const int high = std::min(low + 31, value.width() - 1);
        limbs.push_back(static_cast<uint32_t>(value.slice(high, low).lowU64()));
    }
    std::string digits;
    while (!limbs.empty()) {
        uint64_t rem = 0;
        for (size_t i = limbs.size(); i-- > 0;) {
            const uint64_t cur = (rem << 32) | limbs[i];
            limbs[i] = static_cast<uint32_t>(cur / 10);
            rem = cur % 10;
        }
        digits.push_back(static_cast<char>('0' + rem));
        while (!limbs.empty() && limbs.back() == 0) limbs.pop_back();
    }
    if (digits.empty()) digits = "0";
    std::reverse(digits.begin(), digits.end());
    return digits;
}

// A flop declaration initializer value as a decimal integer: up to 64 bits its raw bit pattern
// as an int64 (as the former int64 leaf values printed); wider values print their unsigned value.
std::string initialValueToString(const BitVectorValue& value) {
    if (value.width() <= 64) return std::to_string(static_cast<int64_t>(value.lowU64()));
    return resetValueToString(value.resized(value.width(), false));
}

} // namespace

void collectAggregateLeafPlan(const Type& type,
                              const std::string& base_name,
                              const AggregatePath& path,
                              std::vector<AggregateLeafBinding>& out) {
    if (type.usesElementLeaves()) {
        // Unpacked dims first, then packed dims of a packed array of structs.
        const Dimension dim = indexRange(type);
        const Type elem = type.arrayElementType();
        int step = dim.left <= dim.right ? 1 : -1;
        for (int i = dim.left; step > 0 ? i <= dim.right : i >= dim.right; i += step) {
            AggregatePath child_path = path;
            child_path.push_back(AggregatePathElem{
                .kind = AggregatePathElemKind::Index,
                .field_name = "",
                .index = i,
            });
            collectAggregateLeafPlan(elem,
                                     base_name + "[" + std::to_string(i) + "]",
                                     child_path,
                                     out);
        }
        return;
    }

    if (type.hasStructBase()) {
        for (const auto& field : type.structInfo().fields) {
            AggregatePath child_path = path;
            child_path.push_back(AggregatePathElem{
                .kind = AggregatePathElemKind::Field,
                .field_name = field.name,
                .index = 0,
            });
            collectAggregateLeafPlan(*field.type, base_name + "." + field.name, child_path, out);
        }
        return;
    }

    out.push_back(AggregateLeafBinding{
        .leaf = nullptr,
        .name = base_name,
        .path = path,
        .leaf_type = scalarLeafType(type),
    });
}

// ============================================================================
// Leaf layout helpers
// ============================================================================

size_t unpackedLeafCount(const Type& type) {
    size_t count = 1;
    for (const auto& dim : type.unpackedDimensions()) {
        count *= static_cast<size_t>(dim.size());
    }
    return count;
}

size_t linearUnpackedIndex(const std::vector<Dimension>& dims,
                           const std::vector<int64_t>& indices) {
    if (indices.size() != dims.size()) {
        throw CompilerError("unpacked index rank mismatch");
    }

    size_t linear = 0;
    size_t stride = 1;

    // Iterate from innermost (rightmost) dimension outward.
    for (size_t rev = dims.size(); rev-- > 0;) {
        const auto& dim = dims[rev];
        int64_t idx = indices[rev];

        int64_t lo = std::min<int64_t>(dim.left, dim.right);
        int64_t hi = std::max<int64_t>(dim.left, dim.right);
        if (idx < lo || idx > hi) {
            throw CompilerError(std::format("unpacked index {} out of bounds [{}, {}]",
                                            idx, lo, hi));
        }

        size_t pos = dim.left <= dim.right
            ? static_cast<size_t>(idx - dim.left)
            : static_cast<size_t>(dim.left - idx);

        linear += pos * stride;
        stride *= static_cast<size_t>(dim.size());
    }

    return linear;
}

std::vector<std::string> unpackedIndexSuffixes(const Type& type) {
    if (type.unpackedDimensions().empty()) {
        return {""};
    }

    std::vector<std::string> result = {""};
    for (const auto& dim : type.unpackedDimensions()) {
        std::vector<std::string> newResult;
        int step = (dim.left <= dim.right) ? 1 : -1;
        for (const auto& prefix : result) {
            for (int i = dim.left; step > 0 ? i <= dim.right : i >= dim.right; i += step) {
                newResult.push_back(prefix + "[" + std::to_string(i) + "]");
            }
        }
        result = std::move(newResult);
    }
    return result;
}

size_t aggregateValueLeafCount(const Type& type) {
    std::vector<AggregateLeafBinding> plan;
    collectAggregateLeafPlan(type, "", {}, plan);
    return plan.size();
}

Type dropFirstUnpackedDim(Type type) {
    if (!type.unpackedDimensions().empty()) {
        return indexedType(type);
    }
    return type;
}

Type unpackedElementType(const Type& type) {
    return dropFirstUnpackedDim(type);
}

DFGNode* scalarLeaf(const ModuleNodeBinding& binding) {
    if (binding.leaves.size() != 1) {
        throw CompilerError(std::format(
            "scalarLeaf: expected 1 leaf, got {}", binding.leaves.size()));
    }
    return binding.leaves[0];
}

DFGNode* leafAt(const ModuleNodeBinding& binding,
                const Type& type,
                const std::vector<int64_t>& indices) {
    size_t idx = linearUnpackedIndex(type.unpackedDimensions(), indices);
    if (idx >= binding.leaves.size()) {
        throw CompilerError(std::format(
            "leafAt: index {} out of range (binding has {} leaves)", idx, binding.leaves.size()));
    }
    return binding.leaves[idx];
}

static size_t expectedModuleNodeLeafCount(const Type& type) {
    return aggregateValueLeafCount(type);
}

static void validateModuleNodeBindingShape(const ModuleNode& module_node) {
    const size_t expected = expectedModuleNodeLeafCount(module_node.type);
    if (module_node.binding.aggregate_leaves.size() != expected) {
        throw CompilerError(std::format(
            "module node '{}' aggregate binding mismatch: expected {} leaf/leaves, got {}",
            module_node.name, expected, module_node.binding.aggregate_leaves.size()));
    }
    if (module_node.binding.leaves.size() != expected) {
        throw CompilerError(std::format(
            "module node '{}' binding mismatch: expected {} leaf/leaves, got {}",
            module_node.name, expected, module_node.binding.leaves.size()));
    }
}

bool isInputNode(const ModuleNode& node) {
    return node.role == ModuleNodeRole::Input;
}

bool isOutputNode(const ModuleNode& node) {
    return node.role == ModuleNodeRole::Output;
}

bool isInternalNode(const ModuleNode& node) {
    return node.role == ModuleNodeRole::Internal;
}

bool isPortNode(const ModuleNode& node) {
    return isInputNode(node) || isOutputNode(node);
}

bool isDrivenNode(const ModuleNode& node) {
    return isOutputNode(node) || isInternalNode(node);
}

const ModuleNode* findNode(const Module& module, const std::string& name) {
    auto it = module.nodes.find(name);
    return it == module.nodes.end() ? nullptr : &it->second;
}

ModuleNode* findNode(Module& module, const std::string& name) {
    auto it = module.nodes.find(name);
    return it == module.nodes.end() ? nullptr : &it->second;
}

const ModuleNode* findPort(const Module& module, const std::string& name) {
    if (auto* node = findNode(module, name); node && isPortNode(*node)) return node;
    return nullptr;
}

ModuleNode* findPort(Module& module, const std::string& name) {
    if (auto* node = findNode(module, name); node && isPortNode(*node)) return node;
    return nullptr;
}

const ModuleNode* findInputNode(const Module& module, const std::string& name) {
    if (auto* node = findNode(module, name); node && isInputNode(*node)) return node;
    return nullptr;
}

ModuleNode* findInputNode(Module& module, const std::string& name) {
    if (auto* node = findNode(module, name); node && isInputNode(*node)) return node;
    return nullptr;
}

const ModuleNode* findOutputNode(const Module& module, const std::string& name) {
    if (auto* node = findNode(module, name); node && isOutputNode(*node)) return node;
    return nullptr;
}

ModuleNode* findOutputNode(Module& module, const std::string& name) {
    if (auto* node = findNode(module, name); node && isOutputNode(*node)) return node;
    return nullptr;
}

const ModuleNode* findInternalNode(const Module& module, const std::string& name) {
    if (auto* node = findNode(module, name); node && isInternalNode(*node)) return node;
    return nullptr;
}

ModuleNode* findInternalNode(Module& module, const std::string& name) {
    if (auto* node = findNode(module, name); node && isInternalNode(*node)) return node;
    return nullptr;
}

void validateModuleNodeNamespace(const Module& module) {
    for (const auto& [name, node] : module.nodes) {
        if (node.name != name) {
            throw CompilerError(std::format(
                "module '{}' has mismatched node key/name for '{}'", module.name, name));
        }
    }
}

ModuleNode& addModuleNode(Module& module, const ModuleNode& node) {
    ModuleNode copy = node;
    if (auto it = module.nodes.find(copy.name); it != module.nodes.end()) {
        throw CompilerError(std::format(
            "module '{}' has duplicate named-value node '{}' across roles '{}' and '{}'",
            module.name, copy.name, moduleNodeRoleName(it->second.role), moduleNodeRoleName(copy.role)));
    }
    auto [it, inserted] = module.nodes.insert({copy.name, copy});
    (void)inserted;
    return it->second;
}

ModuleNode& addInputNode(Module& module, const ModuleNode& node) {
    ModuleNode copy = node;
    copy.role = ModuleNodeRole::Input;
    return addModuleNode(module, copy);
}

ModuleNode& addOutputNode(Module& module, const ModuleNode& node) {
    ModuleNode copy = node;
    copy.role = ModuleNodeRole::Output;
    return addModuleNode(module, copy);
}

ModuleNode& addInternalNode(Module& module, const ModuleNode& node) {
    ModuleNode copy = node;
    copy.role = ModuleNodeRole::Internal;
    return addModuleNode(module, copy);
}

void rebuildModuleNodeIndex(Module& module) {
    // Compatibility hook: phase-3 storage is nodes-only, so rebuild is now validate-only.
    (void)module;
    validateModuleNodeNamespace(module);
}

void rebuildModuleNodeIndexRecursively(Module& module) {
    rebuildModuleNodeIndex(module);
    for (auto& sub : module.hierarchyInstantiation) rebuildModuleNodeIndexRecursively(sub);
}

static void validateFlopBindingShape(const FlopInfo& flop,
                                     const std::vector<DFGNode*>& leaves,
                                     const char* kind) {
    const size_t expected = expectedModuleNodeLeafCount(flop.type);
    if (leaves.size() != expected) {
        throw CompilerError(std::format(
            "flop '{}' {} binding mismatch: expected {} leaf/leaves, got {}",
            flop.name, kind, expected, leaves.size()));
    }
}

const std::vector<DFGNode*>& moduleNodeLeaves(const ModuleNode& module_node) {
    validateModuleNodeBindingShape(module_node);
    return module_node.binding.leaves;
}

DFGNode* scalarModuleNode(const ModuleNode& module_node) {
    try {
        return scalarLeaf(module_node.binding);
    } catch (const CompilerError&) {
        throw CompilerError(std::format(
            "scalarModuleNode: module node '{}' is not scalar-bound ({} leaves)",
            module_node.name, module_node.binding.leaves.size()));
    }
}

const std::vector<DFGNode*>& flopDLeaves(const FlopInfo& flop) {
    validateFlopBindingShape(flop, flop.binding.d_leaves, ".d");
    return flop.binding.d_leaves;
}

const std::vector<DFGNode*>& flopQLeaves(const FlopInfo& flop) {
    validateFlopBindingShape(flop, flop.binding.q_leaves, ".q");
    return flop.binding.q_leaves;
}

DFGNode* scalarFlopDNode(const FlopInfo& flop) {
    if (flop.binding.d_leaves.size() != 1) {
        throw CompilerError(std::format(
            "scalarFlopDNode: flop '{}' is not scalar-bound ({} d leaves)",
            flop.name, flop.binding.d_leaves.size()));
    }
    return flop.binding.d_leaves[0];
}

DFGNode* scalarFlopQNode(const FlopInfo& flop) {
    if (flop.binding.q_leaves.size() != 1) {
        throw CompilerError(std::format(
            "scalarFlopQNode: flop '{}' is not scalar-bound ({} q leaves)",
            flop.name, flop.binding.q_leaves.size()));
    }
    return flop.binding.q_leaves[0];
}

std::vector<ModuleNodeLeafRef> moduleNodeLeafRefs(const ModuleNode& module_node) {
    validateModuleNodeBindingShape(module_node);
    std::vector<ModuleNodeLeafRef> refs;
    refs.reserve(module_node.binding.aggregate_leaves.size());
    if (module_node.binding.aggregate_leaves.empty()) {
        return refs;
    }
    if (module_node.binding.aggregate_leaves.size() == 1) {
        refs.push_back(ModuleNodeLeafRef{
            .module_node = &module_node,
            .node = module_node.binding.aggregate_leaves.front().leaf,
            .leaf_name = module_node.binding.aggregate_leaves.front().name,
            .leaf_index = 0,
            .leaf_type = module_node.binding.aggregate_leaves.front().leaf_type,
        });
        return refs;
    }
    for (size_t i = 0; i < module_node.binding.aggregate_leaves.size(); ++i) {
        const auto& leaf = module_node.binding.aggregate_leaves[i];
        refs.push_back(ModuleNodeLeafRef{
            .module_node = &module_node,
            .node = leaf.leaf,
            .leaf_name = leaf.name,
            .leaf_index = i,
            .leaf_type = leaf.leaf_type,
        });
    }
    return refs;
}

static std::vector<FlopLeafRef> flopLeafRefsImpl(const FlopInfo& flop,
                                                 const std::vector<DFGNode*>& leaves,
                                                 bool isQLeaf) {
    validateFlopBindingShape(flop, leaves, isQLeaf ? ".q" : ".d");
    std::vector<FlopLeafRef> refs;
    refs.reserve(leaves.size());
    const std::string suffix = isQLeaf ? ".q" : ".d";
    for (size_t i = 0; i < leaves.size(); ++i) {
        std::string leafName;
        Type leafType;
        if (!flop.binding.aggregate_leaves.empty()) {
            leafName = flop.binding.aggregate_leaves.at(i).name + suffix;
            leafType = flop.binding.aggregate_leaves.at(i).leaf_type;
        } else if (leaves.size() == 1) {
            leafName = flop.name + suffix;
            leafType = scalarLeafType(flop.type);
        } else {
            throw CompilerError(std::format(
                "flop '{}' is missing aggregate leaf metadata for {} leaves",
                flop.name, leaves.size()));
        }
        refs.push_back(FlopLeafRef{
            .flop = &flop,
            .node = leaves[i],
            .leaf_name = std::move(leafName),
            .leaf_index = i,
            .is_q_leaf = isQLeaf,
            .leaf_type = std::move(leafType),
        });
    }
    return refs;
}

std::vector<FlopLeafRef> flopDLeafRefs(const FlopInfo& flop) {
    return flopLeafRefsImpl(flop, flop.binding.d_leaves, false);
}

std::vector<FlopLeafRef> flopQLeafRefs(const FlopInfo& flop) {
    return flopLeafRefsImpl(flop, flop.binding.q_leaves, true);
}

std::optional<ModuleNodeLeafRef> findModuleDrivenLeaf(
    const Module& module,
    const std::string& leaf_name) {
    std::optional<ModuleNodeLeafRef> found;
    forEachOutputNode(module, [&](const ModuleNode& node) {
        if (found) return;
        for (const auto& ref : moduleNodeLeafRefs(node)) {
            if (ref.leaf_name == leaf_name) {
                found = ref;
                return;
            }
        }
    });
    if (found) return found;
    forEachInternalNode(module, [&](const ModuleNode& node) {
        if (found) return;
        for (const auto& ref : moduleNodeLeafRefs(node)) {
            if (ref.leaf_name == leaf_name) {
                found = ref;
                return;
            }
        }
    });
    return found;
}

std::optional<ModuleNodeLeafRef> findModuleNamedLeaf(
    const Module& module,
    const std::string& leaf_name) {
    std::optional<ModuleNodeLeafRef> found;
    forEachNamedValueNode(module, [&](const ModuleNode& node) {
        if (found) return;
        for (const auto& ref : moduleNodeLeafRefs(node)) {
            if (ref.leaf_name == leaf_name) {
                found = ref;
                return;
            }
        }
    });
    return found;
}

DFGNode* findModuleDebugLeafNode(Module& module, const std::string& leaf_name) {
    if (auto named = findModuleNamedLeaf(module, leaf_name)) return named->node;
    if (auto output = findModuleDrivenLeaf(module, leaf_name)) return output->node;

    for (const auto& flop : module.flops) {
        for (const auto& leaf : flopDLeafRefs(flop)) {
            if (leaf.leaf_name == leaf_name) return leaf.node;
        }
    }
    for (const auto& flop : module.flops) {
        for (const auto& leaf : flopQLeafRefs(flop)) {
            if (leaf.leaf_name == leaf_name) return leaf.node;
        }
    }
    return nullptr;
}

const DFGNode* findModuleDebugLeafNode(const Module& module, const std::string& leaf_name) {
    return findModuleDebugLeafNode(const_cast<Module&>(module), leaf_name);
}

void collectModuleRoots(const Module& module,
                        std::unordered_set<DFGNode*>& roots,
                        const ModuleRootSelection& selection) {
    auto insertModuleNodeLeaves = [&roots](const ModuleNode& module_node) {
        for (auto* leaf : moduleNodeLeaves(module_node)) {
            if (leaf) roots.insert(leaf);
        }
    };

    if (selection.parameters) {
        for (const auto& parameter : module.parameters) {
            if (parameter.dfg_node) roots.insert(parameter.dfg_node);
        }
    }
    if (selection.localparams) {
        for (const auto& parameter : module.localparams) {
            if (parameter.dfg_node) roots.insert(parameter.dfg_node);
        }
    }
    if (selection.inputs) forEachInputNode(module, insertModuleNodeLeaves);
    if (selection.outputs) forEachOutputNode(module, insertModuleNodeLeaves);
    if (selection.internal_nodes) forEachInternalNode(module, insertModuleNodeLeaves);
    if (selection.flop_d) {
        for (const auto& flop : module.flops) {
            for (auto* leaf : flopDLeaves(flop)) {
                if (leaf) roots.insert(leaf);
            }
        }
    }
    if (selection.flop_q) {
        for (const auto& flop : module.flops) {
            for (auto* leaf : flopQLeaves(flop)) {
                if (leaf) roots.insert(leaf);
            }
        }
    }

    if (!selection.recurse_hierarchy) return;
    for (const auto& sub : module.hierarchyInstantiation) {
        collectModuleRoots(sub, roots, selection);
    }
}

void FlopInfo::print(std::ostream& os, int indent) const {
    auto indent_str = [](int n) { return std::string(n * 2, ' '); };

    os << indent_str(indent) << "Flop: " << name << std::endl;
    os << indent_str(indent + 1) << "type: ";
    type.print(os);
    for (const auto& dim : type.unpackedDimensions()) {
        os << "[" << dim.left << ":" << dim.right << "]";
    }
    os << std::endl;
    os << indent_str(indent + 1) << "flop_type: ";
    switch (flop_type) {
        case FLOP_D: os << "FLOP_D"; break;
    }
    os << std::endl;
    os << indent_str(indent + 1) << "clock_domain: " << clock_domain.value << std::endl;
    if (!reset_domains.empty()) {
        os << indent_str(indent + 1) << "reset_domains:";
        for (ResetId id : reset_domains.ids) os << " " << id.value;
        os << std::endl;
    }
    if (reset_value) {
        os << indent_str(indent + 1) << "reset_value: " << resetValueToString(*reset_value) << std::endl;
    }
    if (!initial_values.empty()) {
        os << indent_str(indent + 1) << "initial_values:";
        for (const BitVectorValue& v : initial_values) os << " " << initialValueToString(v);
        os << std::endl;
    }
}

void NamedValueBase::print(std::ostream& os) const {
    os << name << ": ";
    type.print(os);
    for (const auto& dim : type.unpackedDimensions()) {
        os << "[" << dim.left << ":" << dim.right << "]";
    }
}

void ModuleNode::print(std::ostream& os) const {
    NamedValueBase::print(os);
    SyncKind kind = syncKind(*this);
    const char* kindName = kind == SyncKind::Sync  ? "sync"  :
                           kind == SyncKind::Clock ? "clock" :
                           kind == SyncKind::Reset ? "reset" :
                           kind == SyncKind::Static ? "static" : "async";
    os << " sync_kind=" << kindName;
    if (const auto* sync = std::get_if<SyncSignal>(&sync_type)) {
        os << " clock_domain=" << sync->clock_domain.value;
        if (!sync->reset_domains.empty()) {
            os << " reset_domains=";
            for (size_t i = 0; i < sync->reset_domains.ids.size(); ++i) {
                if (i) os << ",";
                os << sync->reset_domains.ids[i].value;
            }
        }
    } else if (const auto* clock = std::get_if<ClockSignal>(&sync_type)) {
        os << " clock_domain=" << clock->clock_domain.value;
    } else if (const auto* reset = std::get_if<ResetSignal>(&sync_type)) {
        os << " reset_domain=" << reset->reset_domain.value;
    }
}

void Module::print(int indent) const {
    auto indent_str = [](int n) { return std::string(n * 2, ' '); };

    std::cout << indent_str(indent) << "Module: " << this->name << std::endl;

    std::cout << indent_str(indent + 1) << "Parameters:" << std::endl;
    for (const auto& param : this->parameters) {
        std::cout << indent_str(indent + 2);
        param.print(std::cout);
        std::cout << std::endl;
    }

    std::cout << indent_str(indent + 1) << "Named types:" << std::endl;
    for (const auto& [type_name, type] : this->named_types) {
        std::cout << indent_str(indent + 2) << type_name << ": ";
        type.print(std::cout);
        std::cout << std::endl;
    }

    std::cout << indent_str(indent + 1) << "Inputs:" << std::endl;
    forEachInputNode(*this, [&](const ModuleNode& in) {
        std::cout << indent_str(indent + 2);
        in.print(std::cout);
        std::cout << std::endl;
    });

    std::cout << indent_str(indent + 1) << "Outputs:" << std::endl;
    forEachOutputNode(*this, [&](const ModuleNode& out) {
        std::cout << indent_str(indent + 2);
        out.print(std::cout);
        std::cout << std::endl;
    });

    std::cout << indent_str(indent + 1) << "Internals:" << std::endl;
    forEachInternalNode(*this, [&](const ModuleNode& module_node) {
        std::cout << indent_str(indent + 2);
        module_node.print(std::cout);
        std::cout << std::endl;
    });

    std::cout << indent_str(indent + 1) << "Flops:" << std::endl;
    for (const auto& flop : this->flops) {
        flop.print(std::cout, indent + 2);
    }

    std::cout << indent_str(indent + 1) << "Submodules:" << std::endl;
    for (const auto& sub : this->hierarchyInstantiation) {
        std::cout << indent_str(indent + 2) << sub.name;
        for (const auto& p : sub.parameters) {
            std::cout << " " << p.name << "=" << p.value.debugString();
        }
        std::cout << std::endl;
    }

}

SyncKind syncKind(const SyncType& sync_type) {
    if (std::holds_alternative<SyncSignal>(sync_type)) return SyncKind::Sync;
    if (std::holds_alternative<ClockSignal>(sync_type)) return SyncKind::Clock;
    if (std::holds_alternative<ResetSignal>(sync_type)) return SyncKind::Reset;
    if (std::holds_alternative<StaticSignal>(sync_type)) return SyncKind::Static;
    return SyncKind::Async;
}

SyncKind syncKind(const ModuleNode& module_node) {
    return syncKind(module_node.sync_type);
}

// ============================================================================
// Combinational loop detection
// ============================================================================

namespace {

std::string leafRefStr(const std::string& modulePath, const char* kind, const std::string& owner,
                       const std::string& leafName, size_t leafIndex) {
    return std::format("{} '{}{}{}' leaf '{}' [{}]", kind, modulePath, modulePath.empty() ? "" : ".",
                       owner, leafName, leafIndex);
}

void collectBoundLeaves(const Module& m, const std::string& path, bool isTop,
                        std::unordered_map<const DFGNode*, std::string>& bound) {
    auto bind = [&](const DFGNode* node, std::string ref) {
        if (!node) throw CompilerError("IR invariant: null leaf binding: " + ref);
        auto [it, inserted] = bound.emplace(node, ref);
        if (!inserted) {
            throw CompilerError(std::format(
                "IR invariant violated: DFG node {} is bound twice: {} and {}",
                node->str(), it->second, ref), const_cast<DFGNode*>(node));
        }
    };
    forEachNamedValueNode(m, [&](const ModuleNode& mn) {
        for (const auto& ref : moduleNodeLeafRefs(mn)) {
            std::string refStr = leafRefStr(path, moduleNodeRoleName(mn.role), mn.name,
                                            ref.leaf_name, ref.leaf_index);
            bind(ref.node, refStr);
            if (isTop || m.external || mn.role == ModuleNodeRole::Internal) continue;
            const DFGNode* n = ref.node;
            // An unconnected child input keeps its own INPUT node (no SIGNAL is created for it).
            const bool unconnectedInput = mn.role == ModuleNodeRole::Input && n->kind() == DFGOp::INPUT;
            if ((n->kind() != DFGOp::SIGNAL && !unconnectedInput) || n->instance_path != path || n->name != ref.leaf_name) {
                throw CompilerError(std::format(
                    "IR invariant violated: boundary port {} is not its own named SIGNAL "
                    "(instance_path '{}', name '{}'), got {} with instance_path '{}' name '{}'",
                    refStr, path, ref.leaf_name, n->str(), n->instance_path, n->name), const_cast<DFGNode*>(n));
            }
        }
    });
    for (const auto& flop : m.flops) {
        for (const auto& ref : flopQLeafRefs(flop)) {
            bind(ref.node, leafRefStr(path, "flop q", flop.name, ref.leaf_name, ref.leaf_index));
        }
        for (const auto& ref : flopDLeafRefs(flop)) {
            bind(ref.node, leafRefStr(path, "flop d", flop.name, ref.leaf_name, ref.leaf_index));
        }
    }
    for (const auto& child : m.hierarchyInstantiation) {
        collectBoundLeaves(child, path.empty() ? child.instance_name : path + "." + child.instance_name,
                           false, bound);
    }
}

} // namespace

void validateBoundLeafInvariants(const Module& top) {
    std::unordered_map<const DFGNode*, std::string> bound;
    collectBoundLeaves(top, "", true, bound);
}

namespace {

bool sameFlopLeafType(const Type& a, const Type& b) {
    if (a.baseKind() != b.baseKind() || a.packedElementWidth() != b.packedElementWidth() || a.packedDimensions() != b.packedDimensions() ||
        a.unpackedDimensions() != b.unpackedDimensions() || a.integralSigned() != b.integralSigned()) {
        return false;
    }
    if (a.baseKind() == TypeKind::Union) return a.unionInfo().type_identity == b.unionInfo().type_identity;
    const auto* sa = std::get_if<StructInfo>(&a.baseMetadata());
    const auto* sb = std::get_if<StructInfo>(&b.baseMetadata());
    if ((sa != nullptr) != (sb != nullptr)) return false;
    if (sa && (sa->is_packed != sb->is_packed || sa->type_identity != sb->type_identity)) return false;
    const auto* ea = std::get_if<EnumInfo>(&a.baseMetadata());
    const auto* eb = std::get_if<EnumInfo>(&b.baseMetadata());
    if ((ea != nullptr) != (eb != nullptr)) return false;
    return !ea || ea->type_name == eb->type_name;
}

bool sameAggregatePath(const AggregatePath& a, const AggregatePath& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (a[i].kind != b[i].kind) return false;
        if (a[i].kind == AggregatePathElemKind::Field ? a[i].field_name != b[i].field_name
                                                      : a[i].index != b[i].index) {
            return false;
        }
    }
    return true;
}

void validateFlopDeclarationsIn(const Module& m, const std::string& path) {
    const std::string where = path.empty() ? m.name : path;
    struct Seen {
        const FlopDeclaration* decl = nullptr;
        std::set<std::string> leaves;
    };
    std::map<std::string, Seen> byDeclName;
    for (const auto& flop : m.flops) {
        auto fail = [&](const std::string& msg) {
            throw CompilerError(std::format("flop declaration: flop '{}' in module '{}': {}",
                                            flop.name, where, msg));
        };
        if (!flop.declaration) fail("missing declaration");
        const FlopDeclaration& decl = *flop.declaration;
        if (flop.binding.aggregate_leaves.size() != 1) {
            fail(std::format("expected exactly one aggregate leaf, got {}",
                             flop.binding.aggregate_leaves.size()));
        }
        const auto& leaf = flop.binding.aggregate_leaves.front();
        std::vector<AggregateLeafBinding> plan;
        collectAggregateLeafPlan(decl.type, decl.name, {}, plan);
        const AggregateLeafBinding* match = nullptr;
        for (const auto& p : plan) {
            if (p.name == flop.name) { match = &p; break; }
        }
        if (!match) {
            fail(std::format("is not a leaf of declaration '{}'", decl.name));
        }
        if (!sameAggregatePath(match->path, leaf.path)) {
            fail(std::format("leaf path does not resolve to this leaf inside declaration '{}'", decl.name));
        }
        if (!sameFlopLeafType(match->leaf_type, flop.type) ||
            !sameFlopLeafType(match->leaf_type, leaf.leaf_type)) {
            fail(std::format("type does not match the leaf type declared by '{}'", decl.name));
        }
        auto& seen = byDeclName[decl.name];
        if (seen.decl && seen.decl != flop.declaration.get()) {
            fail(std::format("declaration name '{}' used by two distinct declarations", decl.name));
        }
        seen.decl = flop.declaration.get();
        if (!seen.leaves.insert(flop.name).second) {
            fail(std::format("leaf present more than once in declaration '{}'", decl.name));
        }
    }
    for (const auto& [name, seen] : byDeclName) {
        std::vector<AggregateLeafBinding> plan;
        collectAggregateLeafPlan(seen.decl->type, name, {}, plan);
        for (const auto& p : plan) {
            if (!seen.leaves.contains(p.name)) {
                throw CompilerError(std::format(
                    "flop declaration: declaration '{}' in module '{}' is missing leaf '{}'",
                    name, where, p.name));
            }
        }
    }
    for (const auto& child : m.hierarchyInstantiation) {
        validateFlopDeclarationsIn(child, path.empty() ? child.instance_name : path + "." + child.instance_name);
    }
}

} // namespace

void validateFlopDeclarations(const Module& top) {
    validateFlopDeclarationsIn(top, "");
}

void validateNoCombLoops(const Module& module) {
    if (!module.dfg) return;

    const auto& nodes = module.dfg->nodes;

    // Standard Kahn's topo sort on the flat DFG.
    // INPUT and CONST nodes have in-degree 0 and are natural sources.
    // .q INPUT nodes break combinational paths (they are loop-cut points).
    std::map<const DFGNode*, int> in_degree;
    std::map<const DFGNode*, std::vector<const DFGNode*>> successors;

    for (const auto& node : nodes) {
        in_degree[node.get()] = 0;
    }

    for (const auto& node : nodes) {
        DFGTraversal::forEachInput(node.get(), [&](size_t, const DFGOutput& input) {
            in_degree[node.get()]++;
            successors[input.node].push_back(node.get());
        });
    }

    std::queue<const DFGNode*> q;
    for (const auto& [node, deg] : in_degree) {
        if (deg == 0) q.push(node);
    }

    std::set<const DFGNode*> sorted;
    while (!q.empty()) {
        const DFGNode* curr = q.front();
        q.pop();
        sorted.insert(curr);

        for (const DFGNode* succ : successors[curr]) {
            if (--in_degree[succ] == 0) {
                q.push(succ);
            }
        }
    }

    if (sorted.size() == nodes.size()) return;  // no cycles

    // Kahn's residual includes both cycles and nodes downstream of them.
    std::set<const DFGNode*> blockedNodes;
    const DFGNode* cursor = nullptr;
    for (const auto& node : nodes) {
        if (!sorted.count(node.get())) {
            blockedNodes.insert(node.get());
            if (!cursor) cursor = node.get();
        }
    }

    // Each blocked node has a blocked predecessor. The repeated suffix of this
    // walk gives a cycle whose signal and source location can anchor the error.
    std::set<const DFGNode*> visited;
    std::vector<const DFGNode*> path;
    while (visited.insert(cursor).second) {
        path.push_back(cursor);
        const DFGNode* predecessor = nullptr;
        DFGTraversal::forEachInput(cursor, [&](size_t, const DFGOutput& input) {
            if (!predecessor && blockedNodes.contains(input.node)) predecessor = input.node;
        });
        if (!predecessor) throw CompilerError("Combinational loop check: missing blocked predecessor");
        cursor = predecessor;
    }

    const DFGNode* signal = nullptr;
    std::optional<SourceLoc> loc;
    for (auto it = std::find(path.begin(), path.end(), cursor); it != path.end(); ++it) {
        const DFGNode* node = *it;
        if (!loc) loc = node->loc;
        if (!node->name.empty() && (!signal || node->loc)) {
            signal = node;
            if (node->loc) {
                loc = node->loc;
                break;
            }
        }
    }

    // A cycle made only of SIGNAL nodes (aliases) carries no expression location: use the
    // declaration site of the named signal.
    if (!loc) {
        for (auto it = std::find(path.begin(), path.end(), cursor); it != path.end() && !loc; ++it) {
            for (const std::string& key : {(*it)->name, (*it)->debugName()}) {
                if (key.empty()) continue;
                const ModuleNode* declared = findNode(module, key);
                if (declared && declared->loc) {
                    loc = declared->loc;
                    break;
                }
            }
        }
    }

    // Write .dot file with the blocked nodes highlighted.
    std::string dir = DEBUG_OUTPUT_DIR + "/" + module.name;
    std::filesystem::create_directories(dir);
    std::string dotPath = dir + "/combo_loop.dot";
    std::ofstream(dotPath) << module.dfg->toDot("combo_loop", blockedNodes);

    // Build informative error message
    std::string msg = std::format("Combinational loop(s) detected in module '{}'", module.name);
    if (signal) msg += std::format(" involving signal '{}'", signal->debugName());
    msg += std::format(":\n"
                       "  {} node(s) blocked by a cycle.\n"
                       "  DOT file written to: {}\n\n"
                       "  Blocked nodes:\n", blockedNodes.size(), dotPath);

    for (const DFGNode* node : blockedNodes) {
        std::string loopInputs;
        DFGTraversal::forEachInput(node, [&](size_t, const DFGOutput& input) {
            if (blockedNodes.count(input.node)) {
                if (!loopInputs.empty()) loopInputs += ", ";
                loopInputs += input.node->str();
            }
        });
        msg += std::format("    {} <- [{}]\n", node->str(), loopInputs);
    }

    throw CompilerError(msg, loc);
}

} // namespace mate
