#include "replay/replay_engine.h"

#include "abi/abi_native_internal.h"
#include "tracer/signal_names.h"
#include "util/source_loc.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <format>
#include <functional>
#include <map>
#include <mutex>
#include <queue>
#include <thread>
#include <unordered_map>

namespace mate::replay {

namespace {

[[noreturn]] void bad(const std::string& what) { throw CompilerError("mate-replay: " + what); }

using Clock = std::chrono::steady_clock;
double since(Clock::time_point t0) { return std::chrono::duration<double>(Clock::now() - t0).count(); }

// Stream ids: 0 = flop Q cells (shown at COMMIT / RESET time), 1 = async cells (shown at change
// time), 2 + c = sync cells of clock domain c (shown at the domain's previous EDGE time).
constexpr uint32_t kStreamQ = 0, kStreamAsync = 1, kStreamSync0 = 2;

// Bijective base-94 VCD identifier ('!'..'~').
std::string vcdId(size_t n) {
    std::string s;
    ++n;
    while (n > 0) {
        --n;
        s.push_back(static_cast<char>('!' + n % 94));
        n /= 94;
    }
    return s;
}

struct BitTable {
    uint64_t t[256];
    BitTable() {
        for (int x = 0; x < 256; ++x) {
            char c[8];
            for (int k = 0; k < 8; ++k) c[k] = static_cast<char>('0' + ((x >> (7 - k)) & 1));
            std::memcpy(&t[x], c, 8);
        }
    }
};
const BitTable kBits;

// MSB-first binary digits of a width-bit value.
inline char* fmtBits(char* d, const uint64_t* w, uint32_t width) {
    const uint32_t nw = (width + 63) / 64;
    for (uint32_t i = nw; i-- > 0;) {
        uint32_t bits = (i == nw - 1 && width % 64) ? width % 64 : 64;
        const uint64_t v = w[i];
        if (bits == 64) {
            for (int j = 7; j >= 0; --j) {
                std::memcpy(d, &kBits.t[(v >> (8 * j)) & 0xff], 8);
                d += 8;
            }
        } else {
            for (uint32_t b = bits; b-- > 0;) *d++ = static_cast<char>('0' + ((v >> b) & 1));
        }
    }
    return d;
}

struct TextBuf {
    char* p = nullptr;
    size_t n = 0, cap = 0;
    TextBuf() = default;
    TextBuf(const TextBuf&) = delete;
    TextBuf& operator=(const TextBuf&) = delete;
    TextBuf(TextBuf&& o) noexcept : p(o.p), n(o.n), cap(o.cap) { o.p = nullptr; o.n = o.cap = 0; }
    ~TextBuf() { std::free(p); }
    void ensure(size_t extra) {
        if (n + extra <= cap) return;
        size_t nc = std::max(cap + cap / 2, n + extra + 65536);
        char* q = static_cast<char*>(std::realloc(p, nc));
        if (!q) throw std::bad_alloc();
        p = q;
        cap = nc;
    }
};

struct StreamOut {
    struct Group {
        int64_t time;
        size_t begin;
    };
    TextBuf text;
    std::vector<Group> groups;
};

// cpp-vcd-tracer's sanitize_vcd_name (scope and variable names): the tracer writes these, so the
// reconstruction must too.
std::string sanitizeVcdName(const std::string& name) {
    std::string r(name);
    for (char& c : r) {
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_' && c != '[' && c != ']') c = '_';
    }
    if (!r.empty() && std::isdigit(static_cast<unsigned char>(r[0]))) r.insert(r.begin(), '_');
    return r;
}

std::string sanitizeScopePath(const std::string& path) {
    std::string out;
    size_t start = 0;
    while (start <= path.size() && !path.empty()) {
        const size_t dot = path.find('.', start);
        const std::string part = path.substr(start, dot == std::string::npos ? std::string::npos : dot - start);
        if (!out.empty()) out += '.';
        out += sanitizeVcdName(part);
        if (dot == std::string::npos) break;
        start = dot + 1;
    }
    return out;
}

std::string timescaleString(int64_t exp) {
    static const char* units[] = {"fs", "ps", "ns", "us", "ms", "s"};
    int64_t e = exp + 15;  // 0 = fs
    if (e < 0 || e > 17) bad(std::format("unsupported time unit 10^{} s", exp));
    const int mag = static_cast<int>(e % 3);
    return std::format("{}{}", mag == 0 ? "1" : mag == 1 ? "10" : "100", units[e / 3]);
}

} // namespace

struct Replayer::Impl {
    const RecFile& rec;
    const RecHeader& hdr;
    const MateModel* model = nullptr;
    MateInstance* probe = nullptr;
    size_t nclk = 0;
    size_t snap_words = 0;
    StateMap imap;

