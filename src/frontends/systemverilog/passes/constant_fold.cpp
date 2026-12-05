#include "frontends/systemverilog/passes/constant_fold.h"
#include "frontends/systemverilog/passes/type_propagation.h"

#include "mateir/dfg_eval.h"
#include "util/source_loc.h"

#include <algorithm>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace mate {

// Every value this pass computes goes through the reference semantics in
// mateir/dfg_eval.h, so folding and simplification can never change what the
// generated model observes. A rewrite that cannot be proven equivalent under
// those semantics (typically because it would change a width or signedness
// seen by consumers) is skipped, never approximated.

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

static bool isConst(const DFGNode* n) {
    return n->kind() == DFGOp::CONST;
}

static bool hasEvaluableType(const DFGNode* n) {
    return n->hasType() && isEvaluableBitVectorType(*n->type);
}

static int widthOf(const DFGNode* n) {
    return n->type->width;
}

// Replacing every use of `node` by `replacement` preserves semantics when both
// have the same width: operands are never extended and every op reads its
// signedness from the op itself, not from operand node types.
static bool sameValueType(const DFGNode* node, const DFGNode* replacement) {
    return hasEvaluableType(node) && hasEvaluableType(replacement) &&
           node->type->width == replacement->type->width;
}

static bool isConstZero(const DFGNode* n) {
    return isConst(n) && hasEvaluableType(n) && constNodeValue(*n).isZero();
}

// True when CONST `n` has exactly the bits of `expected` (same width).
static bool constOperandEquals(const DFGNode* n, const BitVectorValue& expected) {
    if (!isConst(n) || !hasEvaluableType(n)) return false;
    return constNodeValue(*n).eq(expected);
}

static DFGNode* unaryNode(const DFGNode* n) {
    return n->unaryInputs().operand.node;
}

static std::pair<DFGNode*, DFGNode*> binaryNodes(const DFGNode* n) {
    auto inputs = n->binaryInputs();
    return {inputs.lhs.node, inputs.rhs.node};
}

// Rewrite typed `n` in place to the CONST holding `value` at n's type.
// Always succeeds; returns true so callers can report the change.
static bool rewriteToConstValue(DFGNode* n, const BitVectorValue& value) {
    if (value.width() != n->type->width) {
        throw CompilerError(std::format("constant_fold: value width {} does not match {}",
                                        value.width(), n->str()), n);
    }
    n->rewriteToConst(value);
    return true;
}

// Rewrite `n` to the CONST of `n`'s own width holding zero.
static bool makeZero(DFGNode* n) {
    if (!n->hasType()) inferNodeType(n);
    if (!hasEvaluableType(n)) return false;
    return rewriteToConstValue(n, BitVectorValue::zero(n->type->width, false));
}

// Comparisons are 1 bit wide; any other width is a producer bug.
static bool makeCompareResult(DFGNode* n, bool value) {
    if (!n->hasType()) inferNodeType(n);
    if (!hasEvaluableType(n)) return false;
    return rewriteToConstValue(n, BitVectorValue::fromU64(value ? 1 : 0, 1, false));
}

// ---------------------------------------------------------------------------
// Post-order traversal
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

static std::vector<DFGNode*> buildPostOrder(
        DFG& graph,
        const std::unordered_set<DFGNode*>& extraRoots) {
    std::unordered_set<DFGNode*> visited;
    std::vector<DFGNode*> order;
    // Start from graph outputs and explicit external roots.
    graph.forEachGraphOutput([&](const auto&, DFGNode* node) {
        postOrderVisit(node, visited, order);
    });
    // extraRoots is address-ordered; visit in creation order so traversal
    // (and hence the order new nodes are created in) is reproducible.
    for (auto* node : graph.sortedByCreationOrder(extraRoots)) {
        postOrderVisit(node, visited, order);
    }
    // Do NOT visit orphaned nodes (not reachable from any output/internal node).
    // Visiting orphaned nodes causes constant_fold to loop forever: when
    // redirectConsumers() silently no-ops on an already-orphaned node,
    // tryAlgebraicSimplify still returns true, so 'changed' is set and the
    // outer do-while never terminates.  Orphaned nodes cannot affect any
    // output, so skipping them is both safe and correct.
    return order;
}

