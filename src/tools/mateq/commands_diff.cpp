// diff <other.ir.json>: compares the loaded IR (a) with a second IR (b), pairing objects by ref.
//
// Conventions where the spec is silent:
//  - --what ports|flops|domains|cones (default: all four, in that order). Rows are listed for every
//    compared object with its status, plus objects present on one side only. The summary
//    (per section: compared, identical, differs, only_in_a, only_in_b) counts everything.
//  - Rows: a's objects in a's total order, then the objects only in b in b's order. status is
//    "identical" / "differs" / "only in a" / "only in b"; for cones "identical canonical cone" / "differs".
//  - --under INST filters both sides by instance path (INST is resolved in a, or in b when a does not
//    have it); a ref pairs only with the same ref, so a renamed top module pairs nothing.
//  - ports: direction, type, leaf names/widths. flops: type, reset_value, initial_values, synchronizer
//    (origin), leaf names/widths. domains: the stored domain of every port, internal signal and flop,
//    with clocks and resets named by display name and edge (registry ids are not compared: they may
//    shift between revisions). Locs are never compared.
//  - cones: one per flop d leaf and per output-port leaf of every instance. The canonical form is the
//    operand DAG down to its leaves, hashed (SHA-256): leaves (flop q, top input, or any bound node without
//    operands) by ref and width, other nodes by op, width, payload (SLICE bit_indices, MUX keys per arm,
//    CONST bits) and their operands in order. SIGNAL/OUTPUT wires are transparent (their names are not part
//    of the cone); no commutativity or algebra. Rows carry the first 16 hex digits of each side's hash.
//  - The envelope's "other_ir" carries the second IR's identity (sha256, format_version, mate_version, top).
//    An unreadable or invalid second IR is exit 3, prefixed "other IR:".

#include "tools/mateq/commands.h"
#include "tools/mateq/loader.h"
#include "tools/mateq/path_report.h"
#include "tools/mateq/refs.h"
#include "tools/mateq/sha256.h"
#include "tools/mateq/traversal.h"

#include <algorithm>
#include <format>
#include <map>
#include <set>

