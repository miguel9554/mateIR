#include "replay/name_table.h"

#include "sim/runtime_metadata.h"
#include "util/source_loc.h"

#include <algorithm>
#include <format>
#include <map>
#include <set>

namespace mate::replay {

namespace {

[[noreturn]] void bad(const std::string& what) { throw CompilerError("mate-replay: name table: " + what); }

std::vector<std::string> splitDots(const std::string& s) {
    std::vector<std::string> out;
    size_t b = 0;
    while (true) {
        const size_t d = s.find('.', b);
        out.push_back(s.substr(b, d == std::string::npos ? std::string::npos : d - b));
        if (d == std::string::npos) break;
        b = d + 1;
    }
    return out;
}

std::string joinDots(const std::vector<std::string>& v) {
    std::string s;
    for (const auto& x : v) s += (s.empty() ? "" : ".") + x;
    return s;
}

// "[0:1][3:0]" -> dims in declared order ("" -> none).
std::vector<Dimension> parseDims(const std::string& s, const std::string& what) {
    std::vector<Dimension> dims;
    size_t i = 0;
    while (i < s.size()) {
        if (s[i] != '[') bad(std::format("{}: bad array_dims '{}'", what, s));
        const size_t colon = s.find(':', i), close = s.find(']', i);
        if (colon == std::string::npos || close == std::string::npos || colon > close) bad(std::format("{}: bad array_dims '{}'", what, s));
        Dimension d;
        d.left = std::stoi(s.substr(i + 1, colon - i - 1));
        d.right = std::stoi(s.substr(colon + 1, close - colon - 1));
        dims.push_back(d);
        i = close + 1;
    }
    return dims;
}

// The declared range of a packed value. A single packed dimension of an integer type that describes its
// width keeps its declared range; a scalar has none; every other packed value (several dimensions, struct,
// enum, an atom type) is one vector and is written [W-1:0].
std::string rangeOf(const Type& t) {
    if (t.baseKind() == TypeKind::Integer && t.packedDimensions().size() == 1 && t.packedDimensions()[0].size() == t.packedElementWidth()) {
        return std::format("[{}:{}]", t.packedDimensions()[0].left, t.packedDimensions()[0].right);
    }
    if (t.packedElementWidth() == 1 && t.packedDimensions().empty() && !t.hasStructBase()) return "";
    return std::format("[{}:0]", t.packedElementWidth() - 1);
}

using EmitFn = std::function<void(const std::vector<std::string>& scope, const std::string& name, const Type& type,
                                  const std::string& key)>;

// Walks a declared type exactly as its declaration says: an unpacked dimension is one variable per
// element ("name[i]"), an unpacked struct is a scope with one entry per member, everything packed (vector,
// enum, packed struct, packed array of structs) is one vector. 'key' follows the parameter leaf naming
// of the runtime metadata (dimensions "[i]", members ".m").
void visitType(const Type& type, const std::vector<std::string>& scope, const std::string& name, const std::string& key,
               const EmitFn& emit) {
    if (!type.unpackedDimensions().empty()) {
        const Dimension dim = type.unpackedDimensions().front();
        const Type elem = dropFirstUnpackedDim(type);
        const int step = dim.left <= dim.right ? 1 : -1;
        for (int i = dim.left; step > 0 ? i <= dim.right : i >= dim.right; i += step) {
            const std::string idx = "[" + std::to_string(i) + "]";
            visitType(elem, scope, name + idx, key + idx, emit);
        }
        return;
    }
    if (type.isUnpackedStruct()) {
        std::vector<std::string> inner = scope;
        inner.push_back(name);
        for (const auto& f : type.structInfo().fields) visitType(*f.type, inner, f.name, key + "." + f.name, emit);
        return;
    }
    emit(scope, name, type, key);
}

struct IfaceInfo {
    std::string inst;              // qualified instance (or port) name, e.g. "g.bus"
    std::string member;            // member / parameter name
    std::vector<Dimension> dims;   // array dimensions of the instance
    bool port = false;
};

struct Builder {
    const MateIR& ir;
    const NameTableInputs& in;
    MateIRRuntimeMetadata md;
    NameTable out;
    std::map<std::string, size_t> index;  // scope + name -> vars
    std::map<std::string, IfaceInfo> iface;  // module_path \n entity \n name
    std::set<std::string> top_iface_ports;   // key3 of the members / parameters of an sv.interface_port record of the top module
    std::map<std::pair<const DFGNode*, uint32_t>, uint32_t> shared_unnamed;
    std::set<std::string> used_params;

    Builder(const MateIR& i, const NameTableInputs& n) : ir(i), in(n), md(buildMateIRRuntimeMetadata(i)) {}

