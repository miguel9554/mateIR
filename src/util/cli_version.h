#pragma once

#include "mate_release.h"
#include "mate_version.h"
#include "mateir/ir_json.h"

#include <ostream>

namespace mate {

inline void printCliVersion(std::ostream& os, const char* tool) {
    os << tool << " " << MATE_RELEASE_VERSION_STRING << "\n"
       << "commit: " << MATE_GIT_COMMIT_STRING << "\n"
       << "worktree: " << MATE_GIT_STATE_STRING << "\n"
       << "compiler: " << MATE_VERSION_STRING << "\n"
       << "mateir-format: " << kMateIRFormatVersion << "\n";
}

} // namespace mate