    struct Cell {
        uint32_t off = 0, nw = 0, width = 0, stream = 0;
        std::string id;
    };
    std::vector<Cell> cells;
    struct Stream {
        std::vector<uint32_t> cells;                         // sorted by word offset
        std::vector<std::pair<uint32_t, uint32_t>> runs;    // [first, last) word ranges
    };
    std::vector<Stream> streams;
    std::vector<uint32_t> cell_of_word;

    std::string header_text;
    std::string const_text;  // value lines of the parameter constants (written at time 0)

    Impl(const RecFile& r) : rec(r), hdr(r.header()) {}
    ~Impl() {
        MateStatus st{};
        if (probe) mate_instance_destroy(probe, &st);
        if (model) mate_model_destroy(model, &st);
    }

    MateInstance* newInstance() const {
        MateStatus st{};
        MateInstance* inst = nullptr;
        if (mate_instance_create(model, "replay", &inst, &st) != MATE_STATUS_OK) {
            bad(std::format("mate_instance_create failed: {}", st.message ? st.message : "?"));
        }
        return inst;
    }

    void checkHeader();
    void build(bool flat, std::vector<SigInfo>& sigs, std::string& top_scope, std::vector<QueryName>& qnames);
};

void Replayer::Impl::checkHeader() {
    const auto& info = model->record_info;
    mate::abi::RecorderOptions opts;
    opts.top = info.top;
    opts.top_params = info.top_params;
    opts.mate_version = info.mate_version;
    opts.ir_hash = info.ir_hash;
    opts.time_unit_exp = static_cast<int32_t>(hdr.time_unit_exp);
    opts.time_precision_exp = static_cast<int32_t>(hdr.time_precision_exp);
    opts.observables_enabled = hdr.observables_enabled;  // the one flag the replay model may differ in
    opts.flops_initial_mode = MATE_FLOPS_INITIAL_ZERO;
    opts.use_initial_values = true;
    opts.strict_flop_init = static_cast<uint8_t>(info.strict_flop_init);
    const std::vector<uint8_t> expected = mate::abi::Recorder::expectedHeader(*model, *probe, opts);
    if (expected.size() == rec.headerSize() && std::memcmp(expected.data(), rec.headerBytes(), expected.size()) == 0) return;

    RecHeader exp = parseHeader(expected.data(), expected.size());
    auto differs = [&](const char* what, const std::string& recorded, const std::string& model_value) {
        bad(std::format("recording '{}' does not match this replay model: {} differs (recording '{}', model '{}')",
                        rec.path(), what, recorded, model_value));
    };
    if (hdr.mate_version != exp.mate_version) differs("mate_version", hdr.mate_version, exp.mate_version);
    if (hdr.ir_hash != exp.ir_hash) differs("IR hash", hdr.ir_hash, exp.ir_hash);
    if (hdr.top != exp.top) differs("top module", hdr.top, exp.top);
    if (hdr.top_params != exp.top_params) differs("top parameters", hdr.top_params, exp.top_params);
    if (hdr.flops_initial_mode != exp.flops_initial_mode) {
        differs("flops initial mode", std::to_string(hdr.flops_initial_mode), std::to_string(exp.flops_initial_mode));
    }
    if (hdr.use_initial_values != exp.use_initial_values) differs("use_initial_values", "?", "?");
    if (hdr.strict_flop_init != exp.strict_flop_init) {
        differs("--strict-flop-init", std::to_string(hdr.strict_flop_init), std::to_string(exp.strict_flop_init));
    }
    if (hdr.layout_hash != exp.layout_hash) differs("signal layout hash", hdr.layout_hash, exp.layout_hash);
    bad(std::format("recording '{}' header differs from the replay model's expected header", rec.path()));
}

void Replayer::Impl::build(bool flat, std::vector<SigInfo>& sigs, std::string& top_scope, std::vector<QueryName>& qnames) {
    nclk = model->clocks.size();
    snap_words = model->observable_snapshot_words_total;
    imap = instanceStateMap(hdr);
    top_scope = model->record_info.module_name;
    if (top_scope.empty()) bad("the model carries no module name");

    std::unordered_map<uint32_t, uint32_t> q_of_off;
    for (size_t q = 0; q < hdr.qslots.size(); ++q) q_of_off.emplace(hdr.qslots[q].word_offset, static_cast<uint32_t>(q));

    // Cells: one per distinct word offset of the observable snapshot.
    std::unordered_map<uint32_t, uint32_t> cell_at;
    struct NameRec {
        std::string scope, var;
        uint32_t cell;
    };
    std::vector<NameRec> names;
    for (size_t i = 0; i < model->observables.size(); ++i) {
        const auto& ob = model->observables[i];
        const uint32_t off = static_cast<uint32_t>(model->observable_snapshot_offset[i]);
        uint32_t stream;
        if (q_of_off.contains(off)) {
            stream = kStreamQ;
        } else if (ob.domain == mate::abi::kGeneratedDomainNoClock) {
            bad(std::format("observable '{}' is synchronous to a clock domain with no ABI clock: it cannot be replayed", ob.full_path));
        } else if (ob.domain >= 0) {
            if (static_cast<size_t>(ob.domain) >= nclk) bad(std::format("observable '{}' has clock domain {} of {}", ob.full_path, ob.domain, nclk));
            stream = kStreamSync0 + static_cast<uint32_t>(ob.domain);
        } else {
            stream = kStreamAsync;
        }
        auto [it, fresh] = cell_at.emplace(off, static_cast<uint32_t>(cells.size()));
        if (fresh) {
            Cell c;
            c.off = off;
            c.width = static_cast<uint32_t>(ob.width);
            c.nw = wordsFor(c.width);
            c.stream = stream;
            cells.push_back(std::move(c));
        } else {
            const Cell& c = cells[it->second];
            if (c.width != static_cast<uint32_t>(ob.width) || c.stream != stream) {
                bad(std::format("observable '{}' shares word {} with a signal of another width / domain (stream {} vs {})",
                                ob.full_path, off, stream, c.stream));
            }
        }
        {
            QueryName qn;
            qn.cell = it->second;
            qn.width = static_cast<uint32_t>(ob.width);
            qn.raw = ob.full_path;
            auto joined = [](const mate::tracer::ParsedSignal& p) {
                const std::string scope = sanitizeScopePath(p.scope_path), var = sanitizeVcdName(p.leaf_name);
                return scope.empty() ? var : scope + "." + var;
            };
            if (auto pf = mate::tracer::parseFullPathFlat(ob.full_path, ob.leaf_name)) qn.flat = joined(*pf);
            qn.hier = joined(mate::tracer::parseFullPath(ob.full_path));
            auto clockName = [&](int64_t id) {
                return id >= 0 && static_cast<size_t>(id) < hdr.clocks.size() ? hdr.clocks[static_cast<size_t>(id)].display_name
                                                                              : std::format("clock{}", id);
            };
            if (stream == kStreamQ) qn.domain = clockName(hdr.qslots[q_of_off.at(off)].clock_id);
            else if (stream == kStreamAsync) qn.domain = ob.domain == mate::abi::kGeneratedDomainStatic ? "static" : "async";
            else qn.domain = clockName(ob.domain);
            qnames.push_back(std::move(qn));
        }
        std::optional<mate::tracer::ParsedSignal> parsed;
        if (flat) {
            parsed = mate::tracer::parseFullPathFlat(ob.full_path, ob.leaf_name);
        } else {
            parsed = mate::tracer::parseFullPath(ob.full_path);
        }
        if (!parsed) continue;  // flat mode: flop_d has no RTL net
        names.push_back({sanitizeScopePath(parsed->scope_path), sanitizeVcdName(parsed->leaf_name), it->second});
    }

    // Only cells with a declared name are scanned; ids in cell order.
    std::vector<bool> declared(cells.size(), false);
    for (const auto& n : names) declared[n.cell] = true;
    size_t next_id = 0;
    streams.assign(kStreamSync0 + nclk, Stream{});
    for (uint32_t c = 0; c < cells.size(); ++c) {
        if (!declared[c]) continue;
        cells[c].id = vcdId(next_id++);
        streams[cells[c].stream].cells.push_back(c);
    }
    cell_of_word.assign(snap_words, ~uint32_t{0});
    for (auto& st : streams) {
        std::sort(st.cells.begin(), st.cells.end(), [&](uint32_t a, uint32_t b) { return cells[a].off < cells[b].off; });
        for (uint32_t c : st.cells) {
            const Cell& cell = cells[c];
            if (cell.off + cell.nw > snap_words) bad("observable outside the snapshot region");
            for (uint32_t k = 0; k < cell.nw; ++k) cell_of_word[cell.off + k] = c;
            if (!st.runs.empty() && st.runs.back().second == cell.off) st.runs.back().second = cell.off + cell.nw;
            else st.runs.push_back({cell.off, cell.off + cell.nw});
        }
    }

    // Header text: scope tree, $var per name, parameter constants.
    struct Node {
        std::map<std::string, Node> kids;
        std::vector<std::string> vars;
    };
    Node root;
    auto nodeFor = [&](const std::string& path) -> Node& {
        Node* n = &root;
        size_t start = 0;
        while (!path.empty() && start <= path.size()) {
            const size_t dot = path.find('.', start);
            const std::string part = path.substr(start, dot == std::string::npos ? std::string::npos : dot - start);
            n = &n->kids[part];
            if (dot == std::string::npos) break;
            start = dot + 1;
        }
        return *n;
    };
    sigs.clear();
    for (const auto& n : names) {
        const Cell& c = cells[n.cell];
        nodeFor(n.scope).vars.push_back(std::format("$var wire {} {} {} $end\n", c.width, c.id, n.var));
        SigInfo si;
        si.path = n.scope.empty() ? n.var : n.scope + "." + n.var;
        si.width = c.width;
        si.q = c.stream == kStreamQ;
        if (c.stream == kStreamAsync) {
            si.cls = SigClass::Async;
        } else {
            si.cls = SigClass::Sync;
            si.domain = c.stream == kStreamQ ? hdr.qslots[q_of_off.at(c.off)].clock_id : static_cast<int32_t>(c.stream - kStreamSync0);
        }
        sigs.push_back(std::move(si));
    }
    size_t param_ids = next_id;
    for (const auto& p : model->params) {
        const std::string scope = sanitizeScopePath(flat ? p.module_path : (p.module_path.empty() ? "params" : p.module_path + ".params"));
        const std::string id = vcdId(param_ids++);
        nodeFor(scope).vars.push_back(std::format("$var wire {} {} {} $end\n", p.width, id, sanitizeVcdName(p.leaf_name)));
        {
            SigInfo si;
            si.path = scope.empty() ? sanitizeVcdName(p.leaf_name) : scope + "." + sanitizeVcdName(p.leaf_name);
            si.width = static_cast<uint32_t>(p.width);
            si.cls = SigClass::Async;
            si.param = true;
            sigs.push_back(std::move(si));
        }
        const uint32_t w = static_cast<uint32_t>(p.width);
        std::vector<uint64_t> words(p.words);
        words.resize(std::max<size_t>(words.size(), wordsFor(w)), 0);
        if (w == 1) {
            const_text += std::format("{}{}\n", words[0] & 1 ? '1' : '0', id);
        } else {
            std::string bits(w, '0');
            fmtBits(bits.data(), words.data(), w);
            const_text += std::format("b{} {}\n", bits, id);
        }
    }
    header_text = "$date\n   replay\n$end\n$timescale\n   " + timescaleString(hdr.time_unit_exp) +
                  "\n$end\n$version\n   mate-replay\n$end\n";
    std::function<void(const std::string&, const Node&)> emit = [&](const std::string& name, const Node& n) {
        header_text += "$scope module " + name + " $end\n";
        for (const auto& v : n.vars) header_text += v;
        for (const auto& [k, child] : n.kids) emit(k, child);
        header_text += "$upscope $end\n";
    };
    emit(sanitizeVcdName(top_scope), root);
    header_text += "$enddefinitions $end\n";
}

Replayer::Replayer(const RecFile& rec, bool flat) : rec_(rec), impl_(std::make_unique<Impl>(rec)) {
    MateStatus st{};
    if (mate_model_create(&impl_->model, &st) != MATE_STATUS_OK) {
        bad(std::format("mate_model_create failed: {}", st.message ? st.message : "?"));
    }
    if (!impl_->model->observables_enabled) {
        bad("the linked model was generated with --dpi-no-observables; the replay needs a model with observables enabled "
            "(build the replay binary with 'make replay')");
    }
    impl_->probe = impl_->newInstance();
    impl_->checkHeader();
    impl_->build(flat, sigs_, top_scope_, qnames_);
}

uint32_t Replayer::cellWidth(uint32_t cell) const { return impl_->cells.at(cell).width; }

Replayer::~Replayer() = default;

namespace {

// Query mode of a SegmentRun: only the requested cells are observed, a stream is scanned (and the model
// evaluated) only when it holds a requested cell and the scan time is <= 'to'.
struct QueryCtx {
    std::vector<uint8_t> want;                    // per stream
    std::vector<std::vector<uint32_t>> stream_cells;  // per stream: the requested cells
    std::vector<std::vector<uint32_t>> stream_slot;   // per stream: request index of each cell in stream_cells
    int64_t to = 0;
    int clock = -1;
    QueryResult* res = nullptr;
};

// One segment's replay: its own instance, 'last written' words and output streams.
struct SegmentRun {
    const Replayer::Impl& R;
    const RecFile& rec;
    const Index& idx;
    MateInstance* inst;
    uint64_t* W;
    const StateMap cmap;
    std::vector<uint64_t> last;
    std::vector<uint8_t> known;
    std::vector<int64_t> prev_edge;
    std::vector<StreamOut> out;
    bool dirty = true;
    double eval_s = 0, total_s = 0;
    uint64_t evals = 0;
    QueryCtx* q = nullptr;