    static std::string key3(const std::string& mp, const char* entity, const std::string& name) {
        return mp + "\n" + entity + "\n" + name;
    }

    void collectIfaces() {
        for (const auto& rec : ir.lang_metadata.records) {
            const bool inst = rec.kind == "sv.interface_instance", port = rec.kind == "sv.interface_port";
            if (!inst && !port) continue;
            const std::vector<Dimension> dims = parseDims(rec.attrs.at("array_dims"), rec.name);
            for (const auto& b : rec.bindings) {
                const bool member = b.role.rfind("member:", 0) == 0, param = b.role.rfind("param:", 0) == 0;
                if (!member && !param) continue;
                const std::string leaf = b.role.substr(b.role.find(':') + 1);
                const std::string suffix = "." + leaf;
                const std::string& full = b.anchor.name;
                if (full.size() <= suffix.size() || full.compare(full.size() - suffix.size(), suffix.size(), suffix) != 0) {
                    bad(std::format("interface binding '{}' of '{}' does not end in '{}'", full, rec.name, suffix));
                }
                IfaceInfo info{full.substr(0, full.size() - suffix.size()), leaf, dims, port};
                const std::string k = key3(b.anchor.module_path, member ? "module_node" : "param", full);
                if (!iface.emplace(k, info).second) bad(std::format("'{}' is bound by two interface records", full));
                if (port && b.anchor.module_path.empty()) top_iface_ports.insert(k);
            }
        }
    }

    // ---- value sources ----
    const DFGNode* rootOf(const DFGNode* n) const {
        for (int guard = 0; guard < 10000000; ++guard) {
            if (n->kind() != DFGOp::SIGNAL && n->kind() != DFGOp::OUTPUT) return n;
            const DFGNode* next = nullptr;
            size_t count = 0;
            DFGTraversal::forEachInput(n, [&](size_t, const DFGOutput& d) {
                if (!next) next = d.node;
                ++count;
            });
            if (count != 1 || !next) return n;
            if (!n->hasWidth() || !next->hasWidth() || n->width() != next->width()) return n;
            n = next;
        }
        bad("alias cycle in the DFG");
    }

    static int priority(RuntimeObservableKind k) {
        switch (k) {
            case RuntimeObservableKind::FlopQ: return 0;
            case RuntimeObservableKind::Internal: return 1;
            case RuntimeObservableKind::Input: return 2;
            case RuntimeObservableKind::Output: return 3;
            case RuntimeObservableKind::FlopD: return -1;
        }
        return -1;
    }

    std::optional<uint32_t> bestObs(const DFGNode* n) const {
        const auto it = md.observables_by_node.find(n);
        if (it == md.observables_by_node.end()) return std::nullopt;
        const RuntimeObservableMetadata* best = nullptr;
        for (RuntimeObservableId id : it->second) {
            const auto& ob = md.observables.at(id.value);
            const int p = priority(ob.kind);
            if (p < 0) continue;
            if (!best || p < priority(best->kind)) best = &ob;
        }
        if (!best) return std::nullopt;
        const auto m = in.obs_by_path->find(best->full_path);
        if (m == in.obs_by_path->end()) bad(std::format("the model has no observable '{}'", best->full_path));
        return m->second;
    }

    uint32_t obsFor(const DFGNode* node, const std::string& what) {
        const DFGNode* root = rootOf(node);
        ++out.leaves;
        if (const auto o = bestObs(root)) {
            if (root != node) {
                ++out.alias_leaves;
                if (const auto own = bestObs(node)) {
                    if (in.stream_of(*own) != in.stream_of(*o)) {
                        out.overrides.push_back(std::format("{}: {} -> {}", what, in.stream_name(in.stream_of(*own)), in.stream_name(in.stream_of(*o))));
                    }
                }
            }
            return *o;
        }
        const auto own = bestObs(node);
        if (!own) bad(std::format("'{}' has no model observable", what));
        // An unnamed root (an operator): its named users share the first one's observable, but only inside one stream.
        const auto key = std::make_pair(root, in.stream_of(*own));
        const auto [it, fresh] = shared_unnamed.emplace(key, *own);
        if (!fresh && it->second != *own) ++out.alias_leaves;
        return it->second;
    }

    // ---- variables ----
    void addVar(TableVar v) {
        std::string k;
        for (const auto& s : v.scope) k += s + "\x1f";
        k += "\x1e" + v.name;
        const auto [it, fresh] = index.emplace(k, out.vars.size());
        if (fresh) {
            out.vars.push_back(std::move(v));
            return;
        }
        const TableVar& old = out.vars[it->second];
        if (old.obs != v.obs || old.param != v.param || old.width != v.width || old.range != v.range) {
            bad(std::format("the IR declares '{}' twice with different values ('{}' and '{}')", joinDots(v.scope) + "." + v.name, old.source,
                            v.source));
        }
    }

