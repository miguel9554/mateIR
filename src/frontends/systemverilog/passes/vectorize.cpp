#include "frontends/systemverilog/passes/vectorize.h"

#include "frontends/systemverilog/passes/constant_fold.h"

#include <format>
#include <map>
#include <unordered_map>
#include <vector>

namespace mate {

namespace {

// Lanes are LSB-first throughout this pass; CONCAT parts are MSB-first, so
// lane i corresponds to part (N-1-i).
std::vector<DFGNode*> lanesOf(const DFGNode* concat) {
    const auto& parts = concat->concatParts();
    std::vector<DFGNode*> lanes;
    lanes.reserve(parts.size());
    for (size_t i = parts.size(); i-- > 0;) lanes.push_back(parts[i].node);
    return lanes;
}

int typedWidth(const DFGNode* node) {
    return node->hasType() ? node->type->width : -1;
}

void adoptIdentity(DFGNode* fresh, const DFGNode* original) {
    fresh->loc = original->loc;
    fresh->instance_path = original->instance_path;
}

// Unsigned value of CONST lanes packed lane i at the bits above lanes 0..i-1.
// Each lane contributes `lane_width` bits (truncated or zero-extended), or
// its own type width when lane_width is 0.
BitVectorValue packConstLanes(const std::vector<DFGNode*>& lanes, int lane_width) {
    std::vector<BitVectorValue> parts;  // MSB-first for concat
    parts.reserve(lanes.size());
    for (size_t i = lanes.size(); i-- > 0;) {
        const int w = lane_width > 0 ? lane_width : typedWidth(lanes[i]);
        if (w <= 0) throw CompilerError("vectorize: untyped CONST lane " + lanes[i]->str(), lanes[i]);
        parts.push_back(lanes[i]->constValue().resized(w, false));
    }
    return BitVectorValue::concat(parts);
}

// Build one node carrying the lane values as a packed vector (lane i at bits
// [w*(i+1)-1 : w*i]). Materialized CONCATs are picked up again by the
// fixpoint, which is how deeper cone levels vectorize.
DFGNode* materializeVector(DFG& graph, const std::vector<DFGNode*>& lanes,
                           int lane_width, const DFGNode* site) {
    const int total = lane_width * static_cast<int>(lanes.size());

    bool all_same = true;
    bool all_const = true;
    for (DFGNode* lane : lanes) {
        all_same &= lane == lanes.front();
        all_const &= lane->kind() == DFGOp::CONST;
    }

    if (all_same && lanes.size() > 1) {
        // Replication: a SLICE with repeated indices (result bit w*i+j reads
        // source bit j).
        std::vector<int64_t> indices;
        indices.reserve(static_cast<size_t>(total));
        for (size_t i = 0; i < lanes.size(); ++i) {
            for (int j = 0; j < lane_width; ++j) indices.push_back(j);
        }
        DFGNode* replicated = graph.slice(lanes.front(), std::move(indices));
        replicated->type = Type::makeInteger(total, false);
        adoptIdentity(replicated, site);
        return replicated;
    }

    if (all_const) {
        DFGNode* packed = graph.constant(packConstLanes(lanes, lane_width));
        packed->type = Type::makeInteger(total, false);
        adoptIdentity(packed, site);
        return packed;
    }

    std::vector<DFGNode*> parts(lanes.rbegin(), lanes.rend());
    DFGNode* vec = graph.concat(parts);
    vec->type = Type::makeInteger(total, false);
    adoptIdentity(vec, site);
    return vec;
}

// The rule builders return the replacement node for a lane group (or nullptr
// when the group doesn't fit the rule); the caller decides whether that node
// replaces a whole CONCAT or becomes one segment of a rebuilt CONCAT.

// R1: every lane is a SLICE of one common source -> merge the index lists.
// Lane widths may differ.
DFGNode* buildSliceMerge(DFG& graph, const std::vector<DFGNode*>& lanes, const DFGNode* site) {
    DFGNode* source = nullptr;
    for (DFGNode* lane : lanes) {
        // Element-peel-typed slices (typed wider than their index count, the
        // open NZB inconsistency) don't merge cleanly; skip them.
        if (typedWidth(lane) != static_cast<int>(lane->sliceIndices().size())) return nullptr;
        DFGNode* lane_source = lane->sliceSource().node;
        if (!source) source = lane_source;
        if (lane_source != source) return nullptr;
    }

    std::vector<int64_t> merged;
    for (DFGNode* lane : lanes) {
        const auto& indices = lane->sliceIndices();
        merged.insert(merged.end(), indices.begin(), indices.end());
    }

    // Identity gather of the full source is the source itself.
    if (source->hasType() && static_cast<int>(merged.size()) == source->type->width &&
        !source->type->isSigned()) {
        bool identity = true;
        for (size_t j = 0; j < merged.size(); ++j) identity &= merged[j] == static_cast<int64_t>(j);
        if (identity) return source;
    }

    DFGNode* fused = graph.slice(source, std::move(merged));
    fused->type = Type::makeInteger(static_cast<int>(fused->sliceIndices().size()), false);
    adoptIdentity(fused, site);
    return fused;
}

// CONST run: pack the lane values into one constant.
DFGNode* buildConstPack(DFG& graph, const std::vector<DFGNode*>& lanes, const DFGNode* site) {
    int total = 0;
    for (DFGNode* lane : lanes) {
        const int w = typedWidth(lane);
        if (w <= 0) return nullptr;
        total += w;
    }
    DFGNode* packed = graph.constant(packConstLanes(lanes, 0));
    packed->type = Type::makeInteger(total, false);
    adoptIdentity(packed, site);
    return packed;
}

bool isVectorizableBitwise(DFGOp op) {
    // Lane-independent ops only: anything with carries (ADD/SUB/MUL) or
    // cross-lane reads (shifts, reductions, compares) must not merge.
    switch (op) {
        case DFGOp::BITWISE_NOT:
        case DFGOp::BITWISE_AND:
        case DFGOp::BITWISE_OR:
        case DFGOp::BITWISE_XOR:
        case DFGOp::BITWISE_XNOR:
            return true;
        default:
            return false;
    }
}

// R2: every lane is the same bitwise op with the same lane width -> one wide
// op over materialized operand vectors.
DFGNode* buildBitwiseMerge(DFG& graph, const std::vector<DFGNode*>& lanes, const DFGNode* site) {
    const DFGOp op = lanes.front()->kind();
    if (!isVectorizableBitwise(op)) return nullptr;
    const int lane_width = typedWidth(lanes.front());
    if (lane_width <= 0) return nullptr;
    for (DFGNode* lane : lanes) {
        if (typedWidth(lane) != lane_width) return nullptr;
    }

    const int total = lane_width * static_cast<int>(lanes.size());
    DFGNode* wide = nullptr;
    if (op == DFGOp::BITWISE_NOT) {
        std::vector<DFGNode*> operands;
        operands.reserve(lanes.size());
        for (DFGNode* lane : lanes) operands.push_back(lane->unaryInputs().operand.node);
        DFGNode* vec = materializeVector(graph, operands, lane_width, site);
        wide = graph.bitwiseNot(vec);
    } else {
        std::vector<DFGNode*> lhs, rhs;
        lhs.reserve(lanes.size());
        rhs.reserve(lanes.size());
        for (DFGNode* lane : lanes) {
            auto inputs = lane->binaryInputs();
            lhs.push_back(inputs.lhs.node);
            rhs.push_back(inputs.rhs.node);
        }
        DFGNode* lvec = materializeVector(graph, lhs, lane_width, site);
        DFGNode* rvec = materializeVector(graph, rhs, lane_width, site);
        switch (op) {
            case DFGOp::BITWISE_AND:  wide = graph.bitwiseAnd(lvec, rvec); break;
            case DFGOp::BITWISE_OR:   wide = graph.bitwiseOr(lvec, rvec); break;
            case DFGOp::BITWISE_XOR:  wide = graph.bitwiseXor(lvec, rvec); break;
            case DFGOp::BITWISE_XNOR: wide = graph.bitwiseXnor(lvec, rvec); break;
            default: return nullptr;
        }
    }
    wide->type = Type::makeInteger(total, false);
    adoptIdentity(wide, site);
    return wide;
}

// R3a over lanes whose keys differ: the arms are the common refinement of the
// lanes' keys. Each piece is a set of selector values on which every lane
// selects one fixed data input (an arm, or its default); pieces with the same
// per-lane data share one arm whose data is the vector of those lanes. The
// default exists iff every lane has one. No size cap: the refinement is
// subject to the MUX key budget (located throw).
DFGNode* buildRefinedSharedSelectorMux(DFG& graph, const std::vector<DFGNode*>& lanes,
                                       const DFGNode* site) {
    const DFGNode* first = lanes.front();
    DFGNode* selector = first->muxSelector().node;
    const int lane_width = typedWidth(first);
    const int key_width = first->muxKeyWidth();
    for (DFGNode* lane : lanes) {
        if (lane->muxKeyWidth() != key_width) return nullptr;
    }
    struct Piece {
        DFGMuxKey key;
        std::vector<DFGNode*> data;  // one per lane merged so far
    };
    auto overBudget = [&](size_t count) {
        if (count > kMuxKeyBudget) {
            throw CompilerError(std::format(
                "vectorize: the common refinement of {} MUX lanes on one selector needs more than "
                "{} MUX keys (resource limit)", lanes.size(), kMuxKeyBudget), site);
        }
    };
    auto allKeys = [&](const DFGNode* lane) {
        MuxKeyClaims claims(key_width, kMuxKeyBudget, site->loc, "vectorize: MUX lane");
        for (size_t a = 0; a < lane->muxArmCount(); ++a) {
            for (const DFGMuxKey& key : lane->muxArmKeys(a)) claims.claim(key);
        }
        return claims;
    };

    std::vector<Piece> pieces;
    for (size_t a = 0; a < first->muxArmCount(); ++a) {
        for (const DFGMuxKey& key : first->muxArmKeys(a)) pieces.push_back({key, {first->muxArmData(a).node}});
    }
    bool has_default = first->muxDefault() != nullptr;
    std::vector<DFGNode*> default_data;
    if (has_default) default_data.push_back(first->muxDefault());

    for (size_t l = 1; l < lanes.size(); ++l) {
        const DFGNode* lane = lanes[l];
        DFGNode* lane_default = lane->muxDefault();
        std::vector<Piece> next;
        auto add = [&](DFGMuxKey key, const std::vector<DFGNode*>& data, DFGNode* lane_data) {
            std::vector<DFGNode*> merged = data;
            merged.push_back(lane_data);
            next.push_back({std::move(key), std::move(merged)});
            overBudget(next.size());
        };
        // Pieces in a key of this lane. Exact pieces are found by value.
        std::unordered_map<std::string, size_t> exact_piece;
        std::vector<size_t> masked_pieces;
        for (size_t p = 0; p < pieces.size(); ++p) {
            if (pieces[p].key.isExact()) exact_piece.emplace(pieces[p].key.value.toHexString(), p);
            else masked_pieces.push_back(p);
        }
        for (size_t a = 0; a < lane->muxArmCount(); ++a) {
            DFGNode* data = lane->muxArmData(a).node;
            for (const DFGMuxKey& key : lane->muxArmKeys(a)) {
                if (key.isExact()) {
                    if (auto it = exact_piece.find(key.value.toHexString()); it != exact_piece.end()) {
                        add(key, pieces[it->second].data, data);
                    }
                    for (size_t p : masked_pieces) {
                        if (muxKeysOverlap(pieces[p].key, key)) add(key, pieces[p].data, data);
                    }
                    continue;
                }
                for (const Piece& piece : pieces) {
                    if (muxKeysOverlap(piece.key, key)) add(muxKeyIntersect(piece.key, key), piece.data, data);
                }
            }
        }
        // Pieces outside every key of this lane take its default.
        if (lane_default) {
            const MuxKeyClaims lane_keys = allKeys(lane);
            for (const Piece& piece : pieces) {
                for (DFGMuxKey& rest : lane_keys.unclaimed(piece.key)) add(std::move(rest), piece.data, lane_default);
            }
        }
        // This lane's keys outside every piece: the lanes so far take their defaults.
        if (has_default) {
            MuxKeyClaims piece_keys(key_width, kMuxKeyBudget, site->loc, "vectorize: MUX refinement");
            for (const Piece& piece : pieces) piece_keys.claim(piece.key);
            for (size_t a = 0; a < lane->muxArmCount(); ++a) {
                for (const DFGMuxKey& key : lane->muxArmKeys(a)) {
                    for (DFGMuxKey& rest : piece_keys.unclaimed(key)) {
                        add(std::move(rest), default_data, lane->muxArmData(a).node);
                    }
                }
            }
        }
        has_default = has_default && lane_default;
        if (has_default) default_data.push_back(lane_default);
        else default_data.clear();
        pieces = std::move(next);
    }

    // One arm per distinct per-lane data.
    std::map<std::vector<DFGNode*>, size_t> arm_for_data;
    std::vector<std::vector<DFGNode*>> arm_data;
    std::vector<std::vector<DFGMuxKey>> arm_keys;
    for (Piece& piece : pieces) {
        auto [it, inserted] = arm_for_data.try_emplace(piece.data, arm_keys.size());
        if (inserted) {
            arm_keys.emplace_back();
            arm_data.push_back(piece.data);
        }
        arm_keys[it->second].push_back(std::move(piece.key));
    }
    std::vector<DFGMuxArm> arms;
    arms.reserve(arm_keys.size());
    for (size_t a = 0; a < arm_keys.size(); ++a) {
        arms.push_back({std::move(arm_keys[a]),
                        DFGOutput(materializeVector(graph, arm_data[a], lane_width, site))});
    }
    std::optional<DFGOutput> wide_default;
    if (has_default) wide_default = DFGOutput(materializeVector(graph, default_data, lane_width, site));
    const int total = lane_width * static_cast<int>(lanes.size());
    if (arms.empty() || (arms.size() == 1 && !wide_default)) {
        DFGNode* only = arms.empty() ? wide_default->node : arms.front().data.node;
        return only;
    }
    DFGNode* wide = graph.mux(selector, std::move(arms), wide_default, "", site->loc);
    wide->type = Type::makeInteger(total, false);
    adoptIdentity(wide, site);
    return wide;
}

// R3a: every lane is a MUX on one shared selector -> one wide MUX with
// vectorized arms. Equal keys arm by arm (and a default in every lane or in
// none) merge arm by arm; otherwise the arms are the lanes' common refinement.
DFGNode* buildSharedSelectorMux(DFG& graph, const std::vector<DFGNode*>& lanes,
                                const DFGNode* site) {
    const DFGNode* first = lanes.front();
    DFGNode* selector = first->muxSelector().node;
    const size_t arm_count = first->muxArmCount();
    const bool has_default = first->muxDefault() != nullptr;
    const int lane_width = typedWidth(first);
    if (lane_width <= 0) return nullptr;
    bool equal_keys = true;
    for (DFGNode* lane : lanes) {
        if (lane->muxSelector().node != selector) return nullptr;
        if (typedWidth(lane) != lane_width) return nullptr;
        if (!equal_keys) continue;
        if (lane->muxArmCount() != arm_count || (lane->muxDefault() != nullptr) != has_default) {
            equal_keys = false;
            continue;
        }
        for (size_t a = 0; a < arm_count && equal_keys; ++a) {
            equal_keys = lane->muxArmKeys(a) == first->muxArmKeys(a);
        }
    }
    if (!equal_keys) return buildRefinedSharedSelectorMux(graph, lanes, site);

    const int total = lane_width * static_cast<int>(lanes.size());
    std::vector<DFGMuxArm> arms;
    arms.reserve(arm_count);
    for (size_t a = 0; a < arm_count; ++a) {
        std::vector<DFGNode*> arm_lanes;
        arm_lanes.reserve(lanes.size());
        for (DFGNode* lane : lanes) arm_lanes.push_back(lane->muxArmData(a).node);
        arms.push_back({first->muxArmKeys(a),
                        DFGOutput(materializeVector(graph, arm_lanes, lane_width, site))});
    }
    std::optional<DFGOutput> wide_default;
    if (has_default) {
        std::vector<DFGNode*> default_lanes;
        default_lanes.reserve(lanes.size());
        for (DFGNode* lane : lanes) default_lanes.push_back(lane->muxDefault());
        wide_default = DFGOutput(materializeVector(graph, default_lanes, lane_width, site));
    }
    DFGNode* wide = graph.mux(selector, std::move(arms), wide_default, "", site->loc);
    wide->type = Type::makeInteger(total, false);
    adoptIdentity(wide, site);
    return wide;
}

// R3b: every lane is a 2-arm MUX with its own 1-bit selector -> masked merge
// (mask & taken) | (~mask & fallthrough), expanding the mask per lane bit via
// a repeated-index SLICE when lanes are wider than one bit.
DFGNode* buildMaskedMerge(DFG& graph, const std::vector<DFGNode*>& lanes, const DFGNode* site) {
    const int lane_width = typedWidth(lanes.front());
    if (lane_width <= 0) return nullptr;
    for (DFGNode* lane : lanes) {
        if (!lane->isBinaryMux()) return nullptr;
        if (typedWidth(lane) != lane_width) return nullptr;
        DFGNode* selector = lane->muxSelector().node;
        if (typedWidth(selector) != 1) return nullptr;
    }

    const int total = lane_width * static_cast<int>(lanes.size());
    std::vector<DFGNode*> selectors, taken, fallthrough;
    selectors.reserve(lanes.size());
    taken.reserve(lanes.size());
    fallthrough.reserve(lanes.size());
    for (DFGNode* lane : lanes) {
        selectors.push_back(lane->muxSelector().node);
        taken.push_back(lane->muxDataForValue(1));
        fallthrough.push_back(lane->muxDataForValue(0));
    }

    DFGNode* mask = materializeVector(graph, selectors, 1, site);
    if (lane_width > 1) {
        std::vector<int64_t> expand;
        expand.reserve(static_cast<size_t>(total));
        for (size_t i = 0; i < lanes.size(); ++i) {
            for (int j = 0; j < lane_width; ++j) expand.push_back(static_cast<int64_t>(i));
        }
        DFGNode* expanded = graph.slice(mask, std::move(expand));
        expanded->type = Type::makeInteger(total, false);
        adoptIdentity(expanded, site);
        mask = expanded;
    }

    DFGNode* taken_vec = materializeVector(graph, taken, lane_width, site);
    DFGNode* fall_vec = materializeVector(graph, fallthrough, lane_width, site);
    DFGNode* inverted = graph.bitwiseNot(mask);
    inverted->type = Type::makeInteger(total, false);
    DFGNode* on_taken = graph.bitwiseAnd(mask, taken_vec);
    on_taken->type = Type::makeInteger(total, false);
    DFGNode* on_fall = graph.bitwiseAnd(inverted, fall_vec);
    on_fall->type = Type::makeInteger(total, false);
    DFGNode* merged = graph.bitwiseOr(on_taken, on_fall);
    merged->type = Type::makeInteger(total, false);
    for (DFGNode* fresh : {inverted, on_taken, on_fall, merged}) adoptIdentity(fresh, site);
    return merged;
}

// Vectorize a group of same-kind lanes; nullptr when no rule fits.
DFGNode* buildLaneGroup(DFG& graph, const std::vector<DFGNode*>& lanes, const DFGNode* site) {
    switch (lanes.front()->kind()) {
        case DFGOp::SLICE:
            return buildSliceMerge(graph, lanes, site);
        case DFGOp::CONST:
            return buildConstPack(graph, lanes, site);
        case DFGOp::MUX:
            if (DFGNode* wide = buildSharedSelectorMux(graph, lanes, site)) return wide;
            return buildMaskedMerge(graph, lanes, site);
        default:
            return buildBitwiseMerge(graph, lanes, site);
    }
}

// Segmentation key: lanes are grouped into maximal runs that could merge.
// SLICE lanes additionally segment by source so multi-source concats split
// into per-source merges.
bool sameSegment(const DFGNode* a, const DFGNode* b) {
    if (a->kind() != b->kind()) return false;
    if (a->kind() == DFGOp::SLICE) {
        return a->sliceSource().node == b->sliceSource().node;
    }
    return true;
}

bool tryVectorizeConcat(DFG& graph, DFGNode* concat) {
    const auto lanes = lanesOf(concat);
    if (lanes.size() < 2) return false;
    if (!concat->hasType()) return false;
    for (DFGNode* lane : lanes) {
        if (!lane->hasType()) return false;
    }

    // Uniform fast path: the whole concat collapses into one node.
    bool uniform = true;
    for (DFGNode* lane : lanes) uniform &= sameSegment(lane, lanes.front());
    if (uniform && lanes.front()->kind() != DFGOp::CONST) {
        if (DFGNode* wide = buildLaneGroup(graph, lanes, concat)) {
            graph.redirectConsumers(concat, wide);
            return true;
        }
        return false;
    }

    // Segmentation: vectorize maximal compatible runs and rebuild a shorter
    // CONCAT around them. Only rewrite when at least one run actually merged,
    // so the result is strictly smaller and the fixpoint terminates.
    std::vector<DFGNode*> new_lanes;
    bool any_merged = false;
    size_t i = 0;
    while (i < lanes.size()) {
        size_t j = i + 1;
        while (j < lanes.size() && sameSegment(lanes[j], lanes[i])) ++j;
        DFGNode* segment = nullptr;
        if (j - i >= 2) {
            std::vector<DFGNode*> run(lanes.begin() + static_cast<long>(i),
                                      lanes.begin() + static_cast<long>(j));
            segment = buildLaneGroup(graph, run, concat);
        }
        if (segment) {
            new_lanes.push_back(segment);
            any_merged = true;
        } else {
            for (size_t k = i; k < j; ++k) new_lanes.push_back(lanes[k]);
        }
        i = j;
    }
    if (!any_merged || new_lanes.size() < 2) {
        if (any_merged && new_lanes.size() == 1) {
            graph.redirectConsumers(concat, new_lanes.front());
            return true;
        }
        return false;
    }

    std::vector<DFGNode*> parts(new_lanes.rbegin(), new_lanes.rend());
    DFGNode* rebuilt = graph.concat(parts);
    rebuilt->type = concat->type;
    adoptIdentity(rebuilt, concat);
    graph.redirectConsumers(concat, rebuilt);
    return true;
}

} // namespace

bool vectorizeDFG(DFG& graph, const std::unordered_set<DFGNode*>& extraRoots) {
    bool any_changed = false;
    bool changed;
    size_t sweeps = 0;
    do {
        if (++sweeps > 1000) {
            throw CompilerError("vectorize: fixpoint did not converge after 1000 sweeps");
        }
        changed = false;
        // Snapshot: rewrites append nodes; new CONCATs are visited on the
        // next fixpoint iteration. Only live CONCATs (ones some node still
        // consumes) are candidates — replaced concats stay in the node list
        // until DCE and would otherwise match forever.
        std::unordered_set<const DFGNode*> consumed;
        for (const auto& node : graph.nodes) {
            DFGTraversal::forEachInput(node.get(), [&](size_t, const DFGOutput& input) {
                consumed.insert(input.node);
            });
        }
        std::vector<DFGNode*> snapshot;
        snapshot.reserve(graph.nodes.size());
        for (const auto& node : graph.nodes) snapshot.push_back(node.get());
        for (DFGNode* node : snapshot) {
            if (node->kind() != DFGOp::CONCAT) continue;
            if (!consumed.count(node)) continue;
            if (tryVectorizeConcat(graph, node)) changed = true;
        }
        if (changed) {
            // Pack const operand vectors, fold replicated-constant slices,
            // and let algebraic MUX/identity rules clean up before the next
            // sweep sees the graph.
            constantFold(graph, extraRoots);
        }
        any_changed |= changed;
    } while (changed);
    return any_changed;
}

} // namespace mate
