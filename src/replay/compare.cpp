#include "replay/compare.h"

#include "util/source_loc.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <format>
#include <map>
#include <set>
#include <string_view>
#include <unordered_map>

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace mate::replay {

namespace {

[[noreturn]] void bad(const std::string& what) { throw CompilerError("mate-replay: " + what); }

struct VcdVar {
    std::string path;  // dot-joined scope path + name
    uint64_t code;
    uint32_t width;
    std::string range;  // "[7:0]" or "" (none declared)
};

uint64_t idCode(std::string_view id) {
    uint64_t c = 0;
    for (char ch : id) c = c * 95 + static_cast<uint64_t>(ch - 32);
    return c;
}

// Streaming VCD reader: header (vars, timescale) then time groups.
class Vcd {
public:
    explicit Vcd(const std::string& path) : path_(path) {
        fd_ = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
        if (fd_ < 0) bad(std::format("cannot open VCD '{}'", path));
        struct stat st{};
        ::fstat(fd_, &st);
        size_ = static_cast<size_t>(st.st_size);
        void* m = size_ ? ::mmap(nullptr, size_, PROT_READ, MAP_PRIVATE, fd_, 0) : nullptr;
        if (size_ == 0 || m == MAP_FAILED) bad(std::format("cannot map VCD '{}'", path));
        ::madvise(m, size_, MADV_SEQUENTIAL);
        data_ = static_cast<const char*>(m);
        p_ = data_;
        end_ = data_ + size_;
        parseHeader();
        next_time_ = 0;  // values before the first '#' count as time 0
        has_next_ = true;
    }
    ~Vcd() {
        if (data_) ::munmap(const_cast<char*>(data_), size_);
        if (fd_ >= 0) ::close(fd_);
    }
    Vcd(const Vcd&) = delete;
    Vcd& operator=(const Vcd&) = delete;

    const std::vector<VcdVar>& vars() const { return vars_; }
    int64_t psPerTick() const { return ps_per_tick_; }

    bool hasNext() const { return has_next_; }
    int64_t nextTimePs() const { return next_time_ * ps_per_tick_; }

    // Consumes the pending group: calls fn(code, canonical value) per value line, then reads up to the
    // next '#' marker.
    template <typename Fn>
    void consume(Fn&& fn) {
        std::string val;
        while (p_ < end_) {
            skipWs();
            if (p_ >= end_) break;
            const char c = *p_;
            if (c == '#') {
                ++p_;
                int64_t t = 0;
                while (p_ < end_ && *p_ >= '0' && *p_ <= '9') t = t * 10 + (*p_++ - '0');
                next_time_ = t;
                has_next_ = true;
                return;
            }
            if (c == '$') {
                skipDirective();
                continue;
            }
            if (c == 'b' || c == 'B') {
                ++p_;
                const char* s = p_;
                while (p_ < end_ && *p_ != ' ' && *p_ != '\n' && *p_ != '\r') ++p_;
                canonical(s, p_, val);
                skipWs();
                const char* i0 = p_;
                while (p_ < end_ && *p_ > ' ') ++p_;
                fn(idCode(std::string_view(i0, static_cast<size_t>(p_ - i0))), val);
            } else if (c == 'r' || c == 'R') {
                while (p_ < end_ && *p_ != '\n') ++p_;
            } else {
                const char s = c;
                ++p_;
                const char* i0 = p_;
                while (p_ < end_ && *p_ > ' ') ++p_;
                val.assign(1, static_cast<char>(s == 'X' ? 'x' : s == 'Z' ? 'z' : s));
                fn(idCode(std::string_view(i0, static_cast<size_t>(p_ - i0))), val);
            }
        }
        has_next_ = false;
    }

private:
    void skipWs() {
        while (p_ < end_ && (*p_ == ' ' || *p_ == '\n' || *p_ == '\r' || *p_ == '\t')) ++p_;
    }
    std::string_view token() {
        skipWs();
        const char* s = p_;
        while (p_ < end_ && *p_ > ' ') ++p_;
        return std::string_view(s, static_cast<size_t>(p_ - s));
    }
    void skipDirective() {
        const std::string_view t = token();
        if (t == "$comment") {
            while (true) {
                const std::string_view u = token();
                if (u.empty() || u == "$end") return;
            }
        }
        // $dumpvars / $end / $dumpall ...: the value lines inside are read as ordinary lines
    }
    static void canonical(const char* s, const char* e, std::string& out) {
        while (s + 1 < e && *s == '0' && (s[1] == '0' || s[1] == '1')) ++s;
        out.assign(s, static_cast<size_t>(e - s));
        for (char& ch : out) {
            if (ch == 'X') ch = 'x';
            if (ch == 'Z') ch = 'z';
        }
    }
    void parseHeader() {
        std::vector<std::string> scopes;
        while (true) {
            const std::string_view t = token();
            if (t.empty()) bad(std::format("VCD '{}' has no $enddefinitions", path_));
            if (t == "$enddefinitions") {
                while (token() != "$end") {}
                break;
            }
            if (t == "$scope") {
                token();  // kind
                scopes.emplace_back(token());
                while (token() != "$end") {}
            } else if (t == "$upscope") {
                if (scopes.empty()) bad("VCD upscope underflow");
                scopes.pop_back();
                while (token() != "$end") {}
            } else if (t == "$var") {
                token();  // type
                const auto w = token();
                const auto id = token();
                const auto name = token();
                VcdVar v;
                for (const auto& s : scopes) v.path += s + ".";
                v.path += std::string(name);
                v.code = idCode(id);
                v.width = static_cast<uint32_t>(std::stoul(std::string(w)));
                while (true) {
                    const auto u = token();
                    if (u == "$end" || u.empty()) break;
                    if (u[0] == '[') v.range = std::string(u);
                }
                vars_.push_back(std::move(v));
            } else if (t == "$timescale") {
                std::string ts;
                while (true) {
                    const auto u = token();
                    if (u == "$end" || u.empty()) break;
                    ts += std::string(u);
                }
                size_t i = 0;
                int64_t mag = 0;
                while (i < ts.size() && ts[i] >= '0' && ts[i] <= '9') mag = mag * 10 + (ts[i++] - '0');
                const std::string unit = ts.substr(i);
                int64_t ps = unit == "fs" ? 0 : unit == "ps" ? 1 : unit == "ns" ? 1000 : unit == "us" ? 1000000
                           : unit == "ms" ? 1000000000 : unit == "s" ? 1000000000000LL : -1;
                if (ps < 0 || mag == 0) bad(std::format("VCD '{}': unsupported timescale '{}'", path_, ts));
                if (unit == "fs") bad("femtosecond VCD timescales are not supported");
                ps_per_tick_ = mag * ps;
            } else {
                while (true) {
                    const auto u = token();
                    if (u == "$end" || u.empty()) break;
                }
            }
        }
    }

    std::string path_;
    int fd_ = -1;
    size_t size_ = 0;
    const char* data_ = nullptr;
    const char* p_ = nullptr;
    const char* end_ = nullptr;
    std::vector<VcdVar> vars_;
    int64_t ps_per_tick_ = 1000;
    int64_t next_time_ = 0;
    bool has_next_ = false;
};

struct Sig {
    std::string path;
    SigClass cls;
    int32_t domain;
    bool q;
    uint32_t width = 0;
    uint32_t low = 0;  // bit offset from the LSB of the VCD value
    bool slice = false;
    bool mapped = false;
    std::string rv, ov;
    bool rset = false, oset = false;
    bool in_dirty = false;
    uint64_t checks = 0, mismatches = 0, excused = 0;
    int64_t first_bad_time = -1;
    std::string first_bad_r, first_bad_o;
    bool param = false;
    int64_t settle_until = -1;
    int64_t last_excused = -1;  // per-signal settle window (ignore PATH@<=PS)
    bool allow_unchecked = false;
    std::string unchecked_reason;
    bool ignored = false;
    std::vector<int64_t> ignore_times;
    std::string ignore_reason;
};

} // namespace

int compareVcd(const Replayer& rp, const CompareOptions& opts) {
    const RecFile& rec = rp.recording();
    const RecHeader& hdr = rec.header();
    Vcd recon(opts.recon_vcd);
    Vcd oracle(opts.oracle_vcd);

    // ---- signal tables ----
    std::vector<Sig> sigs;
    std::vector<uint32_t> first_part;
    for (const auto& s : rp.signals()) {
        first_part.push_back(static_cast<uint32_t>(sigs.size()));
        Sig g;
        g.path = s.path;
        g.cls = s.cls;
        g.domain = s.domain;
        g.q = s.q;
        g.param = s.param;
        for (const auto& [spec, reason] : opts.allow_unchecked) {
            if (s.path == spec || s.path.starts_with(spec + ".")) {
                g.allow_unchecked = true;
                g.unchecked_reason = reason;
            }
        }
        for (const auto& [spec, reason] : opts.ignore) {
            // "PATH" excludes the signal (and its children) entirely; "PATH@PS" excuses only its checks at that time, "PATH@<=PS" its checks at or before it.
            const auto at = spec.find('@');
            const std::string prefix = spec.substr(0, at);
            if (s.path == prefix || s.path.starts_with(prefix + ".")) {
                if (at == std::string::npos) {
                    g.ignored = true;
                    g.ignore_reason = reason;
                } else if (spec.compare(at + 1, 2, "<=") == 0) {
                    g.settle_until = std::max<int64_t>(g.settle_until, std::stoll(spec.substr(at + 3)));
                    g.ignore_reason = reason;
                } else {
                    g.ignore_times.push_back(std::stoll(spec.substr(at + 1)));
                    g.ignore_reason = reason;
                }
            }
        }
        if (s.parts.empty()) {
            sigs.push_back(std::move(g));
            continue;
        }
        uint32_t remaining = s.width;
        for (const auto& part : s.parts) {
            if (part.width == 0 || part.width > remaining) bad(std::format("invalid comparison slices for '{}'", s.path));
            remaining -= part.width;
            Sig slice = g;
            slice.cls = part.cls;
            slice.domain = part.domain;
            slice.q = part.q;
            slice.slice = true;
            slice.width = part.width;
            slice.low = remaining;
            slice.path = std::format("{} (bits {}:{})", s.path, remaining + part.width - 1, remaining);
            sigs.push_back(std::move(slice));
        }
        if (remaining != 0) bad(std::format("incomplete comparison slices for '{}'", s.path));
    }
    first_part.push_back(static_cast<uint32_t>(sigs.size()));
    struct StrictReport {
        size_t ours = 0, oracle = 0, equal = 0, scalar_range = 0, c5 = 0, c6 = 0, c7 = 0, missing = 0, extra = 0, shape = 0, excused = 0;
        std::vector<std::string> missing_l, extra_l, shape_l, excused_l, c7_l;
    } sr;
    // C7: a declaration only the oracle has, which is a local of a procedural block or of a static subroutine. Verilator dumps
    // these as their own scopes (`unnamedblk<digits>`) or as `<subroutine>__Vstatic__<var>`; MateIR has no such signals.
    // Only below the oracle scope (the path is relative to it): an enclosing scope component that is exactly
    // `unnamedblk<digits>`, or a component (the variable name, or the scope Verilator dumps for a struct-typed static
    // variable, whose members are the leaves) in the generated static-name form. Never applied to a declaration we also have.
    // TODO: workaround. The goal is for MateIR to keep procedural block / static subroutine scopes in the hierarchy with their
    // internal signals living there, so they are recorded and compared; then remove C7.
    auto isC7 = [](const std::string& path) {
        constexpr std::string_view blk = "unnamedblk", vs = "__Vstatic__";
        const size_t last = path.rfind('.');
        for (size_t b = 0; b < path.size();) {
            size_t e = path.find('.', b);
            if (e == std::string::npos) e = path.size();
            const std::string_view comp = std::string_view(path).substr(b, e - b);
            const bool is_scope = last != std::string::npos && e <= last;
            if (is_scope && comp.size() > blk.size() && comp.starts_with(blk) &&
                comp.substr(blk.size()).find_first_not_of("0123456789") == std::string_view::npos) {
                return true;
            }
            const size_t p = comp.find(vs);
            if (p != std::string_view::npos && p > 0 && p + vs.size() < comp.size()) return true;
            b = e + 1;
        }
        return false;
    };
    // An excused declaration difference (written exception with a reason), or nullptr.
    auto excusedDecl = [&](const std::string& path) -> const std::string* {
        for (const auto& [spec, reason] : opts.excuse_decl) {
            if (path == spec || path.starts_with(spec + ".") || path.starts_with(spec + "[")) return &reason;
        }
        return nullptr;
    };
    std::unordered_map<uint64_t, std::vector<uint32_t>> recon_codes, oracle_codes;
    const size_t declarations = rp.signals().size();
    std::vector<uint8_t> recon_seen(declarations, 0), oracle_seen(declarations, 0);
    auto addCode = [&](auto& codes, uint64_t code, uint32_t decl) {
        auto& parts = codes[code];
        for (uint32_t i = first_part[decl]; i < first_part[decl + 1]; ++i) parts.push_back(i);
    };
    size_t unmapped = 0, recon_missing = 0;
    const std::string recon_prefix = rp.topScope() + ".";
    const std::string oracle_prefix = opts.oracle_scope + ".";
    auto norm = [](const std::string& r) { return r.empty() ? std::string("[0:0]") : r; };
    std::unordered_map<std::string, const VcdVar*> recon_by;
    for (const auto& v : recon.vars()) {
        if (!v.path.starts_with(recon_prefix)) bad(std::format("unexpected reconstruction declaration '{}'", v.path));
        if (!recon_by.emplace(v.path.substr(recon_prefix.size()), &v).second) {
            bad(std::format("duplicate reconstruction declaration '{}'", v.path));
        }
    }
    std::unordered_map<std::string, std::vector<const VcdVar*>> oracle_by;
    for (const auto& v : oracle.vars()) {
        if (v.path.starts_with(oracle_prefix)) oracle_by[v.path.substr(oracle_prefix.size())].push_back(&v);
    }
    if (oracle_by.empty()) bad(std::format("oracle VCD has no signals under scope '{}'", opts.oracle_scope));
    // The testbench's top-level interface instances (class C6 counterparts), by path below that scope.
    std::unordered_map<std::string, std::vector<const VcdVar*>> iface_by;
    const bool iface_enabled = !opts.oracle_iface_scope.empty();
    if (iface_enabled) {
        const std::string iface_prefix = opts.oracle_iface_scope + ".";
        for (const auto& v : oracle.vars()) {
            if (v.path.starts_with(iface_prefix)) iface_by[v.path.substr(iface_prefix.size())].push_back(&v);
        }
    }
    // The pins of every external module instance are in the IR: the first path segment of every declared name below the
    // instance scope. Only what the oracle declares below the instance under another name is an internal (class C5).
    std::map<std::string, std::set<std::string>> external_pins;
    for (const auto& ext : rp.externalScopes()) {
        auto& pins = external_pins[ext];
        for (const auto& s : rp.signals()) {
            if (!s.path.starts_with(ext + ".")) continue;
            const std::string rest = s.path.substr(ext.size() + 1);
            pins.insert(rest.substr(0, rest.find_first_of(".[")));
        }
    }
    size_t c6_checked = 0;
    std::vector<std::string> c6_unverified;
    std::unordered_map<std::string, uint32_t> ours;
    for (uint32_t i = 0; i < declarations; ++i) {
        const auto& s = rp.signals()[i];
        const auto r = recon_by.find(s.path);
        if (r == recon_by.end() || r->second->width != s.width || r->second->range != s.range) {
            bad(std::format("the reconstruction VCD does not declare '{}' as the name table does", s.path));
        }
        recon_seen[i] = 1;
        if (!ours.emplace(s.path, i).second) bad(std::format("duplicate name table declaration '{}'", s.path));
        ++sr.ours;
        auto o = oracle_by.find(s.path);
        const std::vector<const VcdVar*>* oracle_vars = o == oracle_by.end() ? nullptr : &o->second;
        bool via_iface = false;
        if (!oracle_vars && s.top_iface_port && iface_enabled) {
            const auto k = iface_by.find(s.path);
            if (k != iface_by.end()) {
                oracle_vars = &k->second;
                via_iface = true;
            }
        }
        if (!oracle_vars) {
            if (s.top_iface_port) {
                ++sr.c6;
                if (iface_enabled) c6_unverified.push_back(s.path);
            } else if (const auto* why = excusedDecl(s.path)) {
                ++sr.excused;
                sr.excused_l.push_back(std::format("{} (only ours): {}", s.path, *why));
            } else {
                ++sr.missing;
                sr.missing_l.push_back(s.path);
            }
            continue;
        }
        if (oracle_vars->size() != 1) {
            if (const auto* why = excusedDecl(s.path)) {
                ++sr.excused;
                sr.excused_l.push_back(std::format("{} (declared {} times by the oracle): {}", s.path, oracle_vars->size(), *why));
            } else {
                ++sr.shape;
                sr.shape_l.push_back(std::format("{}: declared {} times by the oracle", s.path, oracle_vars->size()));
            }
            continue;
        }
        const VcdVar& ov = *(*oracle_vars)[0];
        if (ov.width != s.width || norm(ov.range) != norm(s.range)) {
            if (const auto* why = excusedDecl(s.path)) {
                ++sr.excused;
                sr.excused_l.push_back(std::format("{} (shape: ours {}{} oracle {}{}): {}", s.path, s.width, s.range, ov.width, ov.range, *why));
            } else {
                ++sr.shape;
                sr.shape_l.push_back(std::format("{}: ours {}{} oracle {}{}", s.path, s.width, s.range, ov.width, ov.range));
            }
            continue;
        }
        ++sr.equal;
        if (via_iface) ++c6_checked;
        if (ov.range != s.range) ++sr.scalar_range;
        oracle_seen[i] = 1;
        addCode(oracle_codes, ov.code, i);
        addCode(recon_codes, r->second->code, i);
    }
    for (const auto& [path, v] : recon_by) {
        if (!ours.contains(path)) bad(std::format("unexpected reconstruction declaration '{}'", v->path));
    }
    for (const auto& [path, vars] : oracle_by) {
        sr.oracle += vars.size();
        if (ours.count(path)) continue;
        bool inside_external = false;
        for (const auto& [ext, pins] : external_pins) {
            if (!path.starts_with(ext + ".")) continue;
            const std::string rest = path.substr(ext.size() + 1);
            if (!pins.contains(rest.substr(0, rest.find_first_of(".[")))) inside_external = true;
        }
        if (inside_external) {
            sr.c5 += vars.size();
        } else if (isC7(path)) {
            sr.c7 += vars.size();
            sr.c7_l.push_back(path);
        } else if (const auto* why = excusedDecl(path)) {
            sr.excused += vars.size();
            sr.excused_l.push_back(std::format("{} (only the oracle): {}", path, *why));
        } else {
            sr.extra += vars.size();
            sr.extra_l.push_back(path);
        }
    }
    for (uint32_t i = 0; i < declarations; ++i) {
        for (uint32_t j = first_part[i]; j < first_part[i + 1]; ++j) {
            sigs[j].mapped = recon_seen[i] && oracle_seen[i];
        }
        if (!recon_seen[i]) ++recon_missing;
        else if (!oracle_seen[i]) ++unmapped;
    }
    // ---- frame points: EDGE times per domain (ps) ----
    const int64_t ps_per_unit = [&] {
        int64_t e = hdr.time_unit_exp + 12;  // 10^e ps per recording tick
        if (e < 0) bad("recording time unit is finer than 1 ps");
        int64_t v = 1;
        while (e-- > 0) v *= 10;
        return v;
    }();
    std::vector<std::pair<int64_t, uint32_t>> edges;
    {
        Cursor cur = rec.begin();
        Rec r;
        while (rec.next(cur, r)) {
            if (r.kind != kEdge || r.time == 0) continue;
            Payload pl{r.p, r.end};
            edges.push_back({r.time * ps_per_unit, static_cast<uint32_t>(pl.varint())});
        }
        std::stable_sort(edges.begin(), edges.end(), [](auto& a, auto& b) { return a.first < b.first; });
    }

    // ---- sweep ----
    std::vector<std::vector<uint32_t>> dirty_sync(hdr.clocks.size());
    std::vector<uint32_t> dirty_async;
    std::vector<uint32_t> touched_async;
    auto markDirty = [&](uint32_t i) {
        Sig& g = sigs[i];
        if (!g.mapped) return;  // ignored signals are still checked, only to report whether they differ
        if (g.cls == SigClass::Sync) {
            if (!g.in_dirty) {
                g.in_dirty = true;
                if (g.domain < 0 || static_cast<size_t>(g.domain) >= dirty_sync.size()) {
                    bad(std::format("synchronous signal '{}' has clock domain {} outside the header's {} clocks", g.path, g.domain, dirty_sync.size()));
                }
                dirty_sync[g.domain].push_back(i);
            }
        } else if (!g.in_dirty) {
            g.in_dirty = true;
            dirty_async.push_back(i);
        }
    };
    // Returns whether the two values differ NOW, whether or not this check was excused: a signal stays dirty
    // while it differs, so an excused (settle window / PATH@PS) difference that never changes again is
    // re-checked at every later frame point instead of being forgotten.
    auto check = [&](Sig& g, int64_t t_ps) -> bool {
        if (!g.rset || !g.oset) return false;
        const bool differs = g.rv != g.ov;
        if ((opts.settle_ps > 0 && t_ps <= opts.settle_ps) || t_ps <= g.settle_until) {
            // An equal value inside the window is a real comparison; only a differing one is excused.
            if (differs) {
                ++g.excused;
                g.last_excused = t_ps;
            }
            else ++g.checks;
            return differs;
        }
        ++g.checks;
        if (differs) {
            if (std::find(g.ignore_times.begin(), g.ignore_times.end(), t_ps) != g.ignore_times.end()) {
                ++g.excused;
                g.last_excused = t_ps;
                return true;
            }
            if (g.mismatches++ == 0) {
                g.first_bad_time = t_ps;
                g.first_bad_r = g.rv;
                g.first_bad_o = g.ov;
            }
        }
        return differs;
    };
    auto updateValue = [&](uint32_t i, const std::string& value, bool reconstruction) {
        Sig& g = sigs[i];
        std::string sliced;
        if (g.slice) {
            // VCD vector values omit leading zeroes (or leading X/Z for an X/Z-prefixed value).
            const char pad = !value.empty() && (value.front() == 'x' || value.front() == 'z') ? value.front() : '0';
            const size_t present = value.size() > g.low ? std::min<size_t>(g.width, value.size() - g.low) : 0;
            sliced.assign(g.width - present, pad);
            if (present) sliced.append(value, value.size() - g.low - present, present);
        }
        const auto& incoming = g.slice ? sliced : value;
        auto& current = reconstruction ? g.rv : g.ov;
        auto& set = reconstruction ? g.rset : g.oset;
        if (set && current == incoming) return;
        current = incoming;
        set = true;
        markDirty(i);
    };
    uint64_t total_checks = 0;
    size_t ei = 0;
    const int64_t kInf = INT64_MAX;
    while (true) {
        const int64_t tr = recon.hasNext() ? recon.nextTimePs() : kInf;
        const int64_t to = oracle.hasNext() ? oracle.nextTimePs() : kInf;
        const int64_t te = ei < edges.size() ? edges[ei].first : kInf;
        const int64_t t = std::min({tr, to, te});
        if (t == kInf) break;
        // Sync frame points: just before the groups at time t.
        while (ei < edges.size() && edges[ei].first == t) {
            const uint32_t dom = edges[ei].second;
            ++ei;
            if (dom >= dirty_sync.size()) bad("EDGE record names a clock outside the header");
            auto& lst = dirty_sync[dom];
            size_t keep = 0;
            for (uint32_t i : lst) {
                Sig& g = sigs[i];
                const bool differs = check(g, t);
                ++total_checks;
                if (differs) lst[keep++] = i;  // still differing (even if excused): stays dirty
                else g.in_dirty = false;
            }
            lst.resize(keep);
        }
        const bool any = tr == t || to == t;
        if (tr == t) {
            recon.consume([&](uint64_t code, const std::string& v) {
                const auto it = recon_codes.find(code);
                if (it == recon_codes.end()) return;
                for (uint32_t i : it->second) updateValue(i, v, true);
            });
        }
        if (to == t) {
            oracle.consume([&](uint64_t code, const std::string& v) {
                const auto it = oracle_codes.find(code);
                if (it == oracle_codes.end()) return;
                for (uint32_t i : it->second) updateValue(i, v, false);
            });
        }
        if (any && !dirty_async.empty()) {
            // Async signals are compared at the end of every time they changed on either side.
            size_t keep = 0;
            for (uint32_t i : dirty_async) {
                Sig& g = sigs[i];
                const bool differs = check(g, t);
                ++total_checks;
                if (differs) dirty_async[keep++] = i;
                else g.in_dirty = false;
            }
            dirty_async.resize(keep);
        }
    }

    // ---- report ----
    size_t compared = 0, bad_sigs = 0, ignored_bad = 0, ignored_n = 0, never = 0, allowed_never = 0, params_compared = 0, params_mapped = 0;
    std::vector<std::string> never_lines;
    uint64_t mismatches = 0, excused_total = 0;
    for (uint32_t i = 0; i < declarations; ++i) {
        const auto& first = sigs[first_part[i]];
        if (!first.mapped) continue;
        if (first.ignored) {
            ++ignored_n;
            for (uint32_t j = first_part[i]; j < first_part[i + 1]; ++j) {
                if (sigs[j].mismatches) {
                    ++ignored_bad;
                    break;
                }
            }
            continue;
        }
        bool all_checked = true, mismatch = false;
        for (uint32_t j = first_part[i]; j < first_part[i + 1]; ++j) {
            const auto& g = sigs[j];
            excused_total += g.excused;
            mismatches += g.mismatches;
            mismatch |= g.mismatches != 0;
            if (g.checks) continue;
            all_checked = false;
            if (g.allow_unchecked) continue;
            const char* why = !g.rset ? "recon VCD never gave it a value"
                              : !g.oset ? "oracle VCD never gave it a value"
                              : g.excused ? "only excused checks (settle window / time-specific ignore)"
                                          : "no frame point after both sides had a value";
            never_lines.push_back(std::format("  NEVER-CHECKED {} [{}{}{} domain {}]: {}", g.path, g.cls == SigClass::Sync ? "sync" : "async",
                                              g.q ? " Q" : "", g.param ? " param" : "", g.domain, why));
        }
        if (mismatch) ++bad_sigs;
        if (first.param) {
            ++params_mapped;
            if (all_checked) ++params_compared;
        }
        if (all_checked && opts.list_compared) {
            uint64_t n = 0;
            for (uint32_t j = first_part[i]; j < first_part[i + 1]; ++j) n += sigs[j].checks;
            const SigInfo& si = rp.signals()[i];
            std::printf("COMPARED %s %s%s%s%s checks=%llu\n", si.path.c_str(),
                        si.mixed ? "mixed" : si.cls == SigClass::Sync ? "sync" : "async", si.q ? " Q" : "",
                        si.param ? " param" : "", si.composite ? " composite" : "", static_cast<unsigned long long>(n));
        }
        if (all_checked) ++compared;
        else if (first.allow_unchecked) ++allowed_never;
        else ++never;
    }
    std::printf("compare vs %s: signals=%zu mapped=%zu name-unmapped(in %s)=%zu missing-in-recon=%zu\n", opts.label.c_str(),
                declarations, declarations - unmapped - recon_missing, opts.label.c_str(), unmapped, recon_missing);
    std::printf("  compared=%zu never-checked=%zu ignored=%zu (of which mismatching %zu) checks=%llu\n", compared, never,
                ignored_n, ignored_bad, static_cast<unsigned long long>(total_checks));
    std::printf("  parameters: mapped=%zu compared=%zu; allowed-unchecked (written exceptions)=%zu\n", params_mapped, params_compared,
                allowed_never);
    for (size_t k = 0; k < never_lines.size() && k < 400; ++k) std::printf("%s\n", never_lines[k].c_str());
    for (const auto& g : sigs) {
        if (g.mapped && !g.ignored && !g.checks && g.allow_unchecked) {
            std::printf("  ALLOWED-UNCHECKED %s: %s\n", g.path.c_str(), g.unchecked_reason.c_str());
        }
    }
    if (opts.verbose) {
        unsigned n = 0;
        for (uint32_t i = 0; i < declarations; ++i) {
            if (recon_seen[i] && !oracle_seen[i] && n++ < 400) std::printf("  NAME-UNMAPPED %s\n", rp.signals()[i].path.c_str());
        }
    }
    std::printf("  mismatching signals=%zu mismatching checks=%llu\n", bad_sigs, static_cast<unsigned long long>(mismatches));
    std::printf("  strict: ours=%zu oracle=%zu equal=%zu (scalar vs [0:0]: %zu) excluded-C5=%zu excluded-C6=%zu excluded-C7=%zu missing=%zu extra=%zu shape-mismatch=%zu excused=%zu\n",
                sr.ours, sr.oracle, sr.equal, sr.scalar_range, sr.c5, sr.c6, sr.c7, sr.missing, sr.extra, sr.shape, sr.excused);
    if (iface_enabled) {
        std::printf("  c6-checked=%zu c6-unverified=%zu (oracle interface scope %s)\n", c6_checked, c6_unverified.size(),
                    opts.oracle_iface_scope.c_str());
        for (const auto& p : c6_unverified) std::printf("  C6-UNVERIFIED %s\n", p.c_str());
    }
    if (opts.verbose) {
        for (const auto& p : sr.c7_l) std::printf("  C7-EXCLUDED %s\n", p.c_str());
    }
    for (const auto& e : sr.excused_l) std::printf("  EXCUSED-DECL %s\n", e.c_str());
    std::printf("  mixed-stream variables=%zu\n", static_cast<size_t>(std::count_if(rp.signals().begin(), rp.signals().end(), [](const SigInfo& s) { return s.mixed; })));
    auto list = [&](const char* tag, const std::vector<std::string>& l) {
        for (size_t k = 0; k < l.size() && k < opts.max_report; ++k) std::printf("  %s %s\n", tag, l[k].c_str());
        if (l.size() > opts.max_report) std::printf("  ... %zu more %s\n", l.size() - opts.max_report, tag);
    };
    std::printf("  stream-overrides=%zu\n", rp.streamOverrides().size());
    if (opts.verbose) list("STREAM-OVERRIDE", rp.streamOverrides());
    list("MISSING-IN-ORACLE", sr.missing_l);
    list("EXTRA-IN-ORACLE", sr.extra_l);
    list("SHAPE", sr.shape_l);
    if (opts.settle_ps > 0 || excused_total) {
        std::printf("  excused checks (differing): %llu (settle <= %lld ps: %s; or time-specific ignores)\n",
                    static_cast<unsigned long long>(excused_total), static_cast<long long>(opts.settle_ps),
                    opts.settle_reason.c_str());
    }
    if (opts.verbose) {
        unsigned n = 0;
        for (const auto& g : sigs) {
            if (g.mapped && !g.ignored && g.excused && n++ < 400) {
                std::printf("  EXCUSED %s: %llu differing checks, last at %lld ps\n", g.path.c_str(),
                            static_cast<unsigned long long>(g.excused), static_cast<long long>(g.last_excused));
            }
        }
    }
    unsigned shown = 0;
    for (const auto& g : sigs) {
        if (!g.mapped || g.ignored || !g.mismatches) continue;
        if (shown++ >= opts.max_report) {
            std::printf("  ... (more mismatching signals not shown)\n");
            break;
        }
        std::printf("  MISMATCH %s [%s%s domain %d] x%llu first at %lld ps: recon=%s %s=%s\n", g.path.c_str(),
                    g.cls == SigClass::Sync ? "sync" : "async", g.q ? " Q" : "", g.domain,
                    static_cast<unsigned long long>(g.mismatches), static_cast<long long>(g.first_bad_time),
                    g.first_bad_r.c_str(), opts.label.c_str(), g.first_bad_o.c_str());
    }
    for (const auto& g : sigs) {
        if (g.mapped && g.ignored && g.mismatches) {
            std::printf("  IGNORED-MISMATCH %s: %s\n", g.path.c_str(), g.ignore_reason.c_str());
        }
    }
    // With an interface scope given, a top-level interface port member whose testbench counterpart was not found is
    // verified by nothing: that is a failure, not a note.
    const bool strict_ok = sr.missing == 0 && sr.extra == 0 && sr.shape == 0 && c6_unverified.empty();
    return (bad_sigs == 0 && never == 0 && compared > 0 && strict_ok) ? 0 : 1;
}

} // namespace mate::replay
