#pragma once

#include "mateir/module.h"
#include "frontends/systemverilog/domain_facts.h"

namespace mate {

// Parse top-level YAML domain configuration into frontend-private facts.
// Must run after flop_resolve + port_type_propagation.
void loadTopIODomains(Module& module,
                      const std::string& yamlPath,
                      FrontendDomainFacts& domainFacts);

// Same, for an external module instantiated at `path`. Its ports are internal
// nets of its parent, not top-level IO, so nothing is recorded as top input
// facts; the classification lands in the module occurrence's own facts. Every
// external module needs one of these: mate never sees the body, so the domain
// of each port is knowable only from this file.
void loadExternalIODomains(Module& module,
                           const InstancePath& path,
                           const std::string& yamlPath,
                           FrontendDomainFacts& domainFacts);

} // namespace mate
