#include "frontends/systemverilog/passes/type_propagation.h"

#include "mateir/dfg_types.h"
#include "util/source_loc.h"

#include <algorithm>
#include <cstdlib>
#include <format>
#include <stdexcept>
#include <unordered_set>
#include <utility>
#include <vector>

namespace mate {

// ---------------------------------------------------------------------------
// Post-order traversal (same pattern as constant_fold)
// ---------------------------------------------------------------------------

static void postOrderVisit(DFGNode* node,
                           std::unordered_set<DFGNode*>& visited,
                           std::vector<DFGNode*>& order) {
    if (!node || visited.count(node)) return;
    visited.insert(node);
    DFGTraversal::forEachInput(node, [&](size_t, const DFGOutput& input) {
        postOrderVisit(input.node, visited, order);
    });
    order.push_back(node);
}

static std::vector<DFGNode*> buildPostOrder(DFG& graph) {
    std::unordered_set<DFGNode*> visited;
    std::vector<DFGNode*> order;
    for (const auto& node : graph.nodes) {
        postOrderVisit(node.get(), visited, order);
    }
    return order;
}

// ---------------------------------------------------------------------------
// Per-node type inference
// ---------------------------------------------------------------------------

// The forward rule for every operator lives in mateir/dfg_types.cpp
// (dfgResultType); this only applies it to untyped nodes.
bool inferNodeType(DFGNode* node) {
    if (node->hasType() && node->type->isStruct()) {
        throw CompilerError(std::format(
            "Invariant violation: struct type '{}' cannot reach type propagation (node: {})",
            node->type->structInfo().type_name, node->str()), node->loc);
    }
    if (node->hasType()) return false;

    // Leaf nodes: type must already be set during construction
    switch (node->kind()) {
        case DFGOp::INPUT:
            throw CompilerError(std::format(
                "Type propagation: INPUT node '{}' has no type", node->name), node->loc);
        case DFGOp::CONST:
            throw CompilerError(std::format(
                "Type propagation: CONST node '{}' has no type", node->str()), node->loc);
        case DFGOp::X:
            throw CompilerError(std::format(
                "Type propagation: X node '{}' has no type", node->str()), node->loc);
        default:
            break;
    }

    std::optional<Type> result = dfgResultType(*node);
    if (!result) return false;
    node->type = std::move(*result);
    return true;
}

// ---------------------------------------------------------------------------
// Main pass
// ---------------------------------------------------------------------------

bool propagateTypes(DFG& graph) {
    // Every node is typed when built; an untyped node here is a producer bug.
    for (const auto& node : graph.nodes) {
        if (node->hasType()) continue;
        // A rejected rule (illegal operands) reports its own located message.
        (void)dfgResultType(*node);
        throw CompilerError(std::format(
            "Type propagation: node {} reached type propagation untyped (producer bug)",
            node->str()), node->loc);
    }
    bool anyChanged = false;
    bool changed;
    do {
        changed = false;
        auto order = buildPostOrder(graph);
        for (DFGNode* node : order) {
            if (inferNodeType(node)) {
                changed = true;
            }
        }
        anyChanged |= changed;
    } while (changed);

    // Backward pass: implement Verilog context-determined width rule.
    // When a SIGNAL or OUTPUT of width W consumes an arithmetic op of width W' < W,
    // widen the arithmetic op to W so the simulator masks at the correct width.
    {
        static const auto isArithOp = [](DFGOp op) {
            return op == DFGOp::ADD || op == DFGOp::SUB ||
                   op == DFGOp::MUL;
        };
        bool backwardChanged;
        do {
            backwardChanged = false;
            for (const auto& node : graph.nodes) {
                if (node->kind() != DFGOp::SIGNAL && node->kind() != DFGOp::OUTPUT) continue;
                if (!node->hasType()) continue;
                int contextWidth = node->type->width;
                DFGTraversal::forEachInput(node.get(), [&](size_t, const DFGOutput& edge) {
                    DFGNode* src = edge.node;
                    if (src->hasType() && isArithOp(src->kind()) && src->type->width < contextWidth) {
                        src->type = Type::makeInteger(contextWidth, src->type->isSigned());
                        backwardChanged = true;
                        anyChanged = true;
                    }
                });
            }
            // Propagate context width down through arithmetic chains.
            // A widened arith op must also widen its arith-op inputs.
            for (const auto& node : graph.nodes) {
                if (!isArithOp(node->kind()) || !node->hasType()) continue;
                int contextWidth = node->type->width;
                DFGTraversal::forEachInput(node.get(), [&](size_t, const DFGOutput& edge) {
                    DFGNode* src = edge.node;
                    if (src->hasType() && isArithOp(src->kind()) && src->type->width < contextWidth) {
                        src->type = Type::makeInteger(contextWidth, src->type->isSigned());
                        backwardChanged = true;
                        anyChanged = true;
                    }
                });
            }
        } while (backwardChanged);
    }

    // Verify all nodes have types
    for (const auto& node : graph.nodes) {
        if (!node->hasType()) {
            throw CompilerError(std::format(
                "Type propagation: node {} still untyped after fixed-point",
                node->str()), node->loc);
        }
    }

    return anyChanged;
}

} // namespace mate
