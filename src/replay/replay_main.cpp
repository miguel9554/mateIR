#include "replay/replay_main.h"

#include "replay/compare.h"
#include "replay/query.h"
#include "replay/rec_index.h"
#include "replay/replay_engine.h"
#include "mateir/ir_json.h"
#include "util/source_loc.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <format>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

namespace mate::replay {

namespace {

void usage() {
    std::fputs(
        "usage: mate-replay <command> <recording> [options]\n"
        "  index   <rec> [--index PATH] [--interval N]       (re)build the keyframe index (default <rec>.idx)\n"
        "  info    <rec> [--index PATH] [--keyframes]        print the header and the index summary\n"
        "  vcd     <rec> --ir IR.json -o OUT.vcd [--threads N]  reconstruct every variable of the IR into a VCD (plain layout)\n"
        "          [--from T --to T] [--index PATH] [--interval N] [--no-rebuild-index]\n"
        "  fst     <rec> --ir IR.json -o OUT.fst [same options]   the same waveform as an FST file (regular file; written via a private\n"
        "          temporary directory next to OUT, renamed on success)\n"
        "  compare <rec> --ir IR.json --recon R.vcd --oracle O.vcd --oracle-scope SCOPE [--label NAME]\n"
        "          [--ignore PATH::REASON ...] [--allow-unchecked PATH::REASON ...] [--settle-ps N --settle-reason TEXT]\n"
        "          [--excuse-decl PATH::REASON ...] [--oracle-iface-scope SCOPE] [--list-compared] [--verbose] [--index PATH]   strict comparison of R (from 'vcd') with a Verilator VCD\n"
        "  query   <rec> --ir IR.json --signals a,b[,glob*] (--from T0 --to T1 | --around T --cycles N --clock C) [--at-edges CLOCK] [--stats]\n"
        "          value of each signal at T0 and every change in (T0,T1]; with --at-edges one row per EDGE of CLOCK with the\n"
        "          values sampled just before it. Times: <number>[fs|ps|ns|us|ms|s], no unit = recording ticks\n"
        "  list    <rec> --ir IR.json [glob]                   signal names, widths and domains\n"
        "--ir is the MateIR the model was generated from (its hash is checked against the recording).\n"
        "The binary embeds the generated model; it must have been built from the same IR as the recording.\n",
        stderr);
}

struct Args {
    std::string cmd, rec;
    std::string out, index, recon, oracle, oracle_scope, oracle_iface_scope, label = "oracle", ir;
    bool rebuild = true, window = false, keyframes = false;
    unsigned threads = 0;
    uint32_t interval = 0;
    int64_t from = 0, to = 0, settle_ps = 0;
    std::string settle_reason;
    std::vector<std::pair<std::string, std::string>> ignore, allow_unchecked, excuse_decl;
    bool verbose = false, list_compared = false;
    std::string from_s, to_s, around, cycles, clock, at_edges, pattern;
    std::vector<std::string> signals;
    bool stats = false;
};

Args parse(int argc, char** argv) {
    if (argc < 3) {
        usage();
        throw CompilerError("mate-replay: missing arguments");
    }
    Args a;
    a.cmd = argv[1];
    a.rec = argv[2];
    auto need = [&](int& i) -> std::string {
        if (i + 1 >= argc) throw CompilerError(std::format("mate-replay: {} needs a value", argv[i]));
        return argv[++i];
    };
    for (int i = 3; i < argc; ++i) {
        const std::string o = argv[i];
        if (o == "-o" || o == "--out") a.out = need(i);
        else if (o == "--index") a.index = need(i);
        else if (o == "--ir") a.ir = need(i);
        else if (o == "--keyframes") a.keyframes = true;
        else if (o == "--threads") a.threads = static_cast<unsigned>(std::stoul(need(i)));
        else if (o == "--interval") a.interval = static_cast<uint32_t>(std::stoul(need(i)));
        else if (o == "--no-rebuild-index") a.rebuild = false;
        else if (o == "--from") { a.from_s = need(i); a.window = true; }
        else if (o == "--to") { a.to_s = need(i); a.window = true; }
        else if (o == "--signals") {
            const std::string v = need(i);
            size_t b = 0;
            while (b <= v.size()) {
                const size_t c = v.find(',', b);
                const std::string part = v.substr(b, c == std::string::npos ? std::string::npos : c - b);
                if (!part.empty()) a.signals.push_back(part);
                if (c == std::string::npos) break;
                b = c + 1;
            }
        }
        else if (o == "--around") a.around = need(i);
        else if (o == "--cycles") a.cycles = need(i);
        else if (o == "--clock") a.clock = need(i);
        else if (o == "--at-edges") a.at_edges = need(i);
        else if (o == "--stats") a.stats = true;
        else if (a.cmd == "list" && !o.empty() && o[0] != '-') a.pattern = o;
        else if (o == "--recon") a.recon = need(i);
        else if (o == "--oracle") a.oracle = need(i);
        else if (o == "--oracle-scope") a.oracle_scope = need(i);
        else if (o == "--oracle-iface-scope") a.oracle_iface_scope = need(i);
        else if (o == "--list-compared") a.list_compared = true;
        else if (o == "--label") a.label = need(i);
        else if (o == "--settle-ps") a.settle_ps = std::stoll(need(i));
        else if (o == "--settle-reason") a.settle_reason = need(i);
        else if (o == "--verbose") a.verbose = true;
        else if (o == "--ignore" || o == "--allow-unchecked" || o == "--excuse-decl") {
            const std::string v = need(i);
            const auto eq = v.find("::");  // PATH may itself contain '=' (PATH@<=PS)
            if (eq == std::string::npos) throw CompilerError(std::format("mate-replay: {} needs PATH::REASON", o));
            (o == "--ignore" ? a.ignore : o == "--excuse-decl" ? a.excuse_decl : a.allow_unchecked).push_back({v.substr(0, eq), v.substr(eq + 2)});
        } else {
            usage();
            throw CompilerError(std::format("mate-replay: unknown option '{}'", o));
        }
    }
    if (a.index.empty()) a.index = a.rec + ".idx";
    return a;
}

// The IR identity recorded in the header: 64-bit FNV-1a of the IR file's bytes, lowercase hex (as 'mate --ir' computes it).
std::string fnv1a64Hex(const std::string& bytes) {
    uint64_t h = 0xcbf29ce484222325ULL;
    for (unsigned char c : bytes) {
        h ^= c;
        h *= 0x100000001b3ULL;
    }
    char buf[17];
    std::snprintf(buf, sizeof buf, "%016llx", static_cast<unsigned long long>(h));
    return buf;
}

// Loads the MateIR the model was generated from and checks it is the recording's.
std::unique_ptr<MateIR> loadIr(const std::string& path, const RecHeader& h, const char* cmd) {
    if (path.empty()) {
        throw CompilerError(std::format("mate-replay: '{}' needs --ir <MateIR file> (the IR the model was generated from, e.g. "
                                        "rtl/generated/<top>.mateir.json)", cmd));
    }
    std::ifstream in(path, std::ios::binary);
    if (!in) throw CompilerError(std::format("mate-replay: cannot open the IR file '{}'", path));
    std::ostringstream text;
    text << in.rdbuf();
    const std::string bytes = text.str();
    const std::string hash = fnv1a64Hex(bytes);
    if (hash != h.ir_hash) {
        throw CompilerError(std::format("mate-replay: IR file '{}' (hash {}) is not the IR of the recording (hash {}): pass the file "
                                        "the model was generated from", path, hash, h.ir_hash));
    }
    std::istringstream is(bytes);
    return std::make_unique<MateIR>(readMateIRJson(is));
}

void printIndex(const Index& idx, bool keyframes = false) {
    std::printf("index: interval=%u keyframes=%zu records=%llu valid_end=%llu truncated=%d end_seen=%d init_time=%lld\n",
                idx.interval, idx.keyframes.size(), static_cast<unsigned long long>(idx.n_records),
                static_cast<unsigned long long>(idx.valid_end), idx.truncated, idx.end_seen,
                static_cast<long long>(idx.init_time));
    for (size_t c = 0; c < idx.edge_count.size(); ++c) {
        std::printf("  clock %zu: %llu edges, last at %lld\n", c, static_cast<unsigned long long>(idx.edge_count[c]),
                    idx.final_last_edge_time[c] == kNone ? -1LL : static_cast<long long>(idx.final_last_edge_time[c]));
    }
    if (keyframes) {
        for (size_t s = 0; s < idx.keyframes.size(); ++s) {
            std::printf("  keyframe %zu rec=%llu off=%llu last_time=%lld seg_time=[%lld,%lld]\n", s,
                        static_cast<unsigned long long>(idx.keyframes[s].rec_no),
                        static_cast<unsigned long long>(idx.keyframes[s].off),
                        static_cast<long long>(idx.keyframes[s].last_time), static_cast<long long>(idx.seg_min_time[s]),
                        static_cast<long long>(idx.seg_max_time[s]));
        }
    }
}

} // namespace

int replayMain(int argc, char** argv) {
    try {
        const Args a = parse(argc, argv);
        const auto rec = RecFile::open(a.rec);
        const RecHeader& h = rec->header();
        if (a.cmd == "index") {
            const Index idx = buildIndex(*rec, a.interval ? a.interval : kDefaultKeyframeInterval);
            saveIndex(idx, a.index);
            printIndex(idx, a.keyframes);
            return 0;
        }
        if (a.cmd == "info") {
            std::printf("recording: top=%s params='%s' mate_version=%s ir_hash=%s layout_hash=%s\n", h.top.c_str(),
                        h.top_params.c_str(), h.mate_version.c_str(), h.ir_hash.c_str(), h.layout_hash.c_str());
            std::printf("  inputs=%zu clocks=%zu resets=%zu qslots=%zu time_unit=10^%lld s observables=%d\n", h.inputs.size(),
                        h.clocks.size(), h.resets.size(), h.qslots.size(), static_cast<long long>(h.time_unit_exp),
                        h.observables_enabled);
            try {
                printIndex(loadIndex(a.index, *rec), a.keyframes);
            } catch (const IndexStale& e) {
                std::printf("index: unusable (%s)\n", e.what());
            }
            return 0;
        }
        if (a.cmd == "list") {
            const auto ir = loadIr(a.ir, h, "list");
            Replayer rp(*rec, *ir);
            runList(rp, a.pattern);
            return 0;
        }
        if (a.cmd == "query") {
            const auto t_setup = std::chrono::steady_clock::now();
            const auto ir = loadIr(a.ir, h, "query");
            Replayer rp(*rec, *ir);
            const auto t_idx = std::chrono::steady_clock::now();
            const EnsureResult ens = ensureIndex(*rec, a.index, a.interval, a.rebuild);
            if (ens.rebuilt) std::fprintf(stderr, "mate-replay: index rebuilt (%s)\n", ens.why.c_str());
            if (ens.index.truncated) {
                std::fprintf(stderr, "mate-replay: recording is truncated (no END record or a torn tail): using %llu complete records\n",
                             static_cast<unsigned long long>(ens.index.n_records));
            }
            QueryCli q;
            q.signals = a.signals;
            q.from = a.from_s;
            q.to = a.to_s;
            q.around = a.around;
            q.cycles = a.cycles;
            q.clock = a.clock;
            q.at_edges = a.at_edges;
            q.stats = a.stats;
            using D = std::chrono::duration<double>;
            runQuery(rp, ens.index, q, D(t_idx - t_setup).count(), D(std::chrono::steady_clock::now() - t_idx).count());
            return 0;
        }
        if (a.cmd != "vcd" && a.cmd != "fst" && a.cmd != "compare") {
            usage();
            throw CompilerError(std::format("mate-replay: unknown command '{}'", a.cmd));
        }
        const EnsureResult ens = ensureIndex(*rec, a.index, a.interval, a.rebuild);
        if (ens.rebuilt) std::fprintf(stderr, "mate-replay: index rebuilt (%s)\n", ens.why.c_str());
        if (ens.index.truncated) {
            std::fprintf(stderr, "mate-replay: recording is truncated (no END record or a torn tail): using %llu complete records\n",
                         static_cast<unsigned long long>(ens.index.n_records));
        }
        if (a.cmd == "vcd" || a.cmd == "fst") {
            if (a.out.empty()) throw CompilerError(std::format("mate-replay: {} needs -o OUT.{}", a.cmd, a.cmd));
            const auto ir = loadIr(a.ir, h, a.cmd.c_str());
            Replayer rp(*rec, *ir);
            ReplayOptions o;
            o.out = a.out;
            o.fst = a.cmd == "fst";
            o.threads = a.threads;
            o.window = a.window;
            o.from = a.from_s.empty() ? 0 : std::stoll(a.from_s);
            o.to = a.to_s.empty() ? (a.from_s.empty() ? 0 : INT64_MAX) : std::stoll(a.to_s);
            const ReplayStats s = rp.writeWaveform(ens.index, o);
            std::fprintf(stderr,
                         "replay: segments=%llu run=%llu threads=%u index=%.3fs(%s) eval=%.3fs scan+write=%.3fs (cpu, summed) "
                         "merge=%.3fs (of which writing %.3fs) wall=%.3fs evals=%llu bytes=%llu vars=%llu ids=%llu composites=%llu multistream=%llu\n",
                         static_cast<unsigned long long>(s.segments), static_cast<unsigned long long>(s.segments_run),
                         s.threads, ens.seconds, ens.rebuilt ? "built" : "cached", s.eval_s, s.scan_s, s.merge_s, s.write_s, s.wall_s,
                         static_cast<unsigned long long>(s.evals), static_cast<unsigned long long>(s.bytes),
                         static_cast<unsigned long long>(s.vars), static_cast<unsigned long long>(s.ids),
                         static_cast<unsigned long long>(s.composites), static_cast<unsigned long long>(s.multistream));
            return 0;
        }
        if (a.recon.empty() || a.oracle.empty() || a.oracle_scope.empty()) {
            throw CompilerError("mate-replay: compare needs --recon, --oracle and --oracle-scope");
        }
        const auto ir = loadIr(a.ir, h, "compare");
        Replayer rp(*rec, *ir);
        CompareOptions c;
        c.verbose = a.verbose;
        c.allow_unchecked = a.allow_unchecked;
        c.recon_vcd = a.recon;
        c.oracle_vcd = a.oracle;
        c.oracle_scope = a.oracle_scope;
        c.oracle_iface_scope = a.oracle_iface_scope;
        c.list_compared = a.list_compared;
        c.label = a.label;
        c.ignore = a.ignore;
        c.excuse_decl = a.excuse_decl;
        c.settle_ps = a.settle_ps;
        c.settle_reason = a.settle_reason;
        return compareVcd(rp, c);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 2;
    }
}

} // namespace mate::replay
