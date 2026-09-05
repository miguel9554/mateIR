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

struct FrontendOptions {
    std::vector<std::string> source_files;
    std::optional<std::string> top_module;
    std::map<std::string, int64_t> parameters;
    std::vector<std::string> domain_files;
    // Modules to treat as black boxes. Infer mode only, where it is the sole
    // source of externality: that mode reads no sidecars at all, so a design can
    // be bootstrapped before any sidecar exists. YAML mode uses the
    // '<module>.external.yaml' sidecars instead and rejects this.
    std::vector<std::string> external_modules;
    TopDomainMode top_domain_mode = TopDomainMode::Yaml;
    bool infer_synchronizers = false;
    std::optional<std::string> emit_inferred_domains_path;
    std::optional<std::string> emit_inferred_synchronizers_dir;
    std::vector<DebugNodeSpec> debug_dfg_nodes;
    bool dump_passes = false;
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
