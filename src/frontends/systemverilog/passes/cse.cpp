#include "frontends/systemverilog/passes/cse.h"

#include <format>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace mate {

namespace {

// Post-order over nodes reachable from graph outputs and extra roots.
// Unreachable (orphaned) nodes are deliberately not visited: merging a live
// node into an orphaned canonical would be legal but pointless, and skipping
// them matches constant_fold's traversal.
void postOrderVisit(DFGNode* node,
                    std::unordered_set<DFGNode*>& visited,
                    std::vector<DFGNode*>& order) {
    if (!node || visited.count(node)) return;
    visited.insert(node);
    DFGTraversal::forEachInput(node, [&](size_t, const DFGOutput& input) {
        postOrderVisit(input.node, visited, order);
    });
    order.push_back(node);
}

void appendTypeSignature(std::string& key, const DFGNode* node) {
    if (!node->hasType()) {
        key += "|t?";
        return;
    }
    const Type& type = *node->type;
    key += std::format("|t{}:{}:{}", static_cast<int>(type.kind), type.width,
                       type.isSigned() ? 1 : 0);
    for (const auto& dim : type.packed_dims) {
        key += std::format(",{}:{}", dim.left, dim.right);
    }
}

// Operand identity inside keys. Every keyable node (named or not) is
// identified by its structural class index (assigned in post-order, so
// producers resolve first), so operands match whenever they land in the same
// class. Non-keyable nodes (boundary, X) are identified by their stable
// position in graph.nodes. No addresses: keys depend only on graph structure
// and creation order.
std::string operandIdentity(const DFGNode* node,
                            const std::unordered_map<const DFGNode*, size_t>& class_of,
                            const std::unordered_map<const DFGNode*, size_t>& position) {
    if (auto it = class_of.find(node); it != class_of.end()) {
        return std::format("c{}", it->second);
    }
    return std::format("n{}", position.at(node));
}

// Structural key for a node. Returns empty when the node must not
// participate in CSE.
std::string nodeKey(const DFGNode* node,
                    const std::unordered_map<const DFGNode*, size_t>& class_of,
                    const std::unordered_map<const DFGNode*, size_t>& position) {
    const DFGOp kind = node->kind();
    switch (kind) {
        case DFGOp::INPUT:
        case DFGOp::OUTPUT:
        case DFGOp::SIGNAL:
        case DFGOp::X:
            // Boundary/named nodes carry identity; X values are independent
            // unknowns. Never merge.
            return {};
        case DFGOp::CONST: {
            // Hash-cons integer constants by value + type. Non-integer types
            // (enum/struct payloads) carry metadata the key doesn't cover.
            if (node->hasType() && node->type->kind != TypeKind::Integer) return {};
            std::string key = std::format("C{}", node->constValue().toHexString());
            appendTypeSignature(key, node);
            return key;
        }
        case DFGOp::MUX: {
            // Canonical: selector, then (sorted keys, data) per arm in
            // canonical arm order, then the default or "none". Arm order in
            // the payload does not matter (keys are disjoint).
            auto operand = [&](const DFGOutput& input) {
                return std::format("{}:{}", operandIdentity(input.node, class_of, position), input.port);
            };
            std::string key = std::format("O{}|{}", static_cast<int>(kind), operand(node->muxSelector()));
            for (const auto& arm : node->canonicalMuxArms()) {
                key += "|a";
                for (const auto& muxKey : arm.keys) key += "," + muxKey.str();
                key += "=" + operand(arm.data);
            }
            const auto& fallback = node->muxPayload().default_data;
            key += fallback ? "|d" + operand(*fallback) : std::string("|dnone");
            appendTypeSignature(key, node);
            return key;
        }
        default: {
            std::string key = std::format("O{}", static_cast<int>(kind));
            DFGTraversal::forEachInput(node, [&](size_t, const DFGOutput& input) {
                key += std::format("|{}:{}", operandIdentity(input.node, class_of, position), input.port);
            });
            if (kind == DFGOp::SLICE) {
                key += "|s";
                for (int64_t bit : node->sliceIndices()) {
                    key += std::format(",{}", bit);
                }
            }
            appendTypeSignature(key, node);
            return key;
        }
    }
}

} // namespace

bool eliminateCommonSubexpressions(DFG& graph,
                                   const std::unordered_set<DFGNode*>& extraRoots) {
    std::unordered_set<DFGNode*> visited;
    std::vector<DFGNode*> order;
    graph.forEachGraphOutput([&](const auto&, DFGNode* node) {
        postOrderVisit(node, visited, order);
    });
    for (auto* node : graph.sortedByCreationOrder(extraRoots)) postOrderVisit(node, visited, order);

    // Pass 1: partition reachable nodes into structural classes. Class indices
    // depend on traversal order but only feed keys; the partition itself and
    // the representatives chosen below do not.
    const auto position = graph.nodePositions();
    std::unordered_map<std::string, size_t> class_for_key;
    std::unordered_map<const DFGNode*, size_t> class_of;
    std::vector<std::vector<DFGNode*>> members;
    for (DFGNode* node : order) {
        std::string key = nodeKey(node, class_of, position);
        if (key.empty()) continue;
        auto [it, inserted] = class_for_key.try_emplace(std::move(key), members.size());
        if (inserted) members.emplace_back();
        members[it->second].push_back(node);
        class_of.emplace(node, it->second);
    }

    // Pass 2: representative = member earliest in graph.nodes (creation
    // order), a pure function of graph structure and creation order. Named nodes may
    // be referenced by name-based lookups (named constants, debug specs); they
    // can be the representative but are never merged away.
    std::unordered_map<const DFGNode*, DFGNode*> replacement;
    for (const auto& group : members) {
        if (group.size() < 2) continue;
        DFGNode* rep = group.front();
        for (DFGNode* node : group) {
            if (position.at(node) < position.at(rep)) rep = node;
        }
        for (DFGNode* node : group) {
            if (node != rep && node->name.empty()) replacement.emplace(node, rep);
        }
    }
    if (replacement.empty()) return false;

    for (auto& node : graph.nodes) {
        // Collect first, mutate after: replaceInputAt rewrites the payload
        // forEachInput is iterating over.
        std::vector<std::pair<size_t, DFGNode*>> rewrites;
        DFGTraversal::forEachInput(node.get(), [&](size_t index, const DFGOutput& input) {
            auto it = replacement.find(input.node);
            if (it != replacement.end()) rewrites.emplace_back(index, it->second);
        });
        for (const auto& [index, canonical] : rewrites) {
            node->replaceInputAt(index, DFGOutput(canonical));
        }
    }
    for (const auto& [victim, canonical] : replacement) {
        graph.replaceNodeInMaps(const_cast<DFGNode*>(victim), canonical);
    }
    return true;
}

} // namespace mate
