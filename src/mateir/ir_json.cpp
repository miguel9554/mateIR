#include "mateir/ir_json.h"

#include <nlohmann/json.hpp>

#include <bit>
#include <cstdint>
#include <format>
#include <map>
#include <ostream>
#include <span>
#include <string>
#include <unordered_map>

#ifndef MATE_VERSION_STRING
#error "MATE_VERSION_STRING must be defined by the build (see CMakeLists.txt)"
#endif

namespace mate {
namespace {

using json = nlohmann::ordered_json;

[[noreturn]] void fail(const std::string& msg) {
    throw CompilerError("writeMateIRJson: " + msg);
}

std::string wordsHex(std::span<const uint64_t> words) {
    std::string out;
    out.reserve(words.size() * 16);
    for (size_t i = words.size(); i-- > 0;) out += std::format("{:016x}", words[i]);
    return out;
}

json bitVectorToJson(const BitVectorValue& v) {
    json j = json::object();
    j["width"] = v.width();
    j["signed"] = v.isSigned();
    if (v.isAggregate()) {
        json elements = json::array();
        for (const auto& e : v.elements()) elements.push_back(bitVectorToJson(e));
        j["elements"] = std::move(elements);
    } else {
        j["hex"] = wordsHex(v.words());
    }
    return j;
}

json dimsToJson(const std::vector<Dimension>& dims) {
    json a = json::array();
    for (const auto& d : dims) a.push_back({{"left", d.left}, {"right", d.right}});
    return a;
}

json typeToJson(const Type& t) {
    json j = json::object();
    switch (t.kind) {
        case TypeKind::Integer: j["kind"] = "integer"; break;
        case TypeKind::Enum: j["kind"] = "enum"; break;
        case TypeKind::Struct: j["kind"] = "struct"; break;
        default: fail("unknown TypeKind");
    }
    j["width"] = t.width;
    if (!t.packed_dims.empty()) j["packed_dims"] = dimsToJson(t.packed_dims);
    if (!t.unpacked_dims.empty()) j["unpacked_dims"] = dimsToJson(t.unpacked_dims);
    // metadata mirrors the TypeMetadata variant: absent = monostate.
    if (const auto* i = std::get_if<IntegerInfo>(&t.metadata)) {
        j["metadata"] = {{"info", "integer"}, {"is_signed", i->is_signed}};
    } else if (const auto* e = std::get_if<EnumInfo>(&t.metadata)) {
        json members = json::array();
        for (const auto& m : e->members) {
            members.push_back({{"name", m.name}, {"value", bitVectorToJson(m.value)}});
        }
        j["metadata"] = {{"info", "enum"},
                         {"type_name", e->type_name},
                         {"is_signed", e->is_signed},
                         {"members", std::move(members)}};
    } else if (const auto* s = std::get_if<StructInfo>(&t.metadata)) {
        json fields = json::array();
        for (const auto& f : s->fields) {
            json fj = json::object();
            fj["name"] = f.name;
            fj["type"] = f.type ? typeToJson(*f.type) : json(nullptr);
            fields.push_back(std::move(fj));
        }
        j["metadata"] = {{"info", "struct"},
                         {"type_name", s->type_name},
                         {"type_identity", s->type_identity},
                         {"is_packed", s->is_packed},
                         {"fields", std::move(fields)}};
    }
    return j;
}

json constantValueToJson(const ConstantValue& v) {
    json j = json::object();
    j["type"] = typeToJson(v.type());
    if (v.isBits()) {
        const auto& b = v.asBits();
        j["bits"] = {{"width", b.width}, {"signed", b.is_signed}, {"hex", wordsHex(b.words)}};
    } else if (v.isReal()) {
        j["real"] = std::format("{:016x}", std::bit_cast<uint64_t>(v.asReal().value));
    } else if (v.isAggregate()) {
        json elements = json::array();
        for (const auto& e : v.asAggregate().elements) elements.push_back(constantValueToJson(e));
        j["aggregate"] = std::move(elements);
    } else {
        fail("ConstantValue holds no payload");
    }
    return j;
}

const char* edgeName(edge_t e) {
    switch (e) {
        case POSEDGE: return "posedge";
        case NEGEDGE: return "negedge";
    }
    fail("unknown edge_t");
}

const char* namespaceName(SignalNamespace ns) {
    switch (ns) {
        case SignalNamespace::Input: return "input";
        case SignalNamespace::Output: return "output";
        case SignalNamespace::Internal: return "internal";
        case SignalNamespace::FlopQ: return "flop_q";
        case SignalNamespace::FlopD: return "flop_d";
    }
    fail("unknown SignalNamespace");
}

json hierSignalRefToJson(const HierSignalRef& r) {
    json path = json::array();
    for (const auto& e : r.instance_path.elems) path.push_back(e);
    return {{"instance_path", std::move(path)}, {"namespace", namespaceName(r.ns)}, {"name", r.name}};
}

json resetDomainsToJson(const ResetDomains& d) {
    json a = json::array();
    for (const auto& id : d.ids) a.push_back(id.value);
    return a;
}

json syncTypeToJson(const SyncType& s) {
    if (const auto* v = std::get_if<SyncSignal>(&s)) {
        return {{"kind", "sync"},
                {"clock_domain", v->clock_domain.value},
                {"reset_domains", resetDomainsToJson(v->reset_domains)}};
    }
    if (const auto* v = std::get_if<ClockSignal>(&s)) {
        return {{"kind", "clock"}, {"clock_domain", v->clock_domain.value}};
    }
    if (const auto* v = std::get_if<ResetSignal>(&s)) {
        return {{"kind", "reset"}, {"reset_domain", v->reset_domain.value}};
    }
    if (std::holds_alternative<AsyncSignal>(s)) return {{"kind", "async"}};
    if (std::holds_alternative<StaticSignal>(s)) return {{"kind", "static"}};
    fail("unknown SyncType alternative");
}

json aggregatePathToJson(const AggregatePath& path) {
    json a = json::array();
    for (const auto& e : path) {
        if (e.kind == AggregatePathElemKind::Field) {
            a.push_back({{"kind", "field"}, {"name", e.field_name}});
        } else if (e.kind == AggregatePathElemKind::Index) {
            a.push_back({{"kind", "index"}, {"value", e.index}});
        } else {
            fail("unknown AggregatePathElemKind");
        }
    }
    return a;
}

json clockToJson(const ClockDomain& c) {
    json j = json::object();
    j["id"] = c.id.value;
    j["display_name"] = c.display_name;
    j["edge"] = edgeName(c.edge);
    j["source"] = hierSignalRefToJson(c.source);
    if (c.derived_from) j["derived_from"] = c.derived_from->value;
    return j;
}

json resetToJson(const ResetDomain& r) {
    return {{"id", r.id.value},
            {"display_name", r.display_name},
            {"active_edge", edgeName(r.active_edge)},
            {"source", hierSignalRefToJson(r.source)}};
}

json langMetadataToJsonValue(const LangMetadata& meta) {
    json records = json::array();
    for (const auto& r : meta.records) {
        json attrs = json::object();
        for (const auto& [k, v] : r.attrs) attrs[k] = v;
        json bindings = json::array();
        for (const auto& b : r.bindings) {
            bindings.push_back({{"role", b.role},
                                {"anchor", {{"module_path", b.anchor.module_path},
                                            {"entity", b.anchor.entity},
                                            {"name", b.anchor.name}}}});
        }
        records.push_back({{"kind", r.kind},
                           {"name", r.name},
                           {"attrs", std::move(attrs)},
                           {"bindings", std::move(bindings)}});
    }
    return {{"records", std::move(records)}};
}

class Writer {
public:
    json write(const MateIR& ir) {
        json top = moduleToJson(ir.top, nullptr);

        json root = json::object();
        root["format_version"] = kMateIRFormatVersion;
        root["mate_version"] = MATE_VERSION_STRING;
        root["frontend_module_count"] = ir.frontend_module_count;
        json sources = json::array();
        for (const auto& s : ir.source_files) sources.push_back(s);
        root["source_files"] = std::move(sources);
        json files = json::array();
        for (const auto& f : locFiles_) files.push_back(f);
        root["loc_files"] = std::move(files);
        json clocks = json::array();
        for (const auto& c : ir.clocks) clocks.push_back(clockToJson(c));
        root["clocks"] = std::move(clocks);
        json resets = json::array();
        for (const auto& r : ir.resets) resets.push_back(resetToJson(r));
        root["resets"] = std::move(resets);
        root["lang_metadata"] = langMetadataToJsonValue(ir.lang_metadata);
        root["top"] = std::move(top);
        return root;
    }

private:
    struct Ctx {
        std::string path;  // dotted instance path, for error messages
        std::unordered_map<const DFGNode*, size_t> position;  // empty when the module has no DFG
        const Ctx* parent = nullptr;
    };

