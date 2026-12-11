// expr: SSA rendering of the stored cone of a ref (docs/mateq_spec.md "expr").
//
// Conventions where the spec is silent:
//  - The cone is the word-level operand DAG of the ref's DFG node(s), cut at the scope's fanin leaves
//    (the scope's input-port nodes plus every flop q of its subtree; a bound node with no operands, e.g. a
//    black-box output, is a leaf too) and at --depth (same module-node counting as fanin: the Nth bound node
//    on a path is a leaf). A bare flop ref names d. @[bit] ranges are rejected: expr renders whole nodes.
//  - SIGNAL / OUTPUT nodes with a driver are pass-through wires, not operators: they get no line. A line is
//    named by the root ref when the cone root resolves to it, else by its own bound module node, else by the
//    lowest-ordered bound module node among the wires that resolve to it, else n<id>. The other names are in
//    the json form (bound_to). A root whose name differs from its line's gets an alias line "root = name".
//  - Names are local to the scope: "wr_ptr:q" for the scope's own objects, "u_lane/g_reg.beat_q.data:q" for
//    objects of descendants. CONST operands are inlined as W'hVALUE; X as W'hx.
//  - Line order: operands before users, depth-first from the roots in operand order (so the spec example's
//    n19 comes first); the root line is last. MUX keys: exact keys as W'hVALUE, masked keys as W'b with '?' for
//    the masked bits; "|" joins the keys of one arm.
//  - Formats: --format ssa (default for expr; also --format text) prints the text; --format json prints the
//    envelope with the cone as objects. --limit/--offset page the operator lines (total = their count); the
//    leaves block is always complete, alias lines are shown with the last page.

#include "tools/mateq/commands.h"
#include "tools/mateq/path_report.h"
#include "tools/mateq/refs.h"
#include "tools/mateq/traversal.h"

#include <algorithm>
#include <format>
#include <map>
#include <set>
#include <tuple>
#include <unordered_map>

namespace mateq {
namespace {

using mate::DFGOp;

std::string widthRange(int w) { return w <= 1 ? "[0]" : std::format("[{}:0]", w - 1); }

std::string keyString(const mate::DFGMuxKey& k) {
    if (k.isExact()) return std::format("{}'h{}", k.width(), k.value.toHexString());
    std::string v = k.value.toBinaryString();
    const std::string m = k.mask.toBinaryString();
    for (size_t i = 0; i < v.size() && i < m.size(); ++i) {
        if (m[i] == '0') v[i] = '?';
    }
    return std::format("{}'b{}", k.width(), v);
}

mate::SyncType flopSync(const mate::FlopInfo& f) {
    mate::SyncSignal s;
    s.clock_domain = f.clock_domain;
    s.reset_domains = f.reset_domains;
    return s;
}

struct LeafInfo {
    int node = -1;
    std::string name, kind, domain, ref;
    int width = 0;
    bool bound = false;
    Key3 key{0, 0, 0};
};

class Expr {
public:
    Expr(const Index& ix, const Graph& g, const Scope& scope, int depth) : ix_(ix), g_(g), scope_(scope), depth_(depth) {}

    // Local name of a node's first bound module node, or n<id>.
    std::string nameOfNode(int n) const {
        if (ix_.bound_to[n].empty()) return "n" + std::to_string(n);
        return rel(ix_.leafRef(ix_.bound_to[n][0]));
    }