    void scopeAndBase(const std::string& name, std::vector<std::string>& scope, std::string& base) const {
        std::vector<std::string> segs = splitDots(name);
        base = segs.back();
        segs.pop_back();
        scope = std::move(segs);
    }

    // The declared thing 'name' of type 'type' whose leaves are 'nodes' (declaration order).
    void declare(const std::vector<std::string>& mscope, const std::string& name, const Type& type,
                 const std::vector<const DFGNode*>& nodes, const IfaceInfo* ifc, bool c6) {
        size_t cursor = 0;
        EmitFn emit = [&](const std::vector<std::string>& scope, const std::string& vname, const Type& vt, const std::string&) {
            std::vector<AggregateLeafBinding> leaf_plan;
            collectAggregateLeafPlan(vt, "", {}, leaf_plan);
            const size_t n = leaf_plan.size();
            if (cursor + n > nodes.size()) bad(std::format("'{}': fewer leaves than its type has", name));
            TableVar v;
            v.scope = mscope;
            v.scope.insert(v.scope.end(), scope.begin(), scope.end());
            v.name = vname;
            v.width = static_cast<uint32_t>(vt.packedElementWidth());
            v.range = rangeOf(vt);
            v.source = name;
            v.top_iface_port = c6;
            std::map<std::string, size_t> field_index;
            int sum = 0;
            for (size_t i = 0; i < n; ++i) {
                const DFGNode* node = nodes[cursor + i];
                if (!node) bad(std::format("'{}': leaf {} has no DFG node", name, cursor + i));
                v.obs.push_back(obsFor(node, name));
                sum += node->hasWidth() ? node->width() : 0;
                std::string suffix;
                for (const auto& elem : leaf_plan[i].path) {
                    if (elem.kind == AggregatePathElemKind::Index) suffix += std::format("[{}]", elem.index);
                    else suffix += "." + elem.field_name;
                    const auto [it, fresh] = field_index.emplace(suffix, v.fields.size());
                    if (fresh) v.fields.push_back({suffix, i, 0});
                    ++v.fields[it->second].count;
                }
            }
            if (sum != vt.packedElementWidth()) bad(std::format("'{}': leaf widths {} do not add up to the declared width {}", name, sum, vt.packedElementWidth()));
            if (n > 1) ++out.composites;
            cursor += n;
            addVar(std::move(v));
        };
        if (ifc) {
            std::vector<std::string> scope = splitDots(ifc->inst);
            visitIface(type, ifc->dims.size(), scope, ifc->member, emit);
        } else {
            std::vector<std::string> scope;
            std::string base;
            scopeAndBase(name, scope, base);
            visitType(type, scope, base, "", emit);
        }
        if (cursor != nodes.size()) bad(std::format("'{}': {} leaves for a type of {}", name, nodes.size(), cursor));
    }

    // The leading 'k' unpacked dimensions of an interface member are the interface array: one scope per element.
    void visitIface(const Type& type, size_t k, const std::vector<std::string>& scope, const std::string& member, const EmitFn& emit) {
        if (k == 0) {
            visitType(type, scope, member, "", emit);
            return;
        }
        if (type.unpackedDimensions().empty()) bad("an interface array member has fewer unpacked dimensions than the instance array");
        const Dimension dim = type.unpackedDimensions().front();
        const Type elem = dropFirstUnpackedDim(type);
        const int step = dim.left <= dim.right ? 1 : -1;
        for (int i = dim.left; step > 0 ? i <= dim.right : i >= dim.right; i += step) {
            std::vector<std::string> s2 = scope;
            s2.back() += "[" + std::to_string(i) + "]";
            visitIface(elem, k - 1, s2, member, emit);
        }
    }

