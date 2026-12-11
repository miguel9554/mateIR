#include "tools/mateq/commands.h"
#include "tools/mateq/refs.h"

#include <algorithm>
#include <format>
#include <regex>

namespace mateq {
namespace {

using mate::DFGOp;

// ---------------------------------------------------------------------------------------------
// helpers

CmdResult finish(json query, std::vector<json> rows, const Args& a) {
    CmdResult r;
    r.query = std::move(query);
    r.total = rows.size();
    const size_t start = std::min(a.offset, rows.size());
    const size_t end = std::min(rows.size(), start + a.limit);
    r.result = json::array();
    for (size_t i = start; i < end; ++i) r.result.push_back(std::move(rows[i]));
    r.truncated = end < rows.size();
    return r;
}

void needPos(const Args& a, const std::string& cmd, size_t n) {
    if (a.pos.size() != n) throw UsageError(std::format("{}: expected {} positional argument(s), got {}", cmd, n, a.pos.size()));
}

std::string bvString(const mate::BitVectorValue& v) {
    return std::format("{}'{}h{}", v.width(), v.isSigned() ? "s" : "", v.toHexString());
}

json bvJson(const mate::BitVectorValue& v) {
    if (!v.isAggregate()) return bvString(v);
    json arr = json::array();
    for (const auto& e : v.elements()) arr.push_back(bvJson(e));
    return arr;
}

json constantJson(const mate::ConstantValue& c) {
    if (c.isAggregate()) {
        json arr = json::array();
        for (const auto& e : c.asAggregate().elements) arr.push_back(constantJson(e));
        return arr;
    }
    if (c.isReal()) return c.asReal().value;
    return bvString(c.toBitVectorValue());
}

json dimsJson(const std::vector<mate::Dimension>& dims) {
    json arr = json::array();
    for (const auto& d : dims) arr.push_back(json::array({d.left, d.right}));
    return arr;
}

json typeJson(const mate::Type& t) {
    json o = json::object();
    o["kind"] = t.kind == mate::TypeKind::Integer ? "integer" : t.kind == mate::TypeKind::Enum ? "enum" : "struct";
    o["width"] = t.width;
    o["signed"] = t.integralSigned();
    o["packed_dims"] = dimsJson(t.packed_dims);
    o["unpacked_dims"] = dimsJson(t.unpacked_dims);
    if (const auto* e = std::get_if<mate::EnumInfo>(&t.metadata)) o["type_name"] = e->type_name;
    if (const auto* s = std::get_if<mate::StructInfo>(&t.metadata)) o["type_name"] = s->type_name;
    return o;
}

// Compact type for list rows.
void addTypeFields(json& row, const mate::Type& t) {
    row["width"] = t.width;
    row["signed"] = t.integralSigned();
    if (!t.packed_dims.empty() && t.packed_dims.size() > 1) row["packed_dims"] = dimsJson(t.packed_dims);
    if (!t.unpacked_dims.empty()) row["unpacked_dims"] = dimsJson(t.unpacked_dims);
}

json synchronizerJson(const std::optional<mate::SynchronizerOrigin>& s) {
    if (!s) return nullptr;
    json o = json::object();
    o["origin"] = *s == mate::SynchronizerOrigin::CdcYaml ? "cdc_yaml" : "inferred";
    return o;
}

const char* nsString(mate::SignalNamespace ns) {
    switch (ns) {
        case mate::SignalNamespace::Input: return "input";
        case mate::SignalNamespace::Output: return "output";
        case mate::SignalNamespace::Internal: return "internal";
        case mate::SignalNamespace::FlopQ: return "flop_q";
        case mate::SignalNamespace::FlopD: return "flop_d";
    }
    return "?";
}

json sourceJson(const mate::HierSignalRef& s) {
    json o = json::object();
    o["instance_path"] = joinPath(s.instance_path.elems);
    o["namespace"] = nsString(s.ns);
    o["name"] = s.name;
    return o;
}

std::string clockRef(uint32_t id) { return "clock:" + std::to_string(id); }
std::string resetRef(uint32_t id) { return "reset:" + std::to_string(id); }

int rootOf(const Index& ix, int id) {
    return static_cast<int>(mate::rootClock(ix.ir.clocks, mate::ClockId{static_cast<uint32_t>(id)}).value);
}

void checkClockId(const Index& ix, mate::ClockId id, const std::string& what) {
    if (id == mate::InvalidClockId || id.value >= ix.ir.clocks.size()) throw IRError(what + ": clock id outside the registry");
}
void checkResetId(const Index& ix, mate::ResetId id, const std::string& what) {
    if (id == mate::InvalidResetId || id.value >= ix.ir.resets.size()) throw IRError(what + ": reset id outside the registry");
}

json clockObj(const Index& ix, uint32_t id) {
    const auto& c = ix.ir.clocks.at(id);
    json o = json::object();
    o["ref"] = clockRef(id);
    o["name"] = c.display_name;
    o["edge"] = edgeString(c.edge);
    o["root"] = clockRef(static_cast<uint32_t>(rootOf(ix, static_cast<int>(id))));
    return o;
}

json resetObj(const Index& ix, uint32_t id) {
    const auto& r = ix.ir.resets.at(id);
    json o = json::object();
    o["ref"] = resetRef(id);
    o["name"] = r.display_name;
    o["active_edge"] = edgeString(r.active_edge);
    return o;
}

// null (no reset), one object, or an array when the IR stores more than one.
template <typename Fn>
json resetsJson(const mate::ResetDomains& rd, Fn&& one) {
    if (rd.empty()) return nullptr;
    if (rd.size() == 1) return one(rd.ids[0].value);
    json arr = json::array();
    for (auto id : rd.ids) arr.push_back(one(id.value));
    return arr;
}

// Domain filter: sync | sync(clock:K) | sync(clock:K,reset:A+B) | async | clock | clock(clock:K) |
// reset | reset(reset:K) | static.
struct DomainFilter {
    std::string text;
    enum Type { Sync, Async, Clock, Reset, Static } type = Async;
    std::optional<uint32_t> id;
    std::optional<std::vector<uint32_t>> resets;

