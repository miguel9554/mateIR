#pragma once

#include "mateir/mateir.h"

#include <string>

namespace mate {

// Builds the resources.json document (per-instance compute-op counts, flops and
// per-node fanout) for the final IR. Throws CompilerError if an invariant fails.
std::string resourcesToJson(const MateIR& ir);

// Writes debug_output/<top>/resources.json.
void writeResourcesJson(const MateIR& ir);

} // namespace mate
