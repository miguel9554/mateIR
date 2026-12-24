// stats --resources: per-design resource report (per-instance compute-op counts,
// flop counts, per-node fanout) computed from the mateq index and returned as a result.
//
// Conventions:
//  - Counts, owner resolution (a node belongs to the longest instance path that is a prefix of its
//    instance_path) and the fanout definitions (distinct reader nodes, counted in the producer's own
//    instance / its subtree / the whole design) are those of resources.json.
//  - The scope is --under (default the top); "totals" is the full count of that instance. Instances of
//    the subtree are paged with --limit / --offset; each instance's "nodes" list (compute-op nodes in
//    ascending node id, as in resources.json) is cut to --limit entries, with nodes_total and
//    nodes_truncated; the flops list is complete.
//  - ops_by_kind is ordered by op name; nodes of other kinds (SIGNAL/INPUT/OUTPUT/X) are not counted;
//    CONST nodes are counted as consts.
//  - The op width contracts of resources.cpp are checked; a violation is an IR error (exit 3).

#include "tools/mateq/commands.h"
#include "tools/mateq/path_report.h"
#include "tools/mateq/refs.h"
#include "tools/mateq/traversal.h"

#include <algorithm>
#include <format>
#include <map>

namespace mateq {
namespace {

using mate::DFGOp;

struct Counts {
    size_t flops = 0, flop_bits = 0, ops = 0, consts = 0;
    std::map<std::string, size_t> ops_by_kind;

