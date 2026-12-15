#pragma once

// Window query CLI of mate-replay ('query' and 'list'): resolves signal names, replays only the window
// (Replayer::query) and prints the value changes / the per-edge table. See src/replay/replay.md.

#include "replay/rec_index.h"
#include "replay/replay_engine.h"

#include <string>
#include <vector>

namespace mate::replay {

struct QueryCli {
    std::vector<std::string> signals;  // names / globs
    std::string from, to;              // "<number>[fs|ps|ns|us|ms|s]"; no unit = recording ticks
    std::string around, cycles, clock; // --around T --cycles N --clock C: window of N edges of C each side of T
    std::string at_edges;              // clock name: one row per EDGE of it instead of changes
    bool stats = false;
};

// Prints the query result to stdout. 'index_s' is only reported with stats. Throws CompilerError.
void runQuery(Replayer& rp, const Index& idx, const QueryCli& cli, double setup_s, double index_s);

// Prints "<name> <width> <domain>" for every observable matching 'pattern' ("*" when empty).
void runList(const Replayer& rp, const std::string& pattern, bool hier);

} // namespace mate::replay
