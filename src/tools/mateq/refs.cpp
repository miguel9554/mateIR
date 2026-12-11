#include "tools/mateq/refs.h"

#include <algorithm>
#include <cctype>
#include <format>
#include <regex>

namespace mateq {
namespace {

bool allDigits(const std::string& s) {
    return !s.empty() && std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isdigit(c); });
}

int toInt(const std::string& s, const std::string& what) {
    if (!allDigits(s) || s.size() > 9) throw UsageError("bad number in " + what + ": '" + s + "'");
    return std::stoi(s);
}

void escapeInto(std::string& out, char c) {
    if (std::isalnum(static_cast<unsigned char>(c)) || c == '_') out += c;
    else {
        out += '\\';
        out += c;
    }
}

// Translates a glob to a regex. inst=true: '*' stays inside one segment, '**' crosses segments
// (and may match zero segments next to a '.').
std::string globRegex(const std::string& p, bool inst) {
    std::string out;
    for (size_t i = 0; i < p.size();) {
        if (p[i] != '*') {
            escapeInto(out, p[i]);
            ++i;
            continue;
        }
        size_t j = i;
        while (j < p.size() && p[j] == '*') ++j;
        const bool dbl = j - i >= 2;
        if (!inst) {
            out += ".*";
        } else if (!dbl) {
            out += "[^./]*";
        } else {
            const bool before_dot = i > 0 && p[i - 1] == '.';
            const bool after_dot = j < p.size() && p[j] == '.';
            if (before_dot && after_dot) {
                out.resize(out.size() - 2);  // drop the escaped '.' before
                out += "(?:\\..*)?";
            } else if (before_dot && j == p.size()) {
                out.resize(out.size() - 2);
                out += "(?:\\..*)?";
            } else if (i == 0 && after_dot) {
                out += "(?:.*\\.)?";
                ++j;  // consume the '.'
            } else {
                out += ".*";
            }
        }
        i = j;
    }
    return out;
}

std::regex compile(const std::string& p, bool inst) {
    try {
        return std::regex(globRegex(p, inst));
    } catch (const std::regex_error& e) {
        throw UsageError("bad glob '" + p + "': " + e.what());
    }
}

int widthOf(const Index& ix, const Target& t) {
    const Obj& o = ix.objs[t.obj];
    if (t.leaf >= 0) return o.leaves[t.leaf].width;
    if (o.aggregate) return -1;
    return o.leaves.at(0).width;
}

} // namespace

ParsedRef parseRef(const std::string& text) {
    ParsedRef r;
    const auto colon = text.find(':');
    if (colon == std::string::npos || !parseKind(text.substr(0, colon), r.kind)) {
        throw UsageError("bad ref '" + text + "': expected <kind>:<body> with kind inst|port|sig|flop|param|clock|reset|node");
    }
    std::string rest = text.substr(colon + 1);
    if (rest.empty()) throw UsageError("bad ref '" + text + "': empty body");

    // @[hi:lo] / @[i]
    if (rest.back() == ']') {
        const auto at = rest.rfind("@[");
        if (at == std::string::npos) {
            // A '[' index belongs to an aggregate leaf name: leave it alone.
        } else {
            const std::string spec = rest.substr(at + 2, rest.size() - at - 3);
            const auto sep = spec.find(':');
            int hi, lo;
            if (sep == std::string::npos) hi = lo = toInt(spec, text);
            else {
                hi = toInt(spec.substr(0, sep), text);
                lo = toInt(spec.substr(sep + 1), text);
            }
            if (hi < lo) throw UsageError("bad bit range in '" + text + "': hi < lo");
            r.bits = std::make_pair(hi, lo);
            rest.resize(at);
        }
    }
    if (r.kind == Kind::Flop && rest.size() > 2 && (rest.ends_with(":q") || rest.ends_with(":d"))) {
        r.part = rest.back();
        rest.resize(rest.size() - 2);
    }
    if (rest.empty()) throw UsageError("bad ref '" + text + "': empty body");
    r.glob = rest.find('*') != std::string::npos;

    switch (r.kind) {
        case Kind::Clock:
        case Kind::Reset:
        case Kind::Node:
            if (r.bits || r.part) throw UsageError("bad ref '" + text + "': no suffix allowed on " + kindName(r.kind));
            r.id = toInt(rest, text);
            return r;
        case Kind::Inst:
            if (r.bits || r.part) throw UsageError("bad ref '" + text + "': no suffix allowed on inst");
            r.inst = rest;
            return r;
        default: break;
    }
    if (r.kind == Kind::Param && r.bits) throw UsageError("bad ref '" + text + "': bit range on a parameter");
    const auto slash = rest.find('/');
    if (slash == std::string::npos || slash == 0 || slash + 1 == rest.size()) {
        throw UsageError("bad ref '" + text + "': expected <instance path>/<name>");
    }
    r.inst = rest.substr(0, slash);
    r.local = rest.substr(slash + 1);
    if (r.local.find('/') != std::string::npos) throw UsageError("bad ref '" + text + "': more than one '/'");
    return r;
}