    void add(const Counts& o) {
        flops += o.flops;
        flop_bits += o.flop_bits;
        ops += o.ops;
        consts += o.consts;
        for (const auto& [k, v] : o.ops_by_kind) ops_by_kind[k] += v;
    }
    json toJson() const {
        json o = json::object();
        o["flops"] = flops;
        o["flop_bits"] = flop_bits;
        o["ops"] = ops;
        o["consts"] = consts;
        json k = json::object();
        for (const auto& [name, v] : ops_by_kind) k[name] = v;
        o["ops_by_kind"] = std::move(k);
        return o;
    }
};

struct NodeRec {
    int id = 0;
    size_t fanout_own = 0, fanout_full = 0, fanout_total = 0;
};

bool isComputeOp(DFGOp op) {
    switch (op) {
        case DFGOp::INPUT:
        case DFGOp::OUTPUT:
        case DFGOp::SIGNAL:
        case DFGOp::CONST:
        case DFGOp::X:
            return false;
        default:
            return true;
    }
}

[[noreturn]] void violation(int n, const Graph& g, const std::string& what) {
    throw IRError(std::format("resources: node {} ({}): {}", n, mate::to_string(g.op(n)), what));
}

// Checks the op's width contract and returns the op-specific fields.
json opFields(const Index& ix, const Graph& g, int n) {
    const DFGOp op = g.op(n);
    const int w = g.width(n);
    std::vector<int> in;
    for (int i = 0; i < g.numInputs(n); ++i) in.push_back(g.width(g.inputOf(n, i)));
    auto need = [&](size_t count) {
        if (in.size() != count) violation(n, g, std::format("expected {} operands, got {}", count, in.size()));
    };
    auto eq = [&](int got, int want, const char* what) {
        if (got != want) violation(n, g, std::format("{} width {} != expected {}", what, got, want));
    };
    json o = json::object();
    switch (op) {
        case DFGOp::ADD: case DFGOp::SUB: case DFGOp::MUL:
        case DFGOp::BITWISE_AND: case DFGOp::BITWISE_OR: case DFGOp::BITWISE_XOR: case DFGOp::BITWISE_XNOR:
            need(2);
            eq(in[0], w, "lhs");
            eq(in[1], w, "rhs");
            return o;
        case DFGOp::UNARY_NEGATE: case DFGOp::BITWISE_NOT:
            need(1);
            eq(in[0], w, "operand");
            return o;
        case DFGOp::EQ: case DFGOp::LT: case DFGOp::LE: case DFGOp::GT: case DFGOp::GE:
        case DFGOp::SLT: case DFGOp::SLE: case DFGOp::SGT: case DFGOp::SGE:
            need(2);
            eq(in[1], in[0], "rhs");
            eq(w, 1, "result");
            o["operand_width"] = in[0];
            return o;
        case DFGOp::REDUCTION_AND: case DFGOp::REDUCTION_NAND: case DFGOp::REDUCTION_OR:
        case DFGOp::REDUCTION_NOR: case DFGOp::REDUCTION_XOR: case DFGOp::REDUCTION_XNOR:
            need(1);
            eq(w, 1, "result");
            o["operand_width"] = in[0];
            return o;
        case DFGOp::SHL: case DFGOp::SHR: case DFGOp::ASR:
            need(2);
            eq(in[0], w, "value");
            o["shamt_width"] = in[1];
            return o;
        case DFGOp::MUX: {
            const mate::DFGNode* node = ix.nodes[n];
            const bool has_default = node->muxDefault() != nullptr;
            const size_t arms = node->muxArmCount();
            need(1 + arms + (has_default ? 1 : 0));
            for (size_t i = 1; i < in.size(); ++i) eq(in[i], w, "arm/default");
            o["sel_width"] = in[0];
            o["arms"] = arms;
            o["has_default"] = has_default;
            return o;
        }
        case DFGOp::CONCAT: {
            if (in.empty()) violation(n, g, "CONCAT has no parts");
            long long sum = 0;
            json parts = json::array();
            for (int p : in) {
                sum += p;
                parts.push_back(p);
            }
            if (sum != w) violation(n, g, std::format("part widths sum {} != width {}", sum, w));
            o["parts"] = std::move(parts);
            return o;
        }
        case DFGOp::SLICE:
            need(1);
            o["src_width"] = in[0];
            return o;
        default:
            violation(n, g, "unhandled op in resources");
    }
}

} // namespace

CmdResult cmdResources(const Index& ix, const Args& a) {
    const Graph g(ix);
    const int under = a.has("under") ? resolveInst(ix, a.get("under")) : 0;
    const int ninst = static_cast<int>(ix.insts.size());

    std::map<std::string, int> by_rel;
    for (int i = 0; i < ninst; ++i) {
        if (!by_rel.emplace(ix.insts[i].rel_path, i).second) {
            throw IRError(std::format("resources: duplicate instance path '{}'", ix.insts[i].path));
        }
    }
    auto ownerOf = [&](const std::string& instance_path) {
        std::string p = instance_path;
        auto it = by_rel.find(p);
        while (it == by_rel.end()) {
            const size_t dot = p.rfind('.');
            p = dot == std::string::npos ? std::string() : p.substr(0, dot);
            it = by_rel.find(p);
        }
        return it->second;
    };

    std::vector<Counts> own(ninst), full(ninst);
    std::vector<std::vector<NodeRec>> recs(ninst);
    for (int i = 0; i < ninst; ++i) {
        for (const auto& f : ix.insts[i].mod->flops) {
            own[i].flops += 1;
            own[i].flop_bits += static_cast<size_t>(reportedTypeWidth(f.type));
        }
    }

    const int nn = g.size();
    std::vector<int> owner(nn);
    for (int n = 0; n < nn; ++n) owner[n] = ownerOf(ix.nodes[n]->instance_path);

    // distinct readers per producer
    std::vector<std::vector<int>> readers(nn);
    for (int n = 0; n < nn; ++n) {
        for (int i = 0; i < g.numInputs(n); ++i) readers[g.inputOf(n, i)].push_back(n);
    }

    for (int n = 0; n < nn; ++n) {
        const DFGOp op = g.op(n);
        Counts& c = own[owner[n]];
        if (op == DFGOp::CONST) {
            c.consts += 1;
            continue;
        }
        if (!isComputeOp(op)) continue;
        c.ops += 1;
        c.ops_by_kind[mate::to_string(op)] += 1;
        auto& rs = readers[n];  // ascending: built in node order
        rs.erase(std::unique(rs.begin(), rs.end()), rs.end());
        NodeRec rec;
        rec.id = n;
        rec.fanout_total = rs.size();
        const Inst& inst = ix.insts[owner[n]];
        for (int r : rs) {
            if (owner[r] == owner[n]) rec.fanout_own++;
            if (owner[r] >= owner[n] && owner[r] < inst.subtree_end) rec.fanout_full++;
        }
        recs[owner[n]].push_back(rec);
    }

    // full = own + children, children after parents in pre-order: accumulate backwards.
    for (int i = 0; i < ninst; ++i) full[i] = own[i];
    for (int i = ninst - 1; i > 0; --i) full[ix.insts[i].parent].add(full[i]);

    const auto [lo, hi] = ix.subtree(under);
    const size_t total = static_cast<size_t>(hi - lo);
    const size_t start = std::min(a.offset, total);
    const size_t end = std::min(total, start + a.limit);
    json instances = json::array();
    for (size_t k = start; k < end; ++k) {
        const int i = lo + static_cast<int>(k);
        const Inst& inst = ix.insts[i];
        json row = json::object();
        row["ref"] = "inst:" + inst.path;
        row["module"] = inst.mod->name;
        json children = json::array();
        for (int c : inst.children) children.push_back("inst:" + ix.insts[c].path);
        row["children"] = std::move(children);
        row["own"] = own[i].toJson();
        row["full"] = full[i].toJson();
        json flops = json::array();
        for (int oi = inst.obj_begin; oi < inst.obj_end; ++oi) {
            const Obj& o = ix.objs[oi];
            if (o.kind != Kind::Flop) continue;
            json f = json::object();
            f["ref"] = o.ref;
            f["width"] = reportedTypeWidth(o.flop->type);
            flops.push_back(std::move(f));
        }
        row["flops"] = std::move(flops);
        json nodes = json::array();
        const size_t shown = std::min(recs[i].size(), a.limit);
        for (size_t r = 0; r < shown; ++r) {
            const NodeRec& rec = recs[i][r];
            json nj = json::object();
            nj["id"] = rec.id;
            nj["op"] = mate::to_string(g.op(rec.id));
            nj["width"] = g.width(rec.id);
            const json extra = opFields(ix, g, rec.id);
            for (const auto& [key, v] : extra.items()) nj[key] = v;
            json fo = json::object();
            fo["own"] = rec.fanout_own;
            fo["full"] = rec.fanout_full;
            fo["total"] = rec.fanout_total;
            nj["fanout"] = std::move(fo);
            nodes.push_back(std::move(nj));
        }
        row["nodes_total"] = recs[i].size();
        row["nodes_truncated"] = shown < recs[i].size();
        row["nodes"] = std::move(nodes);
        instances.push_back(std::move(row));
    }
    // The op contracts hold for every compute node, not only the listed ones.
    for (int n = 0; n < nn; ++n) {
        if (isComputeOp(g.op(n))) (void)opFields(ix, g, n);
    }

    json result = json::object();
    result["top"] = ix.ir.top.name;
    result["scope"] = "inst:" + ix.insts[under].path;
    result["totals"] = full[under].toJson();
    result["instances"] = std::move(instances);

    json q = json::object();
    q["cmd"] = "stats";
    q["under"] = "inst:" + ix.insts[under].path;
    q["group_by"] = nullptr;
    q["resources"] = true;
    CmdResult r;
    r.query = std::move(q);
    r.result = std::move(result);
    r.total = total;
    r.truncated = end < total;
    return r;
}

} // namespace mateq