    std::vector<std::string> locFiles_;
    std::map<std::string, size_t> locFileIndex_;

    json locToJson(const SourceLoc& loc) {
        auto it = locFileIndex_.find(loc.file);
        if (it == locFileIndex_.end()) {
            it = locFileIndex_.emplace(loc.file, locFiles_.size()).first;
            locFiles_.push_back(loc.file);
        }
        json j = json::object();
        j["file"] = it->second;
        j["line"] = loc.line;
        j["column"] = loc.column;
        if (!loc.member_path.empty()) {
            json mp = json::array();
            for (uint32_t m : loc.member_path) mp.push_back(m);
            j["member_path"] = std::move(mp);
        }
        return j;
    }

    // Where a node lives: index in the DFG of the module `up` levels above ctx's module (0 = the
    // module's own DFG). After dfg_inline a submodule's DFG is gone and its bindings point into
    // an ancestor's DFG, so a binding may reference a node up the hierarchy. Throws when the
    // node is in none of them.
    struct NodeLoc {
        size_t up;
        size_t index;
    };

    static NodeLoc locate(const Ctx& ctx, const DFGNode* node, const std::string& what) {
        if (!node) fail(std::format("module '{}': {} is a null node pointer", ctx.path, what));
        size_t up = 0;
        for (const Ctx* c = &ctx; c; c = c->parent, ++up) {
            auto it = c->position.find(node);
            if (it != c->position.end()) return {up, it->second};
        }
        fail(std::format("module '{}': {} references a node not in the DFG of the module or any "
                         "ancestor ({})", ctx.path, what, node->str()));
    }