    static DomainFilter parse(const std::string& s) {
        DomainFilter f;
        f.text = s;
        static const std::regex re(R"(^(sync|clock|reset)(?:\((clock|reset):(\d+)(?:,reset:(\d+(?:\+\d+)*))?\))?$)");
        if (s == "async") { f.type = Async; return f; }
        if (s == "static") { f.type = Static; return f; }
        std::smatch m;
        if (!std::regex_match(s, m, re)) {
            throw UsageError("bad domain '" + s + "': expected sync, sync(clock:K[,reset:R[+R]]), async, clock, clock(clock:K), reset, reset(reset:K) or static");
        }
        const std::string head = m[1];
        f.type = head == "sync" ? Sync : head == "clock" ? Clock : Reset;
        if (m[2].matched) {
            const std::string want = f.type == Reset ? "reset" : "clock";
            if (m[2] != want) throw UsageError("bad domain '" + s + "': " + head + "(...) takes " + want + ":K");
            f.id = static_cast<uint32_t>(std::stoul(m[3]));
            if (m[4].matched) {
                if (f.type != Sync) throw UsageError("bad domain '" + s + "'");
                std::vector<uint32_t> rs;
                std::string list = m[4];
                size_t pos = 0;
                while (pos <= list.size()) {
                    const auto plus = list.find('+', pos);
                    rs.push_back(static_cast<uint32_t>(std::stoul(list.substr(pos, plus == std::string::npos ? plus : plus - pos))));
                    if (plus == std::string::npos) break;
                    pos = plus + 1;
                }
                std::sort(rs.begin(), rs.end());
                f.resets = rs;
            }
        }
        return f;
    }

