#include "replay/replay_main.h"

#include "replay/compare.h"
#include "replay/query.h"
#include "replay/rec_index.h"
#include "replay/replay_engine.h"
#include "util/source_loc.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <format>
#include <iostream>
#include <string>
#include <vector>

namespace mate::replay {

namespace {

void usage() {
    std::fputs(
        "usage: mate-replay <command> <recording> [options]\n"
        "  index   <rec> [--index PATH] [--interval N]       (re)build the keyframe index (default <rec>.idx)\n"
        "  info    <rec> [--index PATH] [--keyframes]        print the header and the index summary\n"
        "  vcd     <rec> -o OUT.vcd [--flat] [--threads N]   reconstruct every observable into a VCD\n"
        "          [--from T --to T] [--index PATH] [--interval N] [--no-rebuild-index]\n"
        "  compare <rec> --recon R.vcd --oracle O.vcd --oracle-scope SCOPE [--label NAME]\n"
        "          [--ignore PATH::REASON ...] [--allow-unchecked PATH::REASON ...] [--settle-ps N --settle-reason TEXT]\n"
        "          [--hier] [--verbose] [--index PATH]       compare R (from 'vcd --flat', or 'vcd' with --hier) with an oracle VCD\n"
        "  query   <rec> --signals a,b[,glob*] (--from T0 --to T1 | --around T --cycles N --clock C) [--at-edges CLOCK] [--stats]\n"
        "          value of each signal at T0 and every change in (T0,T1]; with --at-edges one row per EDGE of CLOCK with the\n"
        "          values sampled just before it. Times: <number>[fs|ps|ns|us|ms|s], no unit = recording ticks\n"
        "  list    <rec> [glob] [--hier]                      observable names (flat; --hier: hierarchical), width, domain\n"
        "The binary embeds the generated model; it must have been built from the same IR as the recording.\n",
        stderr);
}

struct Args {
    std::string cmd, rec;
    std::string out, index, recon, oracle, oracle_scope, label = "oracle";
    bool flat = false, rebuild = true, window = false, keyframes = false;
    unsigned threads = 0;
    uint32_t interval = 0;
    int64_t from = 0, to = 0, settle_ps = 0;
    std::string settle_reason;
    std::vector<std::pair<std::string, std::string>> ignore, allow_unchecked;
    bool hier = false, verbose = false;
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
        else if (o == "--flat") a.flat = true;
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
        else if (o == "--label") a.label = need(i);
        else if (o == "--settle-ps") a.settle_ps = std::stoll(need(i));
        else if (o == "--settle-reason") a.settle_reason = need(i);
        else if (o == "--hier") a.hier = true;
        else if (o == "--verbose") a.verbose = true;
        else if (o == "--ignore" || o == "--allow-unchecked") {
            const std::string v = need(i);
            const auto eq = v.find("::");  // PATH may itself contain '=' (PATH@<=PS)
            if (eq == std::string::npos) throw CompilerError(std::format("mate-replay: {} needs PATH::REASON", o));
            (o == "--ignore" ? a.ignore : a.allow_unchecked).push_back({v.substr(0, eq), v.substr(eq + 2)});
        } else {
            usage();
            throw CompilerError(std::format("mate-replay: unknown option '{}'", o));
        }
    }
    if (a.index.empty()) a.index = a.rec + ".idx";
    return a;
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
            Replayer rp(*rec, /*flat=*/true);
            runList(rp, a.pattern, a.hier);
            return 0;
        }
        if (a.cmd == "query") {
            const auto t_setup = std::chrono::steady_clock::now();
            Replayer rp(*rec, /*flat=*/true);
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
        if (a.cmd != "vcd" && a.cmd != "compare") {
            usage();
            throw CompilerError(std::format("mate-replay: unknown command '{}'", a.cmd));
        }
        const EnsureResult ens = ensureIndex(*rec, a.index, a.interval, a.rebuild);
        if (ens.rebuilt) std::fprintf(stderr, "mate-replay: index rebuilt (%s)\n", ens.why.c_str());
        if (ens.index.truncated) {
            std::fprintf(stderr, "mate-replay: recording is truncated (no END record or a torn tail): using %llu complete records\n",
                         static_cast<unsigned long long>(ens.index.n_records));
        }
        if (a.cmd == "vcd") {
            if (a.out.empty()) throw CompilerError("mate-replay: vcd needs -o OUT.vcd");
            Replayer rp(*rec, a.flat);
            ReplayOptions o;
            o.out = a.out;
            o.flat = a.flat;
            o.threads = a.threads;
            o.window = a.window;
            o.from = a.from_s.empty() ? 0 : std::stoll(a.from_s);
            o.to = a.to_s.empty() ? (a.from_s.empty() ? 0 : INT64_MAX) : std::stoll(a.to_s);
            const ReplayStats s = rp.writeVcd(ens.index, o);
            std::fprintf(stderr,
                         "replay: segments=%llu run=%llu threads=%u index=%.3fs(%s) eval=%.3fs scan+write=%.3fs (cpu, summed) "
                         "merge=%.3fs (of which fwrite %.3fs) wall=%.3fs evals=%llu bytes=%llu\n",
                         static_cast<unsigned long long>(s.segments), static_cast<unsigned long long>(s.segments_run),
                         s.threads, ens.seconds, ens.rebuilt ? "built" : "cached", s.eval_s, s.scan_s, s.merge_s, s.write_s, s.wall_s,
                         static_cast<unsigned long long>(s.evals), static_cast<unsigned long long>(s.bytes));
            return 0;
        }
        if (a.recon.empty() || a.oracle.empty() || a.oracle_scope.empty()) {
            throw CompilerError("mate-replay: compare needs --recon, --oracle and --oracle-scope");
        }
        Replayer rp(*rec, /*flat=*/!a.hier);
        CompareOptions c;
        c.verbose = a.verbose;
        c.allow_unchecked = a.allow_unchecked;
        c.recon_vcd = a.recon;
        c.oracle_vcd = a.oracle;
        c.oracle_scope = a.oracle_scope;
        c.label = a.label;
        c.ignore = a.ignore;
        c.settle_ps = a.settle_ps;
        c.settle_reason = a.settle_reason;
        return compareVcd(rp, c);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 2;
    }
}

} // namespace mate::replay
