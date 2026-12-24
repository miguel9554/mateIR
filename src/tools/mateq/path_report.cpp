#include "tools/mateq/path_report.h"

#include "tools/mateq/refs.h"

#include <algorithm>
#include <format>

namespace mateq {

using mate::DFGOp;

static int partRank(char p) { return p == 0 ? 0 : p == 'q' ? 1 : 2; }

Key3 boundKey(const BoundRef& b) { return {b.obj, b.leaf, partRank(b.part)}; }

std::string nodeRef(const Index& ix, int node) {
    if (ix.bound_to[node].empty()) return "node:" + std::to_string(node);
    return ix.leafRef(ix.bound_to[node][0]);
}

Key3 nodeKey(const Index& ix, int node) {
    if (ix.bound_to[node].empty()) throw IRError("node " + std::to_string(node) + " is not bound to a module node");
    return boundKey(ix.bound_to[node][0]);
}


size_t parseUInt(const std::string& name, const std::string& v, size_t min) {
    if (v.empty() || v.size() > 9 || !std::all_of(v.begin(), v.end(), [](unsigned char c) { return std::isdigit(c); })) {
        throw UsageError("--" + name + ": expected a non-negative integer, got '" + v + "'");
    }
    const size_t n = std::stoull(v);
    if (n < min) throw UsageError(std::format("--{}: must be at least {}", name, min));
    return n;
}


json pairsJson(const std::vector<std::pair<int, int>>& pairs, bool word) {
    if (word) return "all";
    json arr = json::array();
    for (const auto& [f, t] : pairs) arr.push_back(json::array({f, t}));
    return arr;
}

const char* precisionOf(bool cons) { return cons ? "word-conservative" : "bit"; }

static json viaOf(const Index& ix, const Graph& g, const PathFacts& p, bool& has_logic) {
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

CmdResult pageRows(json query, std::vector<json> rows, const Args& a, bool max_reached) {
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
// ref -> DFG nodes, scope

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

int leafInst(const Index& ix, const Leaf& l) {
    if (l.obj >= 0) return ix.objs[l.obj].inst;
    if (!ix.bound_to[l.node].empty()) return ix.objs[ix.bound_to[l.node][0].obj].inst;
    return -1;
}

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


// ---------------------------------------------------------------------------------------------
// attribute renderers

std::string bvString(const mate::BitVectorValue& v) {
    return std::format("{}'{}h{}", v.width(), v.isSigned() ? "s" : "", v.toHexString());
}

json bvJson(const mate::BitVectorValue& v) {
    if (!v.isAggregate()) return bvString(v);
    json arr = json::array();
    for (const auto& e : v.elements()) arr.push_back(bvJson(e));
    return arr;
}

json dimsJson(const std::vector<mate::Dimension>& dims) {
    json arr = json::array();
    for (const auto& d : dims) arr.push_back(json::array({d.left, d.right}));
    return arr;
}

json typeJson(const mate::Type& t) {
    json o = json::object();
    switch (t.baseKind()) {
        case mate::TypeKind::Integer: o["kind"] = "integer"; break;
        case mate::TypeKind::Enum: o["kind"] = "enum"; break;
        case mate::TypeKind::Struct: o["kind"] = "struct"; break;
        case mate::TypeKind::Union: o["kind"] = "union"; break;
    }
    o["width"] = reportedTypeWidth(t);
    o["signed"] = t.integralSigned();
    o["packed_dims"] = dimsJson(t.packedDimensions());
    o["unpacked_dims"] = dimsJson(t.unpackedDimensions());
    if (const auto* e = std::get_if<mate::EnumInfo>(&t.baseMetadata())) o["type_name"] = e->type_name;
    if (const auto* s = std::get_if<mate::StructInfo>(&t.baseMetadata())) o["type_name"] = s->type_name;
    if (const auto* u = std::get_if<mate::UnionInfo>(&t.baseMetadata())) o["type_name"] = u->type_name;
    return o;
}

} // namespace mateq
