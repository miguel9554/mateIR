#pragma once

// Ref grammar (docs/mateq_spec.md "Refs"): kind:body with '/' between the instance path and the
// local name, :q/:d on flops, aggregate leaf suffixes inside the local name, @[hi:lo] / @[i] bit
// ranges, '*' within a segment and '**' across instance segments.

#include "tools/mateq/index.h"

#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace mateq {

struct ParsedRef {
    Kind kind = Kind::Inst;
    std::string inst;                          // instance path (inst/port/sig/flop/param)
    std::string local;                         // local name incl. aggregate leaf suffix
    int id = -1;                               // clock / reset / node id
    char part = 0;
    std::optional<std::pair<int, int>> bits;   // (hi, lo)
    bool glob = false;
};

// Throws UsageError on a malformed ref.
ParsedRef parseRef(const std::string& text);

// Exactly one target; UsageError when nothing matches or the ref is ambiguous. A glob is accepted
// when it matches exactly one object.
Target resolveRef(const Index& ix, const std::string& text);

// All objects matching `pattern`, in the total order. A pattern with a kind prefix is a ref glob;
// otherwise it is matched against local names (an instance's own name for instances).
std::vector<Target> matchRefs(const Index& ix, const std::string& pattern, std::optional<Kind> kind);

// An instance given as "inst:<path>" or a bare path.
int resolveInst(const Index& ix, const std::string& text);

// Canonical ref string of a target (with leaf suffix, :q/:d and bit range).
std::string targetRef(const Index& ix, const Target& t);

// Registry id from "clock:K" / "K" / display name (UsageError when unknown or ambiguous).
int resolveClockArg(const Index& ix, const std::string& text);
int resolveResetArg(const Index& ix, const std::string& text);

} // namespace mateq
