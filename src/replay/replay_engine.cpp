#include "replay/replay_engine.h"

#include "abi/abi_native_internal.h"
#include "mateir/mateir.h"
#include "replay/name_table.h"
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
#include <set>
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
        size_t begin;   // into text
        size_t pbegin;  // into ptext
    };
    TextBuf text;   // "<value> <id>" lines of the variables that are one cell
    TextBuf ptext;  // "<piece> <bits>" lines of the cells that are pieces of a composite variable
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

// Names of the plain layout: the IR's names as they are, except characters a VCD identifier cannot hold. A negative index
// "[-3]" keeps its '-'.
std::string sanitizePlain(const std::string& name) {
    std::string r(name);
    for (size_t i = 0; i < r.size(); ++i) {
        const char c = r[i];
        const bool ok = std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '$' || c == '[' || c == ']' ||
                        (c == '-' && i > 0 && r[i - 1] == '[');
        if (!ok) r[i] = '_';
    }
    if (!r.empty() && std::isdigit(static_cast<unsigned char>(r[0]))) r.insert(r.begin(), '_');
    return r;
}

std::vector<std::string> splitPath(const std::string& path) {
    std::vector<std::string> out;
    size_t b = 0;
    while (!path.empty() && b <= path.size()) {
        const size_t d = path.find('.', b);
        out.push_back(path.substr(b, d == std::string::npos ? std::string::npos : d - b));
        if (d == std::string::npos) break;
        b = d + 1;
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
        std::string id;                 // VCD id of the variable that is exactly this cell ("" = none)
        std::vector<uint32_t> prefs;    // pieces: this cell is part of a composite variable (Impl::pieces)
    };
    std::vector<Cell> cells;
    // A variable made of several cells (packed struct / packed array of structs): written at merge time from its
    // pieces, because its cells can live in different streams (different display times).
    struct Comp {
        std::string id;
        uint32_t width = 0;
    };
    struct Piece {
        uint32_t comp = 0, bitpos = 0, width = 0;  // bitpos: offset of the piece in the MSB-first text of the composite
    };
    std::vector<Comp> comps;
    std::vector<Piece> pieces;
    struct Stream {
        std::vector<uint32_t> cells;                         // sorted by word offset
        std::vector<std::pair<uint32_t, uint32_t>> runs;    // [first, last) word ranges
        bool has_pieces = false;
    };
    std::vector<Stream> streams;
    std::vector<uint32_t> cell_of_word;

    std::string header_text;
    std::string const_text;  // value lines of the parameter constants (written at time 0)
    std::vector<std::string> notes;  // leaves shown with their alias root's stream (see NameTable::overrides)
    uint64_t composite_vars = 0, multistream_vars = 0;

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
    void build(const MateIR* ir, std::vector<SigInfo>& sigs, std::string& top_scope, std::vector<QueryName>& qnames,
               std::vector<std::string>& external_scopes, uint64_t& var_count, uint64_t& id_count);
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

void Replayer::Impl::build(const MateIR* ir, std::vector<SigInfo>& sigs, std::string& top_scope, std::vector<QueryName>& qnames,
                           std::vector<std::string>& external_scopes, uint64_t& var_count, uint64_t& id_count) {
    nclk = model->clocks.size();
    snap_words = model->observable_snapshot_words_total;
    imap = instanceStateMap(hdr);
    top_scope = ir ? ir->top.name : model->record_info.module_name;
    if (top_scope.empty()) bad("the model carries no module name");

    std::unordered_map<uint32_t, uint32_t> q_of_off;
    for (size_t q = 0; q < hdr.qslots.size(); ++q) q_of_off.emplace(hdr.qslots[q].word_offset, static_cast<uint32_t>(q));

    // Cells: one per distinct word offset of the observable snapshot.
    std::unordered_map<uint32_t, uint32_t> cell_at;
    std::vector<uint32_t> obs_cell(model->observables.size()), obs_stream(model->observables.size());
    std::vector<std::string> cell_dom;  // display name of the domain of each cell
    struct NameRec {
        std::string scope, var;
        uint32_t cell;
    };
    std::vector<NameRec> names;  // old hierarchical layout only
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
        obs_cell[i] = it->second;
        obs_stream[i] = stream;
        {
            QueryName qn;
            qn.cells = {it->second};
            qn.width = static_cast<uint32_t>(ob.width);
            qn.raw = ob.full_path;
            auto joined = [](const mate::tracer::ParsedSignal& p) {
                const std::string scope = sanitizeScopePath(p.scope_path), var = sanitizeVcdName(p.leaf_name);
                return scope.empty() ? var : scope + "." + var;
            };
            qn.hier = joined(mate::tracer::parseFullPath(ob.full_path));
            auto clockName = [&](int64_t id) {
                return id >= 0 && static_cast<size_t>(id) < hdr.clocks.size() ? hdr.clocks[static_cast<size_t>(id)].display_name
                                                                              : std::format("clock{}", id);
            };
            if (stream == kStreamQ) qn.domain = clockName(hdr.qslots[q_of_off.at(off)].clock_id);
            else if (stream == kStreamAsync) qn.domain = ob.domain == mate::abi::kGeneratedDomainStatic ? "static" : "async";
            else qn.domain = clockName(ob.domain);
            if (fresh) cell_dom.push_back(qn.domain);
            qnames.push_back(std::move(qn));
        }
        if (!ir) {
            const auto parsed = mate::tracer::parseFullPath(ob.full_path);
            names.push_back({sanitizeScopePath(parsed.scope_path), sanitizeVcdName(parsed.leaf_name), it->second});
        }
    }

    // ---- declared variables ----
    struct Decl {
        std::vector<std::string> scope;  // sanitized
        std::string name, range;
        uint32_t width = 0;
        std::vector<uint32_t> cells;  // MSB first; empty for a parameter
        std::vector<TableField> fields;
        int32_t param = -1;
        bool top_iface_port = false;
    };
    std::vector<Decl> decls;
    std::set<std::string> plain_paths;
    auto pathOf = [](const Decl& d) {
        std::string p;
        for (const auto& s : d.scope) p += s + ".";
        return p + d.name;
    };
    if (!ir) {
        for (const auto& n : names) {
            Decl d;
            d.scope = splitPath(n.scope);
            d.name = n.var;
            d.width = cells[n.cell].width;
            d.cells = {n.cell};
            decls.push_back(std::move(d));
        }
        for (size_t pi = 0; pi < model->params.size(); ++pi) {
            const auto& p = model->params[pi];
            Decl d;
            d.scope = splitPath(sanitizeScopePath(p.module_path.empty() ? "params" : p.module_path + ".params"));
            d.name = sanitizeVcdName(p.leaf_name);
            d.width = static_cast<uint32_t>(p.width);
            d.param = static_cast<int32_t>(pi);
            decls.push_back(std::move(d));
        }
    } else {
        std::unordered_map<std::string, uint32_t> obs_by_path, param_by_key;
        for (size_t i = 0; i < model->observables.size(); ++i) obs_by_path.emplace(model->observables[i].full_path, static_cast<uint32_t>(i));
        for (size_t i = 0; i < model->params.size(); ++i) {
            if (!param_by_key.emplace(model->params[i].module_path + "\n" + model->params[i].leaf_name, static_cast<uint32_t>(i)).second) {
                bad(std::format("the model has two parameters '{}' in '{}'", model->params[i].leaf_name, model->params[i].module_path));
            }
        }
        NameTableInputs in;
        in.obs_by_path = &obs_by_path;
        in.param_by_key = &param_by_key;
        in.stream_of = [&](uint32_t o) { return obs_stream.at(o); };
        in.stream_name = [&](uint32_t s) {
            if (s == kStreamQ) return std::string("Q");
            if (s == kStreamAsync) return std::string("async");
            const size_t c = s - kStreamSync0;
            return "sync:" + (c < hdr.clocks.size() ? hdr.clocks[c].display_name : std::format("clock{}", c));
        };
        const NameTable table = buildNameTable(*ir, in);
        notes = table.overrides;
        composite_vars = table.composites;
        for (const auto& v : table.vars) {
            if (v.obs.size() < 2) continue;
            std::set<uint32_t> ss;
            for (uint32_t o : v.obs) ss.insert(obs_stream[o]);
            if (ss.size() > 1) ++multistream_vars;
        }
        std::map<std::vector<std::string>, std::vector<std::string>> raw_scopes;
        auto sanitizeScope = [&](const std::vector<std::string>& scope) {
            std::vector<std::string> clean, raw;
            for (const auto& name : scope) {
                raw.push_back(name);
                clean.push_back(sanitizePlain(name));
                const auto [it, fresh] = raw_scopes.emplace(clean, raw);
                if (!fresh && it->second != raw) {
                    Decl location;
                    location.scope.assign(clean.begin(), clean.end() - 1);
                    location.name = clean.back();
                    bad(std::format("scope names '{}' and '{}' both map to '{}'",
                                    it->second.back(), name, pathOf(location)));
                }
            }
            return clean;
        };
        for (const auto& sc : table.external_scopes) {
            Decl location;
            location.scope = sanitizeScope(sc);
            std::string path = pathOf(location);
            if (!path.empty()) path.pop_back();
            external_scopes.push_back(std::move(path));
        }
        for (const auto& v : table.vars) {
            Decl d;
            d.scope = sanitizeScope(v.scope);
            d.name = sanitizePlain(v.name);
            if (!plain_paths.insert(pathOf(d)).second) {
                bad(std::format("declaration name collision after sanitizing '{}'", pathOf(d)));
            }
            d.range = v.range;
            d.width = v.width;
            d.param = v.param;
            d.top_iface_port = v.top_iface_port;
            d.fields = v.fields;
            uint32_t sum = 0;
            for (uint32_t o : v.obs) {
                d.cells.push_back(obs_cell.at(o));
                sum += cells[d.cells.back()].width;
            }
            if (v.param < 0 && sum != v.width) bad(std::format("'{}': the cells add up to {} bits, declared {}", v.source, sum, v.width));
            if (v.param >= 0 && static_cast<uint32_t>(model->params[static_cast<size_t>(v.param)].width) != v.width) {
                bad(std::format("parameter '{}': model width {} differs from the declared {}", v.source,
                                model->params[static_cast<size_t>(v.param)].width, v.width));
            }
            decls.push_back(std::move(d));
        }
    }

    // ---- ids and the cells that are scanned ----
    std::vector<uint8_t> declared(cells.size(), 0), plain(cells.size(), 0);
    for (const auto& d : decls) {
        for (uint32_t c : d.cells) declared[c] = 1;
        if (d.cells.size() == 1) plain[d.cells[0]] = 1;
    }
    size_t next_id = 0;
    streams.assign(kStreamSync0 + nclk, Stream{});
    for (uint32_t c = 0; c < cells.size(); ++c) {
        if (!declared[c]) continue;
        if (plain[c]) cells[c].id = vcdId(next_id++);
        streams[cells[c].stream].cells.push_back(c);
    }
    std::map<std::vector<uint32_t>, uint32_t> comp_of;
    std::vector<std::string> var_id(decls.size());
    for (size_t k = 0; k < decls.size(); ++k) {
        const Decl& d = decls[k];
        if (d.param >= 0) continue;
        if (d.cells.size() == 1) {
            var_id[k] = cells[d.cells[0]].id;
            continue;
        }
        if (d.cells.empty()) bad(std::format("variable '{}' has no value source", pathOf(d)));
        auto [it, fresh] = comp_of.emplace(d.cells, static_cast<uint32_t>(comps.size()));
        if (fresh) {
            comps.push_back({vcdId(next_id++), d.width});
            uint32_t bitpos = 0;
            for (uint32_t c : d.cells) {
                cells[c].prefs.push_back(static_cast<uint32_t>(pieces.size()));
                pieces.push_back({it->second, bitpos, cells[c].width});
                streams[cells[c].stream].has_pieces = true;
                bitpos += cells[c].width;
            }
        }
        var_id[k] = comps[it->second].id;
    }
    std::map<int32_t, std::string> param_id;
    for (size_t k = 0; k < decls.size(); ++k) {
        if (decls[k].param < 0) continue;
        const auto [it, fresh] = param_id.emplace(decls[k].param, "");
        if (fresh) it->second = vcdId(next_id++);
        var_id[k] = it->second;
    }
    id_count = next_id;
    var_count = decls.size();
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

    // ---- header text: scope tree, $var per variable, parameter constants ----
    struct Node {
        std::map<std::string, Node> kids;
        std::vector<std::string> vars;
    };
    Node root;
    sigs.clear();
    std::set<int32_t> param_done;
    for (size_t k = 0; k < decls.size(); ++k) {
        const Decl& d = decls[k];
        Node* n = &root;
        for (const auto& s : d.scope) n = &n->kids[s];
        n->vars.push_back(std::format("$var wire {} {} {}{}{} $end\n", d.width, var_id[k], d.name, d.range.empty() ? "" : " ", d.range));
        SigInfo si;
        si.path = pathOf(d);
        si.range = d.range;
        si.width = d.width;
        si.top_iface_port = d.top_iface_port;
        if (d.param >= 0) {
            si.cls = SigClass::Async;
            si.param = true;
        } else {
            // class of the variable: its cells' streams (one stream; or Q cells and sync cells of one clock)
            bool any_async = false, any_sync = false, all_q = true, domains_differ = false;
            int32_t dom = -1;
            for (uint32_t c : d.cells) {
                const Cell& cell = cells[c];
                if (cell.stream == kStreamAsync) {
                    if (d.cells.size() > 1) si.parts.push_back({cell.width, SigClass::Async, -1, false});
                    any_async = true;
                    all_q = false;
                    continue;
                }
                any_sync = true;
                const int32_t cd = cell.stream == kStreamQ ? hdr.qslots[q_of_off.at(cell.off)].clock_id : static_cast<int32_t>(cell.stream - kStreamSync0);
                if (d.cells.size() > 1) si.parts.push_back({cell.width, SigClass::Sync, cd, cell.stream == kStreamQ});
                if (cell.stream != kStreamQ) all_q = false;
                if (dom >= 0 && cd != dom) domains_differ = true;
                dom = cd;
            }
            if (any_async && any_sync) si.mixed = true;
            if (domains_differ) si.mixed = true;
            if (!si.mixed) si.parts.clear();
            if (any_sync && !any_async && !domains_differ) {
                si.cls = SigClass::Sync;
                si.domain = dom;
                si.q = all_q;
            } else {
                si.cls = SigClass::Async;
            }
        }
        if (d.param >= 0 && param_done.insert(d.param).second) {
            const auto& p = model->params[static_cast<size_t>(d.param)];
            const uint32_t w = static_cast<uint32_t>(p.width);
            std::vector<uint64_t> words(p.words);
            words.resize(std::max<size_t>(words.size(), wordsFor(w)), 0);
            if (w == 1) {
                const_text += std::format("{}{}\n", words[0] & 1 ? '1' : '0', var_id[k]);
            } else {
                std::string bits(w, '0');
                fmtBits(bits.data(), words.data(), w);
                const_text += std::format("b{} {}\n", bits, var_id[k]);
            }
        }
        sigs.push_back(std::move(si));
    }
    if (ir) {
        auto addQueryName = [&](std::string path, const Decl& d, size_t first, size_t count) {
            QueryName qn;
            qn.flat = std::move(path);
            qn.cells.assign(d.cells.begin() + first, d.cells.begin() + first + count);
            std::set<std::string> domains;
            for (uint32_t c : qn.cells) {
                qn.width += cells[c].width;
                if (domains.insert(cell_dom[c]).second) qn.domain += (qn.domain.empty() ? "" : ",") + cell_dom[c];
            }
            qnames.push_back(std::move(qn));
        };
        for (const Decl& d : decls) {
            if (d.param >= 0) continue;
            const std::string path = pathOf(d);
            addQueryName(path, d, 0, d.cells.size());
            for (const TableField& field : d.fields) {
                std::string field_path = path;
                for (const std::string& segment : splitPath(field.suffix)) {
                    if (segment.empty()) continue;
                    if (segment.front() != '[') field_path += '.';
                    field_path += sanitizePlain(segment);
                }
                if (!plain_paths.insert(field_path).second) {
                    bad(std::format("packed member name collision after sanitizing '{}'", field_path));
                }
                addQueryName(std::move(field_path), d, field.first, field.count);
            }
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
    emit(ir ? sanitizePlain(top_scope) : sanitizeVcdName(top_scope), root);
    header_text += "$enddefinitions $end\n";
}

Replayer::Replayer(const RecFile& rec, const mate::MateIR* ir) : rec_(rec), impl_(std::make_unique<Impl>(rec)) {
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
    impl_->build(ir, sigs_, top_scope_, qnames_, external_scopes_, var_count_, id_count_);
}

uint32_t Replayer::cellWidth(uint32_t cell) const { return impl_->cells.at(cell).width; }

const std::vector<std::string>& Replayer::streamOverrides() const { return impl_->notes; }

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
    bool want_seed = false;
    TextBuf seed;  // piece lines of the values written before this segment (window runs that start mid-recording)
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
        const auto& selected = q ? q->stream_cells[sid] : R.streams[sid].cells;
        for (uint32_t c : selected) {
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

    // "<piece> <bits>\n" for the cell's words (MSB first), into 'buf'.
    static void putPiece(TextBuf& buf, uint32_t piece, const uint64_t* words, uint32_t width) {
        buf.ensure(width + 24);
        char* d = buf.p + buf.n;
        d += std::snprintf(d, 16, "%u", piece);
        *d++ = ' ';
        d = fmtBits(d, words, width);
        *d++ = '\n';
        buf.n = static_cast<size_t>(d - buf.p);
    }

    void emitCell(uint32_t sid, uint32_t c, int64_t time) {
        const auto& cell = R.cells[c];
        StreamOut& so = out[sid];
        if (so.groups.empty() || so.groups.back().time != time) {
            if (!so.groups.empty() && time < so.groups.back().time) {
                bad(std::format("stream {} is not time-ordered (time {} after {}): a record stamps an event earlier than "
                                "an already written one", sid, time, so.groups.back().time));
            }
            so.groups.push_back({time, so.text.n, so.ptext.n});
        }
        std::memcpy(&last[cell.off], W + cell.off, cell.nw * 8);
        if (!cell.id.empty()) {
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
        for (uint32_t p : cell.prefs) putPiece(so.ptext, p, W + cell.off, cell.width);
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
                if (q && !q->want[kStreamSync0 + c]) continue;
                size_t w = s;
                uint64_t last_write = kf.last_edge_rec[c];
                if (last_write == kNone) {
                    if (idx.edge_count[c] != 0) continue;  // first EDGE hasn't written yet
                    last_write = idx.keyframes.front().rec_no;  // domain displayed by INIT only
                }
                while (idx.keyframes[w].rec_no > last_write) --w;
                const Keyframe& base = idx.keyframes[w];
                loadState(base);
                applyThrough(Cursor{base.off, base.rec_no, base.last_time}, last_write);
                evalNow();
                capture(static_cast<uint32_t>(kStreamSync0 + c));
            }
            loadState(kf);
            if (!q || q->want[kStreamAsync]) evalNow();
            capture(kStreamAsync);
            capture(kStreamQ);
            if (want_seed) {
                for (size_t sid = 0; sid < R.streams.size(); ++sid) {
                    if (!known[sid]) continue;
                    for (uint32_t c : R.streams[sid].cells) {
                        for (uint32_t p : R.cells[c].prefs) putPiece(seed, p, &last[R.cells[c].off], R.cells[c].width);
                    }
                }
            }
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
                run->want_seed = (k == 0 && lo > 0);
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
    // Composite variables (several cells, possibly in different streams): their pieces arrive as lines of the
    // streams' groups; the vector is written once per time step, after every group of that step, from the
    // current value of all its pieces.
    struct CompState {
        std::string bits;
        bool dirty = false;
    };
    std::vector<CompState> comp(R.comps.size());
    for (size_t i = 0; i < comp.size(); ++i) comp[i].bits.assign(R.comps[i].width, 'x');
    std::vector<uint32_t> dirty_comps;
    auto absorb = [&](const char* p, const char* e, bool mark) {
        while (p < e) {
            uint32_t gid = 0;
            while (p < e && *p != ' ') gid = gid * 10 + static_cast<uint32_t>(*p++ - '0');
            ++p;
            const auto& pc = R.pieces.at(gid);
            std::memcpy(&comp[pc.comp].bits[pc.bitpos], p, pc.width);
            p += pc.width + 1;  // bits and the newline
            if (mark && !comp[pc.comp].dirty) {
                comp[pc.comp].dirty = true;
                dirty_comps.push_back(pc.comp);
            }
        }
    };
    if (lo > 0 && nseg > 0) absorb(results[0]->seed.p, results[0]->seed.p + results[0]->seed.n, false);
    int64_t cur_t = INT64_MIN;
    auto inWindow = [&](int64_t t) { return !opts.window || (t >= opts.from && t <= opts.to); };
    auto flushComps = [&] {
        if (dirty_comps.empty()) return;
        std::sort(dirty_comps.begin(), dirty_comps.end());
        for (uint32_t i : dirty_comps) {
            comp[i].dirty = false;
            if (!inWindow(cur_t)) continue;
            stamp(cur_t);
            std::string line = "b" + comp[i].bits + " " + R.comps[i].id + "\n";
            put(line.data(), line.size());
        }
        dirty_comps.clear();
    };
    while (!heap.empty()) {
        Head h = heap.top();
        heap.pop();
        if (h.time != cur_t) {
            flushComps();
            cur_t = h.time;
        }
        const StreamOut& so = results[h.seg]->out[h.stream];
        const auto& g = so.groups[h.gi];
        const bool last_g = h.gi + 1 >= so.groups.size();
        const size_t begin = g.begin, end = last_g ? so.text.n : so.groups[h.gi + 1].begin;
        if (inWindow(h.time)) {
            stamp(h.time);
            put(so.text.p + begin, end - begin);
        }
        if (R.streams[h.stream].has_pieces) {
            const size_t pend = last_g ? so.ptext.n : so.groups[h.gi + 1].pbegin;
            absorb(so.ptext.p + g.pbegin, so.ptext.p + pend, true);
        }
        if (!last_g) heap.push({so.groups[h.gi + 1].time, h.seg, h.stream, h.gi + 1});
    }
    flushComps();
    const auto t_close = Clock::now();
    if (std::fclose(f) != 0) bad(std::format("close of '{}' failed", opts.out));
    stats.write_s += since(t_close);
    stats.merge_s = since(t_merge);
    for (const auto& r : results) {
        stats.eval_s += r->eval_s;
        stats.scan_s += r->total_s - r->eval_s;
        stats.evals += r->evals;
    }
    stats.vars = var_count_;
    stats.ids = id_count_;
    stats.composites = R.composite_vars;
    stats.multistream = R.multistream_vars;
    stats.wall_s = since(t_wall);
    return stats;
}

} // namespace mate::replay
