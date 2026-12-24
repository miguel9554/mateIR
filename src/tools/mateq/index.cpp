#include "tools/mateq/index.h"

#include <algorithm>
#include <format>

namespace mateq {

const char* kindName(Kind kind) {
    switch (kind) {
        case Kind::Inst: return "inst";
        case Kind::Port: return "port";
        case Kind::Sig: return "sig";
        case Kind::Flop: return "flop";
        case Kind::Param: return "param";
        case Kind::Clock: return "clock";
        case Kind::Reset: return "reset";
        case Kind::Node: return "node";
    }
    return "?";
}

bool parseKind(const std::string& text, Kind& out) {
    static const Kind all[] = {Kind::Inst, Kind::Port, Kind::Sig, Kind::Flop,
                               Kind::Param, Kind::Clock, Kind::Reset, Kind::Node};
    for (Kind k : all) {
        if (text == kindName(k)) {
            out = k;
            return true;
        }
    }
    return false;
}

std::string edgeString(mate::edge_t edge) { return edge == mate::POSEDGE ? "posedge" : "negedge"; }

std::string joinPath(const std::vector<std::string>& elems) {
    std::string out;
    for (size_t i = 0; i < elems.size(); ++i) {
        if (i) out += '.';
        out += elems[i];
    }
    return out;
}

std::string domainString(const mate::SyncType& sync) {
    using namespace mate;
    auto clk = [](ClockId id) { return id == InvalidClockId ? std::string("none") : std::to_string(id.value); };
    if (const auto* s = std::get_if<SyncSignal>(&sync)) {
        std::string out = "sync(clock:" + clk(s->clock_domain);
        if (!s->reset_domains.empty()) {
            out += ",reset:";
            for (size_t i = 0; i < s->reset_domains.ids.size(); ++i) {
                if (i) out += '+';
                out += std::to_string(s->reset_domains.ids[i].value);
            }
        }
        return out + ")";
    }
    if (const auto* c = std::get_if<ClockSignal>(&sync)) return "clock(clock:" + clk(c->clock_domain) + ")";
    if (const auto* r = std::get_if<ResetSignal>(&sync)) {
        return "reset(reset:" +
               (r->reset_domain == InvalidResetId ? std::string("none") : std::to_string(r->reset_domain.value)) + ")";
    }
    if (std::holds_alternative<AsyncSignal>(sync)) return "async";
    return "static";
}

namespace {

struct Builder {
    Index& ix;

    void addTarget(const std::string& key, const Target& t) { ix.exact[key].push_back(t); }

    void addObject(Obj obj, const std::string& inst_path) {
        const int idx = static_cast<int>(ix.objs.size());
        obj.ref = std::string(kindName(obj.kind)) + ":" + inst_path + "/" + obj.name;
        const std::string base = std::string(kindName(obj.kind)) + ":" + inst_path + "/";
        Target whole;
        whole.kind = obj.kind;
        whole.obj = idx;
        addTarget(base + obj.name, whole);
        if (obj.aggregate) {
            for (size_t i = 0; i < obj.leaves.size(); ++i) {
                Target leaf = whole;
                leaf.leaf = static_cast<int>(i);
                addTarget(base + obj.leaves[i].name, leaf);
            }
        }
        // Bind DFG nodes -> refs (flop: q and d are separate bindings).
        for (size_t i = 0; i < obj.leaves.size(); ++i) {
            const auto& l = obj.leaves[i];
            if (obj.kind == Kind::Param) continue;
            if (l.node) ix.bound_to[ix.nodeId(l.node)].push_back({idx, static_cast<int>(i), obj.kind == Kind::Flop ? 'q' : char(0)});
            if (l.d_node) ix.bound_to[ix.nodeId(l.d_node)].push_back({idx, static_cast<int>(i), 'd'});
        }
        ix.objs.push_back(std::move(obj));
    }

    static void leavesOf(const std::vector<mate::AggregateLeafBinding>& agg, const std::string& name,
                         size_t leaf_count, const std::string& what, std::vector<ObjLeaf>& out, bool& aggregate) {
        if (agg.empty()) {
            if (leaf_count != 1) throw IRError(std::format("{}: {} leaves but no aggregate_leaves", what, leaf_count));
            out.push_back({name, nullptr, nullptr, 0});
            aggregate = false;
            return;
        }
        if (agg.size() != leaf_count) {
            throw IRError(std::format("{}: {} aggregate_leaves but {} bound leaves", what, agg.size(), leaf_count));
        }
        for (const auto& a : agg) out.push_back({a.name, nullptr, nullptr, reportedTypeWidth(a.leaf_type)});
        aggregate = !(agg.size() == 1 && agg[0].name == name);
    }