    void build(const std::vector<int>& roots, const std::vector<std::string>& root_names) {
        // ---- phase 1: reachable set
        std::vector<std::pair<int, int>> stack;
        for (int r : roots) {
            if (leaf(r)) {
                leaves_.insert(r);
                continue;
            }
            visit(r, 0, stack);
        }
        while (!stack.empty()) {
            const auto [n, k] = stack.back();
            stack.pop_back();
            if (best_[n] != k) continue;  // stale: improved after this push
            for (int i = 0; i < g_.numInputs(n); ++i) {
                const int m = g_.inputOf(n, i);
                if (g_.isSource(m)) continue;
                if (leaf(m)) {
                    leaves_.insert(m);
                    continue;
                }
                const int k2 = depth_ > 0 ? k + (g_.bound(m) ? 1 : 0) : 0;
                visit(m, k2, stack);
            }
        }
        for (const auto& [n, k] : best_) {
            if (cut(n, k)) leaves_.insert(n);
        }
        // ---- names of materialized nodes
        std::map<int, std::tuple<int, Key3, std::string>> cand;  // f -> (priority, key, name)
        auto offer = [&](int f, int prio, const Key3& key, const std::string& name) {
            auto it = cand.find(f);
            if (it == cand.end() || std::tie(prio, key) < std::tie(std::get<0>(it->second), std::get<1>(it->second))) {
                cand[f] = {prio, key, name};
            }
        };
        for (size_t i = 0; i < roots.size(); ++i) {
            const int f = resolve(roots[i]);
            if (isOp(f)) offer(f, 0, Key3{static_cast<int>(i), 0, 0}, root_names[i]);
        }
        for (const auto& [n, k] : best_) {
            if (cut(n, k) || ix_.bound_to[n].empty()) continue;
            const int f = resolve(n);
            if (!isOp(f)) continue;
            offer(f, n == f ? 1 : 2, boundKey(ix_.bound_to[n][0]), rel(ix_.leafRef(ix_.bound_to[n][0])));
        }
        for (const auto& [f, c] : cand) name_[f] = std::get<2>(c);
        // ---- phase 2: operands before users
        std::set<int> done;
        for (int r : roots) {
            const int f = resolve(r);
            if (!isOp(f) || done.count(f)) continue;
            struct Fr { int node; int next; };
            std::vector<Fr> st{{f, 0}};
            done.insert(f);
            while (!st.empty()) {
                Fr& fr = st.back();
                if (fr.next >= g_.numInputs(fr.node)) {
                    order_.push_back(fr.node);
                    st.pop_back();
                    continue;
                }
                const int m = resolve(g_.inputOf(fr.node, fr.next++));
                if (isOp(m) && done.insert(m).second) st.push_back({m, 0});
            }
        }
        for (int f : order_) {
            if (!name_.count(f)) name_[f] = "n" + std::to_string(f);
        }
    }

    bool isOp(int f) const { return !g_.isSource(f) && !leaves_.count(f) && best_.count(f); }
    // Follow pass-through wires to the node that carries the value.
    int resolve(int n) const {
        while (!g_.isSource(n) && !leaves_.count(n) && best_.count(n) && isAlias(n)) n = g_.inputOf(n, 0);
        return n;
    }
    bool isAlias(int n) const {
        const DFGOp op = g_.op(n);
        return (op == DFGOp::SIGNAL || op == DFGOp::OUTPUT) && g_.numInputs(n) == 1;
    }
    std::string constText(int n) const {
        const mate::DFGNode& node = *ix_.nodes[n];
        if (g_.op(n) == DFGOp::X) return std::format("{}'hx", g_.width(n));
        return std::format("{}'h{}", g_.width(n), node.constValue().toHexString());
    }
    std::string operandText(int m) const {
        const int f = resolve(m);
        if (g_.isSource(f)) return constText(f);
        if (leaves_.count(f)) return nameOfNode(f);
        return name_.at(f);
    }
    const std::string& lineName(int f) const { return name_.at(f); }

    std::string payloadText(int f) const {
        const mate::DFGNode& node = *ix_.nodes[f];
        switch (g_.op(f)) {
            case DFGOp::SLICE: {
                std::string s = "SLICE(" + operandText(g_.inputOf(f, 0)) + ") { bit_indices: [";
                const auto& idx = node.sliceIndices();
                for (size_t i = 0; i < idx.size(); ++i) s += (i ? ", " : "") + std::to_string(idx[i]);
                return s + "] }";
            }
            case DFGOp::MUX: {
                std::vector<std::string> arms;
                for (size_t a = 0; a < node.muxArmCount(); ++a) {
                    const auto& keys = node.muxArmKeys(a);
                    std::string arm;
                    for (size_t k = 0; k < keys.size(); ++k) arm += (k ? " | " : "") + keyString(keys[k]);
                    arms.push_back(arm + ": " + operandText(g_.inputOf(f, 1 + static_cast<int>(a))));
                }
                if (node.muxDefault()) arms.push_back("default: " + operandText(g_.inputOf(f, 1 + static_cast<int>(node.muxArmCount()))));
                std::string s = "MUX(" + operandText(g_.inputOf(f, 0)) + ") { ";
                for (size_t i = 0; i < arms.size(); ++i) s += (i ? ", " : "") + arms[i];
                return s + " }";
            }
            default: {
                std::string s = std::string(mate::to_string(g_.op(f))) + "(";
                for (int i = 0; i < g_.numInputs(f); ++i) s += (i ? ", " : "") + operandText(g_.inputOf(f, i));
                return s + ")";
            }
        }
    }