    // A node of the module's own DFG only (DFG edges and name maps never cross DFGs).
    static size_t ownIndex(const Ctx& ctx, const DFGNode* node, const std::string& what) {
        const NodeLoc loc = locate(ctx, node, what);
        if (loc.up != 0) {
            fail(std::format("module '{}': {} references a node of an ancestor's DFG ({})",
                             ctx.path, what, node->str()));
        }
        return loc.index;
    }

    // Binding reference: the index for the module's own DFG, {"up": k, "node": index} otherwise.
    static json nodeIndex(const Ctx& ctx, const DFGNode* node, const std::string& what) {
        const NodeLoc loc = locate(ctx, node, what);
        if (loc.up == 0) return loc.index;
        return {{"up", loc.up}, {"node", loc.index}};
    }

    static json outRef(const Ctx& ctx, const DFGOutput& out, const std::string& what) {
        return {{"node", ownIndex(ctx, out.node, what)}, {"port", out.port}};
    }

    // Instance-binding driver: an edge reference that may point into an ancestor's DFG.
    static json bindingOutRef(const Ctx& ctx, const DFGOutput& out, const std::string& what) {
        json j = json::object();
        const NodeLoc loc = locate(ctx, out.node, what);
        if (loc.up != 0) j["up"] = loc.up;
        j["node"] = loc.index;
        j["port"] = out.port;
        return j;
    }

    json nodeToJson(const Ctx& ctx, const DFGNode& n) {
        const DFGOp op = n.kind();
        const std::string what = std::format("node {}", n.str());
        json j = json::object();
        j["op"] = to_string(op);
        j["debug_id"] = n.debug_id;
        if (!n.name.empty()) j["name"] = n.name;
        if (!n.instance_path.empty()) j["instance_path"] = n.instance_path;
        if (n.type) j["type"] = typeToJson(*n.type);
        if (n.loc) j["loc"] = locToJson(*n.loc);
        switch (op) {
            case DFGOp::INPUT:
            case DFGOp::X:
                break;
            case DFGOp::OUTPUT:
            case DFGOp::SIGNAL:
                if (auto d = n.driver()) j["driver"] = outRef(ctx, *d, what + " driver");
                break;
            case DFGOp::CONST:
                j["bits"] = bitVectorToJson(n.constBits());
                break;
            case DFGOp::SLICE: {
                j["source"] = outRef(ctx, n.sliceSource(), what + " source");
                json idx = json::array();
                for (int64_t i : n.sliceIndices()) idx.push_back(i);
                j["bit_indices"] = std::move(idx);
                break;
            }
            case DFGOp::CONCAT: {
                json parts = json::array();
                for (const auto& p : n.concatParts()) parts.push_back(outRef(ctx, p, what + " part"));
                j["parts"] = std::move(parts);
                break;
            }
            case DFGOp::MUX: {
                const auto& p = n.muxPayload();
                j["selector"] = outRef(ctx, p.selector, what + " selector");
                json arms = json::array();
                for (const auto& arm : p.arms) {
                    json keys = json::array();
                    for (const auto& k : arm.keys) {
                        keys.push_back({{"value", bitVectorToJson(k.value)},
                                        {"mask", bitVectorToJson(k.mask)}});
                    }
                    arms.push_back({{"keys", std::move(keys)},
                                    {"data", outRef(ctx, arm.data, what + " arm data")}});
                }
                j["arms"] = std::move(arms);
                if (p.default_data) j["default"] = outRef(ctx, *p.default_data, what + " default");
                break;
            }
            default:
                if (isUnaryDFGOp(op)) {
                    j["operand"] = outRef(ctx, n.unaryInputs().operand, what + " operand");
                } else if (isBinaryDFGOp(op)) {
                    const auto in = n.binaryInputs();
                    j["lhs"] = outRef(ctx, in.lhs, what + " lhs");
                    j["rhs"] = outRef(ctx, in.rhs, what + " rhs");
                } else {
                    fail("unhandled DFGOp " + std::string(to_string(op)));
                }
                break;
        }
        return j;
    }

