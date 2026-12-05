#pragma once

#include "frontends/systemverilog/domain_facts.h"
#include "mateir/mateir.h"

namespace mate {

// Walks every clock/reset use (flop clocks, sidecar clock/reset inputs) up the
// hierarchy: classifies the ports they reach, checks them against the top
// domains, and records which edges of each external output clock are used.
// Must run before resolveGlobalDomains.
void scanClockResetUses(MateIR& ir, FrontendDomainFacts& domainFacts);

void resolveGlobalDomains(MateIR& ir, FrontendDomainFacts& domainFacts);

} // namespace mate
