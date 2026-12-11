#pragma once

// Helpers shared by the traversal and domain commands: path-fact rendering, the total order of
// bound module-node leaves, row paging.

#include "tools/mateq/commands.h"
#include "tools/mateq/traversal.h"

#include <array>
#include <unordered_set>
#include <string>
#include <vector>

namespace mateq {

using Key3 = std::array<int, 3>;

Key3 boundKey(const BoundRef& b);
std::string nodeRef(const Index& ix, int node);
Key3 nodeKey(const Index& ix, int node);
size_t parseUInt(const std::string& name, const std::string& v, size_t min);
json pairsJson(const std::vector<std::pair<int, int>>& pairs, bool word);
const char* precisionOf(bool cons);
// {from?, to?, via, has_logic, bits, precision, flops?, kind, nodes?}
json pathObj(const Index& ix, const Graph& g, const PathFacts& p, bool word, bool nodes, bool with_flops,
             const std::string* from, const std::string* to);
void sortPaths(const Index& ix, const Graph& g, std::vector<PathFacts>& paths);
// --limit / --offset paging of an already ordered row list.
CmdResult pageRows(json query, std::vector<json> rows, const Args& a, bool max_reached = false);

// ---- shared by traversal / expr commands: resolving a ref to DFG nodes and the scope's leaves
enum class Side { Source, Sink };

struct Leaf {
    int node = -1;
    int obj = -1;       // -1 for node:N refs
    int leaf = 0;
    char part = 0;
    int lo = 0, hi = -1;  // selected bits; hi < lo = the whole leaf
};

struct Resolved {
    std::string ref;    // canonical, normalized
    std::vector<Leaf> leaves;
};

// Throws UsageError for refs that are not a port / signal / flop / node. A bare flop ref takes d for
// Side::Sink and q for Side::Source.
Resolved resolveTraversal(const Index& ix, const Graph& g, const std::string& text, Side side);
int leafInst(const Index& ix, const Leaf& l);

struct Scope {
    int inst = 0;
    std::unordered_set<int> in_leaves, out_leaves;
};
Scope makeScope(const Index& ix, int inst);
// --scope (default: the top); UsageError unless it contains every leaf of `ref`.
Scope scopeFor(const Index& ix, const Args& a, const Resolved& ref);

// ---- shared JSON renderers of stored attributes
std::string bvString(const mate::BitVectorValue& v);
json bvJson(const mate::BitVectorValue& v);
json dimsJson(const std::vector<mate::Dimension>& dims);
json typeJson(const mate::Type& t);

} // namespace mateq