std::vector<Target> matchRefs(const Index& ix, const std::string& pattern, std::optional<Kind> kind) {
    std::vector<Target> out;
    Kind pk;
    const auto colon = pattern.find(':');
    const bool prefixed = colon != std::string::npos && parseKind(pattern.substr(0, colon), pk);
    auto wanted = [&](Kind k) { return !kind || *kind == k; };

    if (!prefixed) {
        if (pattern.find('/') != std::string::npos) throw UsageError("bad pattern '" + pattern + "': '/' needs a kind: prefix");
        const std::regex re = compile(pattern, false);
        for (size_t i = 0; i < ix.insts.size(); ++i) {
            const Inst& in = ix.insts[i];
            const std::string& own = in.parent < 0 ? in.mod->name : in.mod->instance_name;
            if (wanted(Kind::Inst) && std::regex_match(own, re)) {
                Target t;
                t.kind = Kind::Inst;
                t.id = static_cast<int>(i);
                out.push_back(t);
            }
            for (int o = in.obj_begin; o < in.obj_end; ++o) {
                const Obj& ob = ix.objs[o];
                if (!wanted(ob.kind) || !std::regex_match(ob.name, re)) continue;
                Target t;
                t.kind = ob.kind;
                t.obj = o;
                out.push_back(t);
            }
        }
        return out;
    }

    const ParsedRef pr = parseRef(pattern);
    if (pr.bits) throw UsageError("bit range in a glob: '" + pattern + "'");
    if (!wanted(pr.kind)) return out;
    if (pr.kind == Kind::Clock || pr.kind == Kind::Reset || pr.kind == Kind::Node) {
        throw UsageError("glob not supported for " + std::string(kindName(pr.kind)) + " refs");
    }
    const std::regex inst_re = compile(pr.inst, true);
    const std::regex local_re = pr.kind == Kind::Inst ? std::regex() : compile(pr.local, false);
    for (size_t i = 0; i < ix.insts.size(); ++i) {
        const Inst& in = ix.insts[i];
        if (!std::regex_match(in.path, inst_re)) continue;
        if (pr.kind == Kind::Inst) {
            Target t;
            t.kind = Kind::Inst;
            t.id = static_cast<int>(i);
            out.push_back(t);
            continue;
        }
        for (int o = in.obj_begin; o < in.obj_end; ++o) {
            const Obj& ob = ix.objs[o];
            if (ob.kind != pr.kind) continue;
            Target t;
            t.kind = ob.kind;
            t.obj = o;
            t.part = pr.part;
            if (std::regex_match(ob.name, local_re)) {
                out.push_back(t);
                continue;
            }
            if (!ob.aggregate) continue;
            for (size_t l = 0; l < ob.leaves.size(); ++l) {
                if (std::regex_match(ob.leaves[l].name, local_re)) {
                    t.leaf = static_cast<int>(l);
                    out.push_back(t);
                }
            }
        }
    }
    return out;
}

