#pragma once

#include "mateir/debug.h"
#include "mateir/mateir.h"

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace mate {

enum class TopDomainMode {
    Yaml,
    Infer,
};

// Compare every DFG node's type with the forward type rule after each pass.
enum class DfgTypeCheckMode {
    Off,
    Log,
};

struct FrontendOptions {
    std::vector<std::string> source_files;
    std::optional<std::string> top_module;
    // Top parameter overrides: name -> SV constant expression text (`-2`, `8'hFF`, `4'hF+4'h1`).
    std::map<std::string, std::string> parameters;
    std::vector<std::string> domain_files;
    TopDomainMode top_domain_mode = TopDomainMode::Yaml;
    bool infer_synchronizers = false;
    std::optional<std::string> emit_inferred_domains_path;
    std::optional<std::string> emit_inferred_synchronizers_dir;
    std::vector<DebugNodeSpec> debug_dfg_nodes;
    bool dump_passes = false;
    DfgTypeCheckMode check_dfg_types = DfgTypeCheckMode::Off;
    // FPGA-style declaration initializers on flops (e.g. `logic q = 1'b0;`).
    // When false (ASIC-strict mode), such initializers are a compile error.
    bool allow_flop_initial_values = true;
};

class Frontend {
public:
    virtual ~Frontend() = default;
    virtual std::string name() const = 0;
    virtual MateIR compile(const FrontendOptions& options) const = 0;
};

} // namespace mate