    json payloadJson(int f) const {
        const mate::DFGNode& node = *ix_.nodes[f];
        if (g_.op(f) == DFGOp::SLICE) {
            json arr = json::array();
            for (auto i : node.sliceIndices()) arr.push_back(i);
            return json{{"bit_indices", arr}};
        }
        if (g_.op(f) == DFGOp::MUX) {
            json arms = json::array();
            for (size_t a = 0; a < node.muxArmCount(); ++a) {
                json keys = json::array();
                for (const auto& k : node.muxArmKeys(a)) keys.push_back(keyString(k));
                arms.push_back(json{{"keys", keys}, {"input", a + 1}});
            }
            json def = node.muxDefault() ? json(node.muxArmCount() + 1) : json(nullptr);
            return json{{"arms", arms}, {"default_input", def}};
        }
        return nullptr;
    }

    // Bound module nodes whose value is node f: its own and those of the wires resolving to it.
    json boundTo(int f) const {
        std::vector<BoundRef> refs;
        for (const auto& [n, k] : best_) {
            if (cut(n, k) || ix_.bound_to[n].empty() || resolve(n) != f) continue;
            for (const auto& b : ix_.bound_to[n]) refs.push_back(b);
        }
        for (const auto& b : ix_.bound_to[f]) refs.push_back(b);
        std::sort(refs.begin(), refs.end(), [](const BoundRef& x, const BoundRef& y) { return boundKey(x) < boundKey(y); });
        refs.erase(std::unique(refs.begin(), refs.end(), [](const BoundRef& x, const BoundRef& y) { return boundKey(x) == boundKey(y); }), refs.end());
        json arr = json::array();
        for (const auto& b : refs) arr.push_back(ix_.leafRef(b));
        return arr;
    }

    std::vector<LeafInfo> leafInfos() const {
        std::vector<LeafInfo> out;
        for (int n : leaves_) {
            LeafInfo l;
            l.node = n;
            l.name = nameOfNode(n);
            l.width = g_.width(n);
            if (ix_.bound_to[n].empty()) {
                l.kind = "node";
                l.domain = "-";
                l.ref = "node:" + std::to_string(n);
                l.key = {1 << 30, n, 0};
            } else {
                const BoundRef& b = ix_.bound_to[n][0];
                const Obj& o = ix_.objs[b.obj];
                l.bound = true;
                l.kind = kindName(o.kind);
                l.domain = domainString(o.kind == Kind::Flop ? flopSync(*o.flop) : o.mn->sync_type);
                l.ref = ix_.leafRef(b);
                l.key = boundKey(b);
            }
            out.push_back(std::move(l));
        }
        std::sort(out.begin(), out.end(), [](const LeafInfo& x, const LeafInfo& y) { return x.key < y.key; });
        return out;
    }

    const std::vector<int>& order() const { return order_; }

private:
    const Index& ix_;
    const Graph& g_;
    const Scope& scope_;
    int depth_;
    std::unordered_map<int, int> best_;  // expanded or cut node -> fewest bound nodes on a path to it
    std::set<int> leaves_;
    std::unordered_map<int, std::string> name_;
    std::vector<int> order_;

    bool leaf(int m) const { return scope_.in_leaves.count(m) || (g_.bound(m) && g_.numInputs(m) == 0); }
    bool cut(int n, int k) const { return depth_ > 0 && k > 0 && g_.bound(n) && k >= depth_; }

