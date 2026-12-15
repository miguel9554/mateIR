#include "replay/rec_reader.h"

#include "util/source_loc.h"

#include <cstring>
#include <format>

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace mate::replay {

namespace {

[[noreturn]] void bad(const std::string& what) { throw CompilerError("mate-replay: " + what); }

constexpr char kMagic[8] = {'M', 'A', 'T', 'E', 'R', 'E', 'C', '\0'};

} // namespace

uint64_t Payload::varint() {
    uint64_t v = 0;
    unsigned shift = 0;
    while (true) {
        if (p >= e) bad("record payload ends inside a varint");
        const uint8_t b = *p++;
        v |= static_cast<uint64_t>(b & 0x7f) << shift;
        if (!(b & 0x80)) return v;
        shift += 7;
        if (shift > 63) bad("varint is too long");
    }
}

int64_t Payload::svarint() {
    const uint64_t v = varint();
    return static_cast<int64_t>(v >> 1) ^ -static_cast<int64_t>(v & 1);
}

uint8_t Payload::u8() {
    if (p >= e) bad("record payload ends early");
    return *p++;
}

const uint8_t* Payload::bytes(size_t n) {
    if (static_cast<size_t>(e - p) < n) bad("record payload ends inside a value");
    const uint8_t* r = p;
    p += n;
    return r;
}

namespace {

std::string readStr(Payload& pl) {
    const uint64_t n = pl.varint();
    const uint8_t* b = pl.bytes(n);
    return std::string(reinterpret_cast<const char*>(b), n);
}

} // namespace

RecHeader parseHeader(const uint8_t* data, size_t size) {
    if (size < 20) bad("recording is shorter than its fixed header");
    if (std::memcmp(data, kMagic, 8) != 0) bad("not a MATE_DPI_RECORD recording (bad magic)");
    RecHeader h;
    std::memcpy(&h.version, data + 8, 2);
    if (h.version != 1) bad(std::format("unsupported recording format version {} (this tool reads 1)", h.version));
    if (data[10] != 1) bad("recording is not little-endian");
    uint64_t body_len = 0;
    std::memcpy(&body_len, data + 12, 8);
    if (20 + body_len > size) bad("recording header is truncated");
    h.records_offset = 20 + body_len;
    Payload pl{data + 20, data + 20 + body_len};
    h.mate_version = readStr(pl);
    h.ir_hash = readStr(pl);
    h.layout_hash = readStr(pl);
    h.top = readStr(pl);
    h.top_params = readStr(pl);
    h.time_unit_exp = pl.svarint();
    h.time_precision_exp = pl.svarint();
    h.observables_enabled = pl.u8() != 0;
    h.flops_initial_mode = pl.u8();
    h.use_initial_values = pl.u8() != 0;
    h.strict_flop_init = pl.u8();
    const uint64_t nin = pl.varint();
    h.inputs.resize(nin);
    for (auto& in : h.inputs) {
        in.leaf_name = readStr(pl);
        in.full_path = readStr(pl);
        in.width = static_cast<uint32_t>(pl.varint());
        in.is_signed = pl.u8() != 0;
        in.kind = pl.u8();
        in.clock_id = static_cast<int32_t>(pl.svarint());
        in.reset_id = static_cast<int32_t>(pl.svarint());
        in.word_offset = static_cast<uint32_t>(pl.varint());
    }
    const uint64_t nclk = pl.varint();
    h.clocks.resize(nclk);
    for (auto& c : h.clocks) {
        c.display_name = readStr(pl);
        c.source_input = static_cast<uint32_t>(pl.varint());
        c.active_edge = pl.u8();
        c.sync_inputs.resize(pl.varint());
        for (auto& v : c.sync_inputs) v = static_cast<uint32_t>(pl.varint());
        c.qslots.resize(pl.varint());
        for (auto& v : c.qslots) v = static_cast<uint32_t>(pl.varint());
    }
    const uint64_t nrst = pl.varint();
    h.resets.resize(nrst);
    for (auto& r : h.resets) {
        r.display_name = readStr(pl);
        r.source_input = static_cast<uint32_t>(pl.varint());
        r.active_edge = pl.u8();
        r.qslots.resize(pl.varint());
        for (auto& v : r.qslots) v = static_cast<uint32_t>(pl.varint());
    }
    const uint64_t nq = pl.varint();
    h.qslots.resize(nq);
    for (auto& q : h.qslots) {
        q.width = static_cast<uint32_t>(pl.varint());
        q.is_signed = pl.u8() != 0;
        q.word_offset = static_cast<uint32_t>(pl.varint());
        q.clock_id = static_cast<int32_t>(pl.svarint());
        q.names.resize(pl.varint());
        for (auto& n : q.names) {
            n.full_path = readStr(pl);
            n.leaf_name = readStr(pl);
        }
    }
    h.nparams = pl.varint();
    for (size_t i = 0; i < h.nparams; ++i) {
        readStr(pl);
        readStr(pl);
        pl.varint();
        pl.u8();
        const uint64_t nw = pl.varint();
        pl.bytes(nw * 8);
    }
    if (!pl.done()) bad("recording header body has trailing bytes");
    return h;
}

std::unique_ptr<RecFile> RecFile::open(const std::string& path) {
    std::unique_ptr<RecFile> f(new RecFile());
    f->path_ = path;
    f->fd_ = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (f->fd_ < 0) bad(std::format("cannot open recording '{}'", path));
    struct stat st{};
    if (::fstat(f->fd_, &st) != 0) bad(std::format("cannot stat recording '{}'", path));
    f->size_ = static_cast<size_t>(st.st_size);
    if (f->size_ == 0) bad(std::format("recording '{}' is empty", path));
    void* m = ::mmap(nullptr, f->size_, PROT_READ, MAP_PRIVATE, f->fd_, 0);
    if (m == MAP_FAILED) bad(std::format("cannot map recording '{}'", path));
    f->data_ = static_cast<const uint8_t*>(m);
    f->hdr_ = parseHeader(f->data_, f->size_);
    return f;
}

RecFile::~RecFile() {
    if (data_) ::munmap(const_cast<uint8_t*>(data_), size_);
    if (fd_ >= 0) ::close(fd_);
}

bool RecFile::next(Cursor& cur, Rec& rec, bool* torn) const {
    if (torn) *torn = false;
    if (cur.off >= size_) return false;
    const uint8_t* p = data_ + cur.off;
    const uint8_t* const end = data_ + size_;
    const uint8_t first = *p++;
    uint64_t len = first >> 3;
    if (len == 31) {
        len = 0;
        unsigned shift = 0;
        while (true) {
            if (p >= end) {
                if (torn) *torn = true;
                return false;
            }
            const uint8_t b = *p++;
            len |= static_cast<uint64_t>(b & 0x7f) << shift;
            if (!(b & 0x80)) break;
            shift += 7;
            if (shift > 63) bad("record length varint is too long");
        }
    }
    if (static_cast<uint64_t>(end - p) < len) {
        if (torn) *torn = true;
        return false;
    }
    rec.kind = first & 7;
    rec.end = p + len;
    Payload pl{p, p + len};
    const int64_t dt = pl.svarint();
    rec.p = pl.p;
    rec.off = cur.off;
    rec.next_off = static_cast<uint64_t>(rec.end - data_);
    rec.time = cur.last_time + dt;
    cur.last_time = rec.time;
    cur.off = rec.next_off;
    ++cur.rec_no;
    return true;
}

uint64_t RecFile::contentHash() const {
    // 8 bytes per step (FNV-1a style mix); the size is folded in so a truncation never collides.
    uint64_t h = 0xcbf29ce484222325ULL ^ size_;
    size_t i = 0;
    for (; i + 8 <= size_; i += 8) {
        uint64_t w;
        std::memcpy(&w, data_ + i, 8);
        h = (h ^ w) * 0x100000001b3ULL;
        h ^= h >> 29;
    }
    for (; i < size_; ++i) h = (h ^ data_[i]) * 0x100000001b3ULL;
    return h;
}

StateMap instanceStateMap(const RecHeader& hdr) {
    StateMap m;
    for (const auto& in : hdr.inputs) {
        m.in_off.push_back(in.word_offset);
        m.in_width.push_back(in.width);
    }
    for (const auto& q : hdr.qslots) {
        m.q_off.push_back(q.word_offset);
        m.q_width.push_back(q.width);
    }
    return m;
}

StateMap compactStateMap(const RecHeader& hdr) {
    StateMap m;
    uint32_t w = 0;
    for (const auto& in : hdr.inputs) {
        m.in_off.push_back(w);
        m.in_width.push_back(in.width);
        w += wordsFor(in.width);
    }
    for (const auto& q : hdr.qslots) {
        m.q_off.push_back(w);
        m.q_width.push_back(q.width);
        w += wordsFor(q.width);
    }
    m.total_words = w;
    return m;
}

namespace {

// Stores a value(width) payload into the slot, masked to its width. True when the words changed.
inline bool storeValue(uint64_t* dst, uint32_t width, Payload& pl) {
    const uint32_t nbytes = (width + 7) / 8;
    const uint8_t* src = pl.bytes(nbytes);
    const uint32_t nw = wordsFor(width);
    uint64_t tmp[4];
    uint64_t* t = nw <= 4 ? tmp : nullptr;
    std::vector<uint64_t> big;
    if (!t) {
        big.assign(nw, 0);
        t = big.data();
    } else {
        for (uint32_t i = 0; i < nw; ++i) t[i] = 0;
    }
    std::memcpy(t, src, nbytes);
    if (width % 64) t[nw - 1] &= (uint64_t{1} << (width % 64)) - 1;
    bool changed = false;
    for (uint32_t i = 0; i < nw; ++i) {
        changed |= dst[i] != t[i];
        dst[i] = t[i];
    }
    return changed;
}

} // namespace

Applied applyRecord(const RecHeader& hdr, const StateMap& map, uint64_t* words, const Rec& rec) {
    Applied out;
    Payload pl{rec.p, rec.end};
    switch (rec.kind) {
        case kInit: {
            pl.varint();  // seed
            pl.u8();
            pl.u8();
            for (size_t i = 0; i < map.in_off.size(); ++i) storeValue(words + map.in_off[i], map.in_width[i], pl);
            for (size_t q = 0; q < map.q_off.size(); ++q) storeValue(words + map.q_off[q], map.q_width[q], pl);
            out.changed = true;
            break;
        }
        case kEdge: {
            const uint64_t clock = pl.varint();
            if (clock >= hdr.clocks.size()) bad(std::format("EDGE record names clock {} of {}", clock, hdr.clocks.size()));
            out.id = static_cast<uint32_t>(clock);
            while (!pl.done()) {
                const uint64_t id = pl.varint();
                if (id >= map.in_off.size()) bad(std::format("EDGE record names input {} of {}", id, map.in_off.size()));
                out.changed |= storeValue(words + map.in_off[id], map.in_width[id], pl);
            }
            break;
        }
        case kCommit:
        case kReset: {
            const uint64_t dom = pl.varint();
            if (rec.kind == kReset) {
                if (dom >= hdr.resets.size()) bad(std::format("RESET record names reset {} of {}", dom, hdr.resets.size()));
                pl.u8();
            } else if (dom >= hdr.clocks.size()) {
                bad(std::format("COMMIT record names clock {} of {}", dom, hdr.clocks.size()));
            }
            out.id = static_cast<uint32_t>(dom);
            while (!pl.done()) {
                const uint64_t q = pl.varint();
                if (q >= map.q_off.size()) bad(std::format("record names Q slot {} of {}", q, map.q_off.size()));
                out.changed |= storeValue(words + map.q_off[q], map.q_width[q], pl);
            }
            break;
        }
        case kAsync: {
            const uint64_t v = pl.varint();
            const uint64_t id = v >> 1;
            if (id >= map.in_off.size()) bad(std::format("ASYNC record names input {} of {}", id, map.in_off.size()));
            out.id = static_cast<uint32_t>(id);
            if (map.in_width[id] == 1) {
                const uint64_t bit = v & 1;
                out.changed = (words[map.in_off[id]] & 1) != bit;
                words[map.in_off[id]] = bit;
            } else {
                out.changed = storeValue(words + map.in_off[id], map.in_width[id], pl);
            }
            break;
        }
        case kEnd:
            break;
        default:
            bad(std::format("unknown record kind {}", rec.kind));
    }
    if (!pl.done() && rec.kind != kEdge && rec.kind != kCommit && rec.kind != kReset) bad("record payload has trailing bytes");
    return out;
}

} // namespace mate::replay