    bool matches(const mate::SyncType& st) const {
        using namespace mate;
        switch (type) {
            case Async: return std::holds_alternative<AsyncSignal>(st);
            case Static: return std::holds_alternative<StaticSignal>(st);
            case Sync: {
                const auto* s = std::get_if<SyncSignal>(&st);
                if (!s) return false;
                if (id && s->clock_domain.value != *id) return false;
                if (resets) {
                    std::vector<uint32_t> have;
                    for (auto r : s->reset_domains.ids) have.push_back(r.value);
                    if (have != *resets) return false;
                }
                return true;
            }
            case Clock: {
                const auto* c = std::get_if<ClockSignal>(&st);
                return c && (!id || c->clock_domain.value == *id);
            }
            case Reset: {
                const auto* r = std::get_if<ResetSignal>(&st);
                return r && (!id || r->reset_domain.value == *id);
            }
        }
        return false;
    }
};

int scopeArg(const Index& ix, const Args& a, const std::string& opt) {
    return a.has(opt) ? resolveInst(ix, a.get(opt)) : 0;
}

json leavesJson(const Index& ix, const Obj& o, int only_leaf) {
    json arr = json::array();
    for (size_t i = 0; i < o.leaves.size(); ++i) {
        if (only_leaf >= 0 && static_cast<int>(i) != only_leaf) continue;
        json l = json::object();
        const std::string ref = ix.leafRef({static_cast<int>(&o - ix.objs.data()), static_cast<int>(i), 0});
        l["ref"] = ref;
        l["width"] = o.leaves[i].width;
        if (o.kind == Kind::Flop) {
            l["q"] = ix.nodeId(o.leaves[i].node);
            l["d"] = ix.nodeId(o.leaves[i].d_node);
        } else {
            l["node"] = ix.nodeId(o.leaves[i].node);
        }
        arr.push_back(std::move(l));
    }
    return arr;
}

std::optional<mate::SourceLoc> objLoc(const Obj& o) {
    if (o.kind == Kind::Flop) return o.flop->loc;
    if (o.kind == Kind::Port || o.kind == Kind::Sig) {
        if (!o.leaves.empty() && o.leaves[0].node) return o.leaves[0].node->loc;
    }
    return std::nullopt;
}

// ---------------------------------------------------------------------------------------------
// rows

json flopRow(const Index& ix, const Obj& o, bool with_clock, bool with_reset) {
    const mate::FlopInfo& f = *o.flop;
    checkClockId(ix, f.clock_domain, o.ref);
    for (auto r : f.reset_domains.ids) checkResetId(ix, r, o.ref);
    json row = json::object();
    row["ref"] = o.ref;
    int width = 0;
    for (const auto& l : o.leaves) width += l.width;
    row["width"] = width;
    if (with_clock) row["clock"] = clockRef(f.clock_domain.value);
    if (with_reset) {
        row["reset"] = resetsJson(f.reset_domains, [](uint32_t id) { return json(resetRef(id)); });
    }
    row["reset_value"] = f.reset_value ? bvJson(*f.reset_value) : json(nullptr);
    row["synchronizer"] = synchronizerJson(f.synchronizer);
    row["loc"] = locJson(f.loc);
    return row;
}

json portRow(const Index& ix, const Obj& o) {
    json row = json::object();
    row["ref"] = o.ref;
    if (o.kind == Kind::Port) row["direction"] = o.mn->role == mate::ModuleNodeRole::Input ? "in" : "out";
    addTypeFields(row, o.mn->type);
    row["domain"] = domainString(o.mn->sync_type);
    row["loc"] = locJson(objLoc(o));
    (void)ix;
    return row;
}

json paramRow(const Obj& o) {
    json row = json::object();
    row["ref"] = o.ref;
    row["class"] = o.is_localparam ? "localparam" : "parameter";
    row["type"] = typeJson(o.param->type);
    row["value"] = constantJson(o.param->value);
    return row;
}

// ---------------------------------------------------------------------------------------------
// show

json payloadJson(const mate::DFGNode& n) {
    switch (n.kind()) {
        case DFGOp::CONST: return json{{"value", bvString(n.constValue())}};
        case DFGOp::SLICE: {
            json arr = json::array();
            for (auto i : n.sliceIndices()) arr.push_back(i);
            return json{{"bit_indices", arr}};
        }
        case DFGOp::MUX: {
            json arms = json::array();
            for (size_t i = 0; i < n.muxArmCount(); ++i) {
                json keys = json::array();
                for (const auto& k : n.muxArmKeys(i)) keys.push_back(k.str());
                arms.push_back(json{{"keys", keys}, {"input", i + 1}});
            }
            json def = n.muxDefault() ? json(n.muxArmCount() + 1) : json(nullptr);
            return json{{"arms", arms}, {"default_input", def}};
        }
        default: return nullptr;
    }
}

json showNode(const Index& ix, int id) {
    const mate::DFGNode& n = *ix.nodes.at(id);
    json o = json::object();
    o["ref"] = "node:" + std::to_string(id);
    o["kind"] = "node";
    o["id"] = id;
    o["op"] = mate::to_string(n.kind());
    o["width"] = n.type ? json(n.type->width) : json(nullptr);
    json inputs = json::array();
    mate::DFGTraversal::forEachInput(&n, [&](size_t, const mate::DFGOutput& in) {
        const int nid = ix.nodeId(in.node);
        json e = json::object();
        e["node"] = nid;
        e["port"] = in.port;
        e["bound"] = ix.bound_to[nid].empty() ? json(nullptr) : json(ix.leafRef(ix.bound_to[nid][0]));
        inputs.push_back(std::move(e));
    });
    o["inputs"] = std::move(inputs);
    o["payload"] = payloadJson(n);
    o["name"] = n.name.empty() ? json(nullptr) : json(n.name);
    o["instance_path"] = n.instance_path.empty() ? json(nullptr) : json(n.instance_path);
    o["loc"] = locJson(n.loc);
    json bound = json::array();
    for (const auto& b : ix.bound_to[id]) bound.push_back(ix.leafRef(b));
    o["bound_to"] = std::move(bound);
    return o;
}

json showInst(const Index& ix, int id) {
    const Inst& in = ix.insts[id];
    const mate::Module& m = *in.mod;
    json o = json::object();
    o["ref"] = "inst:" + in.path;
    o["kind"] = "inst";
    o["module"] = m.name;
    o["instance_name"] = id == 0 ? json(nullptr) : json(m.instance_name);
    o["external"] = m.external;
    json params = json::array(), locals = json::array();
    for (int i = in.obj_begin; i < in.obj_end; ++i) {
        const Obj& ob = ix.objs[i];
        if (ob.kind != Kind::Param) continue;
        (ob.is_localparam ? locals : params).push_back(paramRow(ob));
    }
    o["parameters"] = std::move(params);
    o["localparams"] = std::move(locals);
    json children = json::array();
    for (int c : in.children) children.push_back("inst:" + ix.insts[c].path);
    o["children"] = std::move(children);
    json ifaces = json::array();
    auto anchorRef = [&](const mate::LangMetaAnchor& a) -> std::string {
        std::string path = ix.insts[0].path;
        if (!a.module_path.empty()) path += "." + a.module_path;
        const std::string tail = "/" + a.name;
        if (a.entity == "param") {
            if (ix.exact.count("param:" + path + tail)) return "param:" + path + tail;
        } else {
            for (const char* k : {"port:", "sig:"}) {
                if (ix.exact.count(k + path + tail)) return k + path + tail;
            }
        }
        throw IRError("lang_metadata anchor not found: " + path + tail);
    };
    for (const auto& rec : ix.ir.lang_metadata.records) {
        if (rec.bindings.empty() || rec.bindings[0].anchor.module_path != in.rel_path) continue;
        json r = json::object();
        r["kind"] = rec.kind;
        r["name"] = rec.name;
        json attrs = json::object();
        for (const auto& [k, v] : rec.attrs) attrs[k] = v;
        r["attrs"] = std::move(attrs);
        json bs = json::array();
        for (const auto& b : rec.bindings) bs.push_back(json{{"role", b.role}, {"ref", anchorRef(b.anchor)}});
        r["bindings"] = std::move(bs);
        ifaces.push_back(std::move(r));
    }
    o["interfaces"] = std::move(ifaces);
    o["loc"] = locJson(m.instance_loc);
    return o;
}

json showObject(const Index& ix, const Target& t) {
    const Obj& ob = ix.objs[t.obj];
    json o = json::object();
    o["ref"] = targetRef(ix, t);
    o["kind"] = kindName(ob.kind);
    switch (ob.kind) {
        case Kind::Port:
        case Kind::Sig:
            if (ob.kind == Kind::Port) o["direction"] = ob.mn->role == mate::ModuleNodeRole::Input ? "in" : "out";
            o["type"] = typeJson(ob.mn->type);
            o["domain"] = domainString(ob.mn->sync_type);
            o["leaves"] = leavesJson(ix, ob, t.leaf);
            o["loc"] = locJson(objLoc(ob));
            break;
        case Kind::Flop: {
            const mate::FlopInfo& f = *ob.flop;
            checkClockId(ix, f.clock_domain, ob.ref);
            for (auto r : f.reset_domains.ids) checkResetId(ix, r, ob.ref);
            o["type"] = typeJson(f.type);
            o["clock"] = clockObj(ix, f.clock_domain.value);
            o["reset"] = resetsJson(f.reset_domains, [&](uint32_t id) { return resetObj(ix, id); });
            o["reset_value"] = f.reset_value ? bvJson(*f.reset_value) : json(nullptr);
            json iv = json::array();
            for (const auto& v : f.initial_values) iv.push_back(bvJson(v));
            o["initial_values"] = std::move(iv);
            o["synchronizer"] = synchronizerJson(f.synchronizer);
            o["leaves"] = leavesJson(ix, ob, t.leaf);
            o["loc"] = locJson(f.loc);
            break;
        }
        case Kind::Param:
            o["class"] = ob.is_localparam ? "localparam" : "parameter";
            o["type"] = typeJson(ob.param->type);
            o["value"] = constantJson(ob.param->value);
            break;
        default: break;
    }
    if (t.bits) o["bits"] = json::array({t.bits->first, t.bits->second});
    return o;
}

CmdResult cmdShow(const Index& ix, const Args& a) {
    needPos(a, "show", 1);
    const Target t = resolveRef(ix, a.pos[0]);
    json result;
    switch (t.kind) {
        case Kind::Inst: result = showInst(ix, t.id); break;
        case Kind::Node: result = showNode(ix, t.id); break;
        case Kind::Clock: {
            const auto& c = ix.ir.clocks[t.id];
            result = json::object();
            result["ref"] = clockRef(t.id);
            result["kind"] = "clock";
            result["display_name"] = c.display_name;
            result["edge"] = edgeString(c.edge);
            result["source"] = sourceJson(c.source);
            result["derived_from"] = c.derived_from ? json(clockRef(c.derived_from->value)) : json(nullptr);
            result["root"] = clockRef(static_cast<uint32_t>(rootOf(ix, t.id)));
            break;
        }
        case Kind::Reset: {
            const auto& r = ix.ir.resets[t.id];
            result = json::object();
            result["ref"] = resetRef(t.id);
            result["kind"] = "reset";
            result["display_name"] = r.display_name;
            result["active_edge"] = edgeString(r.active_edge);
            result["source"] = sourceJson(r.source);
            break;
        }
        default: result = showObject(ix, t); break;
    }
    CmdResult r;
    r.query = json{{"cmd", "show"}, {"ref", a.pos[0]}};
    r.result = std::move(result);
    r.total = 1;
    return r;
}

// ---------------------------------------------------------------------------------------------
// commands

CmdResult cmdTree(const Index& ix, const Args& a) {
    needPos(a, "tree", 0);
    const int under = scopeArg(ix, a, "under");
    int depth = -1;
    if (a.has("depth")) {
        const std::string& d = a.get("depth");
        if (d.empty() || !std::all_of(d.begin(), d.end(), ::isdigit) || d.size() > 6) throw UsageError("--depth: expected a non-negative integer");
        depth = std::stoi(d);
    }
    std::vector<json> rows;
    const auto [lo, hi] = ix.subtree(under);
    const int base = ix.insts[under].depth;
    for (int i = lo; i < hi; ++i) {
        const Inst& in = ix.insts[i];
        const int rel = in.depth - base;
        if (depth >= 0 && rel > depth) continue;
        json row = json::object();
        row["ref"] = "inst:" + in.path;
        row["module"] = in.mod->name;
        row["depth"] = rel;
        row["external"] = in.mod->external;
        row["children"] = in.children.size();
        rows.push_back(std::move(row));
    }
    json q = json::object();
    q["cmd"] = "tree";
    q["under"] = "inst:" + ix.insts[under].path;
    q["depth"] = depth >= 0 ? json(depth) : json(nullptr);
    return finish(std::move(q), std::move(rows), a);
}

CmdResult cmdFind(const Index& ix, const Args& a) {
    needPos(a, "find", 1);
    std::optional<Kind> kind;
    if (a.has("kind")) {
        Kind k;
        const std::string& s = a.get("kind");
        if (!parseKind(s, k) || k == Kind::Clock || k == Kind::Reset || k == Kind::Node) {
            throw UsageError("--kind: expected inst|port|sig|flop|param");
        }
        kind = k;
    }
    std::vector<json> rows;
    for (const Target& t : matchRefs(ix, a.pos[0], kind)) {
        json row = json::object();
        row["ref"] = targetRef(ix, t);
        row["kind"] = kindName(t.kind);
        if (t.kind == Kind::Inst) row["module"] = ix.insts[t.id].mod->name;
        rows.push_back(std::move(row));
    }
    json q = json::object();
    q["cmd"] = "find";
    q["glob"] = a.pos[0];
    q["kind"] = kind ? json(kindName(*kind)) : json(nullptr);
    return finish(std::move(q), std::move(rows), a);
}

CmdResult cmdFlops(const Index& ix, const Args& a) {
    needPos(a, "flops", 0);
    const int under = scopeArg(ix, a, "under");
    std::optional<int> clock, reset;
    if (a.has("clock")) clock = resolveClockArg(ix, a.get("clock"));
    if (a.has("reset")) reset = resolveResetArg(ix, a.get("reset"));
    const bool no_reset = a.flag.count("no-reset") != 0;
    if (reset && no_reset) throw UsageError("--reset and --no-reset are mutually exclusive");
    const bool syncs = a.flag.count("synchronizers") != 0;
    std::vector<std::string> group;
    if (a.has("group-by")) {
        const std::string& s = a.get("group-by");
        size_t pos = 0;
        while (pos <= s.size()) {
            const auto comma = s.find(',', pos);
            std::string key = s.substr(pos, comma == std::string::npos ? comma : comma - pos);
            if (key != "clock" && key != "reset" && key != "inst") throw UsageError("--group-by: expected a comma list of clock,reset,inst");
            if (std::find(group.begin(), group.end(), key) != group.end()) throw UsageError("--group-by: duplicate key " + key);
            group.push_back(key);
            if (comma == std::string::npos) break;
            pos = comma + 1;
        }
    }
    const auto [lo, hi] = ix.subtree(under);
    std::vector<const Obj*> sel;
    for (int i = lo; i < hi; ++i) {
        const Inst& in = ix.insts[i];
        for (int o = in.obj_begin; o < in.obj_end; ++o) {
            const Obj& ob = ix.objs[o];
            if (ob.kind != Kind::Flop) continue;
            const mate::FlopInfo& f = *ob.flop;
            checkClockId(ix, f.clock_domain, ob.ref);
            if (clock && static_cast<int>(f.clock_domain.value) != *clock) continue;
            if (reset && !f.reset_domains.contains(mate::ResetId{static_cast<uint32_t>(*reset)})) continue;
            if (no_reset && !f.reset_domains.empty()) continue;
            if (syncs && !f.synchronizer) continue;
            sel.push_back(&ob);
        }
    }
    json q = json::object();
    q["cmd"] = "flops";
    q["under"] = "inst:" + ix.insts[under].path;
    q["clock"] = clock ? json(clockRef(static_cast<uint32_t>(*clock))) : json(nullptr);
    q["reset"] = reset ? json(resetRef(static_cast<uint32_t>(*reset))) : json(nullptr);
    q["no_reset"] = no_reset;
    q["synchronizers"] = syncs;
    q["group_by"] = group;

    if (group.empty()) {
        std::vector<json> rows;
        for (const Obj* o : sel) rows.push_back(flopRow(ix, *o, true, true));
        return finish(std::move(q), std::move(rows), a);
    }

    auto keyOf = [&](const Obj* o) {
        std::vector<long> k;
        for (const auto& g : group) {
            if (g == "clock") k.push_back(o->flop->clock_domain.value);
            else if (g == "reset") k.push_back(o->flop->reset_domains.empty() ? long(1) << 40 : long(o->flop->reset_domains.ids[0].value));
            else k.push_back(o->inst);
        }
        return k;
    };
    std::stable_sort(sel.begin(), sel.end(), [&](const Obj* x, const Obj* y) { return keyOf(x) < keyOf(y); });
    const size_t total = sel.size();
    const size_t start = std::min(a.offset, total);
    const size_t end = std::min(total, start + a.limit);
    const bool has_clock = std::find(group.begin(), group.end(), "clock") != group.end();
    const bool has_reset = std::find(group.begin(), group.end(), "reset") != group.end();
    json groups = json::array();
    for (size_t i = start; i < end; ++i) {
        const Obj* o = sel[i];
        if (groups.empty() || keyOf(sel[i - 1]) != keyOf(o) || i == start) {
            json g = json::object();
            for (const auto& key : group) {
                if (key == "clock") g["clock"] = clockObj(ix, o->flop->clock_domain.value);
                else if (key == "reset") g["reset"] = resetsJson(o->flop->reset_domains, [&](uint32_t id) { return resetObj(ix, id); });
                else g["inst"] = "inst:" + ix.insts[o->inst].path;
            }
            g["flops"] = json::array();
            groups.push_back(std::move(g));
        }
        groups.back()["flops"].push_back(flopRow(ix, *o, !has_clock, !has_reset));
    }
    CmdResult r;
    r.query = std::move(q);
    r.result = std::move(groups);
    r.total = total;
    r.truncated = end < total;
    return r;
}

CmdResult cmdPorts(const Index& ix, const Args& a, bool ports) {
    const std::string cmd = ports ? "ports" : "signals";
    needPos(a, cmd, 1);
    const int inst = resolveInst(ix, a.pos[0]);
    std::optional<DomainFilter> dom;
    if (a.has("domain")) dom = DomainFilter::parse(a.get("domain"));
    std::optional<bool> want_in;
    if (ports && a.has("dir")) {
        const std::string& d = a.get("dir");
        if (d != "in" && d != "out") throw UsageError("--dir: expected in|out");
        want_in = d == "in";
    }
    std::vector<json> rows;
    const Inst& in = ix.insts[inst];
    for (int o = in.obj_begin; o < in.obj_end; ++o) {
        const Obj& ob = ix.objs[o];
        if (ob.kind != (ports ? Kind::Port : Kind::Sig)) continue;
        if (want_in && (ob.mn->role == mate::ModuleNodeRole::Input) != *want_in) continue;
        if (dom && !dom->matches(ob.mn->sync_type)) continue;
        rows.push_back(portRow(ix, ob));
    }
    json q = json::object();
    q["cmd"] = cmd;
    q["inst"] = "inst:" + in.path;
    if (ports) q["dir"] = want_in ? json(*want_in ? "in" : "out") : json(nullptr);
    q["domain"] = dom ? json(dom->text) : json(nullptr);
    return finish(std::move(q), std::move(rows), a);
}

CmdResult cmdParams(const Index& ix, const Args& a) {
    needPos(a, "params", 1);
    const int inst = resolveInst(ix, a.pos[0]);
    std::vector<json> rows;
    const Inst& in = ix.insts[inst];
    for (int o = in.obj_begin; o < in.obj_end; ++o) {
        if (ix.objs[o].kind == Kind::Param) rows.push_back(paramRow(ix.objs[o]));
    }
    return finish(json{{"cmd", "params"}, {"inst", "inst:" + in.path}}, std::move(rows), a);
}

// clocks / resets: registry entries used under the scope.
CmdResult cmdRegistry(const Index& ix, const Args& a, bool clocks) {
    const std::string cmd = clocks ? "clocks" : "resets";
    needPos(a, cmd, 0);
    const int under = scopeArg(ix, a, "under");
    const size_t n = clocks ? ix.ir.clocks.size() : ix.ir.resets.size();
    std::vector<size_t> flops(n, 0), nodes(n, 0);
    auto bumpNode = [&](const mate::SyncType& st, const std::string& what) {
        using namespace mate;
        if (const auto* s = std::get_if<SyncSignal>(&st)) {
            if (clocks) {
                checkClockId(ix, s->clock_domain, what);
                ++nodes[s->clock_domain.value];
            } else {
                for (auto r : s->reset_domains.ids) {
                    checkResetId(ix, r, what);
                    ++nodes[r.value];
                }
            }
        } else if (const auto* c = std::get_if<ClockSignal>(&st)) {
            if (clocks) {
                checkClockId(ix, c->clock_domain, what);
                ++nodes[c->clock_domain.value];
            }
        } else if (const auto* r = std::get_if<ResetSignal>(&st)) {
            if (!clocks) {
                checkResetId(ix, r->reset_domain, what);
                ++nodes[r->reset_domain.value];
            }
        }
    };
    const auto [lo, hi] = ix.subtree(under);
    for (int i = lo; i < hi; ++i) {
        const Inst& in = ix.insts[i];
        for (int o = in.obj_begin; o < in.obj_end; ++o) {
            const Obj& ob = ix.objs[o];
            if (ob.kind == Kind::Flop) {
                if (clocks) {
                    checkClockId(ix, ob.flop->clock_domain, ob.ref);
                    ++flops[ob.flop->clock_domain.value];
                } else {
                    for (auto r : ob.flop->reset_domains.ids) {
                        checkResetId(ix, r, ob.ref);
                        ++flops[r.value];
                    }
                }
            } else if (ob.kind == Kind::Port || ob.kind == Kind::Sig) {
                bumpNode(ob.mn->sync_type, ob.ref);
            }
        }
    }
    std::vector<json> rows;
    for (size_t id = 0; id < n; ++id) {
        if (!flops[id] && !nodes[id]) continue;
        json row = json::object();
        if (clocks) {
            const auto& c = ix.ir.clocks[id];
            row["ref"] = clockRef(static_cast<uint32_t>(id));
            row["display_name"] = c.display_name;
            row["edge"] = edgeString(c.edge);
            row["root"] = clockRef(static_cast<uint32_t>(rootOf(ix, static_cast<int>(id))));
            row["derived_from"] = c.derived_from ? json(clockRef(c.derived_from->value)) : json(nullptr);
            row["source"] = sourceJson(c.source);
        } else {
            const auto& r = ix.ir.resets[id];
            row["ref"] = resetRef(static_cast<uint32_t>(id));
            row["display_name"] = r.display_name;
            row["active_edge"] = edgeString(r.active_edge);
            row["source"] = sourceJson(r.source);
        }
        row["flops"] = flops[id];
        row["nodes"] = nodes[id];
        rows.push_back(std::move(row));
    }
    return finish(json{{"cmd", cmd}, {"under", "inst:" + ix.insts[under].path}}, std::move(rows), a);
}

struct Counts {
    size_t instances = 0, external = 0, inputs = 0, outputs = 0, signals = 0, flops = 0, flop_bits = 0,
           synchronizers = 0, parameters = 0, localparams = 0;

