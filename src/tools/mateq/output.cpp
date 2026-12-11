#include "tools/mateq/output.h"

#include <algorithm>
#include <format>

namespace mateq {
namespace {

std::string spaces(int n) { return std::string(static_cast<size_t>(n), ' '); }

std::string compact(const json& v) {
    if (v.is_string()) {
        const std::string s = v.get<std::string>();
        if (!s.empty() && s.find_first_of(" \t\n\"") == std::string::npos) return s;
    }
    return v.dump(-1, ' ', false, json::error_handler_t::replace);
}

bool isObjectArray(const json& v) {
    return v.is_array() && !v.empty() &&
           std::all_of(v.begin(), v.end(), [](const json& e) { return e.is_object(); });
}

void block(const json& v, int ind, std::string& out);

void item(const json& e, int ind, std::string& out) {
    // tree rows indent by their depth
    if (e.contains("depth") && e["depth"].is_number_integer() && e.contains("ref")) ind += 2 * e["depth"].get<int>();
    std::string line = spaces(ind);
    bool first = true;
    auto add = [&](const std::string& s) {
        if (!first) line += "  ";
        line += s;
        first = false;
    };
    if (e.contains("ref") && e["ref"].is_string()) add(compact(e["ref"]));
    for (const auto& [k, x] : e.items()) {
        if (k == "ref" || (k == "depth" && e.contains("ref")) || isObjectArray(x)) continue;
        add(k + "=" + compact(x));
    }
    out += line + "\n";
    for (const auto& [k, x] : e.items()) {
        if (!isObjectArray(x)) continue;
        out += spaces(ind + 2) + k + ":\n";
        block(x, ind + 4, out);
    }
}

void block(const json& v, int ind, std::string& out) {
    if (v.is_array()) {
        for (const auto& e : v) {
            if (e.is_object()) item(e, ind, out);
            else out += spaces(ind) + compact(e) + "\n";
        }
    } else if (v.is_object()) {
        for (const auto& [k, x] : v.items()) {
            if (x.is_object() || isObjectArray(x)) {
                out += spaces(ind) + k + ":\n";
                block(x, ind + 2, out);
            } else {
                out += spaces(ind) + k + ": " + compact(x) + "\n";
            }
        }
    } else {
        out += spaces(ind) + compact(v) + "\n";
    }
}

} // namespace

std::string renderJson(const Envelope& env) {
    json ir = json::object();
    ir["sha256"] = env.sha256;
    ir["format_version"] = env.format_version;
    ir["mate_version"] = env.mate_version;
    ir["top"] = env.top;
    json out = json::object();
    out["schema"] = "mateq/1";
    out["ir"] = std::move(ir);
    if (!env.other_ir.is_null()) out["other_ir"] = env.other_ir;
    out["query"] = env.query;
    out["result"] = env.result;
    out["truncated"] = env.truncated;
    if (env.max_reached) out["max_reached"] = true;
    out["total"] = env.total;
    out["limit"] = env.limit;
    out["offset"] = env.offset;
    return out.dump(-1, ' ', false, json::error_handler_t::replace) + "\n";
}

static std::string textHeader(const Envelope& env) {
    std::string out;
    out += std::format("# mateq/1 {} top={} ir={} format_version={} mate_version={}\n",
                       env.query.value("cmd", std::string("?")), env.top, env.sha256.substr(0, 12),
                       env.format_version, env.mate_version);
    out += "# query " + compact(env.query) + "\n";
    if (!env.other_ir.is_null()) out += "# other_ir " + compact(env.other_ir) + "\n";
    return out;
}

static std::string textTrailer(const Envelope& env) {
    std::string out;
    if (env.max_reached) out += "# max_reached: enumeration stopped at --max; total is a lower bound\n";
    if (env.truncated) {
        out += std::format("# truncated: offset={} limit={} total={}\n", env.offset, env.limit, env.total);
    } else {
        out += std::format("# total={}\n", env.total);
    }
    return out;
}

std::string renderText(const Envelope& env) {
    std::string out = textHeader(env);
    block(env.result, 0, out);
    return out + textTrailer(env);
}

std::string renderSsa(const Envelope& env) { return textHeader(env) + env.ssa + textTrailer(env); }

json locJson(const std::optional<mate::SourceLoc>& loc) {
    if (!loc) return nullptr;
    const auto slash = loc->file.find_last_of('/');
    const std::string base = slash == std::string::npos ? loc->file : loc->file.substr(slash + 1);
    return base + ":" + std::to_string(loc->line);
}

} // namespace mateq
