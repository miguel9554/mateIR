#include "mateir/dfg_types.h"

#include <algorithm>
#include <format>
#include <initializer_list>
#include <sstream>
#include <tuple>

namespace mate {

namespace {

using Status = DfgTypeRuleResult::Status;

DfgTypeRuleResult derived(Type t) {
    DfgTypeRuleResult r;
    r.status = Status::Derived;
    r.type = std::move(t);
    return r;
}

DfgTypeRuleResult operandUntyped() {
    DfgTypeRuleResult r;
    r.status = Status::OperandUntyped;
    return r;
}

DfgTypeRuleResult rejected(std::string message, std::optional<SourceLoc> loc) {
    DfgTypeRuleResult r;
    r.status = Status::Rejected;
    r.message = std::move(message);
    r.loc = std::move(loc);
    return r;
}

DfgTypeRuleResult noRule(const char* reason) {
    DfgTypeRuleResult r;
    r.status = Status::NoRule;
    r.reason = reason;
    return r;
}

Type makeOneBitUnsigned() {
    return Type::makeInteger(1, false);
}

// A rejection is reported against the offending operand's location.
std::optional<DfgTypeRuleResult> rejectStructType(const DFGNode* node, const char* opName) {
    if (node->hasType() && node->type->isStruct()) {
        return rejected(std::format(
            "Invariant violation: struct type '{}' cannot reach DFG operator {}",
            node->type->structInfo().type_name, opName), node->loc);
    }
    return std::nullopt;
}

std::optional<DfgTypeRuleResult> rejectUnpacked(const DFGNode* node, const char* opName) {
    if (node->hasType() && !node->type->unpacked_dims.empty()) {
        return rejected(std::format(
            "Type error: unpacked array value cannot be used with operator {}",
            opName), node->loc);
    }
    return std::nullopt;
}

// Enums cannot be used with arithmetic/bitwise ops.
std::optional<DfgTypeRuleResult> rejectEnum(const DFGNode* node, const char* opName) {
    if (node->hasType() && node->type->isEnum()) {
        return rejected(std::format(
            "Type error: enum type '{}' cannot be used with operator {}",
            node->type->enumInfo().type_name, opName), node->loc);
    }
    return std::nullopt;
}

// Struct check on all operands, then unpacked on all, then (optionally) enum on all.
std::optional<DfgTypeRuleResult> rejectOperands(
        std::initializer_list<const DFGNode*> operands, const char* opName, bool enums) {
    for (const DFGNode* o : operands)
        if (auto r = rejectStructType(o, opName)) return r;
    for (const DFGNode* o : operands)
        if (auto r = rejectUnpacked(o, opName)) return r;
    if (enums) {
        for (const DFGNode* o : operands)
            if (auto r = rejectEnum(o, opName)) return r;
    }
    return std::nullopt;
}

// Return the "wider" type: max width, signed only if both signed.
Type widenTypes(const Type& a, const Type& b) {
    int width = std::max(a.width, b.width);
    bool is_signed = a.isSigned() && b.isSigned();
    return Type::makeInteger(width, is_signed);
}

// Two enum arms must be the same enum type; otherwise the widened integer type.
// Returns nullopt and sets `error` on mismatch.
std::optional<Type> mergeDataTypes(const Type& a, const Type& b, std::string& error) {
    if (a.isEnum() && b.isEnum()) {
        if (a.enumInfo().type_name != b.enumInfo().type_name) {
            error = std::format("Type error: MUX branches have incompatible types '{}' and '{}'",
                                a.enumInfo().type_name, b.enumInfo().type_name);
            return std::nullopt;
        }
        return a;  // same enum type
    }
    return widenTypes(a, b);
}

DfgTypeRuleResult sliceRule(const DFGNode& node) {
    auto* source = node.sliceSource().node;
    if (!source->hasType()) return operandUntyped();

    const auto& indices = node.sliceIndices();
    if (!node.sliceIsContiguous()) {
        // Non-contiguous slices are created only by IR passes, which author
        // the result type themselves; the rule only checks it.
        if (!node.hasType()) {
            return rejected(std::format(
                "[BUG] non-contiguous SLICE {} has no authored result type",
                node.str()), node.loc);
        }
        if (node.type->width != static_cast<int>(indices.size())) {
            return rejected(std::format(
                "[BUG] non-contiguous SLICE {} typed width {} != {} indices",
                node.str(), node.type->width, indices.size()), node.loc);
        }
        return derived(*node.type);
    }

    // Contiguous slices get the legacy SystemVerilog-shaped type (element-peel
    // on packed dims for size-1 selects, inherited signedness on ranges).
    const auto& atype = *source->type;
    const int64_t low_val = indices.front();
    const int64_t high_val = indices.back();

    if (!atype.packed_dims.empty()) {
        if (high_val == low_val) {
            // Single-element bit-select: peel one packed dim
            std::vector<Dimension> remaining(
                atype.packed_dims.begin() + 1, atype.packed_dims.end());
            int new_width = 1;
            for (const auto& d : remaining) {
                new_width *= d.size();
            }
            return derived(Type::makeInteger(new_width, atype.isSigned(), remaining));
        }
        // Range select: result width = |high - low| + 1, no packed dims
        int new_width = static_cast<int>(high_val - low_val) + 1;
        return derived(Type::makeInteger(new_width, atype.isSigned()));
    }

    // No packed dims: flat bit-vector.
    return derived(Type::makeInteger(
        static_cast<int>(high_val - low_val) + 1,
        high_val == low_val ? false : atype.isSigned()));
}

} // namespace

DfgTypeRuleResult dfgTypeRule(const DFGNode& nodeRef) {
    const DFGNode* node = &nodeRef;
    switch (node->kind()) {
        case DFGOp::INPUT:
            return noRule("leaf: type set at construction (module input / flop Q)");
        case DFGOp::CONST:
            return noRule("leaf: type set at construction (literal)");
        case DFGOp::X:
            return noRule("leaf: type set at construction (unspecified value)");

        // SUB: result is always signed (subtraction can produce negative values)
        case DFGOp::SUB: {
            auto inputs = node->binaryInputs();
            const DFGNode* lhs = inputs.lhs.node;
            const DFGNode* rhs = inputs.rhs.node;
            if (!lhs->hasType() || !rhs->hasType()) return operandUntyped();
            if (auto r = rejectOperands({lhs, rhs}, "SUB", true)) return *r;
            int width = std::max(lhs->type->width, rhs->type->width);
            return derived(Type::makeInteger(width, true));
        }

        // Arithmetic binary ops: max(operand widths), signed if both signed
        case DFGOp::ADD:
        case DFGOp::MUL: {
            auto inputs = node->binaryInputs();
            const DFGNode* lhs = inputs.lhs.node;
            const DFGNode* rhs = inputs.rhs.node;
            if (!lhs->hasType() || !rhs->hasType()) return operandUntyped();
            if (auto r = rejectOperands({lhs, rhs}, to_string(node->kind()), true)) return *r;
            return derived(widenTypes(*lhs->type, *rhs->type));
        }

        // Comparisons: an enum operand compares by value as its base integral type (IEEE
        // 1800-2023 §6.19.3), so enum vs integer and enum vs the same enum are fine; two
        // different enum types are rejected.
        case DFGOp::EQ:
        case DFGOp::LT:
        case DFGOp::LE:
        case DFGOp::GT:
        case DFGOp::GE: {
            auto inputs = node->binaryInputs();
            const DFGNode* lhs = inputs.lhs.node;
            const DFGNode* rhs = inputs.rhs.node;
            if (!lhs->hasType() || !rhs->hasType()) return operandUntyped();
            if (auto r = rejectOperands({lhs, rhs}, to_string(node->kind()), false)) return *r;
            if (lhs->type->isEnum() && rhs->type->isEnum() &&
                lhs->type->enumInfo().type_name != rhs->type->enumInfo().type_name) {
                return rejected(std::format(
                    "Type error: cannot compare '{}' and '{}' with {}",
                    lhs->type->enumInfo().type_name, rhs->type->enumInfo().type_name,
                    node->kind() == DFGOp::EQ ? "==" : "relational operator"), node->loc);
            }
            return derived(makeOneBitUnsigned());
        }

        // Shift ops: result = left operand type (enum not allowed)
        case DFGOp::SHL:
        case DFGOp::SHR:
        case DFGOp::ASR: {
            const DFGNode* lhs = node->binaryInputs().lhs.node;
            if (!lhs->hasType()) return operandUntyped();
            if (auto r = rejectOperands({lhs}, to_string(node->kind()), true)) return *r;
            return derived(*lhs->type);
        }

        // MUX: result = type of the data inputs, arms and default (same enum
        // type, or widened integer)
        case DFGOp::MUX: {
            if (node->muxDataCount() < 2) {
                return rejected(std::format(
                    "Type propagation: MUX {} has {} data inputs (expected at least 2)",
                    node->str(), node->muxDataCount()), node->loc);
            }
            const DFGNode* selector = node->muxSelector().node;
            if (selector->hasType() && selector->type->width != node->muxKeyWidth()) {
                return rejected(std::format(
                    "Type propagation: MUX {} has {}-bit keys for a {}-bit selector",
                    node->str(), node->muxKeyWidth(), selector->type->width), node->loc);
            }
            std::vector<const DFGNode*> data;
            data.reserve(node->muxDataCount());
            for (size_t i = 0; i < node->muxArmCount(); ++i) data.push_back(node->muxArmData(i).node);
            if (const DFGNode* fallback = node->muxDefault()) data.push_back(fallback);
            for (const DFGNode* input : data) {
                if (!input->hasType()) return operandUntyped();
                if (auto r = rejectStructType(input, "MUX")) return *r;
            }
            Type result = *data.front()->type;
            for (size_t i = 1; i < data.size(); ++i) {
                std::string error;
                auto merged = mergeDataTypes(result, *data[i]->type, error);
                if (!merged) return rejected(std::move(error), node->loc);
                result = std::move(*merged);
            }
            return derived(std::move(result));
        }

        // Unary arithmetic: same as operand (enum not allowed)
        case DFGOp::UNARY_NEGATE:
        case DFGOp::BITWISE_NOT: {
            const DFGNode* operand = node->unaryInputs().operand.node;
            if (!operand->hasType()) return operandUntyped();
            if (auto r = rejectOperands({operand}, to_string(node->kind()), true)) return *r;
            return derived(*operand->type);
        }

        // Bitwise binary ops: widest operand, signed if both signed (enum not allowed)
        case DFGOp::BITWISE_AND:
        case DFGOp::BITWISE_OR:
        case DFGOp::BITWISE_XOR:
        case DFGOp::BITWISE_XNOR: {
            auto inputs = node->binaryInputs();
            const DFGNode* a = inputs.lhs.node;
            const DFGNode* b = inputs.rhs.node;
            if (!a->hasType() || !b->hasType()) return operandUntyped();
            if (auto r = rejectOperands({a, b}, to_string(node->kind()), true)) return *r;
            int w = std::max(a->type->width, b->type->width);
            bool s = a->type->isSigned() && b->type->isSigned();
            return derived(Type::makeInteger(w, s));
        }

        // Reduction ops: 1-bit unsigned
        case DFGOp::REDUCTION_AND:
        case DFGOp::REDUCTION_NAND:
        case DFGOp::REDUCTION_OR:
        case DFGOp::REDUCTION_NOR:
        case DFGOp::REDUCTION_XOR:
        case DFGOp::REDUCTION_XNOR: {
            const DFGNode* operand = node->unaryInputs().operand.node;
            if (!operand->hasType()) return operandUntyped();
            if (auto r = rejectOperands({operand}, to_string(node->kind()), false)) return *r;
            return derived(makeOneBitUnsigned());
        }

        // OUTPUT/SIGNAL: inherit from driver if present. A declared signal may
        // legitimately be wider than its driver; the checker reports that.
        case DFGOp::OUTPUT:
        case DFGOp::SIGNAL: {
            auto driverOutput = node->driver();
            if (!driverOutput) return noRule("no driver: nothing to inherit from");
            const DFGNode* driver = driverOutput->node;
            if (!driver->hasType()) return operandUntyped();
            if (auto r = rejectStructType(driver, to_string(node->kind()))) return *r;
            return derived(*driver->type);
        }

        // CONCAT: result width = sum of input widths, always unsigned
        case DFGOp::CONCAT: {
            if (node->concatParts().empty()) {
                return rejected(std::format(
                    "Type propagation: CONCAT {} has no inputs", node->str()), node->loc);
            }
            for (const auto& input : node->concatParts()) {
                if (!input.node->hasType()) return operandUntyped();
                if (auto r = rejectStructType(input.node, "CONCAT")) return *r;
            }
            int totalWidth = 0;
            for (const auto& input : node->concatParts()) {
                totalWidth += input.node->type->width;
            }
            return derived(Type::makeInteger(totalWidth, false));
        }

        case DFGOp::SLICE:
            return sliceRule(*node);
    }
    return rejected(std::format("Type propagation: unhandled op {}", node->str()), node->loc);
}

std::optional<Type> dfgResultType(const DFGNode& node) {
    DfgTypeRuleResult r = dfgTypeRule(node);
    switch (r.status) {
        case Status::Derived: return std::move(r.type);
        case Status::OperandUntyped:
        case Status::NoRule: return std::nullopt;
        case Status::Rejected: throw CompilerError(r.message, r.loc);
    }
    throw CompilerError("dfgResultType: invalid rule status", node.loc);
}

std::optional<Type> dfgBuildTimeType(const DFGNode& node) {
    DfgTypeRuleResult r = dfgTypeRule(node);
    if (r.status == DfgTypeRuleResult::Status::Derived) return std::move(r.type);
    return std::nullopt;
}

// ---------------------------------------------------------------------------
// Checker
// ---------------------------------------------------------------------------

std::string describeDfgType(const Type& type) {
    std::ostringstream os;
    type.print(os);
    os << " w=" << type.width;
    for (const auto& d : type.unpacked_dims) os << " unpacked[" << d.left << ":" << d.right << "]";
    return os.str();
}

void DfgTypeCheckReport::merge(DfgTypeCheckReport&& other) {
    for (auto& d : other.disagreements) disagreements.push_back(std::move(d));
    for (auto& o : other.offenders) offenders.push_back(std::move(o));
    for (const auto& [k, v] : other.skipped) skipped[k] += v;
    for (const auto& [k, v] : other.checked_per_pass) checked_per_pass[k] += v;
}

DfgTypeCheckReport checkDfgTypes(const DFG& graph, const std::string& passName) {
    DfgTypeCheckReport report;
    auto skip = [&](const DFGNode& n, const std::string& reason) {
        ++report.skipped[{passName, n.kind(), reason}];
    };
    for (const auto& nodePtr : graph.nodes) {
        const DFGNode& n = *nodePtr;
        DfgTypeRuleResult rule = dfgTypeRule(n);
        switch (rule.status) {
            case Status::NoRule:
                skip(n, rule.reason);
                continue;
            case Status::OperandUntyped:
                skip(n, "operand untyped");
                continue;
            case Status::Rejected:
            case Status::Derived:
                break;
        }
        if (!n.hasType()) {
            // Rejected without a node type is still a finding; a derivable type
            // on an untyped node is just "not yet typed".
            if (rule.status == Status::Derived) {
                skip(n, "node untyped");
                continue;
            }
        }
        ++report.checked_per_pass[passName];
        if (rule.status == Status::Rejected) {
            report.disagreements.push_back({passName, n.kind(), n.debug_id, n.loc, "rejected",
                                            rule.message,
                                            n.hasType() ? describeDfgType(*n.type) : "<untyped>"});
            continue;
        }
        const Type& want = *rule.type;
        const Type& have = *n.type;
        const std::string expected = describeDfgType(want);
        const std::string actual = describeDfgType(have);
        if (expected == actual) continue;
        // Same width/sign/kind/enum/unpacked shape, only the packed-dimension
        // spelling differs ([31:0] vs [32]): reported apart from real mismatches.
        const bool sameValueType =
            want.width == have.width && want.isSigned() == have.isSigned() &&
            want.kind == have.kind && want.unpacked_dims.size() == have.unpacked_dims.size() &&
            (!want.isEnum() || want.enumInfo().type_name == have.enumInfo().type_name);
        report.disagreements.push_back({passName, n.kind(), n.debug_id, n.loc,
                                        sameValueType ? "dims_only" : "mismatch",
                                        expected, actual});
    }
    return report;
}

// ---------------------------------------------------------------------------
// Operand contracts (T3c.1): log-only, never throws
// ---------------------------------------------------------------------------

namespace {

std::optional<int> nodeWidth(const DFGNode* n) {
    if (!n || !n->hasType()) return std::nullopt;
    return n->type->width;
}

} // namespace

void checkDfgOperandContracts(const DFG& graph, const std::string& passName,
                              const std::string& moduleName, DfgTypeCheckReport& report) {
    auto flag = [&](const DFGNode& n, const char* rule, std::string widths) {
        report.offenders.push_back({passName, moduleName, n.kind(), n.debug_id, rule,
                                    std::move(widths), n.loc});
    };
    for (const auto& nodePtr : graph.nodes) {
        const DFGNode& n = *nodePtr;
        std::vector<DFGOutput> in;
        DFGTraversal::forEachInput(&n, [&](size_t, const DFGOutput& e) { in.push_back(e); });
        const auto res = nodeWidth(&n);
        switch (n.kind()) {
            case DFGOp::ADD: case DFGOp::SUB: case DFGOp::MUL:
            case DFGOp::BITWISE_AND: case DFGOp::BITWISE_OR:
            case DFGOp::BITWISE_XOR: case DFGOp::BITWISE_XNOR:
            case DFGOp::EQ: case DFGOp::LT: case DFGOp::LE: case DFGOp::GT: case DFGOp::GE: {
                if (in.size() != 2) break;
                const auto a = nodeWidth(in[0].node);
                const auto b = nodeWidth(in[1].node);
                if (!a || !b) break;
                const bool isCompare = n.kind() == DFGOp::EQ || n.kind() == DFGOp::LT ||
                                       n.kind() == DFGOp::LE || n.kind() == DFGOp::GT ||
                                       n.kind() == DFGOp::GE;
                const std::string w = std::format("{},{}->{}", *a, *b,
                                                  res ? std::to_string(*res) : "?");
                if (*a != *b) {
                    flag(n, "operand_width_mismatch", w);
                } else if (!isCompare && res && *res != *a) {
                    flag(n, "operand_vs_result", w);
                }
                break;
            }
            case DFGOp::MUX: {
                if (!res) break;
                std::string ws;
                bool bad = false;
                for (size_t i = 1; i < in.size(); ++i) {
                    const auto w = nodeWidth(in[i].node);
                    if (!w) continue;
                    ws += (ws.empty() ? "" : ",") + std::to_string(*w);
                    if (*w != *res) bad = true;
                }
                if (bad) flag(n, "mux_arm_vs_result", ws + "->" + std::to_string(*res));
                break;
            }
            case DFGOp::SHL: case DFGOp::SHR: case DFGOp::ASR: {
                if (in.empty() || !res) break;
                const auto a = nodeWidth(in[0].node);
                if (a && *a != *res) {
                    flag(n, "shift_lhs_vs_result", std::format("{}->{}", *a, *res));
                }
                break;
            }
            case DFGOp::SIGNAL: case DFGOp::OUTPUT: {
                if (in.empty() || !res) break;
                const auto a = nodeWidth(in[0].node);
                if (a && *a != *res) {
                    flag(n, "signal_vs_driver", std::format("{}->{}", *a, *res));
                }
                break;
            }
            default:
                break;
        }
    }
}

DfgTypeSnapshot snapshotDfgTypes(const DFG& graph) {
    DfgTypeSnapshot snap;
    snap.reserve(graph.nodes.size());
    for (const auto& n : graph.nodes) {
        snap.emplace(n.get(), n->hasType() ? std::optional<std::string>(describeDfgType(*n->type))
                                           : std::nullopt);
    }
    return snap;
}

void checkTypePropagationChanges(const DFG& graph, const DfgTypeSnapshot& before,
                                 const std::string& passName, const std::string& moduleName,
                                 DfgTypeCheckReport& report) {
    for (const auto& nodePtr : graph.nodes) {
        const DFGNode& n = *nodePtr;
        auto it = before.find(&n);
        if (it == before.end()) continue;
        const std::string after = n.hasType() ? describeDfgType(*n.type) : "<untyped>";
        if (!it->second) {
            report.offenders.push_back({passName, moduleName, n.kind(), n.debug_id,
                                        "untyped_at_type_propagation", "-> " + after, n.loc});
        } else if (*it->second != after) {
            report.offenders.push_back({passName, moduleName, n.kind(), n.debug_id,
                                        "retyped_by_type_propagation",
                                        *it->second + " -> " + after, n.loc});
        }
    }
}

std::string formatDfgOperandLog(const DfgTypeCheckReport& report) {
    std::ostringstream os;
    os << "# dfg operand check: pass\tmodule\top\trule\twidths\tnode_id\tloc\n";
    for (const auto& o : report.offenders) {
        os << o.pass << '\t' << o.module << '\t' << to_string(o.op) << '\t' << o.rule << '\t'
           << o.widths << '\t' << o.node_id << '\t'
           << (o.loc ? o.loc->str() : std::string("<no loc>")) << '\n';
    }
    return os.str();
}

std::string formatDfgTypeCheckLog(const DfgTypeCheckReport& report) {
    std::ostringstream os;
    os << "# dfg type check: pass\top\tnode_id\tloc\tkind\texpected\tactual\n";
    for (const auto& d : report.disagreements) {
        os << d.pass << '\t' << to_string(d.op) << '\t' << d.node_id << '\t'
           << (d.loc ? d.loc->str() : std::string("<no loc>")) << '\t' << d.kind << '\t'
           << d.expected << '\t' << d.actual << '\n';
    }
    os << "# skipped (not compared): pass\top\treason\tcount\n";
    for (const auto& [key, count] : report.skipped) {
        os << std::get<0>(key) << '\t' << to_string(std::get<1>(key)) << '\t'
           << std::get<2>(key) << '\t' << count << '\n';
    }
    return os.str();
}

std::string formatDfgTypeCheckSummary(const DfgTypeCheckReport& report) {
    std::map<std::string, size_t> perPass;
    std::map<std::string, size_t> perOp;
    for (const auto& d : report.disagreements) {
        ++perPass[d.pass];
        ++perOp[to_string(d.op)];
    }
    std::ostringstream os;
    os << "dfg-type-check: " << report.disagreements.size() << " disagreements; per pass:";
    for (const auto& [k, v] : perPass) os << ' ' << k << '=' << v;
    os << "; per op:";
    for (const auto& [k, v] : perOp) os << ' ' << k << '=' << v;
    return os.str();
}

} // namespace mate
