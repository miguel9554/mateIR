// Domain-indexed traversals and graph facts: crossings reset-crossings unused const comb-io
// (docs/mateq_spec.md). Conventions where the spec is silent:
//  - crossings / reset-crossings: --under selects the DESTINATION flops (their d cones are walked);
//    sources are found anywhere in the flat design. Sources are flop q's and top input ports (plus any
//    other bound node without logic inputs, e.g. a black-box output port), taken with their stored
//    domain. Rows are one per (destination leaf, source leaf, DFG path): path facts are per path.
//  - A flop source has the domain sync(clock = its clock_domain, its reset set). A port / signal
//    source has its stored sync_type. Sync sources cross when clocksSynchronous is false, async
//    sources always cross, static sources are skipped. A clock(k)/reset(r)-kind source has no
//    sync clock, so it crosses and is reported with its stored domain (the compiler rejects such a
//    signal in logic but allows it straight into a synchronizer d, e.g. axi_spi_slave spi_cs).
//  - crossings --from / --to compare registry clock ids exactly (not roots); --from CLK never
//    matches async, clock- or reset-kind sources. reset-crossings --from / --to take a reset id/name; a flop matches when
//    its reset set contains it; "none" matches the empty set (both sides).
//  - reset-crossings reports every combinational flop-to-flop pair whose reset sets differ,
//    including a source without reset feeding a destination with one (literal spec reading).
//  - unused: word-level. Sinks are every top output leaf, every flop d (direct) or the d of live
//    flops (--transitive), and the input ports of external (black-box) instances, whose bodies are not
//    stored. A node is reached when it is an operand, at any depth, of a sink; an object is used when
//    one of its leaves (a flop: its q) is reached. Top outputs are sinks and never reported. Objects
//    with a clock or reset domain are consumed by flop clocking, which the DFG does not represent;
//    they are not judged. A flop that feeds only itself is used (direct) and unused (--transitive).
//  - const: ports and internal signals whose stored sync_type is static.
//  - comb-io: one row per (input port leaf, output port leaf) of INST connected through DFG logic
//    that crosses no flop; a feed-through (output bound straight to an input) counts. External
//    instances are rejected: no logic is stored for them.

#include "tools/mateq/commands.h"
#include "tools/mateq/path_report.h"
#include "tools/mateq/refs.h"
#include "tools/mateq/traversal.h"

#include "mateir/domains.h"

#include <algorithm>
#include <format>
#include <map>
#include <optional>
#include <set>
#include <unordered_set>

