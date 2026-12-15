#pragma once

// Offline reconstruction of a recording into a VCD: the recorded inputs / flop Q state is loaded
// into an instance of the SAME generated model the DPI simulation ran (observables enabled), the
// model is evaluated at each record, and the changed observables are written. See
// src/replay/replay.md for the display rules and the merge.

#include "replay/rec_index.h"
#include "replay/rec_reader.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

struct MateModel;
struct MateInstance;

namespace mate::replay {

struct ReplayOptions {
    std::string out;          // output VCD path
    bool flat = false;        // MATE_DPI_TRACE_FLAT naming (default: the tracer's hierarchical naming)
    unsigned threads = 0;     // 0: all hardware threads
    bool window = false;      // only changes with from <= time <= to (ticks of the recording's time unit)
    int64_t from = 0, to = 0;
};

struct ReplayStats {
    double index_s = 0, eval_s = 0, scan_s = 0, merge_s = 0, write_s = 0, wall_s = 0;  // eval/scan: summed over threads
    uint64_t evals = 0, bytes = 0, segments = 0, segments_run = 0;
    unsigned threads = 0;
};

// How a VCD signal is displayed and therefore compared (see replay.md).
enum class SigClass : uint8_t {
    Sync,   // shown at its domain's previous edge; compare just before each EDGE of 'domain'
    Async,  // shown at its change time; compare at change times
};

struct SigInfo {
    std::string path;      // scope path + '.' + var name, below the top scope (flat mode names)
    uint32_t width = 0;
    SigClass cls = SigClass::Async;
    int32_t domain = -1;   // clock id for Sync
    bool q = false;        // a flop Q cell (shown at COMMIT / RESET time)
    bool param = false;    // a parameter constant (written once at time 0; compared like an async signal)
};

// One observable name as the VCD shows it (both naming modes), for the query CLI.
struct QueryName {
    std::string flat;       // flat-mode path (scope + '.' + var, below the top scope); empty: no flat net (flop_d)
    std::string hier;       // hierarchical-mode path
    std::string raw;        // the model's full path (`<kind>:<module path>.<leaf>`)
    uint32_t cell = 0;      // engine cell (one per distinct snapshot word offset; aliases share)
    uint32_t width = 0;
    std::string domain;     // clock display name, "async" or "static"
};

struct QueryRequest {
    std::vector<uint32_t> cells;  // distinct cells to observe (QueryName::cell)
    int64_t from = 0, to = 0;     // ticks of the recording's time unit, from <= to
    int clock = -1;               // >= 0: also collect the EDGE record times of this clock domain
};

// Everything the VCD would show for one cell: the value written before the replayed range (if any),
// then every write in time order (the same times and values as the VCD groups; equal consecutive
// values included). Words are in QueryResult::pool.
struct QueryTimeline {
    bool has_initial = false;
    size_t initial = 0;  // offset into pool
    struct Ev {
        int64_t time;
        size_t off;
    };
    std::vector<Ev> events;
};

struct QueryResult {
    std::vector<QueryTimeline> tl;  // parallel to QueryRequest::cells
    std::vector<uint64_t> pool;
    std::vector<int64_t> edge_times;  // EDGE record times of QueryRequest::clock seen up to the end of the replay
    double seek_s = 0, replay_s = 0, eval_s = 0;
    uint64_t evals = 0, records = 0, warm_records = 0;
    size_t start_segment = 0;
};

class Replayer {
public:
    // Creates the model and an instance; throws unless the model is built from the same IR and
    // flags as the recording and has observables enabled.
    Replayer(const RecFile& rec, bool flat);  // flat: MATE_DPI_TRACE_FLAT names, else the hierarchical ones
    ~Replayer();
    Replayer(const Replayer&) = delete;
    Replayer& operator=(const Replayer&) = delete;

    ReplayStats writeVcd(const Index& idx, const ReplayOptions& opts);

    // The signals written (one per declared name), for the comparator.
    const std::vector<SigInfo>& signals() const { return sigs_; }
    const std::string& topScope() const { return top_scope_; }
    const RecFile& recording() const { return rec_; }

    // Query support (src/replay/query.cpp).
    const std::vector<QueryName>& queryNames() const { return qnames_; }
    uint32_t cellWidth(uint32_t cell) const;
    // Replays from the keyframe at / before the window start up to the last record that can write at a
    // time <= req.to. Evaluates only when a requested cell's stream needs it.
    QueryResult query(const Index& idx, const QueryRequest& req);

    struct Impl;

private:
    const RecFile& rec_;
    std::unique_ptr<Impl> impl_;
    std::vector<SigInfo> sigs_;
    std::string top_scope_;
    std::vector<QueryName> qnames_;
};

} // namespace mate::replay