namespace mateq {
namespace {

using mate::DFGOp;

std::string clockName(const Index& ix, mate::ClockId id) {
    if (id == mate::InvalidClockId) return "none";
    if (id.value >= ix.ir.clocks.size()) throw IRError("clock id outside the registry");
    const auto& c = ix.ir.clocks[id.value];
    return c.display_name + "/" + edgeString(c.edge);
}

std::string resetName(const Index& ix, mate::ResetId id) {
    if (id == mate::InvalidResetId) return "none";
    if (id.value >= ix.ir.resets.size()) throw IRError("reset id outside the registry");
    const auto& r = ix.ir.resets[id.value];
    return r.display_name + "/" + edgeString(r.active_edge);
}

std::string resetSetName(const Index& ix, const mate::ResetDomains& rd) {
    std::vector<std::string> names;
    for (auto r : rd.ids) names.push_back(resetName(ix, r));
    std::sort(names.begin(), names.end());
    std::string out;
    for (size_t i = 0; i < names.size(); ++i) out += (i ? "+" : "") + names[i];
    return out;
}

std::string domainNamed(const Index& ix, const mate::SyncType& sync) {
    using namespace mate;
    if (const auto* s = std::get_if<SyncSignal>(&sync)) {
        std::string out = "sync(clock:" + clockName(ix, s->clock_domain);
        if (!s->reset_domains.empty()) out += ",reset:" + resetSetName(ix, s->reset_domains);
        return out + ")";
    }
    if (const auto* c = std::get_if<ClockSignal>(&sync)) return "clock(clock:" + clockName(ix, c->clock_domain) + ")";
    if (const auto* r = std::get_if<ResetSignal>(&sync)) return "reset(reset:" + resetName(ix, r->reset_domain) + ")";
    if (std::holds_alternative<AsyncSignal>(sync)) return "async";
    return "static";
}

enum class What { Ports, Flops, Domains, Cones };
const char* whatName(What w) {
    switch (w) {
        case What::Ports: return "ports";
        case What::Flops: return "flops";
        case What::Domains: return "domains";
        case What::Cones: return "cones";
    }
    return "?";
}

json leavesAttr(const Obj& o) {
    json arr = json::array();
    for (const auto& l : o.leaves) arr.push_back(json::array({l.name, l.width}));
    return arr;
}

json attrsOf(const Index& ix, const Obj& o, What w) {
    json a = json::object();
    if (w == What::Ports) {
        a["direction"] = o.mn->role == mate::ModuleNodeRole::Input ? "in" : "out";
        a["type"] = typeJson(o.mn->type);
        a["leaves"] = leavesAttr(o);
    } else if (w == What::Flops) {
        const mate::FlopInfo& f = *o.flop;
        a["type"] = typeJson(f.type);
        a["reset_value"] = f.reset_value ? bvJson(*f.reset_value) : json(nullptr);
        json iv = json::array();
        for (const auto& v : f.initial_values) iv.push_back(bvJson(v));
        a["initial_values"] = std::move(iv);
        a["synchronizer"] = !f.synchronizer ? json(nullptr)
                            : json(*f.synchronizer == mate::SynchronizerOrigin::CdcYaml ? "cdc_yaml" : "inferred");
        a["leaves"] = leavesAttr(o);
    } else {
        if (o.kind == Kind::Flop) {
            mate::SyncSignal s;
            s.clock_domain = o.flop->clock_domain;
            s.reset_domains = o.flop->reset_domains;
            a["domain"] = domainNamed(ix, s);
        } else {
            a["domain"] = domainNamed(ix, o.mn->sync_type);
        }
    }
    return a;
}

struct Section {
    size_t compared = 0, identical = 0, differs = 0, only_a = 0, only_b = 0;
    json toJson() const {
        json o = json::object();
        o["compared"] = compared;
        o["identical"] = identical;
        o["differs"] = differs;
        o["only_in_a"] = only_a;
        o["only_in_b"] = only_b;
        return o;
    }
};

bool inUnder(const std::string& under, const std::string& path) {
    return under.empty() || path == under || (path.size() > under.size() && path.starts_with(under) && path[under.size()] == '.');
}

// ---- canonical cone hashing

class ConeHasher {
public:
    explicit ConeHasher(const Index& ix) : ix_(ix), g_(ix), memo_(g_.size()) {
        for (const Inst& inst : ix.insts) {
            for (int oi = inst.obj_begin; oi < inst.obj_end; ++oi) {
                const Obj& o = ix.objs[oi];
                if (o.kind == Kind::Flop) {
                    for (const auto& l : o.leaves) leaves_.insert(ix.nodeId(l.node));
                } else if (o.kind == Kind::Port && o.inst == 0 && o.mn->role == mate::ModuleNodeRole::Input) {
                    for (const auto& l : o.leaves) leaves_.insert(ix.nodeId(l.node));
                }
            }
        }
    }

    const std::string& hash(int root) {
        struct Fr { int node; int next; };
        std::vector<Fr> st{{root, 0}};
        while (!st.empty()) {
            Fr& fr = st.back();
            const int n = fr.node;
            if (!memo_[n].empty()) {
                st.pop_back();
                continue;
            }
            const int nin = terminal(n) ? 0 : g_.numInputs(n);
            if (fr.next < nin) {
                const int m = g_.inputOf(n, fr.next++);
                if (memo_[m].empty()) st.push_back({m, 0});
                continue;
            }
            memo_[n] = compute(n);
            st.pop_back();
        }
        return memo_[root];
    }

private:
    const Index& ix_;
    Graph g_;
    std::vector<std::string> memo_;
    std::set<int> leaves_;

    bool isLeaf(int n) const { return leaves_.count(n) || (g_.bound(n) && g_.numInputs(n) == 0 && !g_.isSource(n)); }
    bool terminal(int n) const { return g_.isSource(n) || isLeaf(n); }
    bool isAlias(int n) const {
        const DFGOp op = g_.op(n);
        return (op == DFGOp::SIGNAL || op == DFGOp::OUTPUT) && g_.numInputs(n) == 1;
    }