namespace mateq {
namespace {

constexpr size_t kDefaultMax = 1000;

size_t maxOf(const Args& a) { return a.has("max") ? parseUInt("max", a.get("max"), 1) : kDefaultMax; }

std::string clockRef(uint32_t id) { return "clock:" + std::to_string(id); }
std::string resetRef(uint32_t id) { return "reset:" + std::to_string(id); }

void checkClock(const Index& ix, mate::ClockId id, const std::string& what) {
    if (id == mate::InvalidClockId || id.value >= ix.ir.clocks.size()) throw IRError(what + ": clock id outside the registry");
}

json resetsOf(const mate::ResetDomains& rd) {
    if (rd.empty()) return nullptr;
    if (rd.size() == 1) return resetRef(rd.ids[0].value);
    json arr = json::array();
    for (auto r : rd.ids) arr.push_back(resetRef(r.value));
    return arr;
}

json synchronizerOf(const std::optional<mate::SynchronizerOrigin>& s) {
    if (!s) return nullptr;
    json o = json::object();
    o["origin"] = *s == mate::SynchronizerOrigin::CdcYaml ? "cdc_yaml" : "inferred";
    return o;
}

std::optional<mate::SourceLoc> objLoc(const Obj& o) {
    if (o.kind == Kind::Flop) return o.flop->loc;
    if (!o.leaves.empty() && o.leaves[0].node) return o.leaves[0].node->loc;
    return std::nullopt;
}

mate::SyncType flopDomain(const mate::FlopInfo& f) {
    mate::SyncSignal s;
    s.clock_domain = f.clock_domain;
    s.reset_domains = f.reset_domains;
    return s;
}

// Scope leaves of the whole design: top input ports and every flop q.
std::unordered_set<int> designLeaves(const Index& ix) {
    std::unordered_set<int> s;
    for (const Inst& inst : ix.insts) {
        for (int oi = inst.obj_begin; oi < inst.obj_end; ++oi) {
            const Obj& o = ix.objs[oi];
            if (o.kind == Kind::Flop) {
                for (const auto& l : o.leaves) s.insert(ix.nodeId(l.node));
            } else if (o.kind == Kind::Port && o.inst == 0 && o.mn->role == mate::ModuleNodeRole::Input) {
                for (const auto& l : o.leaves) s.insert(ix.nodeId(l.node));
            }
        }
    }
    return s;
}

std::optional<int> parseResetFilter(const Index& ix, const Args& a, const std::string& name, bool& none) {
    none = false;
    if (!a.has(name)) return std::nullopt;
    if (a.get(name) == "none") {
        none = true;
        return std::nullopt;
    }
    return resolveResetArg(ix, a.get(name));
}

bool resetMatches(const mate::ResetDomains& rd, bool want_none, const std::optional<int>& want) {
    if (want_none) return rd.empty();
    return rd.contains(mate::ResetId{static_cast<uint32_t>(*want)});
}

struct Entry {
    int src_node = -1, dst_obj = -1, dst_leaf = 0, dst_node = -1;
    std::map<std::pair<int, int>, bool> pairs;  // (source bit, dest bit) -> conservative only
    std::string domain;                          // crossings: source domain string
    int src_obj = -1;                            // reset-crossings: source flop object
};
using EntryKey = std::pair<std::pair<int, int>, Key3>;

void addPair(Entry& e, int sbit, int dbit, bool cons) {
    auto [it, ins] = e.pairs.emplace(std::pair<int, int>{sbit, dbit}, cons);
    if (!ins && it->second && !cons) it->second = false;
}

std::vector<int> allBits(const Graph& g, int node, bool word) {
    if (word) return {0};
    std::vector<int> bits;
    for (int b = 0; b < g.width(node); ++b) bits.push_back(b);
    return bits;
}

// Expand an entry into one row per path; appends to rows. shape builds the row from the path facts.
template <class Shape>
void emitEntryRows(const Index& ix, const Graph& g, const Entry& e, const std::unordered_set<int>& leaves, bool word,
                   bool nodes, size_t& remaining, bool& max_reached, std::vector<json>& rows, Shape&& shape) {
    PathQuery q;
    q.from = e.src_node;
    q.to = e.dst_node;
    std::set<int> sb, db;
    for (const auto& [p, c] : e.pairs) {
        (void)c;
        sb.insert(p.first);
        db.insert(p.second);
    }
    q.from_bits.assign(sb.begin(), sb.end());
    q.to_bits.assign(db.begin(), db.end());
    q.word = word;
    q.stop = &leaves;
    q.max_paths = remaining;
    PathResult pr = enumeratePaths(g, q);
    if (pr.paths.empty() && !pr.truncated) {
        throw IRError(std::format("internal: no path from {} to {} although the cone walk reached it", nodeRef(ix, e.src_node),
                                  nodeRef(ix, e.dst_node)));
    }
    sortPaths(ix, g, pr.paths);
    for (const auto& p : pr.paths) rows.push_back(shape(pathObj(ix, g, p, word, nodes, false, nullptr, nullptr)));
    remaining -= std::min(remaining, pr.paths.size());
    if (pr.truncated) {
        max_reached = true;
        remaining = 0;
    }
}

int underInst(const Index& ix, const Args& a) { return a.has("under") ? resolveInst(ix, a.get("under")) : 0; }

// ---------------------------------------------------------------------------------------------
// crossings

CmdResult cmdCrossings(const Index& ix, const Args& a) {
    const Graph g(ix);
    const bool word = a.flag.count("word") != 0, nodes = a.flag.count("nodes") != 0;
    const size_t max = maxOf(a);
    const int under = underInst(ix, a);
    std::optional<int> from_clk, to_clk;
    if (a.has("from")) from_clk = resolveClockArg(ix, a.get("from"));
    if (a.has("to")) to_clk = resolveClockArg(ix, a.get("to"));
    const auto leaves = designLeaves(ix);
    BackWalk w;
    w.leaves = leaves;
    w.word = word;

    std::map<EntryKey, Entry> entries;
    const auto [ib, ie] = ix.subtree(under);
    for (int i = ib; i < ie; ++i) {
        for (int oi = ix.insts[i].obj_begin; oi < ix.insts[i].obj_end; ++oi) {
            const Obj& dst = ix.objs[oi];
            if (dst.kind != Kind::Flop) continue;
            checkClock(ix, dst.flop->clock_domain, dst.ref);
            if (to_clk && dst.flop->clock_domain.value != static_cast<uint32_t>(*to_clk)) continue;
            for (size_t li = 0; li < dst.leaves.size(); ++li) {
                const int dnode = ix.nodeId(dst.leaves[li].d_node);
                for (int bit : allBits(g, dnode, word)) {
                    std::unordered_map<uint64_t, bool> ends;
                    walkBack(g, w, dnode, bit, ends);
                    for (const auto& [key, cons] : ends) {
                        const int snode = static_cast<int>(key >> 32), sbit = static_cast<int>(key & 0xffffffffu);
                        const Key3 sk = nodeKey(ix, snode);
                        const BoundRef& b = ix.bound_to[snode][0];
                        const Obj& so = ix.objs[b.obj];
                        const mate::SyncType sync = so.kind == Kind::Flop ? flopDomain(*so.flop) : so.mn->sync_type;
                        std::optional<uint32_t> src_clock;
                        if (const auto* s = std::get_if<mate::SyncSignal>(&sync)) {
                            checkClock(ix, s->clock_domain, so.ref);
                            src_clock = s->clock_domain.value;
                            if (mate::clocksSynchronous(ix.ir.clocks, s->clock_domain, dst.flop->clock_domain)) continue;
                        } else if (std::holds_alternative<mate::AsyncSignal>(sync)) {
                            // always a crossing
                        } else if (std::holds_alternative<mate::StaticSignal>(sync)) {
                            continue;
                        } else {
                            // clock(k) / reset(r) kind: has no sync clock, so it is not synchronous with any flop.
                            // The compiler rejects such a signal in logic but allows it straight into a
                            // synchronizer d (axi_spi_slave spi_cs), so report it with its stored domain.
                        }
                        if (from_clk && (!src_clock || *src_clock != static_cast<uint32_t>(*from_clk))) continue;
                        Entry& e = entries[{{oi, static_cast<int>(li)}, sk}];
                        e.src_node = snode;
                        e.dst_obj = oi;
                        e.dst_leaf = static_cast<int>(li);
                        e.dst_node = dnode;
                        e.domain = domainString(sync);
                        addPair(e, sbit, bit, cons);
                    }
                }
            }
        }
    }

    std::vector<json> rows;
    size_t remaining = max;
    bool max_reached = false;
    for (const auto& [k, e] : entries) {
        (void)k;
        if (remaining == 0) {  // entries remain but the --max budget is spent
            max_reached = true;
            break;
        }
        const Obj& dst = ix.objs[e.dst_obj];
        emitEntryRows(ix, g, e, leaves, word, nodes, remaining, max_reached, rows, [&](json po) {
            json o = json::object();
            json from = json::object();
            from["ref"] = nodeRef(ix, e.src_node);
            from["domain"] = e.domain;
            json to = json::object();
            to["ref"] = ix.leafRef({e.dst_obj, e.dst_leaf, 'd'});
            to["clock"] = clockRef(dst.flop->clock_domain.value);
            o["from"] = std::move(from);
            o["to"] = std::move(to);
            o["bits"] = po["bits"];
            o["via"] = po["via"];
            o["has_logic"] = po["has_logic"];
            o["precision"] = po["precision"];
            o["to_synchronizer"] = synchronizerOf(dst.flop->synchronizer);
            o["kind"] = "structural";
            if (nodes) o["nodes"] = po["nodes"];
            return o;
        });
    }
    json q = json::object();
    q["cmd"] = "crossings";
    q["under"] = "inst:" + ix.insts[under].path;
    q["from"] = from_clk ? json(clockRef(*from_clk)) : json(nullptr);
    q["to"] = to_clk ? json(clockRef(*to_clk)) : json(nullptr);
    q["max"] = max;
    q["nodes"] = nodes;
    q["word"] = word;
    return pageRows(std::move(q), std::move(rows), a, max_reached);
}

// ---------------------------------------------------------------------------------------------
// reset-crossings

CmdResult cmdResetCrossings(const Index& ix, const Args& a) {
    const Graph g(ix);
    const bool word = a.flag.count("word") != 0, nodes = a.flag.count("nodes") != 0;
    const size_t max = maxOf(a);
    const int under = underInst(ix, a);
    bool from_none = false, to_none = false;
    const auto from_rst = parseResetFilter(ix, a, "from", from_none);
    const auto to_rst = parseResetFilter(ix, a, "to", to_none);
    const bool has_from = a.has("from"), has_to = a.has("to");
    const auto leaves = designLeaves(ix);
    BackWalk w;
    w.leaves = leaves;
    w.word = word;

    std::map<EntryKey, Entry> entries;
    const auto [ib, ie] = ix.subtree(under);
    for (int i = ib; i < ie; ++i) {
        for (int oi = ix.insts[i].obj_begin; oi < ix.insts[i].obj_end; ++oi) {
            const Obj& dst = ix.objs[oi];
            if (dst.kind != Kind::Flop) continue;
            if (has_to && !resetMatches(dst.flop->reset_domains, to_none, to_rst)) continue;
            for (size_t li = 0; li < dst.leaves.size(); ++li) {
                const int dnode = ix.nodeId(dst.leaves[li].d_node);
                for (int bit : allBits(g, dnode, word)) {
                    std::unordered_map<uint64_t, bool> ends;
                    walkBack(g, w, dnode, bit, ends);
                    for (const auto& [key, cons] : ends) {
                        const int snode = static_cast<int>(key >> 32), sbit = static_cast<int>(key & 0xffffffffu);
                        const Key3 sk = nodeKey(ix, snode);
                        const BoundRef& b = ix.bound_to[snode][0];
                        const Obj& so = ix.objs[b.obj];
                        if (so.kind != Kind::Flop) continue;  // ports have no reset set
                        if (so.flop->reset_domains == dst.flop->reset_domains) continue;
                        if (has_from && !resetMatches(so.flop->reset_domains, from_none, from_rst)) continue;
                        Entry& e = entries[{{oi, static_cast<int>(li)}, sk}];
                        e.src_node = snode;
                        e.src_obj = b.obj;
                        e.dst_obj = oi;
                        e.dst_leaf = static_cast<int>(li);
                        e.dst_node = dnode;
                        addPair(e, sbit, bit, cons);
                    }
                }
            }
        }
    }

    std::vector<json> rows;
    size_t remaining = max;
    bool max_reached = false;
    for (const auto& [k, e] : entries) {
        (void)k;
        if (remaining == 0) {  // entries remain but the --max budget is spent
            max_reached = true;
            break;
        }
        const Obj& dst = ix.objs[e.dst_obj];
        const Obj& so = ix.objs[e.src_obj];
        emitEntryRows(ix, g, e, leaves, word, nodes, remaining, max_reached, rows, [&](json po) {
            json o = json::object();
            json from = json::object();
            from["ref"] = nodeRef(ix, e.src_node);
            from["reset"] = resetsOf(so.flop->reset_domains);
            json to = json::object();
            to["ref"] = ix.leafRef({e.dst_obj, e.dst_leaf, 'd'});
            to["reset"] = resetsOf(dst.flop->reset_domains);
            o["from"] = std::move(from);
            o["to"] = std::move(to);
            o["same_clock"] = so.flop->clock_domain == dst.flop->clock_domain;
            o["bits"] = po["bits"];
            o["via"] = po["via"];
            o["has_logic"] = po["has_logic"];
            o["precision"] = po["precision"];
            o["kind"] = "structural";
            if (nodes) o["nodes"] = po["nodes"];
            return o;
        });
    }
    json q = json::object();
    q["cmd"] = "reset-crossings";
    q["under"] = "inst:" + ix.insts[under].path;
    q["from"] = !has_from ? json(nullptr) : from_none ? json("none") : json(resetRef(*from_rst));
    q["to"] = !has_to ? json(nullptr) : to_none ? json("none") : json(resetRef(*to_rst));
    q["max"] = max;
    q["nodes"] = nodes;
    q["word"] = word;
    return pageRows(std::move(q), std::move(rows), a, max_reached);
}

// ---------------------------------------------------------------------------------------------
// unused / const

const char* roleName(mate::ModuleNodeRole r) {
    switch (r) {
        case mate::ModuleNodeRole::Input: return "input";
        case mate::ModuleNodeRole::Output: return "output";
        case mate::ModuleNodeRole::Internal: return "internal";
    }
    return "?";
}

json objRow(const Obj& o) {
    json r = json::object();
    r["ref"] = o.ref;
    r["kind"] = kindName(o.kind);
    if (o.kind == Kind::Port) r["direction"] = roleName(o.mn->role);
    r["width"] = o.kind == Kind::Flop ? reportedTypeWidth(o.flop->type) : reportedTypeWidth(o.mn->type);
    r["domain"] = domainString(o.kind == Kind::Flop ? flopDomain(*o.flop) : o.mn->sync_type);
    r["loc"] = locJson(objLoc(o));
    return r;
}

CmdResult cmdUnused(const Index& ix, const Args& a) {
    const Graph g(ix);
    const bool transitive = a.flag.count("transitive") != 0;
    const int under = underInst(ix, a);

    std::vector<char> reached(g.size(), 0);
    std::vector<int> stack;
    auto push = [&](int n) {
        if (!reached[n]) {
            reached[n] = 1;
            stack.push_back(n);
        }
    };
    for (const Inst& inst : ix.insts) {
        for (int oi = inst.obj_begin; oi < inst.obj_end; ++oi) {
            const Obj& o = ix.objs[oi];
            if (o.kind == Kind::Flop && !transitive) {
                for (const auto& l : o.leaves) push(ix.nodeId(l.d_node));
            } else if (o.kind == Kind::Port) {
                const bool top_out = o.inst == 0 && o.mn->role == mate::ModuleNodeRole::Output;
                const bool blackbox_in = inst.mod->external && o.mn->role == mate::ModuleNodeRole::Input;
                if (top_out || blackbox_in) {
                    for (const auto& l : o.leaves) push(ix.nodeId(l.node));
                }
            }
        }
    }
    while (!stack.empty()) {
        const int n = stack.back();
        stack.pop_back();
        for (int i = 0; i < g.numInputs(n); ++i) push(g.inputOf(n, i));
        if (transitive) {
            const int d = g.flopD(n);
            if (d >= 0) push(d);  // the flop's q is read: its d is now a sink
        }
    }

    std::vector<json> rows;
    const auto [ib, ie] = ix.subtree(under);
    for (int i = ib; i < ie; ++i) {
        for (int oi = ix.insts[i].obj_begin; oi < ix.insts[i].obj_end; ++oi) {
            const Obj& o = ix.objs[oi];
            if (o.kind != Kind::Port && o.kind != Kind::Sig && o.kind != Kind::Flop) continue;
            if (o.kind == Kind::Port && o.inst == 0 && o.mn->role == mate::ModuleNodeRole::Output) continue;
            if (o.kind != Kind::Flop) {
                const auto& st = o.mn->sync_type;
                if (std::holds_alternative<mate::ClockSignal>(st) || std::holds_alternative<mate::ResetSignal>(st)) continue;
            }
            bool used = false;
            for (const auto& l : o.leaves) used = used || reached[ix.nodeId(l.node)];
            if (!used) rows.push_back(objRow(o));
        }
    }
    json q = json::object();
    q["cmd"] = "unused";
    q["under"] = "inst:" + ix.insts[under].path;
    q["transitive"] = transitive;
    return pageRows(std::move(q), std::move(rows), a);
}

CmdResult cmdConst(const Index& ix, const Args& a) {
    const int under = underInst(ix, a);
    std::vector<json> rows;
    const auto [ib, ie] = ix.subtree(under);
    for (int i = ib; i < ie; ++i) {
        for (int oi = ix.insts[i].obj_begin; oi < ix.insts[i].obj_end; ++oi) {
            const Obj& o = ix.objs[oi];
            if (o.kind != Kind::Port && o.kind != Kind::Sig) continue;
            if (std::holds_alternative<mate::StaticSignal>(o.mn->sync_type)) rows.push_back(objRow(o));
        }
    }
    json q = json::object();
    q["cmd"] = "const";
    q["under"] = "inst:" + ix.insts[under].path;
    return pageRows(std::move(q), std::move(rows), a);
}

// ---------------------------------------------------------------------------------------------
// comb-io

CmdResult cmdCombIo(const Index& ix, const Args& a) {
    const Graph g(ix);
    const bool word = a.flag.count("word") != 0;
    const int inst = resolveInst(ix, a.pos[0]);
    if (ix.insts[inst].mod->external) {
        throw UsageError(std::format("inst:{} is an external module: no logic is stored for it", ix.insts[inst].path));
    }
    BackWalk w;
    std::map<int, std::pair<int, int>> in_port_leaf;  // node -> (obj, leaf)
    const auto [ib, ie] = ix.subtree(inst);
    for (int i = ib; i < ie; ++i) {
        for (int oi = ix.insts[i].obj_begin; oi < ix.insts[i].obj_end; ++oi) {
            const Obj& o = ix.objs[oi];
            if (o.kind == Kind::Flop) {
                for (const auto& l : o.leaves) w.leaves.insert(ix.nodeId(l.node));
            } else if (o.kind == Kind::Port && i == inst && o.mn->role == mate::ModuleNodeRole::Input) {
                for (size_t li = 0; li < o.leaves.size(); ++li) {
                    const int n = ix.nodeId(o.leaves[li].node);
                    w.leaves.insert(n);
                    in_port_leaf[n] = {oi, static_cast<int>(li)};
                }
            }
        }
    }
    w.word = word;

    // ((output obj, leaf), (input obj, leaf)) -> (input bit, output bit) -> conservative only
    std::map<std::pair<std::pair<int, int>, std::pair<int, int>>, std::map<std::pair<int, int>, bool>> by;
    for (int oi = ix.insts[inst].obj_begin; oi < ix.insts[inst].obj_end; ++oi) {
        const Obj& o = ix.objs[oi];
        if (o.kind != Kind::Port || o.mn->role != mate::ModuleNodeRole::Output) continue;
        for (size_t li = 0; li < o.leaves.size(); ++li) {
            const int onode = ix.nodeId(o.leaves[li].node);
            for (int bit : allBits(g, onode, word)) {
                std::unordered_map<uint64_t, bool> ends;
                walkBack(g, w, onode, bit, ends);
                for (const auto& [key, cons] : ends) {
                    const int n = static_cast<int>(key >> 32), nb = static_cast<int>(key & 0xffffffffu);
                    auto it = in_port_leaf.find(n);
                    if (it == in_port_leaf.end()) continue;
                    auto& pairs = by[{{oi, static_cast<int>(li)}, it->second}];
                    auto [pit, ins] = pairs.emplace(std::pair<int, int>{nb, bit}, cons);
                    if (!ins && pit->second && !cons) pit->second = false;
                }
            }
        }
    }
    std::vector<json> rows;
    for (const auto& [k, pm] : by) {
        std::vector<std::pair<int, int>> pairs;
        bool cons = false;
        for (const auto& [p, c] : pm) {
            pairs.push_back(p);
            cons = cons || c;
        }
        json o = json::object();
        o["from"] = ix.leafRef({k.second.first, k.second.second, 0});
        o["to"] = ix.leafRef({k.first.first, k.first.second, 0});
        o["bits"] = pairsJson(pairs, word);
        o["precision"] = precisionOf(cons || word);
        o["kind"] = "structural";
        rows.push_back(std::move(o));
    }
    json q = json::object();
    q["cmd"] = "comb-io";
    q["inst"] = "inst:" + ix.insts[inst].path;
    q["word"] = word;
    return pageRows(std::move(q), std::move(rows), a);
}

} // namespace

bool isDomainCommand(const std::string& cmd) {
    static const std::set<std::string> cmds = {"crossings", "reset-crossings", "unused", "const", "comb-io"};
    return cmds.count(cmd) != 0;
}

CmdResult runDomainCommand(const Index& ix, const std::string& cmd, const Args& a) {
    if (cmd == "crossings") return cmdCrossings(ix, a);
    if (cmd == "reset-crossings") return cmdResetCrossings(ix, a);
    if (cmd == "unused") return cmdUnused(ix, a);
    if (cmd == "const") return cmdConst(ix, a);
    if (cmd == "comb-io") return cmdCombIo(ix, a);
    throw UsageError("unknown command: " + cmd);
}

} // namespace mateq