    void walk(const mate::Module& m, int parent, const std::string& path, const std::string& rel, int depth) {
        const int me = static_cast<int>(ix.insts.size());
        ix.insts.emplace_back();
        {
            Inst& in = ix.insts[me];
            in.path = path;
            in.rel_path = rel;
            in.mod = &m;
            in.parent = parent;
            in.depth = depth;
        }
        Target t;
        t.kind = Kind::Inst;
        t.id = me;
        addTarget("inst:" + path, t);
        if (parent >= 0) ix.insts[parent].children.push_back(me);
        if (parent >= 0 && m.dfg) {
            throw IRError("instance " + path + " owns a DFG: mateq supports fully inlined IRs only");
        }

        ix.insts[me].obj_begin = static_cast<int>(ix.objs.size());
        for (Kind want : {Kind::Port, Kind::Sig}) {
            for (const auto& [name, mn] : m.nodes) {
                const bool port = mn.role != mate::ModuleNodeRole::Internal;
                if ((want == Kind::Port) != port) continue;
                Obj o;
                o.kind = want;
                o.inst = me;
                o.name = name;
                o.mn = &mn;
                const std::string what = path + "/" + name;
                leavesOf(mn.binding.aggregate_leaves, name, mn.binding.leaves.size(), what, o.leaves, o.aggregate);
                for (size_t i = 0; i < o.leaves.size(); ++i) {
                    if (!mn.binding.leaves[i]) throw IRError(what + ": null leaf");
                    o.leaves[i].node = mn.binding.leaves[i];
                    if (o.leaves[i].width == 0) o.leaves[i].width = reportedTypeWidth(mn.type);
                }
                addObject(std::move(o), path);
            }
        }
        {
            std::vector<const mate::FlopInfo*> flops;
            for (const auto& f : m.flops) flops.push_back(&f);
            std::stable_sort(flops.begin(), flops.end(),
                             [](const auto* a, const auto* b) { return a->name < b->name; });
            for (size_t i = 1; i < flops.size(); ++i) {
                if (flops[i]->name == flops[i - 1]->name) throw IRError(path + ": duplicate flop " + flops[i]->name);
            }
            for (const auto* f : flops) {
                Obj o;
                o.kind = Kind::Flop;
                o.inst = me;
                o.name = f->name;
                o.flop = f;
                const std::string what = path + "/" + f->name;
                const auto& b = f->binding;
                if (b.d_leaves.size() != b.q_leaves.size()) throw IRError(what + ": d/q leaf count mismatch");
                leavesOf(b.aggregate_leaves, f->name, b.q_leaves.size(), what, o.leaves, o.aggregate);
                for (size_t i = 0; i < o.leaves.size(); ++i) {
                    if (!b.q_leaves[i] || !b.d_leaves[i]) throw IRError(what + ": null flop leaf");
                    o.leaves[i].node = b.q_leaves[i];
                    o.leaves[i].d_node = b.d_leaves[i];
                    if (o.leaves[i].width == 0) o.leaves[i].width = reportedTypeWidth(f->type);
                }
                addObject(std::move(o), path);
            }
        }
        {
            std::vector<std::pair<const mate::Param*, bool>> params;
            for (const auto& p : m.parameters) params.push_back({&p, false});
            for (const auto& p : m.localparams) params.push_back({&p, true});
            std::stable_sort(params.begin(), params.end(),
                             [](const auto& a, const auto& b) { return a.first->name < b.first->name; });
            for (size_t i = 1; i < params.size(); ++i) {
                if (params[i].first->name == params[i - 1].first->name) {
                    throw IRError(path + ": duplicate parameter name " + params[i].first->name);
                }
            }
            for (const auto& [p, local] : params) {
                Obj o;
                o.kind = Kind::Param;
                o.inst = me;
                o.name = p->name;
                o.param = p;
                o.is_localparam = local;
                o.leaves.push_back({p->name, nullptr, nullptr, reportedTypeWidth(p->type)});
                addObject(std::move(o), path);
            }
        }
        ix.insts[me].obj_end = static_cast<int>(ix.objs.size());

        for (const auto& child : m.hierarchyInstantiation) {
            if (child.instance_name.empty()) throw IRError(path + ": child instance without a name");
            walk(child, me, path + "." + child.instance_name,
                 rel.empty() ? child.instance_name : rel + "." + child.instance_name, depth + 1);
        }
        ix.insts[me].subtree_end = static_cast<int>(ix.insts.size());
    }
};

} // namespace

int Index::nodeId(const mate::DFGNode* node) const {
    auto it = node_id.find(node);
    if (it == node_id.end()) throw IRError("a bound leaf is not a node of the top DFG");
    return it->second;
}

Index::Index(const mate::MateIR& ir_in) : ir(ir_in) {
    if (!ir.top.dfg) throw IRError("top module has no DFG");
    for (const auto& n : ir.top.dfg->nodes) {
        node_id.emplace(n.get(), static_cast<int>(nodes.size()));
        nodes.push_back(n.get());
    }
    bound_to.resize(nodes.size());
    Builder b{*this};
    b.walk(ir.top, -1, ir.top.name, "", 0);
    for (size_t i = 0; i < ir.clocks.size(); ++i) {
        Target t;
        t.kind = Kind::Clock;
        t.id = static_cast<int>(i);
        exact["clock:" + std::to_string(i)].push_back(t);
    }
    for (size_t i = 0; i < ir.resets.size(); ++i) {
        Target t;
        t.kind = Kind::Reset;
        t.id = static_cast<int>(i);
        exact["reset:" + std::to_string(i)].push_back(t);
    }
}

std::string Index::leafRef(const BoundRef& b) const {
    const Obj& o = objs[b.obj];
    std::string ref = o.ref;
    if (o.aggregate) ref = ref.substr(0, ref.size() - o.name.size()) + o.leaves[b.leaf].name;
    if (b.part) ref += std::string(":") + b.part;
    return ref;
}

} // namespace mateq