    json nodeMapToJson(const Ctx& ctx, const char* label,
                       const std::vector<std::pair<std::string, DFGNode*>>& entries) {
        json j = json::object();
        for (const auto& [key, node] : entries) {
            j[key] = ownIndex(ctx, node, std::format("{} map entry '{}'", label, key));
        }
        return j;
    }

    json dfgToJson(const Ctx& ctx, const DFG& dfg) {
        json j = json::object();
        j["next_debug_id"] = dfg.nextDebugId();
        json nodes = json::array();
        for (const auto& n : dfg.nodes) nodes.push_back(nodeToJson(ctx, *n));
        j["nodes"] = std::move(nodes);
        std::vector<std::pair<std::string, DFGNode*>> entries;
        dfg.forEachGraphInput([&](const std::string& k, DFGNode* n) { entries.emplace_back(k, n); });
        j["inputs"] = nodeMapToJson(ctx, "inputs", entries);
        entries.clear();
        dfg.forEachGraphOutput([&](const std::string& k, DFGNode* n) { entries.emplace_back(k, n); });
        j["outputs"] = nodeMapToJson(ctx, "outputs", entries);
        entries.clear();
        for (const auto& [k, n] : dfg.getConstantsMap()) entries.emplace_back(k, n);
        j["constants"] = nodeMapToJson(ctx, "constants", entries);
        return j;
    }

    // allowNullLeaf: a flop's aggregate leaf plan carries no node (the bound nodes are the flop's
    // d_leaves / q_leaves); it is written as null. A non-null leaf is still checked.
    json leafBindingsToJson(const Ctx& ctx, const std::vector<AggregateLeafBinding>& leaves,
                            const std::string& owner, bool allowNullLeaf) {
        json a = json::array();
        for (size_t i = 0; i < leaves.size(); ++i) {
            const auto& l = leaves[i];
            json leaf = (allowNullLeaf && !l.leaf)
                ? json(nullptr)
                : json(nodeIndex(ctx, l.leaf, std::format("{} aggregate leaf {}", owner, i)));
            a.push_back({{"leaf", std::move(leaf)},
                         {"name", l.name},
                         {"path", aggregatePathToJson(l.path)},
                         {"type", typeToJson(l.leaf_type)}});
        }
        return a;
    }

    json nodeListToJson(const Ctx& ctx, const std::vector<DFGNode*>& nodes, const std::string& what) {
        json a = json::array();
        for (size_t i = 0; i < nodes.size(); ++i) {
            a.push_back(nodeIndex(ctx, nodes[i], std::format("{} [{}]", what, i)));
        }
        return a;
    }

    json paramToJson(const Ctx& ctx, const Param& p) {
        json j = json::object();
        j["name"] = p.name;
        j["type"] = typeToJson(p.type);
        j["value"] = constantValueToJson(p.value);
        j["dfg_node"] = p.dfg_node ? json(nodeIndex(ctx, p.dfg_node, "param '" + p.name + "' dfg_node"))
                                   : json(nullptr);
        return j;
    }

    json moduleNodeToJson(const Ctx& ctx, const std::string& key, const ModuleNode& n) {
        if (key != n.name) fail(std::format("module '{}': node map key '{}' != name '{}'", ctx.path, key, n.name));
        json j = json::object();
        j["name"] = n.name;
        j["type"] = typeToJson(n.type);
        switch (n.role) {
            case ModuleNodeRole::Input: j["role"] = "input"; break;
            case ModuleNodeRole::Output: j["role"] = "output"; break;
            case ModuleNodeRole::Internal: j["role"] = "internal"; break;
            default: fail("unknown ModuleNodeRole");
        }
        j["sync_type"] = syncTypeToJson(n.sync_type);
        const std::string owner = "module node '" + n.name + "'";
        j["aggregate_leaves"] = leafBindingsToJson(ctx, n.binding.aggregate_leaves, owner, false);
        j["leaves"] = nodeListToJson(ctx, n.binding.leaves, owner + " leaves");
        return j;
    }