// ---------------------------------------------------------------------------
// Constant folding: evaluate nodes where ALL inputs are constants
// ---------------------------------------------------------------------------

static bool tryConstantFold(DFGNode* node) {
    switch (node->kind()) {
        case DFGOp::INPUT:
        case DFGOp::OUTPUT:
        case DFGOp::SIGNAL:
        case DFGOp::CONST:
        case DFGOp::X:
            return false;
        default:
            break;
    }
    if (!DFGTraversal::hasInputs(node)) return false;
    bool foldable = true;
    DFGTraversal::forEachInput(node, [&](size_t, const DFGOutput& input) {
        if (!isConst(input.node) || !hasEvaluableType(input.node)) foldable = false;
    });
    if (!foldable) return false;

    if (!node->hasType()) inferNodeType(node);
    if (!hasEvaluableType(node)) return false;

    const BitVectorValue value = evaluateDFGNode(
        *node, [](const DFGNode* operand) { return constNodeValue(*operand); });
    return rewriteToConstValue(node, value);
}

// ---------------------------------------------------------------------------
// Algebraic simplification
// ---------------------------------------------------------------------------

static bool hasSimplificationRules(DFGOp op) {
    switch (op) {
        case DFGOp::ADD:
        case DFGOp::SUB:
        case DFGOp::MUL:
        case DFGOp::BITWISE_AND:
        case DFGOp::BITWISE_OR:
        case DFGOp::EQ:
        case DFGOp::LT:
        case DFGOp::LE:
        case DFGOp::GT:
        case DFGOp::GE:
        case DFGOp::SLT:
        case DFGOp::SLE:
        case DFGOp::SGT:
        case DFGOp::SGE:
        case DFGOp::SHL:
        case DFGOp::SHR:
        case DFGOp::ASR:
        case DFGOp::MUX:
        case DFGOp::UNARY_NEGATE:
        case DFGOp::BITWISE_NOT:
            return true;
        default:
            return false;
    }
}

// MUX canonicalization, comparing data by node identity only (X is an
// ordinary data node, never a wildcard): arms with the same data merge into
// one arm holding the union of their keys (sorted), and an arm whose data is
// the default is dropped (its keys fall to the default). Arms keep their
// first-appearance order. Rebuilds the MUX and redirects its consumers only
// when something changes. Not done here: promoting the largest group to the
// default when no default exists; codegen's muxEmissionPlan already does that
// with the same tie-break, and doing it in the IR would only change the shape
// the other passes see.
static bool canonicalizeMux(DFG& graph, DFGNode* node) {
    DFGNode* dflt = node->muxDefault();
    std::vector<DFGMuxArm> arms;
    std::unordered_map<DFGNode*, size_t> arm_for_data;
    bool changed = false;
    for (size_t i = 0; i < node->muxArmCount(); ++i) {
        DFGNode* data = node->muxArmData(i).node;
        if (data == dflt) {
            changed = true;
            continue;
        }
        auto [it, inserted] = arm_for_data.try_emplace(data, arms.size());
        if (inserted) {
            arms.push_back({node->muxArmKeys(i), node->muxArmData(i)});
            continue;
        }
        changed = true;
        auto& keys = arms[it->second].keys;
        const auto& more = node->muxArmKeys(i);
        keys.insert(keys.end(), more.begin(), more.end());
    }
    if (!changed) return false;
    // All data equal: the redirect above did not apply (type mismatch); a MUX
    // needs at least two data inputs, so leave it.
    if (arms.empty() || (arms.size() == 1 && !dflt)) return false;
    for (auto& arm : arms) std::sort(arm.keys.begin(), arm.keys.end(), muxKeyLess);
    std::optional<DFGOutput> default_data;
    if (dflt) default_data = DFGOutput(dflt);
    DFGNode* fresh = graph.mux(node->muxSelector().node, std::move(arms), default_data, "", node->loc);
    fresh->type = node->type;
    fresh->loc = node->loc;
    fresh->instance_path = node->instance_path;
    graph.redirectConsumers(node, fresh);
    return true;
}

