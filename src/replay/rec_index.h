#pragma once

// Keyframe index of a recording (a rebuildable cache file next to it, "<rec>.idx"): built by one
// sequential pass that applies change records to a compact state buffer (no evaluation) and
// snapshots the full state every N records.

#include "replay/rec_reader.h"

#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace mate::replay {

// Keyframe spacing in records. About a thousand ibex cycles (~4 records per cycle); small enough
// that a window query replays little, large enough that the index stays tiny (the state of ibex_top
// is ~3.7 KB, so 100 keyframes per 50k cycles = 370 KB).
constexpr uint32_t kDefaultKeyframeInterval = 2048;
constexpr uint32_t kIndexFormatVersion = 2;
constexpr uint64_t kNone = ~uint64_t{0};

struct Keyframe {
    uint64_t rec_no = 0;     // the keyframe holds the state BEFORE this record
    uint64_t off = 0;        // its file offset
    int64_t last_time = 0;   // running time (the dt base of the record at 'off')
    std::vector<uint64_t> state;  // compact state (compactStateMap layout)
    // Per clock domain: time / record number / file offset of its last EDGE record before this
    // keyframe (kNone when it has had none).
    std::vector<uint64_t> last_edge_time, last_edge_rec, last_edge_off;
};

struct Index {
    uint32_t version = kIndexFormatVersion;
    uint32_t interval = kDefaultKeyframeInterval;
    // Binding to the recording.
    uint64_t rec_size = 0;
    uint64_t rec_hash = 0;
    std::string layout_hash, ir_hash, mate_version;
    // Scan results.
    uint64_t valid_end = 0;   // offset just past the last complete record
    uint64_t n_records = 0;   // complete records (incl. INIT / END)
    bool truncated = false;   // no END record (killed run) or a torn final record
    bool end_seen = false;
    int64_t init_time = 0;
    std::vector<uint64_t> edge_count;  // per clock domain
    // Per clock domain: time of its last EDGE in the recording (kNone: none). A truncated recording is
    // complete only for times below the minimum of these (the next EDGE would write at that domain's last one).
    std::vector<uint64_t> final_last_edge_time;
    std::vector<Keyframe> keyframes;   // keyframes[s] starts segment s; keyframes[0] is INIT
    // Per segment: min / max event time any of its records can write (the lagged EDGE time counts).
    std::vector<int64_t> seg_min_time, seg_max_time;
    uint32_t state_words = 0;

    size_t segments() const { return keyframes.size(); }
    uint64_t segmentEndRec(size_t s) const { return s + 1 < keyframes.size() ? keyframes[s + 1].rec_no : n_records; }
};

// One sequential pass over the recording. A torn or missing tail is not an error: the index covers
// the records up to the last complete one and says so.
Index buildIndex(const RecFile& rec, uint32_t interval);

void saveIndex(const Index& idx, const std::string& path);

// Loads an index and checks it is bound to this recording (size, content hash, header ids). Throws
// IndexStale (naming the mismatch) on any difference or a corrupt file.
Index loadIndex(const std::string& path, const RecFile& rec);

struct IndexStale : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct EnsureResult {
    Index index;
    bool rebuilt = false;
    std::string why;  // why a cached index was not used
    double seconds = 0;
};

// Loads "<idx_path>" when it is valid for 'rec'. Otherwise (missing, stale, corrupt) rebuilds and
// rewrites it when 'rebuild' is set, else throws with the reason.
EnsureResult ensureIndex(const RecFile& rec, const std::string& idx_path, uint32_t interval, bool rebuild);

} // namespace mate::replay
