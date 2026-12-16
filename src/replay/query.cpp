#include "replay/query.h"

#include "util/source_loc.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <format>
#include <map>
#include <set>

namespace mate::replay {

namespace {

[[noreturn]] void bad(const std::string& what) { throw CompilerError("mate-replay: " + what); }

using Clock = std::chrono::steady_clock;
double since(Clock::time_point t0) { return std::chrono::duration<double>(Clock::now() - t0).count(); }

// '*' (any run) and '?' (one char) only: names contain '[' ']' literally.
bool globMatch(const std::string& pat, const std::string& s) {
    size_t p = 0, i = 0, star = std::string::npos, mark = 0;
    while (i < s.size()) {
        if (p < pat.size() && (pat[p] == '?' || pat[p] == s[i])) {
            ++p;
            ++i;
        } else if (p < pat.size() && pat[p] == '*') {
            star = p++;
            mark = i;
        } else if (star != std::string::npos) {
            p = star + 1;
            i = ++mark;
        } else {
            return false;
        }
    }
    while (p < pat.size() && pat[p] == '*') ++p;
    return p == pat.size();
}

bool isGlob(const std::string& s) { return s.find_first_of("*?") != std::string::npos; }

size_t editDistance(const std::string& a, const std::string& b) {
    std::vector<size_t> prev(b.size() + 1), cur(b.size() + 1);
    for (size_t j = 0; j <= b.size(); ++j) prev[j] = j;
    for (size_t i = 1; i <= a.size(); ++i) {
        cur[0] = i;
        for (size_t j = 1; j <= b.size(); ++j) {
            cur[j] = std::min({prev[j] + 1, cur[j - 1] + 1, prev[j - 1] + (a[i - 1] == b[j - 1] ? 0 : 1)});
        }
        std::swap(prev, cur);
    }
    return prev[b.size()];
}

struct Resolved {
    std::string name, hier;
    std::vector<uint32_t> cells;  // MSB first
    uint32_t width = 0;
    std::string domain;
};

struct Names {
    const Replayer& rp;
    std::string top;
    explicit Names(const Replayer& r) : rp(r), top(r.topScope()) {}

    // A leading '<top>.' is optional.
    std::string strip(const std::string& s) const {
        if (!top.empty() && s.size() > top.size() + 1 && s.compare(0, top.size(), top) == 0 && s[top.size()] == '.') {
            return s.substr(top.size() + 1);
        }
        return s;
    }

    // The form of 'qn' that 'matches' accepts (flat first), or "".
    template <class Fn>
    std::string form(const QueryName& qn, Fn matches) const {
        if (!qn.flat.empty()) return matches(qn.flat) ? qn.flat : "";
        if (matches(qn.hier)) return qn.hier;
        if (matches(qn.raw)) return qn.hier;
        return "";
    }

    [[noreturn]] void unknown(const std::string& spec) const {
        const std::string s = strip(spec);
        std::vector<std::pair<size_t, std::string>> cand;
        std::set<std::string> seen;
        for (const auto& qn : rp.queryNames()) {
            for (const std::string* n : {&qn.flat, &qn.hier}) {
                if (n->empty() || !seen.insert(*n).second) continue;
                // cheap prefilter: names far in length cannot be close
                const size_t diff = n->size() > s.size() ? n->size() - s.size() : s.size() - n->size();
                if (diff > 12) continue;
                cand.push_back({editDistance(s, *n), *n});
            }
        }
        std::sort(cand.begin(), cand.end());
        std::string msg = std::format("unknown signal '{}'", spec);
        if (!cand.empty()) {
            msg += "; close matches:";
            for (size_t i = 0; i < cand.size() && i < 5; ++i) msg += "\n    " + cand[i].second;
        }
        msg += "\n  ('mate-replay list <rec> <glob>' shows the observable names)";
        bad(msg);
    }

