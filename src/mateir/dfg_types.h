#pragma once

#include "mateir/dfg.h"

#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace mate {

// ---------------------------------------------------------------------------
// Forward result-type rule: the type an operator node gets from the types of
// its operands (and its payload). One place for the rules; type_propagation
// applies them, the checker below compares them with the types on the graph.
// ---------------------------------------------------------------------------

struct DfgTypeRuleResult {
    enum class Status {
        Derived,        // `type` is the rule's result
        OperandUntyped, // an operand the rule needs has no type yet
        Rejected,       // operands are illegal for the op; `message`/`loc` say why
        NoRule,         // type is not derivable from operands; `reason` says why
    };
    Status status = Status::NoRule;
    std::optional<Type> type;
    std::string message;
    std::optional<SourceLoc> loc;
    const char* reason = "";
};

// Applies the rule for node.kind() to the current operand types. Never reads
// node.type, except for non-contiguous SLICE whose type is authored by the
// pass that created it (the rule validates it against the index count).
DfgTypeRuleResult dfgTypeRule(const DFGNode& node);

// The rule's result type. nullopt when an operand is untyped or the op has no
// rule. Throws CompilerError (located) when the operands are illegal.
std::optional<Type> dfgResultType(const DFGNode& node);

// ---------------------------------------------------------------------------
// Checker: compares node.type with dfgResultType for every typed node.
// ---------------------------------------------------------------------------

struct DfgTypeDisagreement {
    std::string pass;
    DFGOp op;
    uint64_t node_id;
    std::optional<SourceLoc> loc;
    std::string kind;      // "mismatch", "dims_only" (packed-dim spelling only) or "rejected"
    std::string expected;  // rule result, or the rejection message
    std::string actual;
};

struct DfgTypeCheckReport {
    std::vector<DfgTypeDisagreement> disagreements;
    // (pass, op, reason) -> node count for nodes that were not compared.
    std::map<std::tuple<std::string, DFGOp, std::string>, size_t> skipped;
    std::map<std::string, size_t> checked_per_pass;

    void merge(DfgTypeCheckReport&& other);
};

std::string describeDfgType(const Type& type);

DfgTypeCheckReport checkDfgTypes(const DFG& graph, const std::string& passName);

// Full log (one TSV line per disagreement plus skip counts) and the one-line
// stderr summary (counts per pass and per op).
std::string formatDfgTypeCheckLog(const DfgTypeCheckReport& report);
std::string formatDfgTypeCheckSummary(const DfgTypeCheckReport& report);

} // namespace mate
