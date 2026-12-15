#include "replay/rec_index.h"

#include "util/source_loc.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <format>
#include <fstream>

namespace mate::replay {

namespace {

[[noreturn]] void bad(const std::string& what) { throw CompilerError("mate-replay: " + what); }

constexpr char kIdxMagic[8] = {'M', 'A', 'T', 'E', 'I', 'D', 'X', '\0'};

} // namespace

Index buildIndex(const RecFile& rec, uint32_t interval) {
    if (interval == 0) bad("keyframe interval must be at least 1");
    const RecHeader& hdr = rec.header();
    const StateMap map = compactStateMap(hdr);
    const size_t nclk = hdr.clocks.size();

    Index idx;
    idx.interval = interval;
    idx.rec_size = rec.size();
    idx.rec_hash = rec.contentHash();
    idx.layout_hash = hdr.layout_hash;
    idx.ir_hash = hdr.ir_hash;
    idx.mate_version = hdr.mate_version;
    idx.state_words = static_cast<uint32_t>(map.total_words);
    idx.edge_count.assign(nclk, 0);

    std::vector<uint64_t> state(map.total_words, 0);
    std::vector<uint64_t> last_edge_time(nclk, kNone), last_edge_rec(nclk, kNone), last_edge_off(nclk, kNone);

    Cursor cur = rec.begin();
    Rec r;
    bool torn = false;
    int64_t seg_min = INT64_MAX, seg_max = INT64_MIN;
    auto closeSegment = [&] {
        idx.seg_min_time.push_back(seg_min);
        idx.seg_max_time.push_back(seg_max);
        seg_min = INT64_MAX;
        seg_max = INT64_MIN;
    };
    while (true) {
        const Cursor before = cur;
        if (!rec.next(cur, r, &torn)) break;
        if (before.rec_no == 0) {
            if (r.kind != kInit) bad("the first record of a recording must be INIT");
            idx.init_time = r.time;
        } else if (r.kind == kInit) {
            bad(std::format("second INIT record at record {}", before.rec_no));
        }
        if (before.rec_no % interval == 0) {
            if (before.rec_no != 0) closeSegment();
            Keyframe kf;
            kf.rec_no = before.rec_no;
            kf.off = before.off;
            kf.last_time = before.last_time;
            kf.state = state;
            kf.last_edge_time = last_edge_time;
            kf.last_edge_rec = last_edge_rec;
            kf.last_edge_off = last_edge_off;
            idx.keyframes.push_back(std::move(kf));
        }
        const Applied ap = applyRecord(hdr, map, state.data(), r);
        int64_t lo = r.time, hi = r.time;
        if (r.kind == kEdge) {
            const uint64_t prev = last_edge_time[ap.id];
            lo = prev == kNone ? idx.init_time : static_cast<int64_t>(prev);
            last_edge_time[ap.id] = static_cast<uint64_t>(r.time);
            last_edge_rec[ap.id] = before.rec_no;
            last_edge_off[ap.id] = before.off;
            ++idx.edge_count[ap.id];
        }
        if (r.kind == kEnd) {
            idx.end_seen = true;
        } else {
            seg_min = std::min(seg_min, lo);
            seg_max = std::max(seg_max, hi);
        }
        idx.n_records = cur.rec_no;
        idx.valid_end = cur.off;
    }
    if (idx.keyframes.empty()) bad("recording has no INIT record");
    closeSegment();
    idx.truncated = torn || !idx.end_seen;
    idx.final_last_edge_time = last_edge_time;
    return idx;
}

namespace {

struct Out {
    std::ofstream f;
    template <typename T>
    void put(const T& v) {
        f.write(reinterpret_cast<const char*>(&v), sizeof(T));
    }
    void str(const std::string& s) {
        put<uint32_t>(static_cast<uint32_t>(s.size()));
        f.write(s.data(), static_cast<std::streamsize>(s.size()));
    }
    void vec(const std::vector<uint64_t>& v) {
        put<uint32_t>(static_cast<uint32_t>(v.size()));
        f.write(reinterpret_cast<const char*>(v.data()), static_cast<std::streamsize>(v.size() * 8));
    }
};

struct In {
    const char* p;
    const char* e;
    template <typename T>
    T get() {
        if (static_cast<size_t>(e - p) < sizeof(T)) throw IndexStale("index file is truncated");
        T v;
        std::memcpy(&v, p, sizeof(T));
        p += sizeof(T);
        return v;
    }
    std::string str() {
        const uint32_t n = get<uint32_t>();
        if (static_cast<size_t>(e - p) < n) throw IndexStale("index file is truncated");
        std::string s(p, n);
        p += n;
        return s;
    }
    std::vector<uint64_t> vec() {
        const uint32_t n = get<uint32_t>();
        if (static_cast<size_t>(e - p) < size_t{n} * 8) throw IndexStale("index file is truncated");
        std::vector<uint64_t> v(n);
        std::memcpy(v.data(), p, size_t{n} * 8);
        p += size_t{n} * 8;
        return v;
    }
};

} // namespace

void saveIndex(const Index& idx, const std::string& path) {
    const std::string tmp = path + ".tmp";
    Out o;
    o.f.open(tmp, std::ios::binary | std::ios::trunc);
    if (!o.f) bad(std::format("cannot write index '{}'", path));
    o.f.write(kIdxMagic, 8);
    o.put<uint32_t>(idx.version);
    o.put<uint32_t>(idx.interval);
    o.put<uint64_t>(idx.rec_size);
    o.put<uint64_t>(idx.rec_hash);
    o.str(idx.layout_hash);
    o.str(idx.ir_hash);
    o.str(idx.mate_version);
    o.put<uint64_t>(idx.valid_end);
    o.put<uint64_t>(idx.n_records);
    o.put<uint8_t>(idx.truncated);
    o.put<uint8_t>(idx.end_seen);
    o.put<int64_t>(idx.init_time);
    o.put<uint32_t>(idx.state_words);
    o.vec(idx.edge_count);
    o.vec(idx.final_last_edge_time);
    o.put<uint32_t>(static_cast<uint32_t>(idx.keyframes.size()));
    for (const auto& kf : idx.keyframes) {
        o.put<uint64_t>(kf.rec_no);
        o.put<uint64_t>(kf.off);
        o.put<int64_t>(kf.last_time);
        o.vec(kf.state);
        o.vec(kf.last_edge_time);
        o.vec(kf.last_edge_rec);
        o.vec(kf.last_edge_off);
    }
    for (size_t s = 0; s < idx.keyframes.size(); ++s) {
        o.put<int64_t>(idx.seg_min_time[s]);
        o.put<int64_t>(idx.seg_max_time[s]);
    }
    o.put<uint64_t>(0x4d41544549445845ULL);  // trailer: a cut-off file never ends in it
    o.f.close();
    if (!o.f) bad(std::format("cannot write index '{}'", path));
    if (std::rename(tmp.c_str(), path.c_str()) != 0) bad(std::format("cannot rename '{}' to '{}'", tmp, path));
}

Index loadIndex(const std::string& path, const RecFile& rec) {
    std::ifstream f(path, std::ios::binary);
    if (!f) throw IndexStale(std::format("index '{}' does not exist", path));
    std::string data((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    In in{data.data(), data.data() + data.size()};
    if (data.size() < 8 || std::memcmp(data.data(), kIdxMagic, 8) != 0) throw IndexStale("index has a bad magic");
    in.p += 8;
    Index idx;
    idx.version = in.get<uint32_t>();
    if (idx.version != kIndexFormatVersion) {
        throw IndexStale(std::format("index format version {} (this tool writes {})", idx.version, kIndexFormatVersion));
    }
    idx.interval = in.get<uint32_t>();
    idx.rec_size = in.get<uint64_t>();
    idx.rec_hash = in.get<uint64_t>();
    idx.layout_hash = in.str();
    idx.ir_hash = in.str();
    idx.mate_version = in.str();
    const RecHeader& hdr = rec.header();
    if (idx.rec_size != rec.size()) {
        throw IndexStale(std::format("recording size is {} bytes, the index was built for {}", rec.size(), idx.rec_size));
    }
    if (idx.layout_hash != hdr.layout_hash || idx.ir_hash != hdr.ir_hash || idx.mate_version != hdr.mate_version) {
        throw IndexStale("index was built for a recording with a different header (layout / IR / mate version)");
    }
    if (idx.rec_hash != rec.contentHash()) throw IndexStale("recording content changed (hash mismatch)");
    idx.valid_end = in.get<uint64_t>();
    idx.n_records = in.get<uint64_t>();
    idx.truncated = in.get<uint8_t>() != 0;
    idx.end_seen = in.get<uint8_t>() != 0;
    idx.init_time = in.get<int64_t>();
    idx.state_words = in.get<uint32_t>();
    idx.edge_count = in.vec();
    idx.final_last_edge_time = in.vec();
    if (idx.final_last_edge_time.size() != hdr.clocks.size()) throw IndexStale("index edge table does not match the recording header");
    if (idx.state_words != compactStateMap(hdr).total_words || idx.edge_count.size() != hdr.clocks.size()) {
        throw IndexStale("index state layout does not match the recording header");
    }
    const uint32_t nkf = in.get<uint32_t>();
    idx.keyframes.resize(nkf);
    for (auto& kf : idx.keyframes) {
        kf.rec_no = in.get<uint64_t>();
        kf.off = in.get<uint64_t>();
        kf.last_time = in.get<int64_t>();
        kf.state = in.vec();
        kf.last_edge_time = in.vec();
        kf.last_edge_rec = in.vec();
        kf.last_edge_off = in.vec();
        if (kf.state.size() != idx.state_words || kf.last_edge_time.size() != hdr.clocks.size()) {
            throw IndexStale("index keyframe does not match the recording header");
        }
    }
    idx.seg_min_time.resize(nkf);
    idx.seg_max_time.resize(nkf);
    for (uint32_t s = 0; s < nkf; ++s) {
        idx.seg_min_time[s] = in.get<int64_t>();
        idx.seg_max_time[s] = in.get<int64_t>();
    }
    if (in.get<uint64_t>() != 0x4d41544549445845ULL || in.p != in.e) throw IndexStale("index file is corrupt (bad trailer)");
    return idx;
}

EnsureResult ensureIndex(const RecFile& rec, const std::string& idx_path, uint32_t interval, bool rebuild) {
    EnsureResult res;
    const auto t0 = std::chrono::steady_clock::now();
    try {
        res.index = loadIndex(idx_path, rec);
        if (interval != 0 && res.index.interval != interval) {
            throw IndexStale(std::format("index interval is {}, {} was requested", res.index.interval, interval));
        }
    } catch (const IndexStale& e) {
        res.why = e.what();
        if (!rebuild) {
            throw CompilerError(std::format("mate-replay: index '{}' cannot be used: {} (rerun without --no-rebuild-index to rebuild)",
                                            idx_path, e.what()));
        }
        res.index = buildIndex(rec, interval ? interval : kDefaultKeyframeInterval);
        saveIndex(res.index, idx_path);
        res.rebuilt = true;
    }
    res.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    return res;
}

} // namespace mate::replay