Target resolveRef(const Index& ix, const std::string& text) {
    const ParsedRef pr = parseRef(text);
    Target t;
    t.kind = pr.kind;
    switch (pr.kind) {
        case Kind::Clock:
            if (pr.id >= static_cast<int>(ix.ir.clocks.size())) throw UsageError("ref not found: " + text);
            t.id = pr.id;
            return t;
        case Kind::Reset:
            if (pr.id >= static_cast<int>(ix.ir.resets.size())) throw UsageError("ref not found: " + text);
            t.id = pr.id;
            return t;
        case Kind::Node:
            if (pr.id >= static_cast<int>(ix.nodes.size())) throw UsageError("ref not found: " + text);
            t.id = pr.id;
            return t;
        default: break;
    }
    if (pr.glob) {
        auto m = matchRefs(ix, text.substr(0, text.find('@')), pr.kind);
        if (m.size() != 1) {
            throw UsageError(std::format("'{}' matches {} objects, expected exactly one", text, m.size()));
        }
        t = m[0];
        t.bits = pr.bits;
        if (pr.part) t.part = pr.part;
    } else {
        const std::string key = std::string(kindName(pr.kind)) + ":" + pr.inst + (pr.kind == Kind::Inst ? "" : "/" + pr.local);
        auto it = ix.exact.find(key);
        if (it == ix.exact.end()) throw UsageError("ref not found: " + text);
        if (it->second.size() != 1) throw UsageError("ambiguous ref (matches more than one object): " + text);
        t = it->second[0];
        t.part = pr.part;
        t.bits = pr.bits;
    }
    if (t.part && !(t.kind == Kind::Flop)) throw UsageError("':q'/':d' only apply to flops: " + text);
    if (t.bits) {
        if (t.kind == Kind::Inst || t.kind == Kind::Param) throw UsageError("bit range on " + std::string(kindName(t.kind)) + ": " + text);
        const int w = widthOf(ix, t);
        if (w < 0) throw UsageError("bit range on an aggregate (select a leaf first): " + text);
        if (t.bits->first >= w) throw UsageError(std::format("bit {} out of range for width {}: {}", t.bits->first, w, text));
    }
    return t;
}

std::string targetRef(const Index& ix, const Target& t) {
    switch (t.kind) {
        case Kind::Inst: return "inst:" + ix.insts[t.id].path;
        case Kind::Clock: return "clock:" + std::to_string(t.id);
        case Kind::Reset: return "reset:" + std::to_string(t.id);
        case Kind::Node: return "node:" + std::to_string(t.id);
        default: break;
    }
    std::string ref = ix.leafRef({t.obj, t.leaf < 0 ? 0 : t.leaf, t.part});
    if (t.leaf < 0 && ix.objs[t.obj].aggregate) {
        ref = ix.objs[t.obj].ref;
        if (t.part) ref += std::string(":") + t.part;
    }
    if (t.bits) {
        ref += t.bits->first == t.bits->second ? std::format("@[{}]", t.bits->first)
                                                : std::format("@[{}:{}]", t.bits->first, t.bits->second);
    }
    return ref;
}

int resolveInst(const Index& ix, const std::string& text) {
    const std::string ref = text.starts_with("inst:") ? text : "inst:" + text;
    const Target t = resolveRef(ix, ref);
    if (t.kind != Kind::Inst) throw UsageError("not an instance: " + text);
    return t.id;
}

namespace {

int resolveRegistry(const std::string& text, const std::string& prefix, size_t count,
                    const std::vector<std::string>& names) {
    std::string body = text;
    if (body.starts_with(prefix + ":")) body = body.substr(prefix.size() + 1);
    if (allDigits(body)) {
        const int id = toInt(body, text);
        if (id >= static_cast<int>(count)) throw UsageError("ref not found: " + text);
        return id;
    }
    int found = -1;
    for (size_t i = 0; i < names.size(); ++i) {
        if (names[i] != text) continue;
        if (found >= 0) throw UsageError("ambiguous " + prefix + " name (use " + prefix + ":<id>): " + text);
        found = static_cast<int>(i);
    }
    if (found < 0) throw UsageError("no " + prefix + " named '" + text + "'");
    return found;
}

} // namespace

int resolveClockArg(const Index& ix, const std::string& text) {
    std::vector<std::string> names;
    for (const auto& c : ix.ir.clocks) names.push_back(c.display_name);
    return resolveRegistry(text, "clock", ix.ir.clocks.size(), names);
}

int resolveResetArg(const Index& ix, const std::string& text) {
    std::vector<std::string> names;
    for (const auto& r : ix.ir.resets) names.push_back(r.display_name);
    return resolveRegistry(text, "reset", ix.ir.resets.size(), names);
}

} // namespace mateq
