#pragma once

#include <optional>
#include <string>

// Waveform names of MateABI observables, shared by the DPI tracer (vcd_backend.cpp) and the
// offline replay tool (src/replay) so both produce identical VCD scopes and variable names.

namespace mate::tracer {

struct ParsedSignal {
    std::string scope_path; // dot-separated VCD scope path below the top scope ("" = top)
    std::string leaf_name;  // the $var name
};

// Hierarchical mode: "<kind>:<module_path>.<leaf>" grouped under inputs/outputs/signals/flops.
ParsedSignal parseFullPath(const std::string& full_path);

// Flat mode (MATE_DPI_TRACE_FLAT): scope tree identical to the RTL's; flop_d has no net (nullopt).
std::optional<ParsedSignal> parseFullPathFlat(const std::string& full_path, const std::string& leaf_name);

} // namespace mate::tracer
