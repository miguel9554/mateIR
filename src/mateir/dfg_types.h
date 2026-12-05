#pragma once

#include "mateir/dfg.h"

#include <map>
#include <optional>
#include <string>
#include <unordered_map>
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
    std::string kind;      // "mismatch", "shape" (not width-only) or "rejected"
    std::string expected;  // rule result, or the rejection message
    std::string actual;
    const DFGNode* node = nullptr;
};

// Operand-contract finding (logged in log mode, thrown in check mode): one per offending node and rule.
struct DfgOperandOffender {
    std::string pass;
    std::string module;
    DFGOp op;
    uint64_t node_id;      // debug_id (restarts per DFG, survives inlining)
    std::string rule;      // operand_width_mismatch, operand_vs_result, mux_arm_vs_result,
                           // shift_lhs_vs_result, signal_vs_driver, untyped_at_type_propagation,
                           // retyped_by_type_propagation
    std::string widths;    // e.g. "8,16->8"
    std::optional<SourceLoc> loc;
    const DFGNode* node = nullptr;
};

struct DfgTypeCheckReport {
    std::vector<DfgTypeDisagreement> disagreements;
    std::vector<DfgOperandOffender> offenders;
    // (pass, op, reason) -> node count for nodes that were not compared.
    std::map<std::tuple<std::string, DFGOp, std::string>, size_t> skipped;
    std::map<std::string, size_t> checked_per_pass;

    void merge(DfgTypeCheckReport&& other);
};

std::string describeDfgType(const Type& type);

// Why `type` is not a legal DFG node type (an unsigned integer of its width: no sign, dims, enum
// or struct); empty when it is.
std::string dfgNodeTypeShapeViolation(const Type& type);

// Operand contracts (reports; assertDfgContracts throws): binary operand widths, MUX arms,
// shift lhs, SIGNAL/OUTPUT vs driver.
void checkDfgOperandContracts(const DFG& graph, const std::string& passName,
                              const std::string& moduleName, DfgTypeCheckReport& report);

// Type snapshot taken before type_propagation; the diff flags nodes that were
// untyped on arrival and nodes whose type the pass changed.
using DfgTypeSnapshot = std::vector<std::optional<std::string>>;  // indexed by position in graph.nodes
DfgTypeSnapshot snapshotDfgTypes(const DFG& graph);
void checkTypePropagationChanges(const DFG& graph, const DfgTypeSnapshot& before,
                                 const std::string& passName, const std::string& moduleName,
                                 DfgTypeCheckReport& report);

// Check mode: throws a located CompilerError (pass, node op/id/widths, node loc) for the first
// violated neutral op contract: rule result type (dfgResultType), operand contracts, and, when
// typesBefore is given (type_propagation), untyped/retyped nodes.
void assertDfgContracts(const DFG& graph, const std::string& passName,
                        const std::string& moduleName, const DfgTypeSnapshot* typesBefore);

// Check mode: throws a located CompilerError for the first node whose type is not width-only.
void assertDfgNodeTypeShape(const DFG& graph, const std::string& passName);

DfgTypeCheckReport checkDfgTypes(const DFG& graph, const std::string& passName);

// Full log (one TSV line per disagreement plus skip counts) and the one-line
// stderr summary (counts per pass and per op).
std::string formatDfgTypeCheckLog(const DfgTypeCheckReport& report);
std::string formatDfgOperandLog(const DfgTypeCheckReport& report);
std::string formatDfgTypeCheckSummary(const DfgTypeCheckReport& report);

} // namespace mate