static bool tryAlgebraicSimplify(DFG& graph, DFGNode* node) {
    if (!hasSimplificationRules(node->kind())) return false;
    if (!node->hasType()) inferNodeType(node);
    if (!hasEvaluableType(node)) return false;
    bool operandsTyped = true;
    DFGTraversal::forEachInput(node, [&](size_t, const DFGOutput& input) {
        if (!hasEvaluableType(input.node)) operandsTyped = false;
    });
    if (!operandsTyped) return false;

    // Redirect all consumers of `node` to `replacement` when that is
    // provably equivalent.
    auto redirectTo = [&](DFGNode* replacement) {
        if (!sameValueType(node, replacement)) return false;
        graph.redirectConsumers(node, replacement);
        return true;
    };
    const int width = widthOf(node);

    // Equal-width contract: operands of ADD/SUB/MUL are already as wide as the node.
    if (node->kind() == DFGOp::ADD || node->kind() == DFGOp::SUB ||
        node->kind() == DFGOp::MUL) {
        auto [a, b] = binaryNodes(node);
        if (widthOf(a) != width || widthOf(b) != width) {
            throw CompilerError(std::format(
                "[BUG] constant_fold: {} operand widths {},{} differ from node width {}",
                node->str(), widthOf(a), widthOf(b), width), node);
        }
    }

    switch (node->kind()) {
        case DFGOp::ADD: {
            auto [lhs, rhs] = binaryNodes(node);
            // x + 0 -> x, 0 + x -> x
            if (isConstZero(rhs) && redirectTo(lhs)) return true;
            if (isConstZero(lhs) && redirectTo(rhs)) return true;
            // x + UNARY_NEGATE(x) -> 0, when no operand is extended: the
            // negation happens at x's width, the addition at the node's.
            auto cancels = [&](const DFGNode* neg, const DFGNode* x) {
                return neg->kind() == DFGOp::UNARY_NEGATE && unaryNode(neg) == x &&
                       widthOf(x) == width && widthOf(neg) == width;
            };
            if ((cancels(rhs, lhs) || cancels(lhs, rhs)) && makeZero(node)) return true;
            break;
        }
        case DFGOp::SUB: {
            auto [lhs, rhs] = binaryNodes(node);
            // x - 0 -> x
            if (isConstZero(rhs) && redirectTo(lhs)) return true;
            // x - x -> 0
            if (lhs == rhs && makeZero(node)) return true;
            // 0 - x -> UNARY_NEGATE(x): negation runs at x's width, so x
            // must already be as wide as the subtraction.
            if (isConstZero(lhs) && widthOf(rhs) == width) {
                node->rewriteToUnary(DFGOp::UNARY_NEGATE, DFGOutput(rhs));
                return true;
            }
            // x - UNARY_NEGATE(y) -> x + y: y and its negation must be as wide
            // as the node.
            if (rhs->kind() == DFGOp::UNARY_NEGATE) {
                DFGNode* y = unaryNode(rhs);
                if (widthOf(y) == width && widthOf(rhs) == width) {
                    node->rewriteToBinary(DFGOp::ADD, DFGOutput(lhs), DFGOutput(y));
                    return true;
                }
            }
            break;
        }
        case DFGOp::MUL: {
            auto [lhs, rhs] = binaryNodes(node);
            const BitVectorValue one = BitVectorValue::fromU64(1, width, false);
            const BitVectorValue allOnes = BitVectorValue::ones(width, false);
            // x * 0 or 0 * x -> 0
            if ((isConstZero(rhs) || isConstZero(lhs)) && makeZero(node)) return true;
            // x * 1 -> x, 1 * x -> x
            if (constOperandEquals(rhs, one) && redirectTo(lhs)) return true;
            if (constOperandEquals(lhs, one) && redirectTo(rhs)) return true;
            // x * -1 -> UNARY_NEGATE(x), -1 * x -> UNARY_NEGATE(x): negation
            // runs at x's width, so x must be as wide as the product.
            if (constOperandEquals(rhs, allOnes) && widthOf(lhs) == width) {
                node->rewriteToUnary(DFGOp::UNARY_NEGATE, DFGOutput(lhs));
                return true;
            }
            if (constOperandEquals(lhs, allOnes) && widthOf(rhs) == width) {
                node->rewriteToUnary(DFGOp::UNARY_NEGATE, DFGOutput(rhs));
                return true;
            }
            break;
        }
        case DFGOp::BITWISE_AND:
        case DFGOp::BITWISE_OR: {
            // Absorbing operand: x & 0 -> 0, x | ones -> ones. Both operands
            // are as wide as the node (the evaluator requires equal widths),
            // so "all-ones" is judged at the result width. CONSTs are
            // two-state; X is a separate DFGOp::X node and never matches.
            // Logical &&/|| arrive here as 1-bit AND/OR.
            auto [lhs, rhs] = binaryNodes(node);
            if (widthOf(lhs) != width || widthOf(rhs) != width) break;
            if (node->kind() == DFGOp::BITWISE_AND) {
                if ((isConstZero(lhs) || isConstZero(rhs)) && makeZero(node)) return true;
            } else {
                const BitVectorValue allOnes = BitVectorValue::ones(width, false);
                if ((constOperandEquals(lhs, allOnes) || constOperandEquals(rhs, allOnes)) &&
                    rewriteToConstValue(node, allOnes)) {
                    return true;
                }
            }
            break;
        }
        case DFGOp::EQ:
        case DFGOp::LE:
        case DFGOp::GE:
        case DFGOp::SLE:
        case DFGOp::SGE: {
            auto [lhs, rhs] = binaryNodes(node);
            if (lhs == rhs && makeCompareResult(node, true)) return true;
            break;
        }
        case DFGOp::LT:
        case DFGOp::GT:
        case DFGOp::SLT:
        case DFGOp::SGT: {
            auto [lhs, rhs] = binaryNodes(node);
            if (lhs == rhs && makeCompareResult(node, false)) return true;
            break;
        }
        case DFGOp::SHL:
        case DFGOp::SHR:
        case DFGOp::ASR: {
            auto [lhs, rhs] = binaryNodes(node);
            // x << 0 -> x, x >> 0 -> x, x >>> 0 -> x
            if (isConstZero(rhs) && redirectTo(lhs)) return true;
            // 0 << x -> 0, 0 >> x -> 0, 0 >>> x -> 0
            if (isConstZero(lhs) && makeZero(node)) return true;
            break;
        }
        case DFGOp::MUX: {
            auto* sel = node->muxSelector().node;
            if (isConst(sel)) {
                // The selector's raw bits pick the arm, as the generated switch does.
                if (auto* selected = node->muxDataForValue(constNodeValue(*sel));
                    selected && redirectTo(selected)) {
                    return true;
                }
            }

            DFGNode* first = node->muxArmData(0).node;
            bool allSame = !node->muxDefault() || node->muxDefault() == first;
            for (size_t i = 1; allSame && i < node->muxArmCount(); ++i) {
                if (node->muxArmData(i).node != first) allSame = false;
            }
            if (allSame && redirectTo(first)) return true;
            if (canonicalizeMux(graph, node)) return true;
            break;
        }
        case DFGOp::UNARY_NEGATE:
        case DFGOp::BITWISE_NOT: {
            // -(-x) -> x, ~(~x) -> x, when no step changes the width.
            auto* inner = unaryNode(node);
            if (inner->kind() == node->kind()) {
                DFGNode* x = unaryNode(inner);
                if (hasEvaluableType(inner) && widthOf(inner) == widthOf(x) && redirectTo(x)) {
                    return true;
                }
            }
            break;
        }
        default:
            break;
    }

    return false;
}

// ---------------------------------------------------------------------------
// Main pass
// ---------------------------------------------------------------------------

bool constantFold(DFG& graph,
                  const std::unordered_set<DFGNode*>& extraRoots) {
    bool anyChanged = false;
    bool changed;
    do {
        changed = false;
        auto order = buildPostOrder(graph, extraRoots);
        for (DFGNode* node : order) {
            if (tryConstantFold(node))               { changed = true; continue; }
            if (tryAlgebraicSimplify(graph, node))    { changed = true; continue; }
        }
        anyChanged |= changed;
    } while (changed);
    return anyChanged;
}

} // namespace mate