    void visit(int m, int k, std::vector<std::pair<int, int>>& stack) {
        auto it = best_.find(m);
        if (it != best_.end() && it->second <= k) return;
        best_[m] = k;
        if (!(depth_ > 0 && k > 0 && g_.bound(m) && k >= depth_)) stack.push_back({m, k});
    }

public:
    std::string rel(const std::string& ref) const {
        std::string s = ref.substr(ref.find(':') + 1);
        const std::string& p = ix_.insts[scope_.inst].path;
        if (s.starts_with(p + "/")) return s.substr(p.size() + 1);
        if (s.starts_with(p + ".")) return s.substr(p.size() + 1);
        return s;
    }
};

CmdResult cmdExpr(const Index& ix, const Args& a) {
    const Graph g(ix);
    Resolved ref = resolveTraversal(ix, g, a.pos[0], Side::Sink);
    for (const Leaf& l : ref.leaves) {
        if (l.hi >= l.lo) throw UsageError("expr renders whole nodes: drop the @[...] range from " + a.pos[0]);
    }
    const Scope scope = scopeFor(ix, a, ref);
    const size_t depth = a.has("depth") ? parseUInt("depth", a.get("depth"), 1) : 0;

    Expr e(ix, g, scope, static_cast<int>(depth));
    std::vector<int> roots;
    std::vector<std::string> root_names;
    for (const Leaf& l : ref.leaves) {
        roots.push_back(l.node);
        root_names.push_back(e.nameOfNode(l.node));
    }
    e.build(roots, root_names);

    const auto leaves = e.leafInfos();
    size_t name_w = 0, kind_w = 0;
    for (const auto& l : leaves) {
        name_w = std::max(name_w, l.name.size());
        kind_w = std::max(kind_w, (l.kind + widthRange(l.width)).size());
    }
    size_t line_w = 0;
    for (int f : e.order()) line_w = std::max(line_w, e.lineName(f).size());
    std::vector<std::pair<std::string, std::string>> aliases;  // root name -> operand text
    for (size_t i = 0; i < roots.size(); ++i) {
        const std::string text = e.operandText(roots[i]);
        if (text != root_names[i]) aliases.push_back({root_names[i], text});
    }
    for (const auto& [n, t] : aliases) line_w = std::max(line_w, n.size());
    auto pad = [](const std::string& s, size_t w) { return s + std::string(w > s.size() ? w - s.size() : 0, ' '); };

    const size_t total = e.order().size();
    const size_t start = std::min(a.offset, total);
    const size_t end = std::min(total, start + a.limit);
    std::string ssa = "leaves:\n";
    json leaves_json = json::array();
    for (const auto& l : leaves) {
        ssa += "  " + pad(l.name, name_w) + "  " + pad(l.kind + widthRange(l.width), kind_w) + "  " + l.domain + "\n";
        json o = json::object();
        o["name"] = l.name;
        o["ref"] = l.ref;
        o["kind"] = l.kind;
        o["width"] = l.width;
        o["domain"] = l.bound ? json(l.domain) : json(nullptr);
        o["node"] = l.node;
        leaves_json.push_back(std::move(o));
    }
    json nodes = json::array();
    for (size_t i = start; i < end; ++i) {
        const int f = e.order()[i];
        ssa += pad(e.lineName(f), line_w) + " = " + e.payloadText(f) + "\n";
        json o = json::object();
        o["id"] = f;
        o["op"] = mate::to_string(g.op(f));
        o["width"] = g.width(f);
        o["name"] = e.lineName(f);
        json ins = json::array();
        for (int k = 0; k < g.numInputs(f); ++k) {
            json in = json::object();
            in["name"] = e.operandText(g.inputOf(f, k));
            in["node"] = e.resolve(g.inputOf(f, k));
            ins.push_back(std::move(in));
        }
        o["inputs"] = std::move(ins);
        o["payload"] = e.payloadJson(f);
        o["bound_to"] = e.boundTo(f);
        o["loc"] = locJson(ix.nodes[f]->loc);
        nodes.push_back(std::move(o));
    }
    json aliases_json = json::array();
    for (const auto& [n, t] : aliases) {
        if (end == total) ssa += pad(n, line_w) + " = " + t + "\n";
        aliases_json.push_back(json{{"name", n}, {"is", t}});
    }

    json result = json::object();
    result["root"] = ref.ref;
    result["scope"] = "inst:" + ix.insts[scope.inst].path;
    result["depth"] = depth ? json(depth) : json(nullptr);
    result["leaves"] = std::move(leaves_json);
    result["nodes"] = std::move(nodes);
    result["aliases"] = std::move(aliases_json);

    json q = json::object();
    q["cmd"] = "expr";
    q["ref"] = ref.ref;
    q["scope"] = "inst:" + ix.insts[scope.inst].path;
    q["depth"] = depth ? json(depth) : json(nullptr);
    CmdResult r;
    r.query = std::move(q);
    r.result = std::move(result);
    r.ssa = std::move(ssa);
    r.total = total;
    r.truncated = end < total;
    return r;
}

} // namespace

bool isRenderCommand(const std::string& cmd) { return cmd == "expr" || cmd == "diff"; }

CmdResult runRenderCommand(const Index& ix, const std::string& cmd, const Args& a) {
    if (cmd == "expr") return cmdExpr(ix, a);
    if (cmd == "diff") return cmdDiff(ix, a);
    throw UsageError("unknown command: " + cmd);
}

} // namespace mateq