    SegmentRun(const Replayer::Impl& r, const Index& i, MateInstance* in)
        : R(r), rec(r.rec), idx(i), inst(in), W(in->words.data()), cmap(compactStateMap(r.hdr)),
          last(r.snap_words, 0), known(r.streams.size(), 0), prev_edge(r.nclk, 0), out(r.streams.size()) {}

    void evalNow() {
        if (!dirty) return;
        const auto t0 = Clock::now();
        mate::abi::detail::evaluateOutputs(*inst);
        mate::abi::detail::evaluateD(*inst);
        eval_s += since(t0);
        ++evals;
        dirty = false;
    }

    void loadState(const Keyframe& kf) {
        for (size_t i = 0; i < cmap.in_off.size(); ++i) {
            std::memcpy(W + R.imap.in_off[i], kf.state.data() + cmap.in_off[i], wordsFor(cmap.in_width[i]) * 8);
        }
        for (size_t q = 0; q < cmap.q_off.size(); ++q) {
            std::memcpy(W + R.imap.q_off[q], kf.state.data() + cmap.q_off[q], wordsFor(cmap.q_width[q]) * 8);
        }
        dirty = true;
    }

    void capture(uint32_t sid) {
        if (q && !q->want[sid]) return;
        for (uint32_t c : R.streams[sid].cells) {
            const auto& cell = R.cells[c];
            std::memcpy(&last[cell.off], W + cell.off, cell.nw * 8);
        }
        known[sid] = 1;
    }

