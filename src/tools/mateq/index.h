#pragma once

// mateq object index: one pre-order walk of the Module hierarchy. Every list is built in the
// total order of docs/mateq_spec.md (instances in elaboration order, then kind, then name), never
// by iterating an unordered container.

#include "mateir/mateir.h"

#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace mateq {

// Commit C changes aggregate reports to show the total type width.
inline int reportedTypeWidth(const mate::Type& type) {
    return type.packedElementWidth();
}

// Exit code 2: usage error, bad selector, ref not found, ambiguous ref.
class UsageError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// Exit code 3: the IR was rejected (unreadable, malformed, violates an invariant mateq relies on).
class IRError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

enum class Kind { Inst, Port, Sig, Flop, Param, Clock, Reset, Node };

const char* kindName(Kind kind);
// True and sets `out` when `text` is one of the ref kind prefixes.
bool parseKind(const std::string& text, Kind& out);

struct ObjLeaf {
    std::string name;                         // local name of the leaf ("req.addr", "mem[3]", the object name)
    const mate::DFGNode* node = nullptr;      // module node / param leaf, or the flop's q node
    const mate::DFGNode* d_node = nullptr;    // flop d node
    int width = 0;
};

// A port, internal signal, flop or parameter of one instance.
struct Obj {
    Kind kind = Kind::Sig;
    int inst = 0;
    std::string name;
    std::string ref;                          // canonical ref, e.g. port:top.u_a/din
    const mate::ModuleNode* mn = nullptr;
    const mate::FlopInfo* flop = nullptr;
    const mate::Param* param = nullptr;
    bool is_localparam = false;
    std::vector<ObjLeaf> leaves;              // declaration order; scalar = one leaf named like the object
    bool aggregate = false;                   // leaves are named differently from the object
};

struct Inst {
    std::string path;                         // stored instance names joined by '.', top = module name
    std::string rel_path;                     // path without the top segment ("" = top), lang_metadata form
    const mate::Module* mod = nullptr;
    int parent = -1;
    int depth = 0;
    int subtree_end = 0;                      // instances [i, subtree_end) form the subtree of i
    std::vector<int> children;
    int obj_begin = 0, obj_end = 0;           // range in Index::objs
};

struct BoundRef {
    int obj;
    int leaf;
    char part;                                // 0, 'q' or 'd'
};

struct Target {
    Kind kind = Kind::Inst;
    int id = -1;                              // inst / clock / reset / node id
    int obj = -1;                             // Index::objs entry for port/sig/flop/param
    int leaf = -1;                            // -1 = the whole object
    char part = 0;                            // flop: 'q' / 'd' / 0 (the register)
    std::optional<std::pair<int, int>> bits;  // (hi, lo)
};

class Index {
public:
    explicit Index(const mate::MateIR& ir);

    const mate::MateIR& ir;
    std::vector<Inst> insts;
    std::vector<Obj> objs;
    // ref key (no @bits, no :q/:d) -> targets; more than one entry = ambiguous.
    std::map<std::string, std::vector<Target>> exact;
    std::vector<const mate::DFGNode*> nodes;  // top DFG nodes, position = node id
    std::unordered_map<const mate::DFGNode*, int> node_id;
    std::vector<std::vector<BoundRef>> bound_to;  // per node id

    int nodeId(const mate::DFGNode* node) const;  // throws IRError when not in the top DFG
    std::string leafRef(const BoundRef& b) const;
    // Instances of the subtree of `inst`, in order.
    std::pair<int, int> subtree(int inst) const { return {inst, insts[inst].subtree_end}; }
};

std::string domainString(const mate::SyncType& sync);
std::string edgeString(mate::edge_t edge);
std::string joinPath(const std::vector<std::string>& elems);

} // namespace mateq