    void declareParams(const std::vector<Param>& params, const std::vector<std::string>& mscope, const std::string& mpath) {
        for (const Param& p : params) {
            const auto fi = iface.find(key3(mpath, "param", p.name));
            std::vector<std::string> scope;
            std::string base;
            std::vector<Dimension> dims;
            if (fi != iface.end()) {
                scope = splitDots(fi->second.inst);
                base = fi->second.member;
                dims = fi->second.dims;
            } else {
                scopeAndBase(p.name, scope, base);
            }
            EmitFn emit = [&](const std::vector<std::string>& sc, const std::string& vname, const Type& vt, const std::string& key) {
                const std::string leaf = p.name + key;
                const auto pk = in.param_by_key->find(mpath + "\n" + leaf);
                if (pk == in.param_by_key->end()) bad(std::format("parameter '{}' of '{}' has no model counterpart", leaf, mpath));
                used_params.insert(mpath + "\n" + leaf);
                TableVar v;
                v.scope = mscope;
                v.scope.insert(v.scope.end(), sc.begin(), sc.end());
                v.name = vname;
                v.width = static_cast<uint32_t>(vt.packedElementWidth());
                v.range = rangeOf(vt);
                v.param = static_cast<int32_t>(pk->second);
                v.source = p.name;
                v.top_iface_port = top_iface_ports.count(key3(mpath, "param", p.name)) > 0;
                addVar(std::move(v));
            };
            // Parameter leaves are named like the runtime metadata: base name of the whole parameter plus "[i]" / ".m".
            std::function<void(size_t, const std::vector<std::string>&)> over = [&](size_t d, const std::vector<std::string>& sc) {
                if (d == dims.size()) {
                    visitType(p.type, sc, base, "", [&](const std::vector<std::string>& s2, const std::string& vn, const Type& vt, const std::string& key) {
                        // visitType's key starts empty; the metadata leaf name is p.name + key.
                        emit(s2, vn, vt, key);
                    });
                    return;
                }
                const Dimension dim = dims[d];
                const int step = dim.left <= dim.right ? 1 : -1;
                for (int i = dim.left; step > 0 ? i <= dim.right : i >= dim.right; i += step) {
                    std::vector<std::string> s2 = sc;
                    s2.back() += "[" + std::to_string(i) + "]";
                    over(d + 1, s2);
                }
            };
            over(0, scope);
        }
    }

    void walk(const Module& m, std::vector<std::string> mscope, const std::string& mpath) {
        if (m.external) out.external_scopes.push_back(mscope);
        const bool top = mpath.empty() && mscope.empty();
        declareParams(m.parameters, mscope, mpath);
        declareParams(m.localparams, mscope, mpath);
        for (const auto& [name, node] : m.nodes) {
            std::vector<const DFGNode*> nodes;
            for (const auto& ref : moduleNodeLeafRefs(node)) nodes.push_back(ref.node);
            if (nodes.empty()) continue;
            const auto fi = iface.find(key3(mpath, "module_node", name));
            const bool c6 = top && top_iface_ports.count(key3(mpath, "module_node", name)) > 0;
            declare(mscope, name, node.type, nodes, fi == iface.end() ? nullptr : &fi->second, c6);
        }
        // Flops: one variable set per declaration (flop_resolve split the aggregate into one flop per leaf).
        std::vector<const FlopDeclaration*> decls;
        std::map<const FlopDeclaration*, std::map<std::string, const FlopInfo*>> by_decl;
        for (const auto& f : m.flops) {
            if (!f.declaration) bad(std::format("flop '{}' has no declaration", f.name));
            if (!by_decl.count(f.declaration.get())) decls.push_back(f.declaration.get());
            by_decl[f.declaration.get()][f.name] = &f;
        }
        for (const FlopDeclaration* d : decls) {
            std::vector<AggregateLeafBinding> plan;
            collectAggregateLeafPlan(d->type, d->name, {}, plan);
            std::vector<const DFGNode*> nodes;
            for (const auto& leaf : plan) {
                const auto it = by_decl[d].find(leaf.name);
                if (it == by_decl[d].end()) bad(std::format("flop declaration '{}' has no flop '{}'", d->name, leaf.name));
                const auto q = flopQLeafRefs(*it->second);
                if (q.size() != 1) bad(std::format("flop '{}' has {} Q leaves", leaf.name, q.size()));
                nodes.push_back(q[0].node);
            }
            declare(mscope, d->name, d->type, nodes, nullptr, false);
        }
        for (const auto& sub : m.hierarchyInstantiation) {
            const std::string local = sub.instance_name.empty() ? sub.name : sub.instance_name;
            std::vector<std::string> s2 = mscope;  // an instance inside a generate block is named "g[0].u": one scope per part
            for (auto& seg : splitDots(local)) s2.push_back(std::move(seg));
            walk(sub, s2, mpath.empty() ? local : mpath + "." + local);
        }
    }
};

} // namespace

NameTable buildNameTable(const MateIR& ir, const NameTableInputs& in) {
    if (!in.obs_by_path || !in.param_by_key || !in.stream_of || !in.stream_name) bad("incomplete inputs");
    Builder b(ir, in);
    b.out.root = ir.top.name;
    b.collectIfaces();
    b.walk(ir.top, {}, "");
    for (const auto& [key, idx] : *in.param_by_key) {
        if (!b.used_params.count(key)) {
            bad(std::format("the model has parameter '{}' that the IR does not declare", key));
        }
    }
    return std::move(b.out);
}

} // namespace mate::replay