    // Full mode evaluates once per record; query mode evaluates inside scanQ, only for a wanted stream.
    void pre() {
        if (!q) evalNow();
    }

    void scanQ(uint32_t sid, int64_t time) {
        if (!q->want[sid] || time > q->to) return;
        if (sid != kStreamQ) evalNow();  // Q cells are state words: no evaluation needed
        const bool first = !known[sid];
        for (size_t i = 0; i < q->stream_cells[sid].size(); ++i) {
            const auto& cell = R.cells[q->stream_cells[sid][i]];
            if (!first && std::memcmp(&last[cell.off], W + cell.off, cell.nw * 8) == 0) continue;
            std::memcpy(&last[cell.off], W + cell.off, cell.nw * 8);
            QueryTimeline& tl = q->res->tl[q->stream_slot[sid][i]];
            tl.events.push_back({time, q->res->pool.size()});
            q->res->pool.insert(q->res->pool.end(), W + cell.off, W + cell.off + cell.nw);
        }
        known[sid] = 1;
    }

    void doScan(uint32_t sid, int64_t time) {
        if (q) scanQ(sid, time);
        else scan(sid, time);
    }

    void emitCell(uint32_t sid, uint32_t c, int64_t time) {
        const auto& cell = R.cells[c];
        StreamOut& so = out[sid];
        if (so.groups.empty() || so.groups.back().time != time) {
            if (!so.groups.empty() && time < so.groups.back().time) {
                bad(std::format("stream {} is not time-ordered (time {} after {}): a record stamps an event earlier than "
                                "an already written one", sid, time, so.groups.back().time));
            }
            so.groups.push_back({time, so.text.n});
        }
        std::memcpy(&last[cell.off], W + cell.off, cell.nw * 8);
        so.text.ensure(cell.width + cell.id.size() + 8);
        char* d = so.text.p + so.text.n;
        if (cell.width == 1) {
            *d++ = static_cast<char>('0' + (W[cell.off] & 1));
        } else {
            *d++ = 'b';
            d = fmtBits(d, W + cell.off, cell.width);
            *d++ = ' ';
        }
        std::memcpy(d, cell.id.data(), cell.id.size());
        d += cell.id.size();
        *d++ = '\n';
        so.text.n = static_cast<size_t>(d - so.text.p);
    }

