#include "consumers/static_analysis/resources.h"

#include "mateir/dfg.h"
#include "util/debug.h"
#include "util/source_loc.h"

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <sstream>
#include <unordered_map>
#include <vector>

namespace mate {

namespace {

struct Counts {
    size_t flops = 0;
    size_t flop_bits = 0;
    size_t ops = 0;
    size_t consts = 0;
    std::map<std::string, size_t> ops_by_kind;

    void add(const Counts& o) {
        flops += o.flops;
        flop_bits += o.flop_bits;
        ops += o.ops;
        consts += o.consts;
        for (const auto& [k, v] : o.ops_by_kind) ops_by_kind[k] += v;
    }
    bool operator==(const Counts&) const = default;
};

struct NodeRec {
    size_t id = 0;
    const DFGNode* node = nullptr;
    size_t fanout_own = 0;
    size_t fanout_full = 0;
    size_t fanout_total = 0;
};

struct Instance {
    std::string path;
    const Module* module = nullptr;
    std::vector<size_t> children;
    Counts own;
    Counts full;
    std::vector<NodeRec> nodes;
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

bool inSubtree(const std::string& path, const std::string& root) {
    if (root.empty()) return true;
    return path == root || (path.size() > root.size() && path.starts_with(root) && path[root.size()] == '.');
}

int nodeWidth(const DFGNode* n) {
    if (!n->hasType()) {
        throw CompilerError(std::format("resources: node #{} ({}) has no type", n->debug_id, to_string(n->kind())));
    }
    return n->type->width;
}

// Instance path derivation matches dfg_inline: child path is
// parent_path + "." + child.instance_name (instance_name may itself contain dots
// for generate scopes); the top's path is "".
void walk(const Module& m, const std::string& path, std::vector<Instance>& out,
          std::unordered_map<std::string, size_t>& index) {
    size_t self = out.size();
    if (!index.emplace(path, self).second) {
        throw CompilerError(std::format("resources: duplicate instance path '{}'", path));
    }
    out.emplace_back();
    out[self].path = path;
    out[self].module = &m;
    for (const auto& f : m.flops) {
        out[self].own.flops += 1;
        out[self].own.flop_bits += static_cast<size_t>(f.type.width);
    }
    for (const auto& child : m.hierarchyInstantiation) {
        if (child.instance_name.empty()) {
            throw CompilerError(std::format("resources: child of '{}' has empty instance_name", path));
        }
        std::string childPath = path.empty() ? child.instance_name : path + "." + child.instance_name;
        size_t childIdx = out.size();
        walk(child, childPath, out, index);
        out[self].children.push_back(childIdx);
    }
}

void computeFull(std::vector<Instance>& insts, size_t i) {
    insts[i].full = insts[i].own;
    for (size_t c : insts[i].children) {
        computeFull(insts, c);
        insts[i].full.add(insts[c].full);
    }
}

std::string jsonStr(const std::string& s) {
    std::string r = "\"";
    for (char c : s) {
        switch (c) {
            case '"': r += "\\\""; break;
            case '\\': r += "\\\\"; break;
            case '\n': r += "\\n"; break;
            case '\t': r += "\\t"; break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) r += std::format("\\u{:04x}", static_cast<unsigned>(c));
                else r += c;
        }
    }
    return r + "\"";
}

void countsJson(std::ostringstream& ss, const Counts& c) {
    ss << "{\"flops\": " << c.flops << ", \"flop_bits\": " << c.flop_bits
       << ", \"ops\": " << c.ops << ", \"consts\": " << c.consts << ", \"ops_by_kind\": {";
    bool first = true;
    for (const auto& [k, v] : c.ops_by_kind) {
        if (!first) ss << ", ";
        first = false;
        ss << jsonStr(k) << ": " << v;
    }
    ss << "}}";
}

} // namespace

std::string resourcesToJson(const MateIR& ir) {
    const Module& top = ir.top;
    if (!top.dfg) throw CompilerError("resources: top module has no DFG");

    std::vector<Instance> insts;
    std::unordered_map<std::string, size_t> index;
    walk(top, "", insts, index);

    const auto& nodes = top.dfg->nodes;
    std::unordered_map<const DFGNode*, size_t> nodeIndex;
    nodeIndex.reserve(nodes.size());
    std::vector<size_t> owner(nodes.size());
    for (size_t i = 0; i < nodes.size(); ++i) {
        const DFGNode* n = nodes[i].get();
        nodeIndex[n] = i;
        // instance_path is the owning instance path, optionally followed by
        // generate-scope names (e.g. "u_a.g_blk"): a generate scope is not an
        // instance, so resolve to the longest prefix that is a known instance.
        // The top ("") always matches, so this cannot fail.
        std::string p = n->instance_path;
        auto it = index.find(p);
        while (it == index.end()) {
            size_t dot = p.rfind('.');
            p = dot == std::string::npos ? std::string() : p.substr(0, dot);
            it = index.find(p);
        }
        owner[i] = it->second;
    }

    // Distinct readers per producer.
    std::vector<std::vector<size_t>> readers(nodes.size());
    for (size_t i = 0; i < nodes.size(); ++i) {
        DFGTraversal::forEachInput(nodes[i].get(), [&](size_t, const DFGOutput& in) {
            auto it = nodeIndex.find(in.node);
            if (it == nodeIndex.end()) {
                throw CompilerError(std::format(
                    "resources: node #{} reads a node that is not in the top DFG", nodes[i]->debug_id));
            }
            readers[it->second].push_back(i);
        });
    }

    for (size_t i = 0; i < nodes.size(); ++i) {
        const DFGNode* n = nodes[i].get();
        DFGOp op = n->kind();
        Instance& inst = insts[owner[i]];
        if (op == DFGOp::CONST) {
            inst.own.consts += 1;
            continue;
        }
        if (!isComputeOp(op)) continue;
        inst.own.ops += 1;
        inst.own.ops_by_kind[to_string(op)] += 1;

        auto& rs = readers[i];
        std::sort(rs.begin(), rs.end());
        rs.erase(std::unique(rs.begin(), rs.end()), rs.end());
        NodeRec rec;
        rec.id = i;
        rec.node = n;
        rec.fanout_total = rs.size();
        for (size_t r : rs) {
            const std::string& rp = insts[owner[r]].path;
            if (rp == inst.path) rec.fanout_own++;
            if (inSubtree(rp, inst.path)) rec.fanout_full++;
        }
        inst.nodes.push_back(rec);
    }

    computeFull(insts, 0);

    // Invariants.
    Counts childSum;
    for (size_t i = 0; i < insts.size(); ++i) {
        Counts sum = insts[i].own;
        for (size_t c : insts[i].children) sum.add(insts[c].full);
        if (!(sum == insts[i].full)) {
            throw CompilerError(std::format("resources: full != own + children for instance '{}'", insts[i].path));
        }
        size_t listed = 0;
        for (const auto& r : insts[i].nodes) {
            (void)r;
            ++listed;
        }
        if (listed != insts[i].own.ops) {
            throw CompilerError(std::format("resources: node list size != own ops for instance '{}'", insts[i].path));
        }
    }
    Counts totals = insts[0].full;
    {
        Counts sum;
        for (const auto& inst : insts) sum.add(inst.own);
        if (!(sum == totals)) throw CompilerError("resources: totals != sum of own counts");
    }

    std::ostringstream ss;
    ss << "{\n  \"top\": " << jsonStr(top.name) << ",\n  \"totals\": ";
    countsJson(ss, totals);
    ss << ",\n  \"instances\": [\n";
    for (size_t i = 0; i < insts.size(); ++i) {
        const Instance& inst = insts[i];
        if (i) ss << ",\n";
        ss << "    {\n      \"path\": " << jsonStr(inst.path) << ",\n      \"module\": "
           << jsonStr(inst.module->name) << ",\n      \"children\": [";
        for (size_t k = 0; k < inst.children.size(); ++k) {
            if (k) ss << ", ";
            ss << jsonStr(insts[inst.children[k]].path);
        }
        ss << "],\n      \"own\": ";
        countsJson(ss, inst.own);
        ss << ",\n      \"full\": ";
        countsJson(ss, inst.full);
        ss << ",\n      \"flops\": [";
        for (size_t k = 0; k < inst.module->flops.size(); ++k) {
            const auto& f = inst.module->flops[k];
            if (k) ss << ", ";
            ss << "{\"name\": " << jsonStr(f.name) << ", \"width\": " << f.type.width << "}";
        }
        ss << "],\n      \"nodes\": [";
        for (size_t k = 0; k < inst.nodes.size(); ++k) {
            const NodeRec& r = inst.nodes[k];
            if (k) ss << ",";
            ss << "\n        {\"id\": " << r.id << ", \"op\": " << jsonStr(to_string(r.node->kind()))
               << ", \"width\": " << nodeWidth(r.node) << ", \"operand_widths\": [";
            bool first = true;
            DFGTraversal::forEachInput(r.node, [&](size_t, const DFGOutput& in) {
                if (!first) ss << ", ";
                first = false;
                ss << nodeWidth(in.node);
            });
            ss << "], \"fanout\": {\"own\": " << r.fanout_own << ", \"full\": " << r.fanout_full
               << ", \"total\": " << r.fanout_total << "}}";
        }
        ss << (inst.nodes.empty() ? "]" : "\n      ]") << "\n    }";
    }
    ss << "\n  ]\n}\n";
    return ss.str();
}

void writeResourcesJson(const MateIR& ir) {
    std::string json = resourcesToJson(ir);
    std::string dir = DEBUG_OUTPUT_DIR + "/" + ir.top.name;
    std::filesystem::create_directories(dir);
    std::ofstream f(dir + "/resources.json");
    f << json;
    if (!f) throw CompilerError("resources: failed to write " + dir + "/resources.json");
}

} // namespace mate
