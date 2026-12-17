#pragma once

#include "mateir/module.h"

namespace mate {

// An internal struct member (a leaf of a struct-typed signal, any depth, array elements
// included) nobody drives is an error, read or not, like an undriven plain signal. All of them,
// across the hierarchy, are reported at once with the declaration site and the member path.
// Call after dfg_inline (one merged DFG) and before constant folding, which could change
// what counts as driven.
void rejectUndrivenStructMembers(const Module& top);

} // namespace mate