    void scan(uint32_t sid, int64_t time) {
        const auto& st = R.streams[sid];
        if (!known[sid]) {
            for (uint32_t c : st.cells) emitCell(sid, c, time);
            known[sid] = 1;
            return;
        }
        for (const auto& run : st.runs) {
            uint32_t w = run.first;
            while (w < run.second) {
                if (W[w] == last[w]) {
                    ++w;
                    continue;
                }
                const uint32_t c = R.cell_of_word[w];
                emitCell(sid, c, time);
                w = R.cells[c].off + R.cells[c].nw;
            }
        }
    }

    // Applies records from 'cur' up to and including the record numbered 'last_rec'.
    void applyThrough(Cursor cur, uint64_t last_rec) {
        Rec r;
        while (cur.rec_no <= last_rec) {
            if (!rec.next(cur, r)) bad("recording ended inside a warm-up replay");
            if (applyRecord(R.hdr, R.imap, W, r).changed) dirty = true;
        }
    }

    void run(size_t s) {
        const auto t_start = Clock::now();
        const Keyframe& kf = idx.keyframes[s];
        const uint64_t end_rec = q ? idx.n_records : idx.segmentEndRec(s);
        for (size_t c = 0; c < R.nclk; ++c) {
            prev_edge[c] = kf.last_edge_time[c] == kNone ? idx.init_time : static_cast<int64_t>(kf.last_edge_time[c]);
        }
        if (s > 0) {
            // Exact "last written" values: a sync domain's are those of its last EDGE evaluation,
            // the state-determined streams' those of this keyframe's state.
            for (size_t c = 0; c < R.nclk; ++c) {
                if (kf.last_edge_rec[c] == kNone) continue;  // never written yet: first scan is unconditional
                if (q && !q->want[kStreamSync0 + c]) continue;
                size_t w = s;
                while (idx.keyframes[w].rec_no > kf.last_edge_rec[c]) --w;
                const Keyframe& base = idx.keyframes[w];
                loadState(base);
                applyThrough(Cursor{base.off, base.rec_no, base.last_time}, kf.last_edge_rec[c]);
                evalNow();
                capture(static_cast<uint32_t>(kStreamSync0 + c));
            }
            loadState(kf);
            if (!q || q->want[kStreamAsync]) evalNow();
            capture(kStreamAsync);
            capture(kStreamQ);
        }
        if (q) {
            // Values written before this replay starts: the 'last written' words of the known streams.
            for (size_t sid = 0; sid < q->stream_cells.size(); ++sid) {
                if (!known[sid]) continue;
                for (size_t i = 0; i < q->stream_cells[sid].size(); ++i) {
                    const auto& cell = R.cells[q->stream_cells[sid][i]];
                    QueryTimeline& tl = q->res->tl[q->stream_slot[sid][i]];
                    tl.has_initial = true;
                    tl.initial = q->res->pool.size();
                    q->res->pool.insert(q->res->pool.end(), last.begin() + cell.off, last.begin() + cell.off + cell.nw);
                }
            }
        }
        std::vector<uint8_t> seen_edge(R.nclk, 0);
        for (size_t c = 0; c < R.nclk; ++c) seen_edge[c] = kf.last_edge_rec[c] != kNone;
        // A later EDGE of domain c writes at prev_edge[c]; once every record time and every pending
        // domain's write time is past 'to', nothing else can matter.
        auto lagPending = [&] {
            for (size_t c = 0; c < R.nclk; ++c) {
                const uint64_t fin = idx.final_last_edge_time[c];
                if (fin == kNone) continue;
                const bool more = !seen_edge[c] || prev_edge[c] < static_cast<int64_t>(fin);
                if (more && prev_edge[c] <= q->to) return true;
            }
            return false;
        };
        if (q) q->res->seek_s = since(t_start);
        const auto t_loop = Clock::now();
        const double eval_before = eval_s;
        Cursor cur{kf.off, kf.rec_no, kf.last_time};
        Rec r;
        while (cur.rec_no < end_rec) {
            if (!rec.next(cur, r)) bad("recording ended inside a segment");
            if (q) {
                ++q->res->records;
                if (r.time > q->to && !lagPending()) break;
            }
            const Applied ap = applyRecord(R.hdr, R.imap, W, r);
            if (ap.changed) dirty = true;
            switch (r.kind) {
                case kInit:
                    pre();
                    doScan(kStreamQ, r.time);
                    doScan(kStreamAsync, r.time);
                    // A domain that never sees an EDGE is shown only by its initial evaluation.
                    for (size_t c = 0; c < R.nclk; ++c) {
                        if (idx.edge_count[c] == 0) doScan(static_cast<uint32_t>(kStreamSync0 + c), r.time);
                    }
                    break;
                case kEdge:
                    pre();
                    doScan(static_cast<uint32_t>(kStreamSync0 + ap.id), prev_edge[ap.id]);
                    prev_edge[ap.id] = r.time;
                    seen_edge[ap.id] = 1;
                    if (q && q->clock == static_cast<int>(ap.id)) q->res->edge_times.push_back(r.time);
                    doScan(kStreamAsync, r.time);
                    break;
                case kCommit:
                case kReset:
                    pre();
                    doScan(kStreamQ, r.time);
                    doScan(kStreamAsync, r.time);
                    break;
                case kAsync:
                    pre();
                    doScan(kStreamAsync, r.time);
                    break;
                default:
                    break;
            }
        }
        total_s = since(t_start);
        if (q) {
            q->res->replay_s = since(t_loop) - (eval_s - eval_before);
            q->res->eval_s = eval_s;
            q->res->evals = evals;
        }
    }
};

} // namespace

QueryResult Replayer::query(const Index& idx, const QueryRequest& req) {
    const Impl& R = *impl_;
    QueryResult res;
    res.tl.resize(req.cells.size());
    QueryCtx q;
    q.want.assign(R.streams.size(), 0);
    q.stream_cells.resize(R.streams.size());
    q.stream_slot.resize(R.streams.size());
    q.to = req.to;
    q.clock = req.clock;
    q.res = &res;
    for (size_t i = 0; i < req.cells.size(); ++i) {
        const auto& cell = R.cells.at(req.cells[i]);
        q.want[cell.stream] = 1;
        q.stream_cells[cell.stream].push_back(req.cells[i]);
        q.stream_slot[cell.stream].push_back(static_cast<uint32_t>(i));
    }
    if (req.clock >= 0) {
        if (static_cast<size_t>(req.clock) >= R.nclk) bad(std::format("clock {} of {}", req.clock, R.nclk));
    }
    // The first segment that can write at a time >= from: every earlier segment wrote only before 'from'.
    size_t lo = idx.segments();
    for (size_t s = 0; s < idx.segments(); ++s) {
        if (idx.seg_max_time[s] >= req.from) {
            lo = s;
            break;
        }
    }
    if (lo >= idx.segments()) bad(std::format("no record writes at a time >= {}", req.from));
    res.start_segment = lo;
    MateInstance* inst = R.newInstance();
    try {
        SegmentRun run(R, idx, inst);
        run.q = &q;
        run.run(lo);
    } catch (...) {
        MateStatus st{};
        mate_instance_destroy(inst, &st);
        throw;
    }
    MateStatus st{};
    mate_instance_destroy(inst, &st);
    return res;
}

ReplayStats Replayer::writeVcd(const Index& idx, const ReplayOptions& opts) {
    const auto t_wall = Clock::now();
    ReplayStats stats;
    const Impl& R = *impl_;
    stats.segments = idx.segments();

    size_t lo = 0, hi = idx.segments();  // [lo, hi)
    if (opts.window) {
        lo = idx.segments();
        hi = 0;
        for (size_t s = 0; s < idx.segments(); ++s) {
            if (idx.seg_max_time[s] >= opts.from && idx.seg_min_time[s] <= opts.to) {
                lo = std::min(lo, s);
                hi = std::max(hi, s + 1);
            }
        }
        if (lo >= hi) lo = hi = 0;
    }
    const size_t nseg = hi - lo;
    unsigned nthreads = opts.threads ? opts.threads : std::max(1u, std::thread::hardware_concurrency());
    nthreads = static_cast<unsigned>(std::min<size_t>(nthreads, std::max<size_t>(nseg, 1)));
    stats.threads = nthreads;
    stats.segments_run = nseg;

    std::vector<std::unique_ptr<SegmentRun>> results(nseg);
    std::atomic<size_t> next{0};
    std::mutex err_mutex;
    std::exception_ptr err;
    auto worker = [&] {
        try {
            while (true) {
                const size_t k = next.fetch_add(1);
                if (k >= nseg || err) return;
                MateInstance* inst = R.newInstance();
                auto run = std::make_unique<SegmentRun>(R, idx, inst);
                run->run(lo + k);
                MateStatus st{};
                mate_instance_destroy(inst, &st);
                run->inst = nullptr;
                run->W = nullptr;
                results[k] = std::move(run);
            }
        } catch (...) {
            std::lock_guard<std::mutex> lock(err_mutex);
            if (!err) err = std::current_exception();
        }
    };
    {
        std::vector<std::thread> pool;
        for (unsigned t = 1; t < nthreads; ++t) pool.emplace_back(worker);
        worker();
        for (auto& th : pool) th.join();
    }
    if (err) std::rethrow_exception(err);

    // ---- merge ----
    const auto t_merge = Clock::now();
    FILE* f = std::fopen(opts.out.c_str(), "wb");
    if (!f) bad(std::format("cannot open '{}' for writing", opts.out));
    std::vector<char> iobuf(1 << 22);
    std::setvbuf(f, iobuf.data(), _IOFBF, iobuf.size());
    auto put = [&](const char* p, size_t n) {
        const auto tw = Clock::now();
        if (n && std::fwrite(p, 1, n, f) != n) bad(std::format("write to '{}' failed", opts.out));
        stats.write_s += since(tw);
        stats.bytes += n;
    };
    put(R.header_text.data(), R.header_text.size());
    int64_t printed = -1;
    auto stamp = [&](int64_t t) {
        if (t == printed) return;
        char tmp[32];
        const int n = std::snprintf(tmp, sizeof tmp, "#%lld\n", static_cast<long long>(t));
        put(tmp, static_cast<size_t>(n));
        printed = t;
    };
    if (!R.const_text.empty() && (!opts.window || (opts.from <= 0 && opts.to >= 0))) {
        stamp(0);
        put(R.const_text.data(), R.const_text.size());
    }
    struct Head {
        int64_t time;
        size_t seg, stream, gi;
    };
    auto later = [](const Head& a, const Head& b) {
        if (a.time != b.time) return a.time > b.time;
        if (a.seg != b.seg) return a.seg > b.seg;
        return a.stream > b.stream;
    };
    std::priority_queue<Head, std::vector<Head>, decltype(later)> heap(later);
    for (size_t k = 0; k < nseg; ++k) {
        for (size_t sid = 0; sid < results[k]->out.size(); ++sid) {
            if (!results[k]->out[sid].groups.empty()) heap.push({results[k]->out[sid].groups[0].time, k, sid, 0});
        }
    }
    while (!heap.empty()) {
        Head h = heap.top();
        heap.pop();
        const StreamOut& so = results[h.seg]->out[h.stream];
        const size_t begin = so.groups[h.gi].begin;
        const size_t end = h.gi + 1 < so.groups.size() ? so.groups[h.gi + 1].begin : so.text.n;
        if (!opts.window || (h.time >= opts.from && h.time <= opts.to)) {
            stamp(h.time);
            put(so.text.p + begin, end - begin);
        }
        if (h.gi + 1 < so.groups.size()) heap.push({so.groups[h.gi + 1].time, h.seg, h.stream, h.gi + 1});
    }
    const auto t_close = Clock::now();
    if (std::fclose(f) != 0) bad(std::format("close of '{}' failed", opts.out));
    stats.write_s += since(t_close);
    stats.merge_s = since(t_merge);
    for (const auto& r : results) {
        stats.eval_s += r->eval_s;
        stats.scan_s += r->total_s - r->eval_s;
        stats.evals += r->evals;
    }
    stats.wall_s = since(t_wall);
    return stats;
}

} // namespace mate::replay
