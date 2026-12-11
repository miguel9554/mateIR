#pragma once

// Loads a serialized MateIR for mateq (lenient: format_version only; mate_version is reported).

#include "tools/mateq/index.h"

#include <memory>
#include <string>

namespace mateq {

struct Loaded {
    std::string sha256;
    int format_version = 0;
    std::string mate_version;
    std::string top;
    std::unique_ptr<mate::MateIR> ir;
    std::unique_ptr<Index> ix;
};

// Throws IRError when the file is unreadable, not a MateIR, or violates an invariant mateq relies on.
Loaded loadIR(const std::string& path);

} // namespace mateq
