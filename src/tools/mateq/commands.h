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
    std::string format = "json";

    bool has(const std::string& name) const { return opt.count(name) != 0; }
    const std::string& get(const std::string& name) const { return opt.at(name); }
};

struct CmdResult {
    json query;
    json result;
    size_t total = 0;
    bool truncated = false;
};

// Object commands: tree show find flops ports signals params clocks resets stats.
bool isObjectCommand(const std::string& cmd);
CmdResult runObjectCommand(const Index& ix, const std::string& cmd, const Args& args);

} // namespace mateq
