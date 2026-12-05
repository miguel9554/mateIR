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
    return dfgWidthType(1);
}

} // namespace

// Rules are width-only: a DFG node type is the unsigned integer of its width (dfg.h
// dfgWidthType); signedness lives in the ops. Struct/enum/unpacked values never reach the DFG as
// node types (the frontend lowers them to leaves and widths; the checker enforces the shape).
DfgTypeRuleResult dfgTypeRule(const DFGNode& nodeRef) {
    const DFGNode* node = &nodeRef;
    switch (node->kind()) {
        case DFGOp::INPUT:
            return noRule("leaf: type set at construction (module input / flop Q)");
        case DFGOp::CONST:
            return noRule("leaf: type set at construction (literal)");
        case DFGOp::X:
            return noRule("leaf: type set at construction (unspecified value)");

        // Arithmetic and bitwise binary ops: the wider operand's width
        case DFGOp::ADD:
        case DFGOp::SUB:
        case DFGOp::MUL:
        case DFGOp::BITWISE_AND:
        case DFGOp::BITWISE_OR:
        case DFGOp::BITWISE_XOR:
        case DFGOp::BITWISE_XNOR: {
            auto inputs = node->binaryInputs();
            const DFGNode* lhs = inputs.lhs.node;
            const DFGNode* rhs = inputs.rhs.node;
            if (!lhs->hasType() || !rhs->hasType()) return operandUntyped();
            return derived(dfgWidthType(std::max(lhs->type->width, rhs->type->width)));
        }

        // Comparisons: one bit
        case DFGOp::EQ:
        case DFGOp::LT:
        case DFGOp::LE:
        case DFGOp::GT:
        case DFGOp::GE:
        case DFGOp::SLT:
        case DFGOp::SLE:
        case DFGOp::SGT:
        case DFGOp::SGE: {
            auto inputs = node->binaryInputs();
            if (!inputs.lhs.node->hasType() || !inputs.rhs.node->hasType()) return operandUntyped();
            return derived(makeOneBitUnsigned());
        }

        // Shift ops: the left operand's width
        case DFGOp::SHL:
        case DFGOp::SHR:
        case DFGOp::ASR: {
            const DFGNode* lhs = node->binaryInputs().lhs.node;
            if (!lhs->hasType()) return operandUntyped();
            return derived(dfgWidthType(*lhs->type));
        }

        // MUX: the widest data input (arms and default)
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
            int width = 0;
            for (const DFGNode* input : data) {
                if (!input->hasType()) return operandUntyped();
                width = std::max(width, input->type->width);
            }
            return derived(dfgWidthType(width));
        }

        // Unary arithmetic: the operand's width
        case DFGOp::UNARY_NEGATE:
        case DFGOp::BITWISE_NOT: {
            const DFGNode* operand = node->unaryInputs().operand.node;
            if (!operand->hasType()) return operandUntyped();
            return derived(dfgWidthType(*operand->type));
        }

        // Reduction ops: one bit
        case DFGOp::REDUCTION_AND:
        case DFGOp::REDUCTION_NAND:
        case DFGOp::REDUCTION_OR:
        case DFGOp::REDUCTION_NOR:
        case DFGOp::REDUCTION_XOR:
        case DFGOp::REDUCTION_XNOR: {
            const DFGNode* operand = node->unaryInputs().operand.node;
            if (!operand->hasType()) return operandUntyped();
            return derived(makeOneBitUnsigned());
        }

        // OUTPUT/SIGNAL: the driver's width. A declared signal may legitimately be wider than
        // its driver; the checker reports that.
        case DFGOp::OUTPUT:
        case DFGOp::SIGNAL: {
            auto driverOutput = node->driver();
            if (!driverOutput) return noRule("no driver: nothing to inherit from");
            const DFGNode* driver = driverOutput->node;
            if (!driver->hasType()) return operandUntyped();
            return derived(dfgWidthType(*driver->type));
        }

        // CONCAT: the sum of the input widths
        case DFGOp::CONCAT: {
            if (node->concatParts().empty()) {
                return rejected(std::format(
                    "Type propagation: CONCAT {} has no inputs", node->str()), node->loc);
            }
            int totalWidth = 0;
            for (const auto& input : node->concatParts()) {
                if (!input.node->hasType()) return operandUntyped();
                totalWidth += input.node->type->width;
            }
            return derived(dfgWidthType(totalWidth));
        }

        // SLICE: one bit per index
        case DFGOp::SLICE: {
            if (!node->sliceSource().node->hasType()) return operandUntyped();
            return derived(dfgWidthType(static_cast<int>(node->sliceIndices().size())));
        }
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

// A node type is the unsigned integer of its width: no sign, packed or unpacked dims, enum or
// struct. Empty when the shape is right.
std::string dfgNodeTypeShapeViolation(const Type& type) {
    if (type.kind != TypeKind::Integer) return type.isEnum() ? "enum type" : "struct/enum type";
    if (type.isSigned()) return "signed type";
    if (!type.packed_dims.empty()) return "packed dims";
    if (!type.unpacked_dims.empty()) return "unpacked dims";
    if (type.width <= 0) return "non-positive width";
    return "";
}

void DfgTypeCheckReport::merge(DfgTypeCheckReport&& other) {
    for (auto& d : other.disagreements) disagreements.push_back(std::move(d));
    for (auto& o : other.offenders) offenders.push_back(std::move(o));
    for (const auto& [k, v] : other.skipped) skipped[k] += v;
    for (const auto& [k, v] : other.checked_per_pass) checked_per_pass[k] += v;
}

void assertDfgNodeTypeShape(const DFG& graph, const std::string& passName) {
    for (const auto& nodePtr : graph.nodes) {
        const DFGNode& n = *nodePtr;
        if (!n.hasType()) continue;
        if (const std::string why = dfgNodeTypeShapeViolation(*n.type); !why.empty()) {
            throw CompilerError(std::format(
                "[dfg-type-check] after {}: node {} has a non-width-only type ({}): {}", passName,
                n.str(), why, describeDfgType(*n.type)), &n);
        }
    }
}

DfgTypeCheckReport checkDfgTypes(const DFG& graph, const std::string& passName) {
    DfgTypeCheckReport report;
    auto skip = [&](const DFGNode& n, const std::string& reason) {
        ++report.skipped[{passName, n.kind(), reason}];
    };
    for (const auto& nodePtr : graph.nodes) {
        const DFGNode& n = *nodePtr;
        if (n.hasType()) {
            if (const std::string why = dfgNodeTypeShapeViolation(*n.type); !why.empty()) {
                report.disagreements.push_back({passName, n.kind(), n.debug_id, n.loc, "shape",
                                                "unsigned integer of its width (" + why + ")",
                                                describeDfgType(*n.type), &n});
            }
        }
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
                                            n.hasType() ? describeDfgType(*n.type) : "<untyped>", &n});
            continue;
        }
        const std::string expected = describeDfgType(*rule.type);
        const std::string actual = describeDfgType(*n.type);
        if (expected == actual) continue;
        report.disagreements.push_back({passName, n.kind(), n.debug_id, n.loc, "mismatch",
                                        expected, actual, &n});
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
                                    std::move(widths), n.loc, &n});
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
            case DFGOp::EQ: case DFGOp::LT: case DFGOp::LE: case DFGOp::GT: case DFGOp::GE:
            case DFGOp::SLT: case DFGOp::SLE: case DFGOp::SGT: case DFGOp::SGE: {
                if (in.size() != 2) break;
                const auto a = nodeWidth(in[0].node);
                const auto b = nodeWidth(in[1].node);
                if (!a || !b) break;
                const bool isCompare = isCompareDFGOp(n.kind());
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
        snap.push_back(n->hasType() ? std::optional<std::string>(describeDfgType(*n->type))
                                    : std::nullopt);
    }
    return snap;
}

