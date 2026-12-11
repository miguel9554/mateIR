// mateq: deterministic query CLI over a serialized MateIR (docs/mateq_spec.md).
//
//   mateq <ir.json> <command> [refs...] [options] [--format json|text] [--limit N --offset M]
//
// Exit codes: 0 answered (an empty result is an answer); 2 usage error, bad selector, ref not
// found or ambiguous; 3 IR rejected (unreadable, malformed, validation failed).

#include "mateir/ir_json.h"
#include "tools/mateq/commands.h"
#include "tools/mateq/sha256.h"
#include "util/source_loc.h"

#include <cctype>
#include <fstream>
#include <iostream>
#include <regex>
#include <sstream>

namespace {

using namespace mateq;

struct CmdSpec {
    std::set<std::string> values;
    std::set<std::string> flags;
    size_t pos_min = 0, pos_max = 0;
};

const std::map<std::string, CmdSpec>& specs() {
    static const std::map<std::string, CmdSpec> s = {
        {"tree", {{"under", "depth"}, {}, 0, 0}},
        {"show", {{}, {}, 1, 1}},
        {"find", {{"kind"}, {}, 1, 1}},
        {"flops", {{"under", "clock", "reset", "group-by"}, {"no-reset", "synchronizers"}, 0, 0}},
        {"ports", {{"dir", "domain"}, {}, 1, 1}},
        {"signals", {{"domain"}, {}, 1, 1}},
        {"params", {{}, {}, 1, 1}},
        {"clocks", {{"under"}, {}, 0, 0}},
        {"resets", {{"under"}, {}, 0, 0}},
        {"stats", {{"under", "group-by"}, {}, 0, 0}},
        {"fanin", {{"scope", "depth", "max"}, {"paths", "nodes", "word"}, 1, 1}},
        {"fanout", {{"scope", "max"}, {"include-internal", "paths", "nodes", "word"}, 1, 1}},
        {"depends", {{"on"}, {"nodes", "word"}, 1, 1}},
        {"paths", {{"max"}, {"nodes", "word"}, 2, 2}},
        {"seqpaths", {{"max-flops", "max"}, {"nodes", "word"}, 2, 2}},
        {"common-fanout", {{}, {"word"}, 2, 64}},
    };
    return s;
}

const char* kUsage =
    "usage: mateq <ir.json> <command> [refs...] [options] [--format json|text] [--limit N] [--offset M]\n"
    "commands: tree show find flops ports signals params clocks resets stats fanin fanout depends paths seqpaths common-fanout\n";

size_t parseCount(const std::string& name, const std::string& v) {
    if (v.empty() || v.size() > 12 || !std::all_of(v.begin(), v.end(), [](unsigned char c) { return std::isdigit(c); })) {
        throw UsageError("--" + name + ": expected a non-negative integer, got '" + v + "'");
    }
    return std::stoull(v);
}

Args parseArgs(const std::vector<std::string>& argv, const CmdSpec& spec) {
    Args a;
    for (size_t i = 0; i < argv.size(); ++i) {
        const std::string& s = argv[i];
        if (!s.starts_with("--")) {
            a.pos.push_back(s);
            continue;
        }
        std::string name = s.substr(2);
        std::optional<std::string> value;
        if (const auto eq = name.find('='); eq != std::string::npos) {
            value = name.substr(eq + 1);
            name.resize(eq);
        }
        const bool global = name == "format" || name == "limit" || name == "offset";
        if (spec.flags.count(name)) {
            if (value) throw UsageError("--" + name + " takes no value");
            if (!a.flag.insert(name).second) throw UsageError("--" + name + " given twice");
            continue;
        }
        if (!global && !spec.values.count(name)) throw UsageError("unknown option: --" + name);
        if (!value) {
            if (i + 1 >= argv.size()) throw UsageError("--" + name + " needs a value");
            value = argv[++i];
        }
        if (name == "format") {
            if (*value != "json" && *value != "text") throw UsageError("--format: expected json|text");
            a.format = *value;
        } else if (name == "limit") {
            a.limit = parseCount(name, *value);
            if (a.limit == 0) throw UsageError("--limit: must be at least 1");
        } else if (name == "offset") {
            a.offset = parseCount(name, *value);
        } else {
            if (!a.opt.emplace(name, *value).second) throw UsageError("--" + name + " given twice");
        }
    }
    return a;
}

} // namespace

