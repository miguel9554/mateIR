#include "mateir/ir_json.h"
#include "mateir/type_rules.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <bit>
#include <climits>
#include <cstdint>
#include <format>
#include <istream>
#include <map>
#include <ostream>
#include <span>
#include <string>
#include <unordered_map>

// Generated on every build by cmake/mate_version.cmake (defines MATE_VERSION_STRING).
#include "mate_version.h"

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

json typeToJson(const Type& t) {
    const auto* pt = t.packed();
    json j = {{"packed", pt != nullptr}, {"width", t.width()}};
    if (pt) j["signed"] = (*pt)->is_signed;

    const auto writeShape = [&j]<class Shape>(const Shape& shape) {
        if constexpr (std::is_same_v<Shape, Scalar>) {
            j["kind"] = "scalar";
        } else if constexpr (std::is_same_v<Shape, EnumInfo>) {
            j["kind"] = "enum";
            j["type_name"] = shape.type_name;
            j["type_identity"] = shape.type_identity;
            j["base"] = typeToJson(Type(shape.base));
            auto& members = j["members"] = json::array();
            for (const auto& m : shape.members) {
                members.push_back({{"name", m.name}, {"value", bitVectorToJson(m.value)}});
            }
        } else if constexpr (requires { shape.range; }) {
            j["kind"] = "array";
            j["range"] = {{"left", shape.range.left}, {"right", shape.range.right}};
            j["element"] = typeToJson(Type(shape.element));
            if constexpr (std::is_same_v<Shape, PackedArray>) {
                // Commit C removes the legacy distinction for width-only vectors.
                if (shape.width_only) j["width_only"] = true;
            }
        } else {
            j["type_name"] = shape.type_name;
            j["type_identity"] = shape.type_identity;
            const auto writeFields = [](const auto& fields) {
                json result = json::array();
                for (const auto& f : fields) {
                    result.push_back({{"name", f.name}, {"type", typeToJson(Type(f.type))}});
                }
                return result;
            };
            if constexpr (requires { shape.fields; }) {
                j["kind"] = "struct";
                j["fields"] = writeFields(shape.fields);
            } else {
                j["kind"] = "union";
                j["members"] = writeFields(shape.members);
            }
        }
    };
    if (pt) std::visit(writeShape, (*pt)->shape);
    else std::visit(writeShape, (*t.unpacked())->shape);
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

json langMetadataValue(const LangMetadata& meta) {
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
        root["lang_metadata"] = langMetadataValue(ir.lang_metadata);
        root["top"] = std::move(top);
        return root;
    }

private:
    struct Ctx {
        std::string path;  // dotted instance path, for error messages
        std::unordered_map<const DFGNode*, size_t> position;  // empty when the module has no DFG
        const Ctx* parent = nullptr;
        // Index of each flop declaration in the module's "flop_declarations" (first-use order).
        std::map<const FlopDeclaration*, size_t> flopDeclIndex;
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
        if (n.hasWidth()) j["type"] = {{"kind", "integer"}, {"width", n.width()},
                                     {"metadata", {{"info", "integer"}, {"is_signed", false}}}};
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
        if (n.role != ModuleNodeRole::Internal && n.loc) j["loc"] = locToJson(*n.loc);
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
        if (!f.declaration) fail(std::format("flop '{}' has no declaration", f.name));
        j["declaration"] = ctx.flopDeclIndex.at(f.declaration.get());
        j["clock_domain"] = f.clock_domain.value;
        j["reset_domains"] = resetDomainsToJson(f.reset_domains);
        j["loc"] = f.loc ? locToJson(*f.loc) : json(nullptr);
        if (f.synchronizer) {
            j["synchronizer"] = {{"origin", *f.synchronizer == SynchronizerOrigin::CdcYaml ? "cdc_yaml" : "inferred"}};
        } else {
            j["synchronizer"] = nullptr;
        }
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
        j["instance_loc"] = m.instance_loc ? locToJson(*m.instance_loc) : json(nullptr);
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
        json decls = json::array();
        for (const auto& f : m.flops) {
            if (!f.declaration) fail(std::format("module '{}': flop '{}' has no declaration", ctx.path, f.name));
            if (ctx.flopDeclIndex.emplace(f.declaration.get(), decls.size()).second) {
                decls.push_back({{"name", f.declaration->name}, {"type", typeToJson(f.declaration->type)}});
            }
        }
        j["flop_declarations"] = std::move(decls);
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


// ============================================================================
// Reader
// ============================================================================

namespace {

// Context chain for error messages ("module 'top.u': node 12: ...").
thread_local std::vector<std::string> g_readCtx;

struct CtxScope {
    explicit CtxScope(std::string s) { g_readCtx.push_back(std::move(s)); }
    ~CtxScope() { g_readCtx.pop_back(); }
    CtxScope(const CtxScope&) = delete;
    CtxScope& operator=(const CtxScope&) = delete;
};

[[noreturn]] void readFail(const std::string& msg) {
    std::string full = "readMateIRJson: ";
    for (const auto& c : g_readCtx) {
        full += c;
        full += ": ";
    }
    throw CompilerError(full + msg);
}

void checkKeys(const json& o, const char* what, const std::vector<std::string_view>& required,
               const std::vector<std::string_view>& optional = {}) {
    if (!o.is_object()) readFail(std::format("{}: expected an object, got {}", what, o.type_name()));
    for (auto it = o.begin(); it != o.end(); ++it) {
        const std::string& k = it.key();
        const bool known = std::find(required.begin(), required.end(), k) != required.end() ||
                           std::find(optional.begin(), optional.end(), k) != optional.end();
        if (!known) readFail(std::format("{}: unknown key '{}'", what, k));
    }
    for (std::string_view r : required) {
        if (!o.contains(std::string(r))) readFail(std::format("{}: missing key '{}'", what, r));
    }
}

const json* findKey(const json& o, const char* key) {
    auto it = o.find(key);
    return it == o.end() ? nullptr : &*it;
}

const json& needKey(const json& o, const char* key) {
    const json* v = findKey(o, key);
    if (!v) readFail(std::format("missing key '{}'", key));
    return *v;
}

int64_t intValue(const json& v, const char* what, int64_t lo, int64_t hi) {
    if (!v.is_number_integer()) {
        readFail(std::format("'{}': expected an integer, got {}", what, v.type_name()));
    }
    if (v.is_number_unsigned() && v.get<uint64_t>() > static_cast<uint64_t>(INT64_MAX)) {
        readFail(std::format("'{}': integer out of range", what));
    }
    const int64_t x = v.get<int64_t>();
    if (x < lo || x > hi) readFail(std::format("'{}': {} is outside [{}, {}]", what, x, lo, hi));
    return x;
}

int64_t getInt(const json& o, const char* key, int64_t lo = INT64_MIN, int64_t hi = INT64_MAX) {
    return intValue(needKey(o, key), key, lo, hi);
}

size_t getSize(const json& o, const char* key) {
    return static_cast<size_t>(getInt(o, key, 0));
}

std::string strValue(const json& v, const char* what) {
    if (!v.is_string()) readFail(std::format("'{}': expected a string, got {}", what, v.type_name()));
    return v.get<std::string>();
}

std::string getStr(const json& o, const char* key) { return strValue(needKey(o, key), key); }

bool boolValue(const json& v, const char* what) {
    if (!v.is_boolean()) readFail(std::format("'{}': expected a boolean, got {}", what, v.type_name()));
    return v.get<bool>();
}

bool getBool(const json& o, const char* key) { return boolValue(needKey(o, key), key); }

const json& arrValue(const json& v, const char* what) {
    if (!v.is_array()) readFail(std::format("'{}': expected an array, got {}", what, v.type_name()));
    return v;
}

const json& getArr(const json& o, const char* key) { return arrValue(needKey(o, key), key); }

// ---- value types ----

uint64_t parseHexWord(std::string_view digits, const char* what) {
    uint64_t w = 0;
    for (char c : digits) {
        int d;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'a' && c <= 'f') d = 10 + c - 'a';
        else readFail(std::format("'{}': '{}' is not a lowercase hex digit", what, c));
        w = (w << 4) | static_cast<uint64_t>(d);
    }
    return w;
}

// The inverse of wordsHex: little-endian words, most significant word first in the text.
std::vector<uint64_t> parseWords(const std::string& hex, const char* what) {
    if (hex.size() % 16 != 0) {
        readFail(std::format("'{}': hex length {} is not a multiple of 16", what, hex.size()));
    }
    const size_t n = hex.size() / 16;
    std::vector<uint64_t> words(n);
    for (size_t i = 0; i < n; ++i) {
        words[n - 1 - i] = parseHexWord(std::string_view(hex).substr(i * 16, 16), what);
    }
    return words;
}

BitVectorValue readBitVector(const json& j) {
    checkKeys(j, "bit vector", {"width", "signed"}, {"hex", "elements"});
    const int width = static_cast<int>(getInt(j, "width", 0, INT_MAX));
    const bool isSigned = getBool(j, "signed");
    const json* elements = findKey(j, "elements");
    const json* hexKey = findKey(j, "hex");
    if ((elements == nullptr) == (hexKey == nullptr)) {
        readFail("bit vector: exactly one of 'hex' and 'elements' is required");
    }
    BitVectorValue v;
    if (elements) {
        std::vector<BitVectorValue> elems;
        for (const auto& e : arrValue(*elements, "elements")) elems.push_back(readBitVector(e));
        v = BitVectorValue::aggregate(std::move(elems));
    } else {
        const std::string hex = strValue(*hexKey, "hex");
        if (hex.empty()) {
            v = BitVectorValue::zero(width, isSigned);
        } else {
            try {
                v = BitVectorValue::fromHexString("0x" + hex, width, isSigned);
            } catch (const std::exception& e) {
                readFail(std::format("bit vector hex '{}': {}", hex, e.what()));
            }
        }
        if (wordsHex(v.words()) != hex) {
            readFail(std::format("bit vector hex '{}' is not the canonical encoding of a {}-bit value", hex, width));
        }
    }
    if (v.width() != width || v.isSigned() != isSigned) {
        readFail(std::format("bit vector: width/signed ({}/{}) do not match the value ({}/{})", width,
                             isSigned, v.width(), v.isSigned()));
    }
    return v;
}

Type readType(const json& j) {
    const auto kind = getStr(j, "kind");
    const auto packed = getBool(j, "packed");
    const int bits = static_cast<int>(getInt(j, "width", 0, INT_MAX));
    const bool sign = packed && getBool(j, "signed");
    const auto check = [&](std::initializer_list<const char*> keys) {
        for (const auto& entry : j.items()) {
            const auto& key = entry.key();
            if (key == "kind" || key == "packed" || key == "width" || (packed && key == "signed"))
                continue;
            if (std::find(keys.begin(), keys.end(), key) == keys.end())
                readFail(std::format("type: unknown key '{}'", key));
        }
        for (const auto* key : keys) {
            if (std::string_view(key) != "width_only") (void)needKey(j, key);
        }
    };
    const auto name = [&] { return TypeName{getStr(j, "type_name"), getStr(j, "type_identity")}; };
    const Type result = [&]() -> Type {
        if (kind == "scalar") {
            check({});
            if (!packed) readFail("type: scalar must be packed");
            return Type::makeInteger(1, sign);
        }
        if (kind == "array") {
            if (packed) check({"range", "element", "width_only"});
            else check({"range", "element"});
            const auto& r = needKey(j, "range");
            checkKeys(r, "type range", {"left", "right"});
            const Dimension range{static_cast<int>(getInt(r, "left", INT_MIN, INT_MAX)),
                                  static_cast<int>(getInt(r, "right", INT_MIN, INT_MAX))};
            const Type element = readType(needKey(j, "element"));
            if (packed && !element.packed()) readFail("type: packed array has unpacked element");
            if (findKey(j, "width_only")) {
                // Commit C removes the legacy distinction for width-only vectors.
                if (!getBool(j, "width_only") || range.right != 0 || range.left < 1 ||
                    !std::holds_alternative<Scalar>((*element.packed())->shape) ||
                    (*element.packed())->is_signed != sign)
                    readFail("type: invalid width-only array");
                return Type::makeInteger(range.size(), sign);
            }
            return Type::makeArray(range, element, packed);
        }
        if (kind == "enum") {
            check({"type_name", "type_identity", "base", "members"});
            if (!packed) readFail("type: enum must be packed");
            const Type base = readType(needKey(j, "base"));
            if (!base.packed()) readFail("type: enum base must be packed");
            std::vector<EnumMember> members;
            for (const auto& m : getArr(j, "members")) {
                checkKeys(m, "enum member", {"name", "value"});
                auto value = readBitVector(needKey(m, "value"));
                if (value.width() != base.width() || value.isSigned() != isSigned(base))
                    readFail("type: enum member disagrees with its base type");
                members.push_back({getStr(m, "name"), std::move(value)});
            }
            return Type::makeEnum(name(), base, std::move(members));
        }
        if (kind == "struct" || kind == "union") {
            const char* list = kind == "struct" ? "fields" : "members";
            check({"type_name", "type_identity", list});
            if (!packed && kind == "union") readFail("type: union must be packed");
            std::vector<StructField> fields;
            for (const auto& f : getArr(j, list)) {
                checkKeys(f, "type field", {"name", "type"});
                fields.push_back({getStr(f, "name"), readType(needKey(f, "type"))});
            }
            return kind == "struct" ? Type::makeStruct(name(), packed, std::move(fields))
                                    : Type::makeUnion(name(), std::move(fields));
        }
        readFail(std::format("type: unknown kind '{}'", kind));
    }();
    if (result.width() != bits) readFail("type: stored width differs from computed width");
    if (packed && (*result.packed())->is_signed != sign)
        readFail("type: stored sign differs from computed sign");
    return result;
}

ConstantValue readConstantValue(const json& j) {
    checkKeys(j, "constant value", {"type"}, {"bits", "real", "aggregate"});
    Type type = readType(needKey(j, "type"));
    const json* bits = findKey(j, "bits");
    const json* real = findKey(j, "real");
    const json* agg = findKey(j, "aggregate");
    if ((bits != nullptr) + (real != nullptr) + (agg != nullptr) != 1) {
        readFail("constant value: exactly one of 'bits', 'real', 'aggregate' is required");
    }
    if (bits) {
        checkKeys(*bits, "constant bits", {"width", "signed", "hex"});
        const std::string hex = getStr(*bits, "hex");
        ConstantValue v = ConstantValue::bitWords(std::move(type), parseWords(hex, "hex"));
        if (!v.isBits()) readFail("constant value: 'bits' payload for an aggregate type");
        const auto& b = v.asBits();
        if (b.width != getInt(*bits, "width") || b.is_signed != getBool(*bits, "signed") ||
            wordsHex(b.words) != hex) {
            readFail(std::format("constant value: bits {}/{}/'{}' do not match the type", getInt(*bits, "width"),
                                 getBool(*bits, "signed"), hex));
        }
        return v;
    }
    if (real) {
        const std::string hex = strValue(*real, "real");
        if (hex.size() != 16) readFail("constant value: 'real' must be 16 hex digits");
        return ConstantValue::real(std::move(type), std::bit_cast<double>(parseHexWord(hex, "real")));
    }
    std::vector<ConstantValue> elems;
    for (const auto& e : arrValue(*agg, "aggregate")) elems.push_back(readConstantValue(e));
    return ConstantValue::aggregate(std::move(type), std::move(elems));
}

edge_t readEdge(const json& o, const char* key) {
    const std::string s = getStr(o, key);
    if (s == "posedge") return POSEDGE;
    if (s == "negedge") return NEGEDGE;
    readFail(std::format("'{}': unknown edge '{}'", key, s));
}

HierSignalRef readHierSignalRef(const json& j) {
    checkKeys(j, "signal ref", {"instance_path", "namespace", "name"});
    HierSignalRef r;
    for (const auto& e : getArr(j, "instance_path")) r.instance_path.elems.push_back(strValue(e, "instance_path"));
    const std::string ns = getStr(j, "namespace");
    if (ns == "input") r.ns = SignalNamespace::Input;
    else if (ns == "output") r.ns = SignalNamespace::Output;
    else if (ns == "internal") r.ns = SignalNamespace::Internal;
    else if (ns == "flop_q") r.ns = SignalNamespace::FlopQ;
    else if (ns == "flop_d") r.ns = SignalNamespace::FlopD;
    else readFail(std::format("signal ref: unknown namespace '{}'", ns));
    r.name = getStr(j, "name");
    return r;
}

AggregatePath readAggregatePath(const json& a) {
    AggregatePath path;
    for (const auto& e : arrValue(a, "path")) {
        const std::string kind = getStr(e, "kind");
        AggregatePathElem el;
        if (kind == "field") {
            checkKeys(e, "path element", {"kind", "name"});
            el.kind = AggregatePathElemKind::Field;
            el.field_name = getStr(e, "name");
        } else if (kind == "index") {
            checkKeys(e, "path element", {"kind", "value"});
            el.kind = AggregatePathElemKind::Index;
            el.index = getInt(e, "value");
        } else {
            readFail(std::format("path element: unknown kind '{}'", kind));
        }
        path.push_back(std::move(el));
    }
    return path;
}

bool isKnownOp(int i) { return std::string_view(to_string(static_cast<DFGOp>(i))) != "UNKNOWN"; }

DFGOp opFromString(const std::string& s) {
    static const std::map<std::string, DFGOp> ops = [] {
        std::map<std::string, DFGOp> m;
        for (int i = 0; i <= static_cast<int>(DFGOp::REDUCTION_XNOR); ++i) {
            if (isKnownOp(i)) m.emplace(to_string(static_cast<DFGOp>(i)), static_cast<DFGOp>(i));
        }
        return m;
    }();
    auto it = ops.find(s);
    if (it == ops.end()) readFail(std::format("unknown op '{}'", s));
    return it->second;
}

} // namespace

struct MateIRJsonReader {
    std::vector<std::string> locFiles;
    std::vector<DFG*> chain;  // DFG of each module from the top to the module being read (null: none)
    size_t clockCount = 0;
    size_t resetCount = 0;

    // ---- ids ----

    ClockId clockId(const json& v, const char* what) const {
        const int64_t x = intValue(v, what, 0, UINT32_MAX);
        if (static_cast<uint32_t>(x) != InvalidClockId.value && static_cast<size_t>(x) >= clockCount) {
            readFail(std::format("'{}': ClockId {} is not in the clock registry ({} clocks)", what, x, clockCount));
        }
        return ClockId{static_cast<uint32_t>(x)};
    }

    ResetId resetId(const json& v, const char* what) const {
        const int64_t x = intValue(v, what, 0, UINT32_MAX);
        if (static_cast<uint32_t>(x) != InvalidResetId.value && static_cast<size_t>(x) >= resetCount) {
            readFail(std::format("'{}': ResetId {} is not in the reset registry ({} resets)", what, x, resetCount));
        }
        return ResetId{static_cast<uint32_t>(x)};
    }

    ResetDomains readResetDomains(const json& a) const {
        ResetDomains d;
        for (const auto& e : arrValue(a, "reset_domains")) {
            const ResetId id = resetId(e, "reset_domains");
            if (!d.ids.empty() && !(d.ids.back() < id)) {
                readFail("reset_domains: ids must be strictly increasing");
            }
            d.ids.push_back(id);
        }
        return d;
    }

    SyncType readSyncType(const json& j) const {
        const std::string kind = getStr(j, "kind");
        if (kind == "sync") {
            checkKeys(j, "sync_type", {"kind", "clock_domain", "reset_domains"});
            return SyncSignal{clockId(needKey(j, "clock_domain"), "clock_domain"),
                              readResetDomains(needKey(j, "reset_domains"))};
        }
        if (kind == "clock") {
            checkKeys(j, "sync_type", {"kind", "clock_domain"});
            return ClockSignal{clockId(needKey(j, "clock_domain"), "clock_domain")};
        }
        if (kind == "reset") {
            checkKeys(j, "sync_type", {"kind", "reset_domain"});
            return ResetSignal{resetId(needKey(j, "reset_domain"), "reset_domain")};
        }
        if (kind == "async") {
            checkKeys(j, "sync_type", {"kind"});
            return AsyncSignal{};
        }
        if (kind == "static") {
            checkKeys(j, "sync_type", {"kind"});
            return StaticSignal{};
        }
        readFail(std::format("sync_type: unknown kind '{}'", kind));
    }

    SourceLoc readLoc(const json& j) const {
        checkKeys(j, "loc", {"file", "line", "column"}, {"member_path"});
        const size_t file = getSize(j, "file");
        if (file >= locFiles.size()) {
            readFail(std::format("loc: file index {} out of range ({} loc_files)", file, locFiles.size()));
        }
        SourceLoc loc;
        loc.file = locFiles[file];
        loc.line = getSize(j, "line");
        loc.column = getSize(j, "column");
        if (const json* mp = findKey(j, "member_path")) {
            for (const auto& e : arrValue(*mp, "member_path")) {
                loc.member_path.push_back(static_cast<uint32_t>(intValue(e, "member_path", 0, UINT32_MAX)));
            }
        }
        return loc;
    }

    // ---- node references ----

    DFGNode* lookup(size_t up, size_t index, const char* what) const {
        const size_t depth = chain.size() - 1;
        if (up > depth) {
            readFail(std::format("'{}': up {} exceeds the module depth {}", what, up, depth));
        }
        const DFG* dfg = chain[chain.size() - 1 - up];
        if (!dfg) {
            readFail(std::format("'{}': {} reference into a module without a DFG", what,
                                 up == 0 ? "own-DFG" : "ancestor-DFG"));
        }
        if (index >= dfg->nodes.size()) {
            readFail(std::format("'{}': node index {} out of range (DFG has {} nodes)", what, index,
                                 dfg->nodes.size()));
        }
        return dfg->nodes[index].get();
    }

    // Binding reference: an index into the own DFG, or {"up": k >= 1, "node": index}.
    DFGNode* readNodeRef(const json& v, const char* what) const {
        if (v.is_number_integer()) return lookup(0, static_cast<size_t>(intValue(v, what, 0, INT64_MAX)), what);
        checkKeys(v, what, {"up", "node"});
        const size_t up = static_cast<size_t>(getInt(v, "up", 1));
        return lookup(up, getSize(v, "node"), what);
    }

    DFGOutput readOwnEdge(const json& v, const char* what) const {
        checkKeys(v, what, {"node", "port"});
        return DFGOutput(lookup(0, getSize(v, "node"), what), static_cast<int>(getInt(v, "port", 0, INT_MAX)));
    }

    // Instance-input driver: {"up"?: k >= 1, "node", "port"}.
    DFGOutput readDriver(const json& v, const char* what) const {
        checkKeys(v, what, {"node", "port"}, {"up"});
        size_t up = 0;
        if (const json* u = findKey(v, "up")) up = static_cast<size_t>(intValue(*u, "up", 1, INT64_MAX));
        return DFGOutput(lookup(up, getSize(v, "node"), what), static_cast<int>(getInt(v, "port", 0, INT_MAX)));
    }

    std::vector<DFGNode*> readNodeList(const json& a, const char* what) const {
        std::vector<DFGNode*> out;
        for (const auto& e : arrValue(a, what)) out.push_back(readNodeRef(e, what));
        return out;
    }

    std::vector<AggregateLeafBinding> readLeafBindings(const json& a, const char* what, bool allowNullLeaf) const {
        std::vector<AggregateLeafBinding> out;
        size_t i = 0;
        for (const auto& l : arrValue(a, what)) {
            CtxScope scope(std::format("{} [{}]", what, i++));
            checkKeys(l, "aggregate leaf", {"leaf", "name", "path", "type"});
            DFGNode* node = nullptr;
            const json& leaf = needKey(l, "leaf");
            if (leaf.is_null()) {
                if (!allowNullLeaf) readFail("aggregate leaf: null leaf is only allowed on flops");
            } else {
                node = readNodeRef(leaf, "leaf");
            }
            std::string name = getStr(l, "name");
            AggregatePath path = readAggregatePath(needKey(l, "path"));
            out.push_back({node, std::move(name), std::move(path), readType(needKey(l, "type"))});
        }
        return out;
    }

    // ---- DFG ----

    void readNodeCommon(const json& nj, DFGNode& node) const {
        node.debug_id = static_cast<uint64_t>(getInt(nj, "debug_id", 0));
        if (const json* v = findKey(nj, "name")) node.name = strValue(*v, "name");
        if (const json* v = findKey(nj, "instance_path")) node.instance_path = strValue(*v, "instance_path");
        if (const json* v = findKey(nj, "type")) {
            checkKeys(*v, "DFG node type", {"kind", "width", "metadata"});
            const auto& metadata = needKey(*v, "metadata");
            checkKeys(metadata, "DFG node integer metadata", {"info", "is_signed"});
            if (getStr(*v, "kind") != "integer" || getStr(metadata, "info") != "integer" ||
                getBool(metadata, "is_signed")) {
                readFail("DFG node type must be a width-only unsigned integer");
            }
            node.value_width = static_cast<int>(getInt(*v, "width", 0, INT_MAX));
        }
        if (const json* v = findKey(nj, "loc")) node.loc = readLoc(*v);
    }

    void readDfg(DFG& dfg, const json& dj) {
        checkKeys(dj, "dfg", {"next_debug_id", "nodes", "inputs", "outputs", "constants"});
        const json& nodes = getArr(dj, "nodes");

        // Phase 1: create every node (op known, payload empty) so all indices resolve.
        std::vector<DFGOp> ops;
        ops.reserve(nodes.size());
        dfg.nodes.reserve(nodes.size());
        for (size_t i = 0; i < nodes.size(); ++i) {
            CtxScope scope(std::format("node {}", i));
            const json& nj = nodes[i];
            if (!nj.is_object()) readFail("expected an object");
            ops.push_back(opFromString(getStr(nj, "op")));
            dfg.nodes.push_back(dfg.makeNode(DFGInputPayload{}));
            readNodeCommon(nj, *dfg.nodes.back());
        }

        // Phase 2: payloads and edges.
        for (size_t i = 0; i < nodes.size(); ++i) {
            CtxScope scope(std::format("node {}", i));
            readPayload(*dfg.nodes[i], ops[i], nodes[i]);
        }

        readNameMap(dfg.inputs, dj, "inputs");
        readNameMap(dfg.outputs, dj, "outputs");
        readNameMap(dfg.constants, dj, "constants");
        // debug_id is not checked against next_debug_id or for uniqueness: dfg_inline moves nodes
        // from submodule DFGs into their parent keeping the debug_id they had there, so a valid
        // final IR has duplicate ids in one DFG and ids >= next_debug_id.
        dfg.next_debug_id_ = static_cast<uint64_t>(getInt(dj, "next_debug_id", 1));
    }

    void readNameMap(std::map<std::string, DFGNode*>& out, const json& dj, const char* key) const {
        const json& m = needKey(dj, key);
        if (!m.is_object()) readFail(std::format("'{}': expected an object", key));
        for (auto it = m.begin(); it != m.end(); ++it) {
            const std::string what = std::format("{} map entry '{}'", key, it.key());
            out.emplace(it.key(), lookup(0, static_cast<size_t>(intValue(it.value(), key, 0, INT64_MAX)),
                                         what.c_str()));
        }
    }

    void readPayload(DFGNode& node, DFGOp op, const json& nj) const {
        // Keys shared by every op, plus the op's own.
        auto check = [&](std::initializer_list<std::string_view> extraRequired,
                         std::initializer_list<std::string_view> extraOptional) {
            std::vector<std::string_view> req = {"op", "debug_id"};
            req.insert(req.end(), extraRequired.begin(), extraRequired.end());
            std::vector<std::string_view> opt = {"name", "instance_path", "type", "loc"};
            opt.insert(opt.end(), extraOptional.begin(), extraOptional.end());
            checkKeys(nj, to_string(op), req, opt);
        };
        switch (op) {
            case DFGOp::INPUT:
                check({}, {});
                node.payload_ = DFGInputPayload{};
                break;
            case DFGOp::X:
                check({}, {});
                node.payload_ = DFGXPayload{};
                break;
            case DFGOp::OUTPUT:
            case DFGOp::SIGNAL: {
                check({}, {"driver"});
                std::optional<DFGOutput> driver;
                if (const json* d = findKey(nj, "driver")) driver = readOwnEdge(*d, "driver");
                if (op == DFGOp::OUTPUT) node.payload_ = DFGOutputPayload{driver};
                else node.payload_ = DFGSignalPayload{driver};
                break;
            }
            case DFGOp::CONST: {
                check({"bits"}, {});
                BitVectorValue bits = readBitVector(needKey(nj, "bits"));
                if (bits.isAggregate()) readFail("CONST: bits must not be an aggregate");
                node.payload_ = DFGConstPayload{std::move(bits)};
                break;
            }
            case DFGOp::SLICE: {
                check({"source", "bit_indices"}, {});
                DFGSlicePayload p{readOwnEdge(needKey(nj, "source"), "source"), {}};
                for (const auto& e : getArr(nj, "bit_indices")) {
                    p.bit_indices.push_back(intValue(e, "bit_indices", INT64_MIN, INT64_MAX));
                }
                node.payload_ = std::move(p);
                break;
            }
            case DFGOp::CONCAT: {
                check({"parts"}, {});
                DFGConcatPayload p;
                for (const auto& e : getArr(nj, "parts")) p.parts.push_back(readOwnEdge(e, "part"));
                node.payload_ = std::move(p);
                break;
            }
            case DFGOp::MUX: {
                check({"selector", "arms"}, {"default"});
                DFGMuxPayload p{readOwnEdge(needKey(nj, "selector"), "selector"), {}, std::nullopt};
                for (const auto& aj : getArr(nj, "arms")) {
                    checkKeys(aj, "mux arm", {"keys", "data"});
                    std::vector<DFGMuxKey> keysV;
                    for (const auto& kj : getArr(aj, "keys")) {
                        checkKeys(kj, "mux key", {"value", "mask"});
                        keysV.push_back({readBitVector(needKey(kj, "value")), readBitVector(needKey(kj, "mask"))});
                    }
                    p.arms.push_back({std::move(keysV), readOwnEdge(needKey(aj, "data"), "arm data")});
                }
                if (const json* d = findKey(nj, "default")) p.default_data = readOwnEdge(*d, "default");
                node.payload_ = std::move(p);
                break;
            }
            default:
                if (isUnaryDFGOp(op)) {
                    check({"operand"}, {});
                    node.payload_ = DFGUnaryPayload{op, readOwnEdge(needKey(nj, "operand"), "operand")};
                } else if (isBinaryDFGOp(op)) {
                    check({"lhs", "rhs"}, {});
                    node.payload_ = DFGBinaryPayload{op, readOwnEdge(needKey(nj, "lhs"), "lhs"),
                                                     readOwnEdge(needKey(nj, "rhs"), "rhs")};
                } else {
                    readFail(std::format("unhandled op {}", to_string(op)));
                }
                break;
        }
    }

    // ---- module ----

    Param readParam(const json& j) const {
        checkKeys(j, "param", {"name", "type", "value", "dfg_node"});
        const std::string name = getStr(j, "name");
        CtxScope scope("param '" + name + "'");
        Param p{{name, readType(needKey(j, "type"))}};
        p.value = readConstantValue(needKey(j, "value"));
        const json& n = needKey(j, "dfg_node");
        p.dfg_node = n.is_null() ? nullptr : readNodeRef(n, "dfg_node");
        return p;
    }

    ModuleNode readModuleNode(const json& j) const {
        checkKeys(j, "module node", {"name", "type", "role", "sync_type", "aggregate_leaves", "leaves"}, {"loc"});
        const std::string name = getStr(j, "name");
        CtxScope scope("node '" + name + "'");
        ModuleNode n{{name, readType(needKey(j, "type"))}};
        const std::string role = getStr(j, "role");
        if (role == "input") n.role = ModuleNodeRole::Input;
        else if (role == "output") n.role = ModuleNodeRole::Output;
        else if (role == "internal") n.role = ModuleNodeRole::Internal;
        else readFail(std::format("unknown role '{}'", role));
        n.sync_type = readSyncType(needKey(j, "sync_type"));
        if (const json* loc = findKey(j, "loc")) n.loc = readLoc(*loc);
        n.binding.aggregate_leaves = readLeafBindings(needKey(j, "aggregate_leaves"), "aggregate_leaves", false);
        n.binding.leaves = readNodeList(needKey(j, "leaves"), "leaves");
        return n;
    }

    FlopInfo readFlop(const json& j, const std::vector<std::shared_ptr<const FlopDeclaration>>& decls) const {
        checkKeys(j, "flop", {"name", "type", "flop_type", "reset_value", "initial_values", "clock_domain",
                              "reset_domains", "aggregate_leaves", "d_leaves", "q_leaves", "loc", "synchronizer",
                              "declaration"});
        const std::string name = getStr(j, "name");
        CtxScope scope("flop '" + name + "'");
        FlopInfo f{.name = name, .type = readType(needKey(j, "type"))};
        const size_t declIdx = getSize(j, "declaration");
        if (declIdx >= decls.size()) {
            readFail(std::format("declaration index {} out of range (flop_declarations has {})", declIdx, decls.size()));
        }
        f.declaration = decls[declIdx];
        const std::string ft = getStr(j, "flop_type");
        if (ft == "d") f.flop_type = FLOP_D;
        else readFail(std::format("unknown flop_type '{}'", ft));
        const json& rv = needKey(j, "reset_value");
        if (!rv.is_null()) f.reset_value = readBitVector(rv);
        for (const auto& v : getArr(j, "initial_values")) f.initial_values.push_back(readBitVector(v));
        f.clock_domain = clockId(needKey(j, "clock_domain"), "clock_domain");
        f.reset_domains = readResetDomains(needKey(j, "reset_domains"));
        f.binding.aggregate_leaves = readLeafBindings(needKey(j, "aggregate_leaves"), "aggregate_leaves", true);
        f.binding.d_leaves = readNodeList(needKey(j, "d_leaves"), "d_leaves");
        f.binding.q_leaves = readNodeList(needKey(j, "q_leaves"), "q_leaves");
        const json& lj = needKey(j, "loc");
        if (!lj.is_null()) f.loc = readLoc(lj);
        const json& sj = needKey(j, "synchronizer");
        if (!sj.is_null()) {
            checkKeys(sj, "synchronizer", {"origin"});
            const std::string o = getStr(sj, "origin");
            if (o == "cdc_yaml") f.synchronizer = SynchronizerOrigin::CdcYaml;
            else if (o == "inferred") f.synchronizer = SynchronizerOrigin::Inferred;
            else readFail(std::format("unknown synchronizer origin '{}'", o));
        }
        return f;
    }

    ModuleInstanceBinding readInstanceBinding(const json& j) const {
        checkKeys(j, "instance binding", {"instance_name", "module_type", "inputs", "output_bindings"}, {"loc"});
        ModuleInstanceBinding b;
        b.instance_name = getStr(j, "instance_name");
        CtxScope scope("instance '" + b.instance_name + "'");
        b.module_type = getStr(j, "module_type");
        for (const auto& in : getArr(j, "inputs")) {
            checkKeys(in, "instance input", {"port_name", "leaf_name", "path", "driver"});
            b.inputs.push_back({getStr(in, "port_name"), getStr(in, "leaf_name"),
                                readAggregatePath(needKey(in, "path")),
                                readDriver(needKey(in, "driver"), "driver")});
        }
        for (const auto& out : getArr(j, "output_bindings")) {
            checkKeys(out, "instance output", {"port_name", "leaf_name", "path", "placeholder"});
            b.output_bindings.push_back({getStr(out, "port_name"), getStr(out, "leaf_name"),
                                         readAggregatePath(needKey(out, "path")),
                                         readNodeRef(needKey(out, "placeholder"), "placeholder")});
        }
        if (const json* l = findKey(j, "loc")) b.loc = readLoc(*l);
        return b;
    }

    Module readModule(const json& mj, const std::string& parentPath, bool isTop) {
        checkKeys(mj, "module", {"name", "instance_name", "external", "parameters", "localparams", "named_types",
                                 "nodes", "flop_declarations", "flops", "instance_bindings", "dfg", "submodules",
                                 "instance_loc"});
        Module m;
        m.name = getStr(mj, "name");
        m.instance_name = getStr(mj, "instance_name");
        const std::string path = isTop ? m.name : parentPath + "." + m.instance_name;
        CtxScope scope("module '" + path + "'");
        m.external = getBool(mj, "external");
        const json& ilj = needKey(mj, "instance_loc");
        if (!ilj.is_null()) m.instance_loc = readLoc(ilj);

        // The module's own DFG nodes exist before anything is resolved (here or in a descendant).
        const json& dj = needKey(mj, "dfg");
        if (!dj.is_null()) m.dfg = std::make_unique<DFG>();
        chain.push_back(m.dfg.get());
        struct Pop {
            std::vector<DFG*>& c;
            ~Pop() { c.pop_back(); }
        } pop{chain};
        if (m.dfg) readDfg(*m.dfg, dj);

        for (const auto& p : getArr(mj, "parameters")) m.parameters.push_back(readParam(p));
        for (const auto& p : getArr(mj, "localparams")) m.localparams.push_back(readParam(p));
        for (const auto& t : getArr(mj, "named_types")) {
            checkKeys(t, "named type", {"name", "type"});
            const std::string name = getStr(t, "name");
            if (!m.named_types.emplace(name, readType(needKey(t, "type"))).second) {
                readFail(std::format("duplicate named type '{}'", name));
            }
        }
        for (const auto& n : getArr(mj, "nodes")) {
            ModuleNode node = readModuleNode(n);
            const std::string name = node.name;
            if (!m.nodes.emplace(name, std::move(node)).second) {
                readFail(std::format("duplicate module node '{}'", name));
            }
        }
        std::vector<std::shared_ptr<const FlopDeclaration>> flopDecls;
        for (const auto& d : getArr(mj, "flop_declarations")) {
            checkKeys(d, "flop declaration", {"name", "type"});
            const std::string name = getStr(d, "name");
            CtxScope declScope("flop declaration '" + name + "'");
            flopDecls.push_back(std::make_shared<FlopDeclaration>(
                FlopDeclaration{name, readType(needKey(d, "type"))}));
        }
        for (const auto& f : getArr(mj, "flops")) m.flops.push_back(readFlop(f, flopDecls));
        for (const auto& b : getArr(mj, "instance_bindings")) m.instance_bindings.push_back(readInstanceBinding(b));
        for (const auto& s : getArr(mj, "submodules")) m.hierarchyInstantiation.push_back(readModule(s, path, false));
        return m;
    }

    // ---- top level ----

    MateIR read(const json& root, const MateIRReadOptions& options) {
        if (!root.is_object()) readFail("the top level must be an object");
        // Version gate first: a file from another format/build must say so, not "unknown key".
        const json* fv = findKey(root, "format_version");
        if (!fv || !fv->is_number_integer() || fv->get<int64_t>() != kMateIRFormatVersion) {
            readFail(std::format("format_version {} does not match this build's {}",
                                 fv ? fv->dump() : "(missing)", kMateIRFormatVersion));
        }
        const json* mv = findKey(root, "mate_version");
        if (options.check_mate_version &&
            (!mv || !mv->is_string() || mv->get<std::string>() != MATE_VERSION_STRING)) {
            readFail(std::format("mate_version {} does not match this build's \"{}\"; regenerate the IR with "
                                 "this mate", mv ? mv->dump() : "(missing)", MATE_VERSION_STRING));
        }
        checkKeys(root, "mateir", {"format_version", "mate_version", "frontend_module_count", "source_files",
                                   "loc_files", "clocks", "resets", "lang_metadata", "top"});
        MateIR ir;
        ir.frontend_module_count = getSize(root, "frontend_module_count");
        for (const auto& s : getArr(root, "source_files")) ir.source_files.push_back(strValue(s, "source_files"));
        for (const auto& s : getArr(root, "loc_files")) locFiles.push_back(strValue(s, "loc_files"));

        const json& clocks = getArr(root, "clocks");
        const json& resets = getArr(root, "resets");
        clockCount = clocks.size();
        resetCount = resets.size();
        for (size_t i = 0; i < clocks.size(); ++i) {
            CtxScope scope(std::format("clock {}", i));
            const json& c = clocks[i];
            checkKeys(c, "clock", {"id", "display_name", "edge", "source"}, {"derived_from"});
            ClockDomain d;
            d.id = ClockId{static_cast<uint32_t>(getInt(c, "id", 0, UINT32_MAX))};
            if (d.id.value != i) readFail(std::format("clock id {} != its position {}", d.id.value, i));
            d.display_name = getStr(c, "display_name");
            d.edge = readEdge(c, "edge");
            d.source = readHierSignalRef(needKey(c, "source"));
            if (const json* df = findKey(c, "derived_from")) {
                const ClockId id = clockId(*df, "derived_from");
                if (id == InvalidClockId) readFail("derived_from is invalid");
                d.derived_from = id;
            }
            ir.clocks.push_back(std::move(d));
        }
        for (size_t i = 0; i < resets.size(); ++i) {
            CtxScope scope(std::format("reset {}", i));
            const json& r = resets[i];
            checkKeys(r, "reset", {"id", "display_name", "active_edge", "source"});
            ResetDomain d;
            d.id = ResetId{static_cast<uint32_t>(getInt(r, "id", 0, UINT32_MAX))};
            if (d.id.value != i) readFail(std::format("reset id {} != its position {}", d.id.value, i));
            d.display_name = getStr(r, "display_name");
            d.active_edge = readEdge(r, "active_edge");
            d.source = readHierSignalRef(needKey(r, "source"));
            ir.resets.push_back(std::move(d));
        }
        for (size_t i = 0; i < ir.clocks.size(); ++i) rootClock(ir.clocks, ir.clocks[i].id);  // throws on a cycle

        const json& lm = needKey(root, "lang_metadata");
        checkKeys(lm, "lang_metadata", {"records"});
        for (const auto& rj : getArr(lm, "records")) {
            checkKeys(rj, "lang record", {"kind", "name", "attrs", "bindings"});
            LangMetaRecord rec;
            rec.kind = getStr(rj, "kind");
            rec.name = getStr(rj, "name");
            const json& attrs = needKey(rj, "attrs");
            if (!attrs.is_object()) readFail("lang record: attrs must be an object");
            for (auto it = attrs.begin(); it != attrs.end(); ++it) rec.attrs[it.key()] = strValue(it.value(), "attrs");
            for (const auto& bj : getArr(rj, "bindings")) {
                checkKeys(bj, "lang binding", {"role", "anchor"});
                const json& aj = needKey(bj, "anchor");
                checkKeys(aj, "lang anchor", {"module_path", "entity", "name"});
                rec.bindings.push_back({getStr(bj, "role"),
                                        {getStr(aj, "module_path"), getStr(aj, "entity"), getStr(aj, "name")}});
            }
            ir.lang_metadata.records.push_back(std::move(rec));
        }

        ir.top = readModule(needKey(root, "top"), "", true);
        return ir;
    }
};

namespace {

void validateLoaded(const Module& m) {
    CtxScope scope("module '" + m.name + "' (" + m.instance_name + ")");
    validateModuleNodeNamespace(m);
    if (m.dfg) {
        m.dfg->validate();
        m.dfg->validateNoOrphans();
        m.dfg->validateStrictLiveDFG();
    }
    for (const auto& s : m.hierarchyInstantiation) validateLoaded(s);
}

} // namespace

MateIR readMateIRJson(std::istream& is) {
    return readMateIRJson(is, MateIRReadOptions{});
}

MateIR readMateIRJson(std::istream& is, const MateIRReadOptions& options) {
    json root;
    try {
        root = json::parse(is);
    } catch (const json::exception& e) {
        throw CompilerError(std::string("readMateIRJson: malformed JSON: ") + e.what());
    }
    g_readCtx.clear();
    MateIRJsonReader reader;
    MateIR ir = reader.read(root, options);
    // The same checks the pipeline runs on its final IR.
    validateLoaded(ir.top);
    validateFlopDeclarations(ir.top);
    validateNoCombLoops(ir.top);
    validateBoundLeafInvariants(ir.top);
    validateLangMetadata(ir.lang_metadata, ir.top);
    return ir;
}

} // namespace mate
