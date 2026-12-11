#pragma once

#include "tools/mateq/index.h"
#include "tools/mateq/output.h"

#include <map>
#include <set>
#include <string>
#include <vector>

namespace mateq {

struct Args {
    std::vector<std::string> pos;
    std::map<std::string, std::string> opt;   // --name value (name without dashes)
    std::set<std::string> flag;               // --name
    size_t limit = 200;
    size_t offset = 0;
    std::string format = "json";               // json | text | ssa (expr only)
    bool format_set = false;

    bool has(const std::string& name) const { return opt.count(name) != 0; }
    const std::string& get(const std::string& name) const { return opt.at(name); }
};

struct CmdResult {
    json query;
    json result;
    size_t total = 0;
    bool truncated = false;
    bool max_reached = false;   // a --max enumeration bound was hit: total is a lower bound
    std::string ssa;            // expr: the SSA text body of the same result
    json other_ir;              // diff: identity of the second IR (null otherwise)
};

// Object commands: tree show find flops ports signals params clocks resets stats.
bool isObjectCommand(const std::string& cmd);
CmdResult runObjectCommand(const Index& ix, const std::string& cmd, const Args& args);

// Traversal commands: fanin fanout depends paths seqpaths common-fanout.
bool isTraversalCommand(const std::string& cmd);
CmdResult runTraversalCommand(const Index& ix, const std::string& cmd, const Args& args);

// Domain queries and graph facts: crossings reset-crossings unused const comb-io.
bool isDomainCommand(const std::string& cmd);
CmdResult runDomainCommand(const Index& ix, const std::string& cmd, const Args& args);

// Rendering and comparison: expr diff.
bool isRenderCommand(const std::string& cmd);
// diff <other.ir.json> (commands_diff.cpp)
CmdResult cmdDiff(const Index& ix, const Args& args);
CmdResult runRenderCommand(const Index& ix, const std::string& cmd, const Args& args);

// stats --resources (commands_resources.cpp): per-instance compute-op counts, flops, per-node fanout.
CmdResult cmdResources(const Index& ix, const Args& args);

} // namespace mateq
