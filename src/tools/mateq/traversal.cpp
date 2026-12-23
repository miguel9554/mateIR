#include "tools/mateq/traversal.h"

#include <algorithm>
#include <deque>
#include <format>
#include <map>

namespace mateq {

using mate::DFGOp;

namespace {

constexpr int64_t kHuge = int64_t{1} << 40;

struct DepKey {
    uint64_t s;
    int k;
    bool operator==(const DepKey& o) const { return s == o.s && k == o.k; }
};
struct DepKeyHash {
    size_t operator()(const DepKey& d) const {
        return std::hash<uint64_t>()(d.s * 0x9E3779B97F4A7C15ull + static_cast<uint64_t>(d.k));
    }
};

} // namespace

Graph::Graph(const Index& index) : ix(index) {
    const size_t n = ix.nodes.size();
    in_off_.assign(n + 1, 0);
    std::vector<const mate::DFGNode*> ins;
    for (size_t i = 0; i < n; ++i) {
        const mate::DFGNode* node = ix.nodes[i];
        ins.clear();
        switch (node->kind()) {
            case DFGOp::SIGNAL:
            case DFGOp::OUTPUT:
                if (auto d = node->driver()) ins.push_back(d->node);
                break;
            case DFGOp::INPUT:
            case DFGOp::CONST:
            case DFGOp::X:
                break;
            case DFGOp::SLICE: ins.push_back(node->sliceSource().node); break;
            case DFGOp::CONCAT:
                for (const auto& p : node->concatParts()) ins.push_back(p.node);
                break;
            case DFGOp::MUX: {
                const auto& mp = node->muxPayload();
                ins.push_back(mp.selector.node);
                for (const auto& arm : mp.arms) ins.push_back(arm.data.node);
                if (mp.default_data) ins.push_back(mp.default_data->node);
                break;
            }
            default:
                if (mate::isUnaryDFGOp(node->kind())) {
                    ins.push_back(node->unaryInputs().operand.node);
                } else if (mate::isBinaryDFGOp(node->kind())) {
                    const auto b = node->binaryInputs();
                    ins.push_back(b.lhs.node);
                    ins.push_back(b.rhs.node);
                } else {
                    throw IRError(std::format("node {}: op {} has no input mapping", i, mate::to_string(node->kind())));
                }
        }
        for (const auto* m : ins) in_.push_back(ix.nodeId(m));
        in_off_[i + 1] = in_.size();
    }
    for (const auto& o : ix.objs) {
        if (o.kind != Kind::Flop) continue;
        for (const auto& l : o.leaves) {
            const int q = ix.nodeId(l.node), d = ix.nodeId(l.d_node);
            q_to_d_[q] = d;
            d_to_q_[d] = q;
        }
    }
}

int Graph::width(int n) const {
    const auto& t = ix.nodes[n]->value_width;
    if (!t) throw IRError(std::format("node {} has no width", n));
    return *t;
}

bool Graph::isSource(int n) const {
    const DFGOp o = op(n);
    return o == DFGOp::CONST || o == DFGOp::X;
}

int Graph::flopD(int q) const {
    auto it = q_to_d_.find(q);
    return it == q_to_d_.end() ? -1 : it->second;
}
int Graph::flopQ(int d) const {
    auto it = d_to_q_.find(d);
    return it == d_to_q_.end() ? -1 : it->second;
}

const std::vector<UserEdge>& Graph::users(int n) const {
    if (!users_built_) {
        users_.assign(ix.nodes.size(), {});
        for (int u = 0; u < size(); ++u) {
            for (int i = 0; i < numInputs(u); ++i) users_[inputOf(u, i)].push_back({u, i});
        }
        users_built_ = true;
    }
    return users_[n];
}

const std::vector<int>& Graph::concatOffsets(int n) const {
    auto it = concat_off_.find(n);
    if (it != concat_off_.end()) return it->second;
    std::vector<int> off(static_cast<size_t>(numInputs(n)));
    int acc = 0;
    for (int i = numInputs(n) - 1; i >= 0; --i) {
        off[static_cast<size_t>(i)] = acc;
        acc += width(inputOf(n, i));
    }
    return concat_off_.emplace(n, std::move(off)).first->second;
}

const std::vector<std::pair<int64_t, int>>& Graph::sliceInverse(int n) const {
    auto it = slice_inv_.find(n);
    if (it != slice_inv_.end()) return it->second;
    const auto& idx = ix.nodes[n]->sliceIndices();
    std::vector<std::pair<int64_t, int>> inv;
    inv.reserve(idx.size());
    for (size_t j = 0; j < idx.size(); ++j) inv.push_back({idx[j], static_cast<int>(j)});
    std::sort(inv.begin(), inv.end());
    return slice_inv_.emplace(n, std::move(inv)).first->second;
}

int64_t Graph::shiftAmount(int n) const {
    auto it = shift_k_.find(n);
    if (it != shift_k_.end()) return it->second;
    int64_t k = -1;
    const int amt = inputOf(n, 1);
    if (op(amt) == DFGOp::CONST) {
        try {
            k = ix.nodes[amt]->constValue().toInt64("shift amount");
            if (k < 0) k = kHuge;
        } catch (const std::exception&) {
            k = kHuge;
        }
    }
    return shift_k_.emplace(n, k).first->second;
}

void Graph::deps(int n, int bit, bool word, std::vector<Dep>& out) const {
    out.clear();
    const int nin = numInputs(n);
    if (word) {
        for (int i = 0; i < nin; ++i) out.push_back({i, 0, true});
        return;
    }
    auto add = [&](int idx, int64_t b, bool cons) {
        if (b >= 0 && b < width(inputOf(n, idx))) out.push_back({idx, static_cast<int>(b), cons});
    };
    auto all = [&](int idx) {
        const int w = width(inputOf(n, idx));
        for (int b = 0; b < w; ++b) out.push_back({idx, b, true});
    };
    auto prefix = [&](int idx) {
        const int hi = std::min(bit, width(inputOf(n, idx)) - 1);
        for (int b = 0; b <= hi; ++b) out.push_back({idx, b, false});
    };
    switch (op(n)) {
        case DFGOp::INPUT:
        case DFGOp::CONST:
        case DFGOp::X:
            return;
        case DFGOp::SIGNAL:
        case DFGOp::OUTPUT:
        case DFGOp::BITWISE_NOT:
        case DFGOp::BITWISE_AND:
        case DFGOp::BITWISE_OR:
        case DFGOp::BITWISE_XOR:
        case DFGOp::BITWISE_XNOR:
            for (int i = 0; i < nin; ++i) add(i, bit, false);
            return;
        case DFGOp::UNARY_NEGATE:
            prefix(0);
            return;
        case DFGOp::ADD:
        case DFGOp::SUB:
        case DFGOp::MUL:
            prefix(0);
            prefix(1);
            return;
        case DFGOp::SLICE: {
            const auto& idx = ix.nodes[n]->sliceIndices();
            if (bit >= 0 && static_cast<size_t>(bit) < idx.size()) add(0, idx[static_cast<size_t>(bit)], false);
            return;
        }
        case DFGOp::CONCAT: {
            const auto& off = concatOffsets(n);
            // parts are MSB-first, so offsets descend: the part holding `bit` is the first with off <= bit
            const auto it = std::partition_point(off.begin(), off.end(), [&](int o) { return o > bit; });
            if (it == off.end()) return;
            const int i = static_cast<int>(it - off.begin());
            add(i, bit - *it, false);
            return;
        }
        case DFGOp::MUX:
            all(0);
            for (int i = 1; i < nin; ++i) add(i, bit, false);
            return;
        case DFGOp::SHL:
        case DFGOp::SHR:
        case DFGOp::ASR: {
            const int64_t k = shiftAmount(n);
            if (k < 0) {
                all(0);
                all(1);
                return;
            }
            const int w0 = width(inputOf(n, 0));
            if (op(n) == DFGOp::SHL) {
                add(0, bit - k, false);
            } else {
                int64_t src = bit + k;
                if (op(n) == DFGOp::ASR && src >= w0) src = w0 - 1;
                add(0, src, false);
            }
            return;
        }
        default:  // EQ LT.. SLT.., REDUCTION_*: every bit of every operand
            for (int i = 0; i < nin; ++i) all(i);
            return;
    }
}

void Graph::uses(int u, int idx, int bit, bool word, std::vector<Use>& out) const {
    out.clear();
    if (word) {
        out.push_back({0, true});
        return;
    }
    const int wout = width(u);
    auto add = [&](int64_t b, bool cons) {
        if (b >= 0 && b < wout) out.push_back({static_cast<int>(b), cons});
    };
    auto all = [&]() {
        for (int b = 0; b < wout; ++b) out.push_back({b, true});
    };
    switch (op(u)) {
        case DFGOp::INPUT:
        case DFGOp::CONST:
        case DFGOp::X:
            return;
        case DFGOp::SIGNAL:
        case DFGOp::OUTPUT:
        case DFGOp::BITWISE_NOT:
        case DFGOp::BITWISE_AND:
        case DFGOp::BITWISE_OR:
        case DFGOp::BITWISE_XOR:
        case DFGOp::BITWISE_XNOR:
            add(bit, false);
            return;
        case DFGOp::UNARY_NEGATE:
        case DFGOp::ADD:
        case DFGOp::SUB:
        case DFGOp::MUL:
            for (int b = bit; b < wout; ++b) out.push_back({b, false});
            return;
        case DFGOp::SLICE: {
            const auto& inv = sliceInverse(u);
            auto it = std::lower_bound(inv.begin(), inv.end(), std::pair<int64_t, int>{bit, -1});
            for (; it != inv.end() && it->first == bit; ++it) add(it->second, false);
            return;
        }
        case DFGOp::CONCAT: add(concatOffsets(u)[static_cast<size_t>(idx)] + static_cast<int64_t>(bit), false); return;
        case DFGOp::MUX:
            if (idx == 0) all();
            else add(bit, false);
            return;
        case DFGOp::SHL:
        case DFGOp::SHR:
        case DFGOp::ASR: {
            const int64_t k = shiftAmount(u);
            if (k < 0 || idx == 1) {
                all();
                return;
            }
            if (op(u) == DFGOp::SHL) {
                add(bit + k, false);
            } else {
                add(bit - k, false);
                const int w0 = width(inputOf(u, 0));
                if (op(u) == DFGOp::ASR && bit == w0 - 1) {
                    for (int64_t b = std::max<int64_t>(0, w0 - k); b < wout; ++b) add(b, false);
                }
            }
            return;
        }
        default:
            all();
            return;
    }
}

// ---------------------------------------------------------------------------------------------
// walks

namespace {
void emitMin(std::unordered_map<uint64_t, bool>& m, uint64_t key, bool cons) {
    auto [it, ins] = m.emplace(key, cons);
    if (!ins && it->second && !cons) it->second = false;
}
} // namespace

void walkBack(const Graph& g, const BackWalk& w, int start, int bit, std::unordered_map<uint64_t, bool>& endpoints) {
    if (w.leaves.count(start)) return;
    struct St {
        int node, bit, k;
        bool cons;
    };
    std::unordered_map<DepKey, bool, DepKeyHash> seen;
    std::vector<St> stack;
    const int b0 = w.word ? 0 : bit;
    seen[{stateKey(start, b0), 0}] = false;
    stack.push_back({start, b0, 0, false});
    std::vector<Dep> deps;
    while (!stack.empty()) {
        const St s = stack.back();
        stack.pop_back();
        if (!seen[{stateKey(s.node, s.bit), s.k}] && s.cons) continue;  // a worse duplicate; the exact one was pushed
        g.deps(s.node, s.bit, w.word, deps);
        for (const Dep& d : deps) {
            const int m = g.inputOf(s.node, d.idx);
            if (g.isSource(m)) continue;
            const bool cons = s.cons || d.cons;
            const bool bnd = g.bound(m);
            if (w.leaves.count(m) || (bnd && g.numInputs(m) == 0)) {
                emitMin(endpoints, stateKey(m, d.bit), cons);
                continue;
            }
            int k2 = 0;
            if (w.depth > 0) {
                k2 = s.k + (bnd ? 1 : 0);
                if (bnd && k2 >= w.depth) {
                    emitMin(endpoints, stateKey(m, d.bit), cons);
                    continue;
                }
            }
            const DepKey key{stateKey(m, d.bit), k2};
            auto it = seen.find(key);
            if (it == seen.end()) {
                seen.emplace(key, cons);
                stack.push_back({m, d.bit, k2, cons});
            } else if (it->second && !cons) {
                it->second = false;
                stack.push_back({m, d.bit, k2, cons});
            }
        }
    }
}

void walkFwd(const Graph& g, const FwdWalk& w, int start, int bit, std::unordered_map<uint64_t, bool>& seen,
             std::unordered_map<uint64_t, bool>& endpoints) {
    struct St {
        int node, bit;
        bool cons;
    };
    const int b0 = w.word ? 0 : bit;
    std::vector<St> stack{{start, b0, false}};
    seen[stateKey(start, b0)] = false;
    std::vector<Use> uses;
    while (!stack.empty()) {
        const St s = stack.back();
        stack.pop_back();
        if (!seen[stateKey(s.node, s.bit)] && s.cons) continue;
        for (const UserEdge& ue : g.users(s.node)) {
            g.uses(ue.user, ue.idx, s.bit, w.word, uses);
            for (const Use& u : uses) {
                const bool cons = s.cons || u.cons;
                const uint64_t key = stateKey(ue.user, u.bit);
                const auto it = seen.find(key);
                const bool fresh = it == seen.end() || (it->second && !cons);
                emitMin(seen, key, cons);
                if (w.outputs.count(ue.user)) {
                    emitMin(endpoints, key, cons);
                    continue;
                }
                if (fresh) stack.push_back({ue.user, u.bit, cons});
            }
        }
    }
}

std::unordered_set<uint64_t> onPathStates(const Graph& g, bool word, const std::unordered_map<uint64_t, bool>& seen,
                                          const std::unordered_map<uint64_t, bool>& endpoints) {
    std::unordered_set<uint64_t> on;
    std::vector<uint64_t> stack;
    // endpoints in key order for determinism of the walk (the result is a set anyway)
    for (const auto& [k, c] : endpoints) {
        (void)c;
        if (on.insert(k).second) stack.push_back(k);
    }
    std::vector<Dep> deps;
    while (!stack.empty()) {
        const uint64_t k = stack.back();
        stack.pop_back();
        const int node = static_cast<int>(k >> 32);
        const int bit = static_cast<int>(k & 0xffffffffu);
        g.deps(node, bit, word, deps);
        for (const Dep& d : deps) {
            const int m = g.inputOf(node, d.idx);
            const uint64_t mk = stateKey(m, d.bit);
            if (!seen.count(mk)) continue;
            if (on.insert(mk).second) stack.push_back(mk);
        }
    }
    return on;
}

// ---------------------------------------------------------------------------------------------
// path enumeration

PathResult enumeratePaths(const Graph& g, const PathQuery& q) {
    PathResult res;
    if (q.from == q.to) return res;
    constexpr int kInf = 1 << 30;
    const bool word = q.word;
    const std::vector<int> word_bits{0};
    const std::vector<int>& fbits = word ? word_bits : q.from_bits;
    const std::vector<int>& tbits = word ? word_bits : q.to_bits;
    auto stopped = [&](int n) { return q.stop && q.stop->count(n) && n != q.from; };

    // forward distance (flop crossings) from the from-states, 0-1 BFS
    std::unordered_map<uint64_t, int> dist;
    {
        std::deque<std::pair<uint64_t, int>> dq;
        for (int b : fbits) {
            dist[stateKey(q.from, b)] = 0;
            dq.push_back({stateKey(q.from, b), 0});
        }
        std::vector<Use> uses;
        while (!dq.empty()) {
            auto [key, d] = dq.front();
            dq.pop_front();
            if (dist[key] != d) continue;
            const int node = static_cast<int>(key >> 32);
            const int bit = static_cast<int>(key & 0xffffffffu);
            if (node == q.to || stopped(node)) continue;
            auto relax = [&](int n2, int b2, int d2, bool front) {
                if (d2 > q.max_flops) return;
                const uint64_t k2 = stateKey(n2, b2);
                auto it = dist.find(k2);
                if (it != dist.end() && it->second <= d2) return;
                dist[k2] = d2;
                if (front) dq.push_front({k2, d2});
                else dq.push_back({k2, d2});
            };
            for (const UserEdge& ue : g.users(node)) {
                g.uses(ue.user, ue.idx, bit, word, uses);
                for (const Use& u : uses) relax(ue.user, u.bit, d, true);
            }
            if (q.allow_cross) {
                const int qn = g.flopQ(node);
                if (qn >= 0) relax(qn, bit, d + 1, false);
            }
        }
    }
    int best = kInf;
    for (int b : tbits) {
        auto it = dist.find(stateKey(q.to, b));
        if (it != dist.end()) best = std::min(best, it->second);
    }
    if (best == kInf) return res;
    res.min_flops = best;
    const int budget = q.min_budget ? best : q.max_flops;

    auto distOf = [&](int n, int b) {
        auto it = dist.find(stateKey(n, b));
        return it == dist.end() ? kInf : it->second;
    };

    struct Edge {
        int next;
        bool cross;
        bool cons;
        std::vector<std::pair<int, int>> pairs;
    };
    struct Frame {
        int node;
        std::vector<Edge> edges;
        size_t ei = 0;
        int flops = 0;
        bool cons_in = false;
        int cross_q = -1;  // flop q node whose d -> q crossing entered this frame
    };
    using Pairs = std::vector<std::pair<int, int>>;

    std::vector<PathFacts> found;
    std::vector<Frame> stack;

    auto buildEdges = [&](int node, const Pairs& R, int flops) {
        std::map<int, Edge> by_idx;
        std::vector<Dep> deps;
        for (const auto& [cb, tb] : R) {
            g.deps(node, cb, word, deps);
            for (const Dep& d : deps) {
                const int m = g.inputOf(node, d.idx);
                if (g.isSource(m)) continue;
                if (distOf(m, d.bit) + flops > budget) continue;
                Edge& e = by_idx.try_emplace(d.idx, Edge{m, false, false, {}}).first->second;
                e.cons = e.cons || d.cons;
                e.pairs.push_back({d.bit, tb});
            }
        }
        std::vector<Edge> edges;
        for (auto& [idx, e] : by_idx) {
            (void)idx;
            if (stopped(e.next)) continue;
            std::sort(e.pairs.begin(), e.pairs.end());
            e.pairs.erase(std::unique(e.pairs.begin(), e.pairs.end()), e.pairs.end());
            edges.push_back(std::move(e));
        }
        if (q.allow_cross) {
            const int d = g.flopD(node);
            const bool again = std::any_of(stack.begin(), stack.end(), [&](const Frame& fr) { return fr.cross_q == node; });
            if (d >= 0 && !again) {
                Edge e{d, true, false, {}};
                for (const auto& [cb, tb] : R) {
                    if (distOf(d, cb) + flops + 1 <= budget) e.pairs.push_back({cb, tb});
                }
                if (!e.pairs.empty() && !stopped(d)) edges.push_back(std::move(e));
            }
        }
        return edges;
    };

    Pairs R0;
    for (int b : tbits) {
        if (distOf(q.to, b) <= budget) R0.push_back({b, b});
    }
    const size_t frame_guard = (g.ix.nodes.size() + 8) * (static_cast<size_t>(std::min(budget, 1 << 16)) + 2);
    stack.push_back(Frame{q.to, buildEdges(q.to, R0, 0), 0, 0, false, -1});
    bool stop_all = false;
    while (!stack.empty() && !stop_all) {
        Frame& f = stack.back();
        if (f.ei >= f.edges.size()) {
            stack.pop_back();
            continue;
        }
        Edge& e = f.edges[f.ei++];
        const int flops2 = f.flops + (e.cross ? 1 : 0);
        if (e.next == q.from) {
            PathFacts p;
            for (const auto& [fb, tb] : e.pairs) {
                if (std::binary_search(fbits.begin(), fbits.end(), fb)) p.pairs.push_back({fb, tb});
            }
            if (p.pairs.empty()) continue;
            p.cons = word || e.cons;
            for (const Frame& fr : stack) p.cons = p.cons || fr.cons_in;
            p.flops = flops2;
            p.nodes.push_back(q.from);
            for (size_t i = stack.size(); i-- > 0;) p.nodes.push_back(stack[i].node);
            found.push_back(std::move(p));
            if (found.size() > q.max_paths || q.first_only) {
                if (found.size() > q.max_paths) {
                    res.truncated = true;
                    found.pop_back();
                }
                stop_all = true;
            }
            continue;
        }
        if (stack.size() > frame_guard) throw IRError("path enumeration exceeded the graph depth bound: combinational cycle?");
        const int node = e.next;
        const bool cross = e.cross;
        const bool cons_in = e.cons;
        Pairs R = std::move(e.pairs);
        const int cross_q = cross ? f.node : -1;
        std::vector<Edge> edges = buildEdges(node, R, flops2);
        stack.push_back(Frame{node, std::move(edges), 0, flops2, cons_in, cross_q});
    }

    // merge paths with the same node sequence
    std::sort(found.begin(), found.end(), [](const PathFacts& a, const PathFacts& b) { return a.nodes < b.nodes; });
    for (auto& p : found) {
        if (!res.paths.empty() && res.paths.back().nodes == p.nodes) {
            auto& m = res.paths.back();
            m.pairs.insert(m.pairs.end(), p.pairs.begin(), p.pairs.end());
            m.cons = m.cons || p.cons;
        } else {
            res.paths.push_back(std::move(p));
        }
    }
    for (auto& p : res.paths) {
        std::sort(p.pairs.begin(), p.pairs.end());
        p.pairs.erase(std::unique(p.pairs.begin(), p.pairs.end()), p.pairs.end());
    }
    return res;
}

} // namespace mateq
