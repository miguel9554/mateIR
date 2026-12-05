#include "mateir/dfg_eval.h"

#include <format>
#include <vector>

namespace mate {

namespace {

const Type& evaluableType(const DFGNode* node) {
    if (!node->type) {
        throw CompilerError(std::format(
            "evaluateDFGNode: node {} has no type", node->str()), node);
    }
    if (!isEvaluableBitVectorType(*node->type)) {
        throw CompilerError(std::format(
            "evaluateDFGNode: node {} type is not an evaluable bit vector", node->str()), node);
    }
    return *node->type;
}

BitVectorValue operand(const DFGNode* node, const DFGOperandValueFn& operandValue) {
    const Type& type = evaluableType(node);
    BitVectorValue value = operandValue(node);
    // DFG values are raw bits: the width must match; the sign label is not consulted.
    if (value.isAggregate() || value.width() != type.width) {
        throw CompilerError(std::format(
            "evaluateDFGNode: operand value for {} does not match its type", node->str()), node);
    }
    return value;
}

BitVectorValue bit(bool value) {
    return BitVectorValue::fromU64(value ? 1 : 0, 1, false);
}

// Equal-width contract (dfg_types checkDfgOperandContracts): the producer must
// already have made both operands the same width; nothing is extended here.
void requireEqualWidths(const DFGNode& node, const BitVectorValue& lhs,
                        const BitVectorValue& rhs) {
    if (lhs.width() != rhs.width()) {
        throw CompilerError(std::format(
            "[BUG] evaluateDFGNode: {} operand widths differ ({} vs {})",
            node.str(), lhs.width(), rhs.width()), &node);
    }
}

// Result of `node`'s own operation before the final resize to its type.
BitVectorValue evaluateOp(const DFGNode& node, const DFGOperandValueFn& operandValue) {
    auto value = [&](const DFGNode* n) { return operand(n, operandValue); };
    const DFGOp kind = node.kind();
    switch (kind) {
        case DFGOp::CONST:
            return constNodeValue(node);

        case DFGOp::INPUT:
        case DFGOp::X:
            throw CompilerError(std::format(
                "evaluateDFGNode: {} has no defining computation", node.str()), &node);

        case DFGOp::SIGNAL:
        case DFGOp::OUTPUT: {
            auto driver = node.driver();
            if (!driver) {
                throw CompilerError(std::format(
                    "evaluateDFGNode: driven node {} has no driver", node.str()), &node);
            }
            return value(driver->node);
        }

        case DFGOp::ADD:
        case DFGOp::SUB:
        case DFGOp::MUL: {
            const auto inputs = node.binaryInputs();
            const BitVectorValue lhs = value(inputs.lhs.node);
            const BitVectorValue rhs = value(inputs.rhs.node);
            requireEqualWidths(node, lhs, rhs);
            if (kind == DFGOp::ADD) return lhs.add(rhs);
            if (kind == DFGOp::SUB) return lhs.sub(rhs);
            return lhs.mul(rhs);
        }

        case DFGOp::EQ: {
            const auto inputs = node.binaryInputs();
            const BitVectorValue lhs = value(inputs.lhs.node);
            const BitVectorValue rhs = value(inputs.rhs.node);
            requireEqualWidths(node, lhs, rhs);
            return bit(lhs.eq(rhs));
        }

        case DFGOp::LT:
        case DFGOp::LE:
        case DFGOp::GT:
        case DFGOp::GE:
        case DFGOp::SLT:
        case DFGOp::SLE:
        case DFGOp::SGT:
        case DFGOp::SGE: {
            // The op alone picks the reading; operand node signs are not consulted.
            const auto inputs = node.binaryInputs();
            const BitVectorValue lhs = value(inputs.lhs.node);
            const BitVectorValue rhs = value(inputs.rhs.node);
            requireEqualWidths(node, lhs, rhs);
            const bool is_signed = kind == DFGOp::SLT || kind == DFGOp::SLE ||
                                   kind == DFGOp::SGT || kind == DFGOp::SGE;
            auto less = [&](const BitVectorValue& a, const BitVectorValue& b) {
                return is_signed ? a.signedLt(b) : a.unsignedLt(b);
            };
            if (kind == DFGOp::LT || kind == DFGOp::SLT) return bit(less(lhs, rhs));
            if (kind == DFGOp::LE || kind == DFGOp::SLE) return bit(less(lhs, rhs) || lhs.eq(rhs));
            if (kind == DFGOp::GT || kind == DFGOp::SGT) return bit(less(rhs, lhs));
            return bit(!less(lhs, rhs));
        }

        case DFGOp::SHL:
        case DFGOp::SHR:
        case DFGOp::ASR: {
            const auto inputs = node.binaryInputs();
            const BitVectorValue lhs = value(inputs.lhs.node);
            const uint64_t amount = value(inputs.rhs.node).lowU64();
            if (kind == DFGOp::SHL) return lhs.shl(amount);
            return lhs.shr(amount, kind == DFGOp::ASR);
        }

        case DFGOp::MUX: {
            // The arm whose key matches the selector's raw bits, else the default.
            const BitVectorValue selector = value(node.muxSelector().node);
            const DFGNode* selected = node.muxDataForValue(selector);
            if (!selected) {
                throw CompilerError(std::format(
                    "evaluateDFGNode: MUX {} has no arm and no default for selector value 'h{}",
                    node.str(), selector.toHexString()),
                    &node);
            }
            return value(selected);
        }

        case DFGOp::UNARY_NEGATE:
            return value(node.unaryInputs().operand.node).negated();
        case DFGOp::BITWISE_NOT:
            return value(node.unaryInputs().operand.node).bitwiseNot();

        case DFGOp::BITWISE_AND:
        case DFGOp::BITWISE_OR:
        case DFGOp::BITWISE_XOR:
        case DFGOp::BITWISE_XNOR: {
            const auto inputs = node.binaryInputs();
            const BitVectorValue lhs = value(inputs.lhs.node);
            const BitVectorValue rhs = value(inputs.rhs.node);
            requireEqualWidths(node, lhs, rhs);
            if (kind == DFGOp::BITWISE_AND) return lhs.bitwiseAnd(rhs);
            if (kind == DFGOp::BITWISE_OR) return lhs.bitwiseOr(rhs);
            if (kind == DFGOp::BITWISE_XOR) return lhs.bitwiseXor(rhs);
            return lhs.bitwiseXnor(rhs);
        }

        case DFGOp::REDUCTION_AND:
            return bit(value(node.unaryInputs().operand.node).reductionAnd());
        case DFGOp::REDUCTION_NAND:
            return bit(!value(node.unaryInputs().operand.node).reductionAnd());
        case DFGOp::REDUCTION_OR:
            return bit(value(node.unaryInputs().operand.node).reductionOr());
        case DFGOp::REDUCTION_NOR:
            return bit(!value(node.unaryInputs().operand.node).reductionOr());
        case DFGOp::REDUCTION_XOR:
            return bit(value(node.unaryInputs().operand.node).reductionXor());
        case DFGOp::REDUCTION_XNOR:
            return bit(!value(node.unaryInputs().operand.node).reductionXor());

        case DFGOp::SLICE: {
            // Result bit j = source bit indices[j], as an unsigned vector of
            // indices.size() bits (slice / gatherAffine / gatherBits).
            const DFGNode* source_node = node.sliceSource().node;
            const BitVectorValue source = value(source_node);
            const auto& indices = node.sliceIndices();
            BitVectorValue result = BitVectorValue::zero(static_cast<int>(indices.size()), false);
            for (size_t j = 0; j < indices.size(); ++j) {
                if (indices[j] < 0 || indices[j] >= source.width()) {
                    throw CompilerError(std::format(
                        "evaluateDFGNode: SLICE {} reads bit {} outside source width {}",
                        node.str(), indices[j], source.width()), &node);
                }
                result.setBit(static_cast<int>(j), source.getBit(static_cast<int>(indices[j])));
            }
            return result;
        }

        case DFGOp::CONCAT: {
            std::vector<BitVectorValue> parts;
            parts.reserve(node.concatParts().size());
            for (const auto& part : node.concatParts()) parts.push_back(value(part.node));
            return BitVectorValue::concat(parts);
        }
    }
    throw CompilerError(std::format("evaluateDFGNode: unhandled op in {}", node.str()), &node);
}

} // namespace

bool isEvaluableBitVectorType(const Type& type) {
    return type.width > 0 && type.unpacked_dims.empty() && !type.isStruct();
}

BitVectorValue constNodeValue(const DFGNode& node) {
    if (node.kind() != DFGOp::CONST) {
        throw CompilerError(std::format("constNodeValue: {} is not CONST", node.str()), &node);
    }
    evaluableType(&node);
    return node.constValue();
}

BitVectorValue evaluateDFGNode(const DFGNode& node, const DFGOperandValueFn& operandValue) {
    const Type& type = evaluableType(&node);
    BitVectorValue result = evaluateOp(node, operandValue);
    if (result.width() != type.width) {
        throw CompilerError(std::format(
            "[BUG] evaluateDFGNode: {} computes {} bits but its type is {} bits",
            node.str(), result.width(), type.width), &node);
    }
    // Same width: the result is raw (unsigned-labelled) bits; no bit changes.
    return result.resized(type.width, false);
}

} // namespace mate
