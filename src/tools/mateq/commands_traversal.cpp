// Traversal commands: fanin fanout depends paths seqpaths common-fanout (docs/mateq_spec.md).
//
// Conventions where the spec is silent:
//  - A bare flop ref (no :q/:d) names the side the command needs: fanin/paths TO/seqpaths TO/depends REF
//    take the flop's d, fanout/paths FROM/seqpaths FROM/depends --on/common-fanout take its q.
//  - Flops are the combinational boundary: fanin/fanout/paths/common-fanout never cross a flop. seqpaths
//    and depends cross flops (d -> q of the same flop). A seqpaths TO of flop:X:q includes the crossing of X.
//  - --paths / seqpaths / paths enumerate DFG-node routes; routes with the same node sequence are merged.
//    --max bounds the enumeration; reaching it sets "max_reached" in the envelope and "truncated": true.

#include "tools/mateq/commands.h"
#include "tools/mateq/refs.h"
#include "tools/mateq/traversal.h"

#include <algorithm>
#include <array>
#include <format>
#include <map>
#include <set>

namespace mateq {
namespace {

using mate::DFGOp;
using Key3 = std::array<int, 3>;

constexpr size_t kDefaultMax = 1000;
constexpr int kDefaultMaxFlops = 8;
constexpr int kUnlimitedFlops = 1 << 20;

enum class Side { Source, Sink };

struct Leaf {
    int node = -1;
    int obj = -1;       // -1 for node:N refs
    int leaf = 0;
    char part = 0;
    int lo = 0, hi = -1;  // selected bits; hi < lo = the whole leaf
};

struct Resolved {
    std::string ref;    // canonical, normalized
    std::vector<Leaf> leaves;
};

int partRank(char p) { return p == 0 ? 0 : p == 'q' ? 1 : 2; }

Key3 boundKey(const BoundRef& b) { return {b.obj, b.leaf, partRank(b.part)}; }

std::string nodeRef(const Index& ix, int node) {
    if (ix.bound_to[node].empty()) return "node:" + std::to_string(node);
    return ix.leafRef(ix.bound_to[node][0]);
}

Key3 nodeKey(const Index& ix, int node) {
    if (ix.bound_to[node].empty()) throw IRError("node " + std::to_string(node) + " is not bound to a module node");
    return boundKey(ix.bound_to[node][0]);
}

std::string leafRefOf(const Index& ix, const Leaf& l) {
    if (l.obj < 0) return "node:" + std::to_string(l.node);
    return ix.leafRef({l.obj, l.leaf, l.part});
}

Resolved resolveTraversal(const Index& ix, const Graph& g, const std::string& text, Side side) {
    Target t = resolveRef(ix, text);
    Resolved r;
    if (t.kind == Kind::Node) {
        Leaf l;
        l.node = t.id;
        r.leaves.push_back(l);
        r.ref = "node:" + std::to_string(t.id);
        return r;
    }
    if (t.kind != Kind::Port && t.kind != Kind::Sig && t.kind != Kind::Flop) {
        throw UsageError(std::format("'{}' is not a port, signal, flop or node: nothing to traverse", text));
    }
    const Obj& o = ix.objs[t.obj];
    if (t.kind == Kind::Flop && !t.part) t.part = side == Side::Sink ? 'd' : 'q';
    for (size_t li = 0; li < o.leaves.size(); ++li) {
        if (t.leaf >= 0 && static_cast<int>(li) != t.leaf) continue;
        Leaf l;
        l.obj = t.obj;
        l.leaf = static_cast<int>(li);
        l.part = t.kind == Kind::Flop ? t.part : 0;
        l.node = ix.nodeId(l.part == 'd' ? o.leaves[li].d_node : o.leaves[li].node);
        if (t.bits) {
            l.hi = t.bits->first;
            l.lo = t.bits->second;
            if (l.hi >= g.width(l.node)) throw UsageError(std::format("bit {} out of range for width {}: {}", l.hi, g.width(l.node), text));
        }
        r.leaves.push_back(l);
    }
    r.ref = targetRef(ix, t);
    return r;
}

std::vector<int> bitsOf(const Graph& g, const Leaf& l, bool word) {
    if (word) return {0};
    std::vector<int> bits;
    const int lo = l.hi >= l.lo ? l.lo : 0;
    const int hi = l.hi >= l.lo ? l.hi : g.width(l.node) - 1;
    for (int b = lo; b <= hi; ++b) bits.push_back(b);
    return bits;
}

int leafInst(const Index& ix, const Leaf& l) {
    if (l.obj >= 0) return ix.objs[l.obj].inst;
    if (!ix.bound_to[l.node].empty()) return ix.objs[ix.bound_to[l.node][0].obj].inst;
    return -1;
}

struct Scope {
    int inst = 0;
    std::unordered_set<int> in_leaves, out_leaves;
};

Scope makeScope(const Index& ix, int inst) {
    Scope s;
    s.inst = inst;
    const auto [b, e] = ix.subtree(inst);
    for (int i = b; i < e; ++i) {
        for (int oi = ix.insts[i].obj_begin; oi < ix.insts[i].obj_end; ++oi) {
            const Obj& o = ix.objs[oi];
            if (o.kind == Kind::Flop) {
                for (const auto& l : o.leaves) {
                    s.in_leaves.insert(ix.nodeId(l.node));
                    s.out_leaves.insert(ix.nodeId(l.d_node));
                }
            } else if (o.kind == Kind::Port && i == inst) {
                auto& set = o.mn->role == mate::ModuleNodeRole::Input ? s.in_leaves : s.out_leaves;
                for (const auto& l : o.leaves) set.insert(ix.nodeId(l.node));
            }
        }
    }
    return s;
}

Scope scopeFor(const Index& ix, const Args& a, const Resolved& ref) {
    const int inst = a.has("scope") ? resolveInst(ix, a.get("scope")) : 0;
    for (const Leaf& l : ref.leaves) {
        const int li = leafInst(ix, l);
        if (li < 0) {
            if (inst != 0) throw UsageError("--scope: node ref " + ref.ref + " is not bound to a module node, so it has no instance");
            continue;
        }
        if (li < inst || li >= ix.insts[inst].subtree_end) {
            throw UsageError(std::format("--scope inst:{} does not contain {}", ix.insts[inst].path, ref.ref));
        }
    }
    return makeScope(ix, inst);
}

size_t parseUInt(const std::string& name, const std::string& v, size_t min) {
    if (v.empty() || v.size() > 9 || !std::all_of(v.begin(), v.end(), [](unsigned char c) { return std::isdigit(c); })) {
        throw UsageError("--" + name + ": expected a non-negative integer, got '" + v + "'");
    }
    const size_t n = std::stoull(v);
    if (n < min) throw UsageError(std::format("--{}: must be at least {}", name, min));
    return n;
}

size_t maxOf(const Args& a) { return a.has("max") ? parseUInt("max", a.get("max"), 1) : kDefaultMax; }

json pairsJson(const std::vector<std::pair<int, int>>& pairs, bool word) {
    if (word) return "all";
    json arr = json::array();
    for (const auto& [f, t] : pairs) arr.push_back(json::array({f, t}));
    return arr;
}

const char* precisionOf(bool cons) { return cons ? "word-conservative" : "bit"; }

json viaOf(const Index& ix, const Graph& g, const PathFacts& p, bool& has_logic) {
    json via = json::array();
    has_logic = false;
    for (size_t i = 1; i + 1 < p.nodes.size(); ++i) {
        const int n = p.nodes[i];
        const DFGOp op = g.op(n);
        if (op != DFGOp::SIGNAL && op != DFGOp::INPUT && op != DFGOp::OUTPUT) has_logic = true;
        if (g.bound(n)) via.push_back(ix.leafRef(ix.bound_to[n][0]));
    }
    return via;
}

// Path facts object. from/to refs are added by the caller when wanted.
json pathObj(const Index& ix, const Graph& g, const PathFacts& p, bool word, bool nodes, bool with_flops,
             const std::string* from, const std::string* to) {
    json o = json::object();
    if (from) o["from"] = *from;
    if (to) o["to"] = *to;
    bool has_logic = false;
    o["via"] = viaOf(ix, g, p, has_logic);
    o["has_logic"] = has_logic;
    o["bits"] = pairsJson(p.pairs, word);
    o["precision"] = precisionOf(p.cons || word);
    if (with_flops) o["flops"] = p.flops;
    o["kind"] = "structural";
    if (nodes) {
        json arr = json::array();
        for (int n : p.nodes) {
            json e = json::object();
            e["node"] = n;
            e["op"] = mate::to_string(g.op(n));
            arr.push_back(std::move(e));
        }
        o["nodes"] = std::move(arr);
    }
    return o;
}

// Order paths by their sequence of via refs under the total order, then by node ids.
void sortPaths(const Index& ix, const Graph& g, std::vector<PathFacts>& paths) {
    auto keyOf = [&](const PathFacts& p) {
        std::vector<Key3> k;
        for (size_t i = 1; i + 1 < p.nodes.size(); ++i) {
            if (g.bound(p.nodes[i])) k.push_back(boundKey(ix.bound_to[p.nodes[i]][0]));
        }
        return k;
    };
    std::vector<std::pair<std::vector<Key3>, size_t>> keyed;
    for (size_t i = 0; i < paths.size(); ++i) keyed.push_back({keyOf(paths[i]), i});
    std::stable_sort(keyed.begin(), keyed.end(), [&](const auto& a, const auto& b) {
        if (a.first != b.first) return a.first < b.first;
        return paths[a.second].nodes < paths[b.second].nodes;
    });
    std::vector<PathFacts> out;
    out.reserve(paths.size());
    for (const auto& [k, i] : keyed) {
        (void)k;
        out.push_back(std::move(paths[i]));
    }
    paths = std::move(out);
}

CmdResult finish(json query, std::vector<json> rows, const Args& a, bool max_reached = false) {
    CmdResult r;
    r.query = std::move(query);
    r.total = rows.size();
    const size_t start = std::min(a.offset, rows.size());
    const size_t end = std::min(rows.size(), start + a.limit);
    r.result = json::array();
    for (size_t i = start; i < end; ++i) r.result.push_back(std::move(rows[i]));
    r.max_reached = max_reached;
    r.truncated = end < rows.size() || max_reached;
    return r;
}

// ---------------------------------------------------------------------------------------------
// fanin / fanout

struct Entry {
    int node = -1;     // the reached node
    int to_leaf = 0;
    bool internal = false;
    std::map<std::pair<int, int>, bool> pairs;  // (source bit, sink bit) -> conservative only
};

using EntryKey = std::pair<Key3, int>;

json entryJson(const Index& ix, const Graph& g, const Entry& e, const Leaf& ref_leaf, bool fanin, bool word, bool nodes,
               bool with_paths, const Scope& scope, size_t max, bool& max_reached) {
    const std::string far_ref = nodeRef(ix, e.node);
    const std::string ref_ref = leafRefOf(ix, ref_leaf);
    std::vector<std::pair<int, int>> pairs;
    bool cons = false;
    for (const auto& [p, c] : e.pairs) {
        pairs.push_back(p);
        cons = cons || c;
    }
    json o = json::object();
    o["from"] = fanin ? far_ref : ref_ref;
    o["to"] = fanin ? ref_ref : far_ref;
    o["bits"] = pairsJson(pairs, word);
    o["precision"] = precisionOf(cons || word);
    if (e.internal) o["internal"] = true;
    o["kind"] = "structural";
    if (with_paths) {
        PathQuery q;
        q.word = word;
        q.max_paths = max;
        std::set<int> far_bits, ref_bits;
        for (const auto& [p, c] : e.pairs) {
            (void)c;
            far_bits.insert(fanin ? p.first : p.second);
            ref_bits.insert(fanin ? p.second : p.first);
        }
        const auto& src_bits = fanin ? far_bits : ref_bits;
        const auto& dst_bits = fanin ? ref_bits : far_bits;
        q.from = fanin ? e.node : ref_leaf.node;
        q.to = fanin ? ref_leaf.node : e.node;
        q.from_bits.assign(src_bits.begin(), src_bits.end());
        q.to_bits.assign(dst_bits.begin(), dst_bits.end());
        q.stop = fanin ? &scope.in_leaves : &scope.out_leaves;
        PathResult pr = enumeratePaths(g, q);
        sortPaths(ix, g, pr.paths);
        json arr = json::array();
        for (const auto& p : pr.paths) arr.push_back(pathObj(ix, g, p, word, nodes, false, nullptr, nullptr));
        o["paths"] = std::move(arr);
        o["paths_truncated"] = pr.truncated;
        if (pr.truncated) max_reached = true;
    }
    return o;
}

CmdResult cmdFanin(const Index& ix, const Args& a) {
    const Graph g(ix);
    const bool word = a.flag.count("word") != 0, with_paths = a.flag.count("paths") != 0, nodes = a.flag.count("nodes") != 0;
    const Resolved ref = resolveTraversal(ix, g, a.pos[0], Side::Sink);
    const Scope scope = scopeFor(ix, a, ref);
    const size_t depth = a.has("depth") ? parseUInt("depth", a.get("depth"), 1) : 0;
    const size_t max = maxOf(a);
    BackWalk w;
    w.leaves = scope.in_leaves;
    w.depth = static_cast<int>(depth);
    w.word = word;

    std::map<EntryKey, Entry> entries;
    for (size_t li = 0; li < ref.leaves.size(); ++li) {
        for (int bit : bitsOf(g, ref.leaves[li], word)) {
            std::unordered_map<uint64_t, bool> ends;
            walkBack(g, w, ref.leaves[li].node, bit, ends);
            for (const auto& [key, cons] : ends) {
                const int node = static_cast<int>(key >> 32), nb = static_cast<int>(key & 0xffffffffu);
                Entry& e = entries[{nodeKey(ix, node), static_cast<int>(li)}];
                e.node = node;
                e.to_leaf = static_cast<int>(li);
                auto [it, ins] = e.pairs.emplace(std::pair<int, int>{nb, bit}, cons);
                if (!ins && it->second && !cons) it->second = false;
            }
        }
    }
    bool max_reached = false;
    std::vector<json> rows;
    for (const auto& [k, e] : entries) {
        (void)k;
        rows.push_back(entryJson(ix, g, e, ref.leaves[e.to_leaf], true, word, nodes, with_paths, scope, max, max_reached));
    }
    json q = json::object();
    q["cmd"] = "fanin";
    q["ref"] = ref.ref;
    q["scope"] = "inst:" + ix.insts[scope.inst].path;
    q["depth"] = depth ? json(depth) : json(nullptr);
    q["paths"] = with_paths;
    q["nodes"] = nodes;
    q["word"] = word;
    if (with_paths) q["max"] = max;
    return finish(std::move(q), std::move(rows), a, max_reached);
}

CmdResult cmdFanout(const Index& ix, const Args& a) {
    const Graph g(ix);
    const bool word = a.flag.count("word") != 0, with_paths = a.flag.count("paths") != 0, nodes = a.flag.count("nodes") != 0;
    const bool internal = a.flag.count("include-internal") != 0;
    const Resolved ref = resolveTraversal(ix, g, a.pos[0], Side::Source);
    const Scope scope = scopeFor(ix, a, ref);
    const size_t max = maxOf(a);
    FwdWalk w;
    w.outputs = scope.out_leaves;
    w.word = word;

    std::map<EntryKey, Entry> entries;
    auto add = [&](size_t li, int bit, uint64_t key, bool cons, bool is_internal) {
        const int node = static_cast<int>(key >> 32), nb = static_cast<int>(key & 0xffffffffu);
        Entry& e = entries[{nodeKey(ix, node), static_cast<int>(li)}];
        e.node = node;
        e.to_leaf = static_cast<int>(li);
        e.internal = is_internal;
        auto [it, ins] = e.pairs.emplace(std::pair<int, int>{bit, nb}, cons);
        if (!ins && it->second && !cons) it->second = false;
    };
    for (size_t li = 0; li < ref.leaves.size(); ++li) {
        for (int bit : bitsOf(g, ref.leaves[li], word)) {
            std::unordered_map<uint64_t, bool> seen, ends;
            walkFwd(g, w, ref.leaves[li].node, bit, seen, ends);
            for (const auto& [key, cons] : ends) add(li, bit, key, cons, false);
            if (!internal) continue;
            for (uint64_t key : onPathStates(g, word, seen, ends)) {
                const int node = static_cast<int>(key >> 32);
                if (node == ref.leaves[li].node || ends.count(key) || !g.bound(node)) continue;
                add(li, bit, key, seen.at(key), true);
            }
        }
    }
    bool max_reached = false;
    std::vector<json> rows;
    for (const auto& [k, e] : entries) {
        (void)k;
        rows.push_back(entryJson(ix, g, e, ref.leaves[e.to_leaf], false, word, nodes, with_paths, scope, max, max_reached));
    }
    json q = json::object();
    q["cmd"] = "fanout";
    q["ref"] = ref.ref;
    q["scope"] = "inst:" + ix.insts[scope.inst].path;
    q["include_internal"] = internal;
    q["paths"] = with_paths;
    q["nodes"] = nodes;
    q["word"] = word;
    if (with_paths) q["max"] = max;
    return finish(std::move(q), std::move(rows), a, max_reached);
}

// ---------------------------------------------------------------------------------------------
// paths / seqpaths

CmdResult cmdPaths(const Index& ix, const Args& a, bool seq) {
    const Graph g(ix);
    const bool word = a.flag.count("word") != 0, nodes = a.flag.count("nodes") != 0;
    const Resolved from = resolveTraversal(ix, g, a.pos[0], Side::Source);
    const Resolved to = resolveTraversal(ix, g, a.pos[1], Side::Sink);
    const size_t max = maxOf(a);
    const int max_flops = seq && a.has("max-flops") ? static_cast<int>(parseUInt("max-flops", a.get("max-flops"), 0)) : kDefaultMaxFlops;
    std::vector<json> rows;
    size_t remaining = max;
    bool max_reached = false;
    for (const Leaf& fl : from.leaves) {
        for (const Leaf& tl : to.leaves) {
            PathQuery q;
            q.from = fl.node;
            q.to = tl.node;
            q.from_bits = bitsOf(g, fl, word);
            q.to_bits = bitsOf(g, tl, word);
            q.word = word;
            q.allow_cross = seq;
            q.max_flops = seq ? max_flops : 0;
            q.max_paths = remaining;
            PathResult pr = enumeratePaths(g, q);
            sortPaths(ix, g, pr.paths);
            const std::string fr = leafRefOf(ix, fl), tr = leafRefOf(ix, tl);
            for (const auto& p : pr.paths) rows.push_back(pathObj(ix, g, p, word, nodes, seq, &fr, &tr));
            remaining -= std::min(remaining, pr.paths.size());
            if (pr.truncated) {
                max_reached = true;
                remaining = 0;
            }
        }
    }
    json q = json::object();
    q["cmd"] = seq ? "seqpaths" : "paths";
    q["from"] = from.ref;
    q["to"] = to.ref;
    if (seq) q["max_flops"] = max_flops;
    q["max"] = max;
    q["nodes"] = nodes;
    q["word"] = word;
    return finish(std::move(q), std::move(rows), a, max_reached);
}

// ---------------------------------------------------------------------------------------------
// depends

std::string bitSuffixed(const Graph& g, const Leaf& l, const std::string& ref, const std::set<int>& bits) {
    if (bits.size() == 1 && g.width(l.node) > 1) return ref + std::format("@[{}]", *bits.begin());
    return ref;
}

CmdResult cmdDepends(const Index& ix, const Args& a) {
    const Graph g(ix);
    const bool word = a.flag.count("word") != 0, nodes = a.flag.count("nodes") != 0;
    if (!a.has("on")) throw UsageError("depends: --on REF is required");
    const Resolved sink = resolveTraversal(ix, g, a.pos[0], Side::Sink);
    const Resolved src = resolveTraversal(ix, g, a.get("on"), Side::Source);

    int best = -1;
    PathFacts witness;
    const Leaf* wf = nullptr;
    const Leaf* wt = nullptr;
    for (const Leaf& fl : src.leaves) {
        for (const Leaf& tl : sink.leaves) {
            PathQuery q;
            q.from = fl.node;
            q.to = tl.node;
            q.from_bits = bitsOf(g, fl, word);
            q.to_bits = bitsOf(g, tl, word);
            q.word = word;
            q.allow_cross = true;
            q.max_flops = kUnlimitedFlops;
            q.min_budget = true;
            q.first_only = true;
            PathResult pr = enumeratePaths(g, q);
            if (pr.min_flops < 0 || pr.paths.empty()) continue;
            if (best < 0 || pr.min_flops < best) {
                best = pr.min_flops;
                witness = pr.paths[0];
                wf = &fl;
                wt = &tl;
            }
        }
    }
    json res = json::object();
    res["depends"] = best >= 0;
    if (best >= 0) {
        std::set<int> fb, tb;
        for (const auto& [f, t] : witness.pairs) {
            fb.insert(f);
            tb.insert(t);
        }
        const std::string fr = bitSuffixed(g, *wf, leafRefOf(ix, *wf), word ? std::set<int>{} : fb);
        const std::string tr = bitSuffixed(g, *wt, leafRefOf(ix, *wt), word ? std::set<int>{} : tb);
        res["witness"] = pathObj(ix, g, witness, word, nodes, false, &fr, &tr);
        res["crosses_flops"] = best;
    } else {
        res["witness"] = nullptr;
        res["crosses_flops"] = nullptr;
    }
    res["kind"] = "structural";
    json q = json::object();
    q["cmd"] = "depends";
    q["ref"] = sink.ref;
    q["on"] = src.ref;
    q["nodes"] = nodes;
    q["word"] = word;
    CmdResult r;
    r.query = std::move(q);
    r.result = std::move(res);
    r.total = 1;
    return r;
}

// ---------------------------------------------------------------------------------------------
// common-fanout

CmdResult cmdCommonFanout(const Index& ix, const Args& a) {
    const Graph g(ix);
    const bool word = a.flag.count("word") != 0;
    if (a.pos.size() < 2) throw UsageError("common-fanout: expected at least 2 refs");
    std::vector<Resolved> refs;
    for (const auto& p : a.pos) refs.push_back(resolveTraversal(ix, g, p, Side::Source));

    FwdWalk w;
    w.word = word;
    // per ref: reached node -> bit -> conservative only
    std::vector<std::map<int, std::map<int, bool>>> reach(refs.size());
    for (size_t r = 0; r < refs.size(); ++r) {
        std::set<int> starts;
        for (const Leaf& l : refs[r].leaves) starts.insert(l.node);
        for (const Leaf& l : refs[r].leaves) {
            for (int bit : bitsOf(g, l, word)) {
                std::unordered_map<uint64_t, bool> seen, ends;
                walkFwd(g, w, l.node, bit, seen, ends);
                for (const auto& [key, cons] : seen) {
                    const int node = static_cast<int>(key >> 32), nb = static_cast<int>(key & 0xffffffffu);
                    if (starts.count(node) || !g.bound(node)) continue;
                    auto [it, ins] = reach[r][node].emplace(nb, cons);
                    if (!ins && it->second && !cons) it->second = false;
                }
            }
        }
    }
    std::map<Key3, int> common;
    for (const auto& [node, bits] : reach[0]) {
        (void)bits;
        bool all = true;
        for (size_t r = 1; r < refs.size() && all; ++r) all = reach[r].count(node) != 0;
        if (all) common[nodeKey(ix, node)] = node;
    }
    std::vector<json> rows;
    for (const auto& [k, node] : common) {
        (void)k;
        json o = json::object();
        o["ref"] = nodeRef(ix, node);
        json from = json::array();
        for (size_t r = 0; r < refs.size(); ++r) {
            json f = json::object();
            f["ref"] = refs[r].ref;
            bool cons = false;
            json bits = json::array();
            for (const auto& [b, c] : reach[r].at(node)) {
                bits.push_back(b);
                cons = cons || c;
            }
            f["bits"] = word ? json("all") : std::move(bits);
            f["precision"] = precisionOf(cons || word);
            from.push_back(std::move(f));
        }
        o["reached_from"] = std::move(from);
        o["kind"] = "structural";
        rows.push_back(std::move(o));
    }
    json q = json::object();
    q["cmd"] = "common-fanout";
    json rs = json::array();
    for (const auto& r : refs) rs.push_back(r.ref);
    q["refs"] = std::move(rs);
    q["word"] = word;
    return finish(std::move(q), std::move(rows), a);
}

} // namespace

bool isTraversalCommand(const std::string& cmd) {
    static const std::set<std::string> cmds = {"fanin", "fanout", "depends", "paths", "seqpaths", "common-fanout"};
    return cmds.count(cmd) != 0;
}

CmdResult runTraversalCommand(const Index& ix, const std::string& cmd, const Args& a) {
    if (cmd == "fanin") return cmdFanin(ix, a);
    if (cmd == "fanout") return cmdFanout(ix, a);
    if (cmd == "depends") return cmdDepends(ix, a);
    if (cmd == "paths") return cmdPaths(ix, a, false);
    if (cmd == "seqpaths") return cmdPaths(ix, a, true);
    if (cmd == "common-fanout") return cmdCommonFanout(ix, a);
    throw UsageError("unknown command: " + cmd);
}

} // namespace mateq