    std::vector<Resolved> resolve(const std::vector<std::string>& specs) const {
        std::vector<Resolved> out;
        std::map<std::string, const QueryName*> have;
        auto add = [&](const QueryName& qn, const std::string& name) {
            const auto [it, fresh] = have.emplace(name, &qn);
            if (!fresh) {
                if (it->second->cells != qn.cells) {
                    bad(std::format("ambiguous signal '{}': multiple observables have this query name", name));
                }
                return;
            }
            out.push_back({name, qn.hier, qn.cells, qn.width, qn.domain});
        };
        for (const std::string& spec : specs) {
            const std::string s = strip(spec);
            if (isGlob(s)) {
                size_t n = 0;
                for (const auto& qn : rp.queryNames()) {
                    const std::string f = form(qn, [&](const std::string& x) { return globMatch(s, x); });
                    if (!f.empty()) {
                        add(qn, f);
                        ++n;
                    }
                }
                if (n == 0) bad(std::format("pattern '{}' matches no observable ('mate-replay list <rec> '*{}*'' to browse)", spec, s));
            } else {
                std::vector<std::pair<const QueryName*, std::string>> hits;
                for (const auto& qn : rp.queryNames()) {
                    const std::string f = form(qn, [&](const std::string& x) { return x == s; });
                    if (!f.empty()) hits.push_back({&qn, f});
                }
                if (hits.empty()) unknown(spec);
                for (const auto& h : hits) add(*h.first, h.second);
            }
        }
        return out;
    }
};

// "<number>[unit]" -> ticks of 10^time_unit_exp seconds.
int64_t parseTime(const std::string& text, int64_t time_unit_exp, const char* what) {
    size_t n = 0;
    while (n < text.size() && (std::isdigit(static_cast<unsigned char>(text[n])) || text[n] == '.')) ++n;
    if (n == 0) bad(std::format("{}: '{}' is not a time (expected <number>[fs|ps|ns|us|ms|s])", what, text));
    const long double v = std::strtold(text.substr(0, n).c_str(), nullptr);
    const std::string unit = text.substr(n);
    int64_t uexp = time_unit_exp;
    if (unit.empty()) uexp = time_unit_exp;
    else if (unit == "fs") uexp = -15;
    else if (unit == "ps") uexp = -12;
    else if (unit == "ns") uexp = -9;
    else if (unit == "us") uexp = -6;
    else if (unit == "ms") uexp = -3;
    else if (unit == "s") uexp = 0;
    else bad(std::format("{}: unknown time unit '{}' in '{}' (use fs, ps, ns, us, ms, s)", what, unit, text));
    const long double ticks = v * std::pow(10.0L, static_cast<long double>(uexp - time_unit_exp));
    const long double r = std::round(ticks);
    if (std::fabs(ticks - r) > 1e-6L * std::max<long double>(1.0L, std::fabs(ticks))) {
        bad(std::format("{}: '{}' is not a whole number of recording ticks (1 tick = 10^{} s)", what, text, time_unit_exp));
    }
    return static_cast<int64_t>(r);
}

std::string unitName(int64_t exp) {
    static const char* units[] = {"fs", "ps", "ns", "us", "ms", "s"};
    const int64_t e = exp + 15;
    if (e < 0 || e > 17) return std::format("10^{}s", exp);
    const int mag = static_cast<int>(e % 3);
    return std::format("{}{}", mag == 0 ? "1" : mag == 1 ? "10" : "100", units[e / 3]);
}

std::string hexOf(const uint64_t* w, uint32_t width) {
    const uint32_t digits = (width + 3) / 4;
    std::string s = "0x";
    for (uint32_t d = digits; d-- > 0;) {
        const uint32_t bit = d * 4;
        unsigned nib = static_cast<unsigned>((w[bit / 64] >> (bit % 64)) & 0xf);
        if (bit + 4 > width) nib &= (1u << (width - bit)) - 1;
        s.push_back("0123456789abcdef"[nib]);
    }
    return s;
}

int resolveClock(const RecHeader& h, const Names& names, const std::string& spec) {
    const std::string s = names.strip(spec);
    for (size_t i = 0; i < h.clocks.size(); ++i) {
        if (h.clocks[i].display_name == spec || h.clocks[i].display_name == s) return static_cast<int>(i);
    }
    for (size_t i = 0; i < h.inputs.size(); ++i) {  // the clock input's own name
        for (size_t c = 0; c < h.clocks.size(); ++c) {
            if (h.clocks[c].source_input == i && (h.inputs[i].leaf_name == spec || h.inputs[i].full_path == spec)) {
                return static_cast<int>(c);
            }
        }
    }
    std::string m = std::format("unknown clock '{}'; clocks:", spec);
    for (const auto& c : h.clocks) m += " " + c.display_name;
    bad(m);
}

// EDGE times of 'clock' around T: 'n' edges on each side of the last edge at or before T.
std::pair<int64_t, int64_t> edgeWindow(const RecFile& rec, const Index& idx, int clock, int64_t T, int64_t n) {
    const RecHeader& hdr = rec.header();
    const StateMap cmap = compactStateMap(hdr);
    std::vector<uint64_t> scratch(cmap.total_words, 0);
    size_t s = 0;
    for (size_t k = 0; k < idx.segments(); ++k) {
        if (idx.keyframes[k].last_time <= T) s = k;
    }
    while (true) {
        std::vector<int64_t> edges;
        Cursor cur{idx.keyframes[s].off, idx.keyframes[s].rec_no, idx.keyframes[s].last_time};
        Rec r;
        int64_t after = 0;
        while (cur.rec_no < idx.n_records && after < n + 1) {
            if (!rec.next(cur, r)) break;
            const Applied ap = applyRecord(hdr, cmap, scratch.data(), r);
            if (r.kind == kEdge && static_cast<int>(ap.id) == clock) {
                edges.push_back(r.time);
                if (r.time > T) ++after;
            }
        }
        const auto up = std::upper_bound(edges.begin(), edges.end(), T);
        const int64_t center = std::max<int64_t>(0, static_cast<int64_t>(up - edges.begin()) - 1);
        if (center < n && s > 0) {
            --s;
            continue;
        }
        if (edges.empty()) bad("--around: the clock has no EDGE record near that time");
        const int64_t lo = std::max<int64_t>(0, center - n), hi = std::min<int64_t>(static_cast<int64_t>(edges.size()) - 1, center + n);
        return {edges[static_cast<size_t>(lo)], edges[static_cast<size_t>(hi)]};
    }
}

} // namespace

void runList(const Replayer& rp, const std::string& pattern, bool hier) {
    const Names names(rp);
    const std::string pat = names.strip(pattern.empty() ? "*" : pattern);
    std::set<std::string> done;
    for (const auto& qn : rp.queryNames()) {
        if (hier == !qn.flat.empty()) continue;  // --hier: the per-observable (old grouped) names; else the plain ones
        const std::string f = names.form(qn, [&](const std::string& x) { return globMatch(pat, x); });
        if (f.empty()) continue;
        const std::string shown = f;
        if (!done.insert(shown).second) continue;
        std::printf("%s %u %s\n", shown.c_str(), qn.width, qn.domain.c_str());
    }
    if (done.empty()) bad(std::format("pattern '{}' matches no observable", pattern));
}

void runQuery(Replayer& rp, const Index& idx, const QueryCli& cli, double setup_s, double index_s) {
    const auto t_total = Clock::now();
    const RecFile& rec = rp.recording();
    const RecHeader& hdr = rec.header();
    const Names names(rp);
    if (cli.signals.empty()) bad("query needs --signals a,b[,glob*]");
    const auto t_res = Clock::now();
    const std::vector<Resolved> sigs = names.resolve(cli.signals);
    const double resolve_s = since(t_res);

    int clock = -1;
    if (!cli.at_edges.empty()) clock = resolveClock(hdr, names, cli.at_edges);
    int64_t from = 0, to = 0;
    if (!cli.around.empty()) {
        if (!cli.from.empty() || !cli.to.empty()) bad("--around replaces --from/--to");
        if (cli.cycles.empty()) bad("--around needs --cycles N");
        const std::string cname = !cli.clock.empty() ? cli.clock : cli.at_edges;
        if (cname.empty()) bad("--around needs --clock <name> (or --at-edges <clock>)");
        const int cc = resolveClock(hdr, names, cname);
        if (clock >= 0 && cc != clock) bad("--clock and --at-edges name different clocks");
        const int64_t T = parseTime(cli.around, hdr.time_unit_exp, "--around");
        const int64_t n = std::stoll(cli.cycles);
        if (n < 0) bad("--cycles must be >= 0");
        std::tie(from, to) = edgeWindow(rec, idx, cc, T, n);
    } else {
        if (cli.from.empty() || cli.to.empty()) bad("query needs --from T0 --to T1 (or --around T --cycles N --clock C)");
        from = parseTime(cli.from, hdr.time_unit_exp, "--from");
        to = parseTime(cli.to, hdr.time_unit_exp, "--to");
    }
    if (from > to) bad(std::format("empty window: --from {} is after --to {}", from, to));

    int64_t rec_end = idx.init_time;
    for (int64_t m : idx.seg_max_time) rec_end = std::max(rec_end, m);
    const std::string tu = unitName(hdr.time_unit_exp);
    if (from > rec_end || to < idx.init_time) {
        bad(std::format("window [{}, {}] is outside the recording [{}, {}] (ticks of {})", from, to, idx.init_time, rec_end, tu));
    }
    if (from < idx.init_time) {
        std::fprintf(stderr, "mate-replay: window start %lld is before the recording (%lld): clamped\n", static_cast<long long>(from),
                     static_cast<long long>(idx.init_time));
        from = idx.init_time;
    }
    if (to > rec_end) {
        std::fprintf(stderr, "mate-replay: window end %lld is after the recording (%lld): clamped\n", static_cast<long long>(to),
                     static_cast<long long>(rec_end));
        to = rec_end;
    }
    if (idx.truncated) {
        uint64_t safe = kNone;
        for (uint64_t t : idx.final_last_edge_time) {
            if (t != kNone) safe = std::min(safe, t);
        }
        if (safe != kNone && static_cast<uint64_t>(to) >= safe) {
            std::fprintf(stderr,
                         "mate-replay: recording is truncated: synchronous values are complete only for times < %llu "
                         "(window ends at %lld)\n",
                         static_cast<unsigned long long>(safe), static_cast<long long>(to));
        }
    }

    QueryRequest rq;
    std::vector<std::vector<size_t>> slot(sigs.size());  // signal -> index in rq.cells of each of its cells (MSB first)
    std::map<uint32_t, size_t> cell_slot;
    for (size_t i = 0; i < sigs.size(); ++i) {
        for (uint32_t c : sigs[i].cells) {
            const auto [it, fresh] = cell_slot.emplace(c, rq.cells.size());
            if (fresh) rq.cells.push_back(c);
            slot[i].push_back(it->second);
        }
    }
    rq.from = from;
    rq.to = to;
    rq.clock = clock;
    QueryResult res = rp.query(idx, rq);

    const auto t_fmt = Clock::now();
    std::string out;
    out += "# signals:";
    for (const auto& s : sigs) out += std::format(" {}[{}]@{}", s.name, s.width, s.domain);
    out += "\n";
    out += std::format("# window [{}, {}] ticks of {} (time unit of the recording)\n", from, to, tu);

    // Words of the value of timeline 'tl' in effect with events strictly before / up to time t.
    auto valueAt = [&](const QueryTimeline& tl, int64_t t, bool strict) -> const uint64_t* {
        const uint64_t* v = tl.has_initial ? res.pool.data() + tl.initial : nullptr;
        for (const auto& ev : tl.events) {
            if (strict ? ev.time >= t : ev.time > t) break;
            v = res.pool.data() + ev.off;
        }
        return v;
    };
    // The value of signal i at time t (a vector is the concatenation of its cells, MSB first); "x" while any cell was never written.
    auto sigAt = [&](size_t i, int64_t t, bool strict) -> std::string {
        std::vector<uint64_t> acc(wordsFor(sigs[i].width), 0);
        uint32_t pos = sigs[i].width;
        for (size_t k = 0; k < slot[i].size(); ++k) {
            const uint32_t cw = rp.cellWidth(sigs[i].cells[k]);
            const uint64_t* v = valueAt(res.tl[slot[i][k]], t, strict);
            if (!v) return "x";
            pos -= cw;
            for (uint32_t b = 0; b < cw; b += 64) {
                const uint32_t n = std::min<uint32_t>(64, cw - b);
                uint64_t chunk = v[b / 64];
                if (n < 64) chunk &= (uint64_t{1} << n) - 1;
                const uint32_t at = pos + b;
                acc[at / 64] |= chunk << (at % 64);
                if (at % 64 && at % 64 + n > 64) acc[at / 64 + 1] |= chunk >> (64 - at % 64);
            }
        }
        return hexOf(acc.data(), sigs[i].width);
    };

    if (clock >= 0) {
        std::vector<int64_t> edges;
        for (int64_t t : res.edge_times) {
            if (t >= from && t <= to && (edges.empty() || edges.back() != t)) edges.push_back(t);
        }
        out += std::format("# edges of clock {} (sampled values just before each edge): {} rows\n", hdr.clocks[static_cast<size_t>(clock)].display_name,
                           edges.size());
        out += "# columns: time";
        for (const auto& s : sigs) out += " " + s.name;
        out += "\n";
        for (int64_t t : edges) {
            out += std::to_string(t);
            for (size_t i = 0; i < sigs.size(); ++i) out += " " + sigAt(i, t, true);
            out += "\n";
        }
    } else {
        struct Line {
            int64_t time;
            size_t sig;
            std::string text;
        };
        std::vector<Line> lines;
        for (size_t i = 0; i < sigs.size(); ++i) {
            std::string curs = sigAt(i, from, false);
            out += std::format("{} {} {}\n", from, sigs[i].name, curs);
            if (slot[i].size() == 1) {
                // one cell: every write in time order, as the VCD has it (equal consecutive values collapsed)
                for (const auto& ev : res.tl[slot[i][0]].events) {
                    if (ev.time <= from) continue;
                    if (ev.time > to) break;
                    const std::string v = hexOf(res.pool.data() + ev.off, sigs[i].width);
                    if (v == curs) continue;
                    curs = v;
                    lines.push_back({ev.time, i, std::format("{} {} {}\n", ev.time, sigs[i].name, v)});
                }
                continue;
            }
            // several cells: one change per time step (the vector is written once per step, after every group)
            std::set<int64_t> times;
            for (size_t k : slot[i]) {
                for (const auto& ev : res.tl[k].events) {
                    if (ev.time > from && ev.time <= to) times.insert(ev.time);
                }
            }
            for (int64_t t : times) {
                const std::string v = sigAt(i, t, false);
                if (v == curs) continue;
                curs = v;
                lines.push_back({t, i, std::format("{} {} {}\n", t, sigs[i].name, v)});
            }
        }
        std::stable_sort(lines.begin(), lines.end(), [](const Line& a, const Line& b) { return a.time < b.time; });
        for (const auto& l : lines) out += l.text;
    }
    std::fwrite(out.data(), 1, out.size(), stdout);
    if (cli.stats) {
        const double fmt_s = since(t_fmt);
        std::fprintf(stderr,
                     "query stats: setup(model+names)=%.1fms index=%.1fms resolve=%.1fms | seek=%.1fms replay=%.1fms eval=%.1fms (%llu evals) "
                     "format=%.1fms | query total=%.1fms | start segment %zu, %llu records\n",
                     setup_s * 1e3, index_s * 1e3, resolve_s * 1e3, res.seek_s * 1e3, res.replay_s * 1e3, res.eval_s * 1e3,
                     static_cast<unsigned long long>(res.evals), fmt_s * 1e3, since(t_total) * 1e3, res.start_segment,
                     static_cast<unsigned long long>(res.records));
    }
}

} // namespace mate::replay
