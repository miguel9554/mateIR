#include "frontends/systemverilog/passes/undriven_struct_members.h"

#include <format>
#include <string>
#include <vector>

namespace mate {

namespace {

struct Candidate {
    DFGNode* node;
    std::string name;  // instance path + leaf name, e.g. "u_core.s.a.b" or "arr[2].f"
    std::optional<SourceLoc> loc;
};

bool isStructMemberLeaf(const AggregateLeafBinding& leaf) {
    for (const auto& elem : leaf.path) {
        if (elem.kind == AggregatePathElemKind::Field) return true;
    }
    return false;
}

void collectCandidates(const Module& module, const std::string& prefix,
                       std::vector<Candidate>& out) {
    forEachInternalNode(module, [&](const ModuleNode& node) {
        for (const auto& leaf : node.binding.aggregate_leaves) {
            if (!leaf.leaf || !isStructMemberLeaf(leaf)) continue;
            if (leaf.leaf->kind() != DFGOp::SIGNAL || leaf.leaf->driver()) continue;
            out.push_back({leaf.leaf, prefix + leaf.name, node.loc});
        }
    });
    for (const auto& sub : module.hierarchyInstantiation) {
        collectCandidates(sub, prefix + sub.instance_name + ".", out);
    }
}

}  // namespace

void rejectUndrivenStructMembers(const Module& top) {
    std::vector<Candidate> candidates;
    collectCandidates(top, "", candidates);
    if (candidates.empty()) return;

    std::string message;
    for (const auto& c : candidates) {
        if (!message.empty()) message += "\n";
        message += std::format("{}: Struct member '{}' is never driven",
                               c.loc ? c.loc->str() : std::string("<unknown location>"), c.name);
    }
    if (candidates.size() > 1) {
        message = std::format("{} struct members are never driven:\n{}", candidates.size(), message);
    }
    throw CompilerError(message);
}

} // namespace mate