int main(int argc, char** argv) {
    std::vector<std::string> args(argv + 1, argv + argc);
    if (!args.empty() && (args[0] == "--help" || args[0] == "-h")) {
        std::cout << kUsage;
        return 0;
    }
    if (args.size() < 2) {
        std::cerr << "mateq: " << "missing <ir.json> or <command>\n" << kUsage;
        return 2;
    }
    const std::string ir_path = args[0];
    const std::string cmd = args[1];

    Args parsed;
    try {
        auto it = specs().find(cmd);
        if (it == specs().end()) throw UsageError("unknown command: " + cmd);
        parsed = parseArgs({args.begin() + 2, args.end()}, it->second);
        if (parsed.pos.size() < it->second.pos_min || parsed.pos.size() > it->second.pos_max) {
            throw UsageError(cmd + ": expected " + std::to_string(it->second.pos_min) + " positional argument(s), got " +
                             std::to_string(parsed.pos.size()));
        }
    } catch (const UsageError& e) {
        std::cerr << "mateq: " << e.what() << "\n" << kUsage;
        return 2;
    }

    // ---- load the IR (lenient: format_version only)
    std::string data;
    try {
        std::ifstream in(ir_path, std::ios::binary);
        if (!in) throw IRError("cannot open " + ir_path);
        std::ostringstream ss;
        ss << in.rdbuf();
        if (in.bad()) throw IRError("cannot read " + ir_path);
        data = ss.str();
    } catch (const std::exception& e) {
        std::cerr << "mateq: IR rejected: " << e.what() << "\n";
        return 3;
    }

    Envelope env;
    std::unique_ptr<mate::MateIR> ir;
    std::unique_ptr<Index> ix;
    try {
        const std::string head = data.substr(0, 4096);
        std::smatch m;
        static const std::regex fv(R"re("format_version"\s*:\s*(\d+))re");
        static const std::regex mv(R"re("mate_version"\s*:\s*"([^"]*)")re");
        if (!std::regex_search(head, m, fv)) throw IRError("no format_version in the first 4 KiB: not a MateIR file");
        env.format_version = std::stoi(m[1]);
        if (!std::regex_search(head, m, mv)) throw IRError("no mate_version in the first 4 KiB: not a MateIR file");
        env.mate_version = m[1];
        std::istringstream is(data);
        mate::MateIRReadOptions opts;
        opts.check_mate_version = false;
        ir = std::make_unique<mate::MateIR>(mate::readMateIRJson(is, opts));
        ix = std::make_unique<Index>(*ir);
        env.top = ir->top.name;
        env.sha256 = sha256Hex(data);
    } catch (const std::exception& e) {
        std::cerr << "mateq: IR rejected: " << e.what() << "\n";
        return 3;
    }

    try {
        CmdResult r = isTraversalCommand(cmd) ? runTraversalCommand(*ix, cmd, parsed) : runObjectCommand(*ix, cmd, parsed);
        r.query = [&] {
            json q = json::object();
            q["cmd"] = cmd;
            for (const auto& [k, v] : r.query.items()) {
                if (k != "cmd") q[k] = v;
            }
            return q;
        }();
        env.query = std::move(r.query);
        env.result = std::move(r.result);
        env.truncated = r.truncated;
        env.max_reached = r.max_reached;
        env.total = r.total;
        env.limit = parsed.limit;
        env.offset = parsed.offset;
        std::cout << (parsed.format == "text" ? renderText(env) : renderJson(env));
        return 0;
    } catch (const UsageError& e) {
        std::cerr << "mateq: " << e.what() << "\n";
        return 2;
    } catch (const IRError& e) {
        std::cerr << "mateq: IR rejected: " << e.what() << "\n";
        return 3;
    } catch (const mate::CompilerError& e) {
        std::cerr << "mateq: IR rejected: " << e.what() << "\n";
        return 3;
    } catch (const std::exception& e) {
        std::cerr << "mateq: internal error: " << e.what() << "\n";
        return 1;
    }
}