void checkTypePropagationChanges(const DFG& graph, const DfgTypeSnapshot& before,
                                 const std::string& passName, const std::string& moduleName,
                                 DfgTypeCheckReport& report) {
    // Identity is the position in graph.nodes (creation order); nodes created by the pass are
    // appended and have no "before".
    if (graph.nodes.size() < before.size()) {
        throw CompilerError(std::format("[dfg-check] after {}: pass removed nodes ({} -> {})",
                                        passName, before.size(), graph.nodes.size()));
    }
    for (size_t i = 0; i < before.size(); ++i) {
        const DFGNode& n = *graph.nodes[i];
        const auto& was = before[i];
        const std::string after = n.hasType() ? describeDfgType(*n.type) : "<untyped>";
        if (!was) {
            report.offenders.push_back({passName, moduleName, n.kind(), n.debug_id,
                                        "untyped_at_type_propagation", "-> " + after, n.loc, &n});
        } else if (*was != after) {
            report.offenders.push_back({passName, moduleName, n.kind(), n.debug_id,
                                        "retyped_by_type_propagation",
                                        *was + " -> " + after, n.loc, &n});
        }
    }
}

void assertDfgContracts(const DFG& graph, const std::string& passName,
                        const std::string& moduleName, const DfgTypeSnapshot* typesBefore) {
    DfgTypeCheckReport report = checkDfgTypes(graph, passName);
    for (const auto& d : report.disagreements) {
        throw CompilerError(std::format(
            "[dfg-check] after {}: node {} violates the {} rule ({}): expected {}, actual {}",
            passName, d.node ? d.node->str() : std::string(to_string(d.op)), d.kind,
            d.kind == "rejected" ? "operands illegal" : "result type", d.expected, d.actual),
            d.node);
    }
    checkDfgOperandContracts(graph, passName, moduleName, report);
    if (typesBefore) checkTypePropagationChanges(graph, *typesBefore, passName, moduleName, report);
    for (const auto& o : report.offenders) {
        throw CompilerError(std::format(
            "[dfg-check] after {} (module {}): node {} breaks contract {} (widths {})", passName,
            moduleName, o.node ? o.node->str() : std::string(to_string(o.op)), o.rule,
            o.widths), o.node);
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