    json flopToJson(const Ctx& ctx, const FlopInfo& f) {
        json j = json::object();
        j["name"] = f.name;
        j["type"] = typeToJson(f.type);
        switch (f.flop_type) {
            case FLOP_D: j["flop_type"] = "d"; break;
            default: fail("unknown flopType_t");
        }
        j["reset_value"] = f.reset_value ? bitVectorToJson(*f.reset_value) : json(nullptr);
        json inits = json::array();
        for (const auto& v : f.initial_values) inits.push_back(bitVectorToJson(v));
        j["initial_values"] = std::move(inits);
        j["clock_domain"] = f.clock_domain.value;
        j["reset_domains"] = resetDomainsToJson(f.reset_domains);
        const std::string owner = "flop '" + f.name + "'";
        j["aggregate_leaves"] = leafBindingsToJson(ctx, f.binding.aggregate_leaves, owner, true);
        j["d_leaves"] = nodeListToJson(ctx, f.binding.d_leaves, owner + " d_leaves");
        j["q_leaves"] = nodeListToJson(ctx, f.binding.q_leaves, owner + " q_leaves");
        return j;
    }

    json instanceBindingToJson(const Ctx& ctx, const ModuleInstanceBinding& b) {
        const std::string owner = "instance '" + b.instance_name + "'";
        json j = json::object();
        j["instance_name"] = b.instance_name;
        j["module_type"] = b.module_type;
        json inputs = json::array();
        for (const auto& in : b.inputs) {
            inputs.push_back({{"port_name", in.port_name},
                              {"leaf_name", in.leaf_name},
                              {"path", aggregatePathToJson(in.path)},
                              {"driver", bindingOutRef(ctx, in.driver, owner + " input '" + in.leaf_name + "' driver")}});
        }
        j["inputs"] = std::move(inputs);
        json outputs = json::array();
        for (const auto& out : b.output_bindings) {
            outputs.push_back({{"port_name", out.port_name},
                               {"leaf_name", out.leaf_name},
                               {"path", aggregatePathToJson(out.path)},
                               {"placeholder", nodeIndex(ctx, out.placeholder,
                                                         owner + " output '" + out.leaf_name + "' placeholder")}});
        }
        j["output_bindings"] = std::move(outputs);
        if (b.loc) j["loc"] = locToJson(*b.loc);
        return j;
    }

    json moduleToJson(const Module& m, const Ctx* parent) {
        Ctx ctx;
        ctx.parent = parent;
        ctx.path = parent ? parent->path + "." + m.instance_name : m.name;
        if (m.dfg) ctx.position = m.dfg->nodePositions();

        json j = json::object();
        j["name"] = m.name;
        j["instance_name"] = m.instance_name;
        j["external"] = m.external;
        json params = json::array();
        for (const auto& p : m.parameters) params.push_back(paramToJson(ctx, p));
        j["parameters"] = std::move(params);
        json lparams = json::array();
        for (const auto& p : m.localparams) lparams.push_back(paramToJson(ctx, p));
        j["localparams"] = std::move(lparams);
        json named = json::array();
        for (const auto& [name, type] : m.named_types) {
            named.push_back({{"name", name}, {"type", typeToJson(type)}});
        }
        j["named_types"] = std::move(named);
        json nodes = json::array();
        for (const auto& [key, node] : m.nodes) nodes.push_back(moduleNodeToJson(ctx, key, node));
        j["nodes"] = std::move(nodes);
        json flops = json::array();
        for (const auto& f : m.flops) flops.push_back(flopToJson(ctx, f));
        j["flops"] = std::move(flops);
        json ibs = json::array();
        for (const auto& b : m.instance_bindings) ibs.push_back(instanceBindingToJson(ctx, b));
        j["instance_bindings"] = std::move(ibs);
        j["dfg"] = m.dfg ? dfgToJson(ctx, *m.dfg) : json(nullptr);
        json subs = json::array();
        for (const auto& s : m.hierarchyInstantiation) subs.push_back(moduleToJson(s, &ctx));
        j["submodules"] = std::move(subs);
        return j;
    }
};

} // namespace

void writeMateIRJson(const MateIR& ir, std::ostream& os) {
    Writer writer;
    const json root = writer.write(ir);
    os << root << '\n';
    if (!os) throw CompilerError("writeMateIRJson: output stream failed");
}

} // namespace mate
