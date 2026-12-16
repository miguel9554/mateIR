#pragma once

#include "replay/replay_engine.h"

#include <string>

namespace mate::replay {

struct CompareOptions {
    std::string recon_vcd;      // written by 'vcd'
    std::string oracle_vcd;
    std::string oracle_scope;   // dot path of the scope holding the oracle's signals (e.g. tb.uut)
    // Dot path of the scope holding the testbench's top-level interface instances (e.g. tb._if). When set, a member or
    // parameter of a top-level interface port (class C6) that is not declared under oracle_scope is looked up as
    // <oracle_iface_scope>.<path>: found, it is compared like any other variable; not found, it stays excluded (C6)
    // and is listed as C6-UNVERIFIED. Empty: every C6 variable is excluded unchecked.
    std::string oracle_iface_scope;
    // Print one COMPARED line (path, class, Q, composite, param, checks) per variable that was really compared.
    bool list_compared = false;
    std::string label = "oracle";
    unsigned max_report = 40;
    // Checks at or before this time (ps) are excused, not counted as mismatches (0: none). For the Verilator
    // oracle: RTL flops only take their reset values at the first reset / clock edge (2-state, no time-0 edge),
    // while the DPI model applies the power-up reset at INIT. Needs a written reason.
    int64_t settle_ps = 0;
    std::string settle_reason;
    // Signals (by recon path prefix or exact path) excluded from the verdict, with a written reason.
    std::vector<std::pair<std::string, std::string>> ignore;
    // Signals (path prefix) that may legitimately never be checked, each with a written reason. Any other
    // mapped signal that was never compared makes the run fail.
    std::vector<std::pair<std::string, std::string>> allow_unchecked;
    bool verbose = false;  // also list the name-unmapped signals
    // Strict comparison with a Verilator VCD (plain layout, no name mapping): the declaration sets must be equal
    // (scope, name, width, range; a scalar equals [0:0]) except what the IR derives as excluded: Verilator-only
    // variables inside external modules (C5), ours-only members of top-level interface ports (C6). Anything else
    // missing, extra or of another shape fails.
    // Strict mode: declaration differences (missing / extra / another shape) under these paths are excused, each
    // with a written reason (e.g. a test whose RTL differs between Verilator and mate by an `ifdef VERILATOR).
    std::vector<std::pair<std::string, std::string>> excuse_decl;
};

// Compares the reconstructed VCD with an oracle VCD at the frame points of the recording: sync
// signals (and flop Q) just before every nonzero EDGE of their domain, async signals at their change times.
// Packed variables with different sampling domains are checked in slices.
// Prints a report to stdout; returns 0 when every compared signal matched, no mapped signal went
// unchecked (except written allow_unchecked ones) and at least one was compared.
int compareVcd(const Replayer& replayer, const CompareOptions& opts);

} // namespace mate::replay
