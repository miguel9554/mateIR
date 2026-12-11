#pragma once

// mateq traversal engine: bit-level (or word-level) dependency steps over the top DFG, reachability
// walks, and path enumeration. See docs/mateq_spec.md "Bit precision" and "Path facts".
//
// Bit mapping per op (backward = "output bit i reads which operand bits", forward = the inverse):
//   exact:   SIGNAL OUTPUT (driver bit i), BITWISE_NOT/AND/OR/XOR/XNOR (bit i of each operand),
//            SLICE (bit_indices[i]), CONCAT (MSB-first parts), MUX data arms and default (bit i),
//            SHL/SHR/ASR by a CONST amount (shifted bit; ASR repeats the sign bit)
//   prefix:  ADD SUB MUL (bits 0..i of both operands), UNARY_NEGATE (bits 0..i); still "bit" precision
//   word:    EQ LT LE GT GE SLT SLE SGT SGE, REDUCTION_*, the MUX selector, SHL/SHR/ASR by a
//            non-CONST amount (every bit of every operand involved): "word-conservative"
//   none:    INPUT CONST X (no operands)

#include "tools/mateq/index.h"

#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace mateq {

struct Dep {
    int idx;      // input index of the node
    int bit;      // bit of that input
    bool cons;    // word-conservative edge
};

struct Use {
    int bit;      // output bit of the user
    bool cons;
};

struct UserEdge {
    int user;
    int idx;
};

inline uint64_t stateKey(int node, int bit) { return (static_cast<uint64_t>(static_cast<uint32_t>(node)) << 32) | static_cast<uint32_t>(bit); }

class Graph {
public:
    explicit Graph(const Index& ix);

    const Index& ix;

    int size() const { return static_cast<int>(ix.nodes.size()); }
    mate::DFGOp op(int n) const { return ix.nodes[n]->kind(); }
    int width(int n) const;
    int numInputs(int n) const { return static_cast<int>(in_off_[n + 1] - in_off_[n]); }
    int inputOf(int n, int idx) const { return in_[in_off_[n] + idx]; }
    bool bound(int n) const { return !ix.bound_to[n].empty(); }
    bool isSource(int n) const;  // CONST / X: no module-visible dependency

    // Users of every node, in ascending (user, idx) order. Built on first use.
    const std::vector<UserEdge>& users(int n) const;

    // Backward: the operand bits output bit `bit` of node `n` reads. word = whole-node level.
    void deps(int n, int bit, bool word, std::vector<Dep>& out) const;
    // Forward: the output bits of `user` that read bit `bit` of its input `idx`.
    void uses(int user, int idx, int bit, bool word, std::vector<Use>& out) const;

    // Flop q node -> d node and back; -1 when the node is not a flop q / d.
    int flopD(int q) const;
    int flopQ(int d) const;

private:
    std::vector<size_t> in_off_;
    std::vector<int> in_;
    mutable std::vector<std::vector<UserEdge>> users_;
    mutable bool users_built_ = false;
    std::unordered_map<int, int> q_to_d_, d_to_q_;
    mutable std::unordered_map<int, std::vector<int>> concat_off_;            // LSB offset of each part
    mutable std::unordered_map<int, std::vector<std::pair<int64_t, int>>> slice_inv_;  // (source bit, result bit)
    mutable std::unordered_map<int, int64_t> shift_k_;                        // -1 = not a CONST amount

    const std::vector<int>& concatOffsets(int n) const;
    const std::vector<std::pair<int64_t, int>>& sliceInverse(int n) const;
    int64_t shiftAmount(int n) const;
};

struct PathFacts {
    std::vector<int> nodes;                    // DFG nodes, source first
    std::vector<std::pair<int, int>> pairs;    // (from bit, to bit)
    bool cons = false;                         // some step is word-conservative
    int flops = 0;                             // flop d -> q crossings
};

struct PathQuery {
    int from = -1, to = -1;
    std::vector<int> from_bits, to_bits;       // sorted; ignored (bit 0) in word mode
    bool word = false;
    bool allow_cross = false;                  // may cross flops (d -> q of the same flop)
    int max_flops = 0;
    bool min_budget = false;                   // enumerate only paths with the minimum flop count
    const std::unordered_set<int>* stop = nullptr;  // nodes a path may end at but not run through
    size_t max_paths = 1000;
    bool first_only = false;
};

struct PathResult {
    std::vector<PathFacts> paths;              // merged by node sequence, unordered
    bool truncated = false;                    // more than max_paths exist
    int min_flops = -1;                        // minimum flop count over reachable (to bit) states; -1 unreachable
};

PathResult enumeratePaths(const Graph& g, const PathQuery& q);

// Walks. Each reports (node, bit, cons) endpoints through the callback result map.
struct BackWalk {
    std::unordered_set<int> leaves;            // scope leaves: walk stops here
    int depth = 0;                             // 0 = unlimited; N = stop at the Nth module node
    bool word = false;
};
// endpoint (node, bit) -> cons-only flag, for start bit `bit` of `start`.
void walkBack(const Graph& g, const BackWalk& w, int start, int bit,
              std::unordered_map<uint64_t, bool>& endpoints);

struct FwdWalk {
    std::unordered_set<int> outputs;           // endpoints: walk stops here
    bool word = false;
};
// seen: every state reached (key -> cons-only); endpoints: reached output states.
void walkFwd(const Graph& g, const FwdWalk& w, int start, int bit,
             std::unordered_map<uint64_t, bool>& seen, std::unordered_map<uint64_t, bool>& endpoints);

// States of `seen` that lie on a path from the start to one of `endpoints`.
std::unordered_set<uint64_t> onPathStates(const Graph& g, bool word,
                                          const std::unordered_map<uint64_t, bool>& seen,
                                          const std::unordered_map<uint64_t, bool>& endpoints);

} // namespace mateq
