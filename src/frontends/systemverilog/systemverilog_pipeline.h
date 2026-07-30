#pragma once

#include "frontends/frontend.h"
#include "frontends/systemverilog/passes/extractor.h"

#include <set>

namespace slang {
class SourceManager;
}

namespace mate {

using SystemVerilogCompileOptions = FrontendOptions;

// Module names declared external by a `<module>.external.yaml` sidecar found
// beside a source or domains file. An external module is never elaborated:
// only its port list is extracted, and its ports become reversed-direction
// boundary nodes at the model boundary.
std::set<std::string> loadExternalModuleNames(
    const std::vector<std::string>& sourceFiles,
    const std::vector<std::string>& domainFiles);

MateIR lowerSystemVerilogToMateIR(ExtractedIR& extracted,
                                  const slang::SourceManager& sourceManager,
                                  const SystemVerilogCompileOptions& options);

} // namespace mate
