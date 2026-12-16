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

namespace mate {
struct MateIR;
}

namespace mate::replay {

struct ReplayOptions {
    std::string out;          // output VCD path
    unsigned threads = 0;     // 0: all hardware threads
    bool window = false;      // only changes with from <= time <= to (ticks of the recording's time unit)
    int64_t from = 0, to = 0;
};

struct ReplayStats {
    double index_s = 0, eval_s = 0, scan_s = 0, merge_s = 0, write_s = 0, wall_s = 0;  // eval/scan: summed over threads
    uint64_t evals = 0, bytes = 0, segments = 0, segments_run = 0;
    uint64_t vars = 0, ids = 0;  // declared variables / distinct VCD ids (parameters included)
    uint64_t composites = 0, multistream = 0;  // variables of several cells / of which with cells in different streams
    unsigned threads = 0;
};

// How a VCD signal is displayed and therefore compared (see replay.md).
enum class SigClass : uint8_t {
    Sync,   // shown at its domain's previous edge; compare just before each EDGE of 'domain'
    Async,  // shown at its change time; compare at change times
};

struct SigPart {
    uint32_t width;
    SigClass cls;
    int32_t domain;
    bool q;
};

struct SigInfo {
    std::string path;      // scope path + '.' + var name, below the top scope
    std::string range;     // declared range as written in the VCD ("[7:0]"; "" = a plain scalar); plain layout only
    uint32_t width = 0;
    SigClass cls = SigClass::Async;
    int32_t domain = -1;   // clock id for Sync
    bool q = false;        // a flop Q cell (shown at COMMIT / RESET time)
    bool param = false;    // a parameter constant (written once at time 0; compared like an async signal)
    bool top_iface_port = false;  // member of an interface port of the top module (class C6, plain layout)
    bool mixed = false;    // value assembled from leaves with different comparison domains
    std::vector<SigPart> parts;  // mixed vectors only, in MSB-first order
};

// One observable name as the VCD shows it (both naming modes), for the query CLI.
struct QueryName {
    std::string flat;       // plain-layout path (scope + '.' + var, below the top scope); empty for a per-observable entry
    std::string hier;       // hierarchical-mode path (per-observable entries only)
    std::string raw;        // the model's full path (`<kind>:<module path>.<leaf>`; per-observable entries only)
    std::vector<uint32_t> cells;  // engine cells, MSB first (one per distinct snapshot word offset; aliases share)
    uint32_t width = 0;
    std::string domain;     // clock display name, "async" or "static"
};

struct QueryRequest {
    std::vector<uint32_t> cells;  // distinct cells to observe (QueryName::cells)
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
    // flags as the recording and has observables enabled. With 'ir' (the IR the model was generated
    // from) the names are the plain layout derived from the IR (src/replay/name_table.h); without it the
    // old grouped hierarchical names of the DPI tracer.
    Replayer(const RecFile& rec, const mate::MateIR* ir);
    ~Replayer();
    Replayer(const Replayer&) = delete;
    Replayer& operator=(const Replayer&) = delete;

    ReplayStats writeVcd(const Index& idx, const ReplayOptions& opts);

    // The signals written (one per declared name), for the comparator.
    const std::vector<SigInfo>& signals() const { return sigs_; }
    const std::string& topScope() const { return top_scope_; }
    // Plain layout: dotted (sanitized) instance paths of external modules, whose internals only Verilator shows (class C5).
    const std::vector<std::string>& externalScopes() const { return external_scopes_; }
    // Plain layout: "<name>: <own stream> -> <root stream>" of every alias leaf shown with its alias root's stream.
    const std::vector<std::string>& streamOverrides() const;
    uint64_t varCount() const { return var_count_; }
    uint64_t idCount() const { return id_count_; }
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
    std::vector<std::string> external_scopes_;
    uint64_t var_count_ = 0, id_count_ = 0;
};

} // namespace mate::replay
