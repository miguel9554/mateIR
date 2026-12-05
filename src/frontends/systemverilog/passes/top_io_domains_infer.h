#pragma once

#include "frontends/systemverilog/domain_facts.h"
#include "mateir/mateir.h"
#include "mateir/module.h"

namespace mate {

void inferTopClockResetDomains(Module& module, FrontendDomainFacts& domainFacts);
// Adds a top clock domain for each external output clock the sidecars declare
// and the design uses. Runs after scanClockResetUses, before resolveGlobalDomains.
void inferTopExternalClockDomains(FrontendDomainFacts& domainFacts);
void inferTopDataInputDomains(MateIR& ir, FrontendDomainFacts& domainFacts);

} // namespace mate