    void addInst(const Index& ix, int i) {
        const Inst& in = ix.insts[i];
        ++instances;
        if (in.mod->external) ++external;
        for (int o = in.obj_begin; o < in.obj_end; ++o) {
            const Obj& ob = ix.objs[o];
            switch (ob.kind) {
                case Kind::Port: ++(ob.mn->role == mate::ModuleNodeRole::Input ? inputs : outputs); break;
                case Kind::Sig: ++signals; break;
                case Kind::Flop:
                    ++flops;
                    for (const auto& l : ob.leaves) flop_bits += static_cast<size_t>(l.width);
                    if (ob.flop->synchronizer) ++synchronizers;
                    break;
                case Kind::Param: ++(ob.is_localparam ? localparams : parameters); break;
                default: break;
            }
        }
    }

    void fill(json& row, bool with_instances) const {
        if (with_instances) {
            row["instances"] = instances;
            row["external_instances"] = external;
        }
        row["inputs"] = inputs;
        row["outputs"] = outputs;
        row["signals"] = signals;
        row["flops"] = flops;
        row["flop_bits"] = flop_bits;
        row["synchronizers"] = synchronizers;
        row["parameters"] = parameters;
        row["localparams"] = localparams;
    }
};

CmdResult cmdStats(const Index& ix, const Args& a) {
    needPos(a, "stats", 0);
    const int under = scopeArg(ix, a, "under");
    std::string group;
    if (a.has("group-by")) {
        group = a.get("group-by");
        if (group != "inst" && group != "module" && group != "clock") throw UsageError("--group-by: expected inst|module|clock");
    }
    const auto [lo, hi] = ix.subtree(under);
    std::vector<json> rows;
    if (group.empty()) {
        Counts c;
        for (int i = lo; i < hi; ++i) c.addInst(ix, i);
        json row = json::object();
        row["scope"] = "inst:" + ix.insts[under].path;
        c.fill(row, true);
        rows.push_back(std::move(row));
    } else if (group == "inst") {
        for (int i = lo; i < hi; ++i) {
            Counts c;
            c.addInst(ix, i);
            json row = json::object();
            row["ref"] = "inst:" + ix.insts[i].path;
            row["module"] = ix.insts[i].mod->name;
            row["children"] = ix.insts[i].children.size();
            c.fill(row, false);
            rows.push_back(std::move(row));
        }
    } else if (group == "module") {
        std::vector<std::string> order;
        std::map<std::string, Counts> by;
        for (int i = lo; i < hi; ++i) {
            const std::string& m = ix.insts[i].mod->name;
            if (!by.count(m)) order.push_back(m);
            by[m].addInst(ix, i);
        }
        for (const auto& m : order) {
            json row = json::object();
            row["module"] = m;
            by[m].fill(row, true);
            rows.push_back(std::move(row));
        }
    } else {
        struct C { size_t flops = 0, bits = 0, syncs = 0; };
        std::map<uint32_t, C> by;
        for (int i = lo; i < hi; ++i) {
            const Inst& in = ix.insts[i];
            for (int o = in.obj_begin; o < in.obj_end; ++o) {
                const Obj& ob = ix.objs[o];
                if (ob.kind != Kind::Flop) continue;
                checkClockId(ix, ob.flop->clock_domain, ob.ref);
                C& c = by[ob.flop->clock_domain.value];
                ++c.flops;
                for (const auto& l : ob.leaves) c.bits += static_cast<size_t>(l.width);
                if (ob.flop->synchronizer) ++c.syncs;
            }
        }
        for (const auto& [id, c] : by) {
            json row = json::object();
            row["clock"] = clockObj(ix, id);
            row["flops"] = c.flops;
            row["flop_bits"] = c.bits;
            row["synchronizers"] = c.syncs;
            rows.push_back(std::move(row));
        }
    }
    json q = json::object();
    q["cmd"] = "stats";
    q["under"] = "inst:" + ix.insts[under].path;
    q["group_by"] = group.empty() ? json(nullptr) : json(group);
    return finish(std::move(q), std::move(rows), a);
}

} // namespace

bool isObjectCommand(const std::string& cmd) {
    static const std::set<std::string> cmds = {"tree", "show", "find", "flops", "ports",
                                               "signals", "params", "clocks", "resets", "stats"};
    return cmds.count(cmd) != 0;
}

CmdResult runObjectCommand(const Index& ix, const std::string& cmd, const Args& a) {
    if (cmd == "tree") return cmdTree(ix, a);
    if (cmd == "show") return cmdShow(ix, a);
    if (cmd == "find") return cmdFind(ix, a);
    if (cmd == "flops") return cmdFlops(ix, a);
    if (cmd == "ports") return cmdPorts(ix, a, true);
    if (cmd == "signals") return cmdPorts(ix, a, false);
    if (cmd == "params") return cmdParams(ix, a);
    if (cmd == "clocks") return cmdRegistry(ix, a, true);
    if (cmd == "resets") return cmdRegistry(ix, a, false);
    if (cmd == "stats") return cmdStats(ix, a);
    throw UsageError("unknown command: " + cmd);
}

} // namespace mateq