    std::string compute(int n) {
        const mate::DFGNode& node = *ix_.nodes[n];
        const int w = g_.width(n);
        if (g_.op(n) == DFGOp::CONST) return sha256Hex(std::format("C|{}|{}", w, node.constValue().toHexString()));
        if (g_.op(n) == DFGOp::X) return sha256Hex(std::format("X|{}", w));
        if (isLeaf(n)) return sha256Hex(std::format("L|{}|{}", nodeRef(ix_, n), w));
        if (isAlias(n)) return memo_[g_.inputOf(n, 0)];
        std::string s = std::format("O|{}|{}", mate::to_string(g_.op(n)), w);
        if (g_.op(n) == DFGOp::SLICE) {
            s += "|bits";
            for (auto i : node.sliceIndices()) s += "," + std::to_string(i);
        } else if (g_.op(n) == DFGOp::MUX) {
            s += "|mux";
            for (size_t a = 0; a < node.muxArmCount(); ++a) {
                s += "|arm";
                for (const auto& k : node.muxArmKeys(a)) s += std::format(",{}/{}", k.value.toHexString(), k.mask.toHexString());
            }
            s += node.muxDefault() ? "|default" : "|nodefault";
        }
        s += "|in";
        for (int i = 0; i < g_.numInputs(n); ++i) s += "," + memo_[g_.inputOf(n, i)];
        return sha256Hex(s);
    }
};

struct ConeEntry {
    std::string ref;
    int node;
};

std::vector<ConeEntry> coneRoots(const Index& ix, const std::string& under) {
    std::vector<ConeEntry> out;
    for (const Inst& inst : ix.insts) {
        if (!inUnder(under, inst.path)) continue;
        for (int oi = inst.obj_begin; oi < inst.obj_end; ++oi) {
            const Obj& o = ix.objs[oi];
            if (o.kind == Kind::Flop) {
                for (size_t li = 0; li < o.leaves.size(); ++li) {
                    out.push_back({ix.leafRef({oi, static_cast<int>(li), 'd'}), ix.nodeId(o.leaves[li].d_node)});
                }
            } else if (o.kind == Kind::Port && o.mn->role == mate::ModuleNodeRole::Output) {
                for (size_t li = 0; li < o.leaves.size(); ++li) {
                    out.push_back({ix.leafRef({oi, static_cast<int>(li), 0}), ix.nodeId(o.leaves[li].node)});
                }
            }
        }
    }
    return out;
}

} // namespace

CmdResult cmdDiff(const Index& ix, const Args& a) {
    Loaded other;
    try {
        other = loadIR(a.pos[0]);
    } catch (const IRError& e) {
        throw IRError(std::string("other IR: ") + e.what());
    }
    const Index& bx = *other.ix;

    std::vector<What> whats = {What::Ports, What::Flops, What::Domains, What::Cones};
    if (a.has("what")) {
        const std::string& w = a.get("what");
        if (w == "ports") whats = {What::Ports};
        else if (w == "flops") whats = {What::Flops};
        else if (w == "domains") whats = {What::Domains};
        else if (w == "cones") whats = {What::Cones};
        else throw UsageError("--what: expected cones|ports|domains|flops");
    }

    std::string under;
    if (a.has("under")) {
        try {
            under = ix.insts[resolveInst(ix, a.get("under"))].path;
        } catch (const UsageError&) {
            try {
                under = bx.insts[resolveInst(bx, a.get("under"))].path;
            } catch (const UsageError&) {
                throw UsageError("--under " + a.get("under") + ": not an instance of either IR");
            }
        }
    }

    std::vector<json> rows;
    json summary = json::object();
    auto row = [&](What w, const std::string& ref, const char* status) {
        json r = json::object();
        r["what"] = whatName(w);
        r["ref"] = ref;
        r["status"] = status;
        return r;
    };

    for (What w : whats) {
        Section sec;
        if (w != What::Cones) {
            auto collect = [&](const Index& x) {
                std::vector<const Obj*> list;
                for (const Inst& inst : x.insts) {
                    if (!inUnder(under, inst.path)) continue;
                    for (int oi = inst.obj_begin; oi < inst.obj_end; ++oi) {
                        const Obj& o = x.objs[oi];
                        const bool take = w == What::Ports ? o.kind == Kind::Port
                                          : w == What::Flops ? o.kind == Kind::Flop
                                                             : (o.kind == Kind::Port || o.kind == Kind::Sig || o.kind == Kind::Flop);
                        if (take) list.push_back(&o);
                    }
                }
                return list;
            };
            const auto la = collect(ix), lb = collect(bx);
            std::map<std::string, const Obj*> mb;
            for (const Obj* o : lb) mb.emplace(o->ref, o);
            std::set<std::string> seen;
            for (const Obj* o : la) {
                auto it = mb.find(o->ref);
                if (it == mb.end()) {
                    ++sec.only_a;
                    rows.push_back(row(w, o->ref, "only in a"));
                    continue;
                }
                seen.insert(o->ref);
                ++sec.compared;
                const json aa = attrsOf(ix, *o, w), bb = attrsOf(bx, *it->second, w);
                json changes = json::array();
                for (const auto& [k, v] : aa.items()) {
                    if (v != bb[k]) changes.push_back(json{{"field", k}, {"a", v}, {"b", bb[k]}});
                }
                if (changes.empty()) {
                    ++sec.identical;
                    rows.push_back(row(w, o->ref, "identical"));
                } else {
                    ++sec.differs;
                    json r = row(w, o->ref, "differs");
                    r["changes"] = std::move(changes);
                    rows.push_back(std::move(r));
                }
            }
            for (const Obj* o : lb) {
                if (seen.count(o->ref)) continue;
                ++sec.only_b;
                rows.push_back(row(w, o->ref, "only in b"));
            }
        } else {
            const auto ra = coneRoots(ix, under), rb = coneRoots(bx, under);
            ConeHasher ha(ix), hb(bx);
            std::map<std::string, int> mb;
            for (const auto& e : rb) mb.emplace(e.ref, e.node);
            std::set<std::string> seen;
            for (const auto& e : ra) {
                auto it = mb.find(e.ref);
                if (it == mb.end()) {
                    ++sec.only_a;
                    rows.push_back(row(w, e.ref, "only in a"));
                    continue;
                }
                seen.insert(e.ref);
                ++sec.compared;
                const std::string& h1 = ha.hash(e.node);
                const std::string& h2 = hb.hash(it->second);
                if (h1 == h2) {
                    ++sec.identical;
                    rows.push_back(row(w, e.ref, "identical canonical cone"));
                } else {
                    ++sec.differs;
                    json r = row(w, e.ref, "differs");
                    r["a"] = h1.substr(0, 16);
                    r["b"] = h2.substr(0, 16);
                    rows.push_back(std::move(r));
                }
            }
            for (const auto& e : rb) {
                if (seen.count(e.ref)) continue;
                ++sec.only_b;
                rows.push_back(row(w, e.ref, "only in b"));
            }
        }
        summary[whatName(w)] = sec.toJson();
    }

    json q = json::object();
    q["cmd"] = "diff";
    q["under"] = under.empty() ? json(nullptr) : json("inst:" + under);
    json wl = json::array();
    for (What w : whats) wl.push_back(whatName(w));
    q["what"] = std::move(wl);
    CmdResult r = pageRows(std::move(q), std::move(rows), a);
    json result = json::object();
    result["summary"] = std::move(summary);
    result["rows"] = std::move(r.result);
    r.result = std::move(result);
    json oi = json::object();
    oi["sha256"] = other.sha256;
    oi["format_version"] = other.format_version;
    oi["mate_version"] = other.mate_version;
    oi["top"] = other.top;
    r.other_ir = std::move(oi);
    return r;
}

} // namespace mateq
