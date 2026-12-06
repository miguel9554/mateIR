#pragma once

#include "mateir/types.h"
#include "util/bit_vector_value.h"
#include "util/source_loc.h"

#include <algorithm>
#include <format>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <string>
#include <variant>

namespace mate {

enum class DFGOp {
    // Identity ops
    INPUT,      // Graph source boundary node (module inputs + flop .q leaves)
    OUTPUT,     // Graph sink boundary node (module outputs + flop .d leaves)
    SIGNAL,     // Internal signal (named placeholder)
    CONST,      // Constant value (data: int64_t)
    X,          // Unspecified value with a fixed simulation choice per node
    // Arithmetic ops
    ADD,
    SUB,
    MUL,
    UNARY_NEGATE,
    // Bit extraction / concatenation ops
    SLICE,      // Bit gather: in[0]=source; payload stores bit_indices —
                // result bit j = source bit bit_indices[j] (LSB-first,
                // repetition allowed). Contiguous ranges are the common
                // case; synthesis lowers any index pattern as wiring, and
                // codegen decomposes it (shift / strided loop / per-bit).
    CONCAT,     // Concatenation: in[0..N-1] = parts, MSB-first
    // MUX
    MUX,        // Keyed select: in[0]=sel, in[1..n]=arm data, in[n+1]=default (optional);
                // each arm holds disjoint (value, mask) keys (DFGMuxPayload)
    // Comparison ops
    EQ,         // Equal (==)
    LT,         // Less than (<), operands read as unsigned
    LE,         // Less or equal (<=), operands read as unsigned
    GT,         // Greater than (>), operands read as unsigned
    GE,         // Greater or equal (>=), operands read as unsigned
    SLT,        // Signed less than (<), operands read as two's complement
    SLE,        // Signed less or equal (<=)
    SGT,        // Signed greater than (>)
    SGE,        // Signed greater or equal (>=)
    // Shift ops
    SHL,        // Shift left (<< and <<<)
    SHR,        // Logical shift right (>>)
    ASR,        // Arithmetic shift right (>>>): always fills with the sign bit
    // Binary bitwise/logical ops
    BITWISE_NOT,
    BITWISE_AND,
    BITWISE_OR,
    BITWISE_XOR,
    BITWISE_XNOR,
    REDUCTION_AND,
    REDUCTION_NAND,
    REDUCTION_OR,
    REDUCTION_NOR,
    REDUCTION_XOR,
    REDUCTION_XNOR,
};

inline const char* to_string(DFGOp op) {
    switch (op) {
        case DFGOp::INPUT: return "INPUT";
        case DFGOp::OUTPUT: return "OUTPUT";
        case DFGOp::SIGNAL: return "SIGNAL";
        case DFGOp::CONST: return "CONST";
        case DFGOp::X: return "X";
        case DFGOp::SLICE: return "SLICE";
        case DFGOp::CONCAT: return "CONCAT";
        case DFGOp::ADD: return "ADD";
        case DFGOp::SUB: return "SUB";
        case DFGOp::MUL: return "MUL";
        case DFGOp::EQ: return "EQ";
        case DFGOp::LT: return "LT";
        case DFGOp::LE: return "LE";
        case DFGOp::GT: return "GT";
        case DFGOp::GE: return "GE";
        case DFGOp::SLT: return "SLT";
        case DFGOp::SLE: return "SLE";
        case DFGOp::SGT: return "SGT";
        case DFGOp::SGE: return "SGE";
        case DFGOp::SHL: return "SHL";
        case DFGOp::SHR: return "SHR";
        case DFGOp::ASR: return "ASR";
        case DFGOp::MUX: return "MUX";
        case DFGOp::UNARY_NEGATE: return "UNARY_NEGATE";
        case DFGOp::BITWISE_NOT: return "BITWISE_NOT";
        case DFGOp::BITWISE_AND:  return "BITWISE_AND";
        case DFGOp::BITWISE_OR:   return "BITWISE_OR";
        case DFGOp::BITWISE_XOR:  return "BITWISE_XOR";
        case DFGOp::BITWISE_XNOR: return "BITWISE_XNOR";
        case DFGOp::REDUCTION_AND: return "REDUCTION_AND";
        case DFGOp::REDUCTION_NAND: return "REDUCTION_NAND";
        case DFGOp::REDUCTION_OR: return "REDUCTION_OR";
        case DFGOp::REDUCTION_NOR: return "REDUCTION_NOR";
        case DFGOp::REDUCTION_XOR: return "REDUCTION_XOR";
        case DFGOp::REDUCTION_XNOR: return "REDUCTION_XNOR";
    }
    return "UNKNOWN";
}

// Returns the expected number of inputs for a given op.
// -1 means variable (validated separately).
inline int expectedInputs(DFGOp op) {
    switch (op) {
        case DFGOp::INPUT:  return 0;
        case DFGOp::CONST:  return 0;
        case DFGOp::X:      return 0;
        // OUTPUT: 0 (undriven) or 1 (driven) — validated separately
        case DFGOp::OUTPUT: return -1;
        // SIGNAL: 0 (undriven during construction) or 1 (driven) — validated separately
        case DFGOp::SIGNAL: return -1;
        // MUX: variable input count, validated separately
        case DFGOp::MUX:    return -1;

        case DFGOp::SLICE:  return 1;
        case DFGOp::CONCAT: return -1; // variable
        case DFGOp::ADD:    return 2;
        case DFGOp::SUB:    return 2;
        case DFGOp::MUL:    return 2;
        case DFGOp::EQ:     return 2;
        case DFGOp::LT:     return 2;
        case DFGOp::LE:     return 2;
        case DFGOp::GT:     return 2;
        case DFGOp::GE:     return 2;
        case DFGOp::SLT:    return 2;
        case DFGOp::SLE:    return 2;
        case DFGOp::SGT:    return 2;
        case DFGOp::SGE:    return 2;
        case DFGOp::SHL:    return 2;
        case DFGOp::SHR:    return 2;
        case DFGOp::ASR:    return 2;

        case DFGOp::UNARY_NEGATE:    return 1;
        case DFGOp::BITWISE_NOT:     return 1;
        case DFGOp::BITWISE_AND:  return 2;
        case DFGOp::BITWISE_OR:   return 2;
        case DFGOp::BITWISE_XOR:  return 2;
        case DFGOp::BITWISE_XNOR: return 2;
        case DFGOp::REDUCTION_AND:   return 1;
        case DFGOp::REDUCTION_NAND:  return 1;
        case DFGOp::REDUCTION_OR:    return 1;
        case DFGOp::REDUCTION_NOR:   return 1;
        case DFGOp::REDUCTION_XOR:   return 1;
        case DFGOp::REDUCTION_XNOR:  return 1;
    }
    return -1;
}

} // namespace mate

template<>
struct std::formatter<mate::DFGOp> : std::formatter<const char*> {
    auto format(mate::DFGOp op, std::format_context& ctx) const {
        return std::formatter<const char*>::format(mate::to_string(op), ctx);
    }
};

namespace mate {

struct DFGNode; // forward declare

// A DFG node's type is the width of its value, an unsigned integer: no sign, packed dims, enum or
// struct. Signedness lives in ops (SLT.., ASR, SLICE repeating the MSB) and in Module types.
inline Type dfgWidthType(int width) { return Type::makeInteger(width, false); }
inline Type dfgWidthType(const Type& type) { return dfgWidthType(type.width); }
struct DFG;     // forward declare
struct DFGTraversal; // forward declare
struct MateIRJsonReader; // ir_json.cpp: rebuilds nodes, debug ids and name maps from a file

struct DFGOutput {
    DFGNode* node;
    int port = 0;
    DFGOutput(DFGNode* n, int p = 0) : node(n), port(p) {
        if (!n) throw CompilerError("DFGOutput: null node");
        if (p < 0) throw CompilerError("DFGOutput: negative port");
    }
};

// One MUX match key: matches iff (sel & mask) == value. Raw bit patterns at
// the selector's width (no sign). mask all-ones = exact value; value & ~mask
// must be 0.
struct DFGMuxKey {
    BitVectorValue value;
    BitVectorValue mask;

    static DFGMuxKey exact(const BitVectorValue& value) {
        const BitVectorValue bits = value.resized(value.width(), false);
        return {bits, BitVectorValue::ones(bits.width(), false)};
    }
    int width() const { return value.width(); }
    bool isExact() const { return mask.reductionAnd(); }
    // A selector wider than the key must have zero bits above the key width;
    // anything else is a width mismatch the caller should have caught.
    bool matches(const BitVectorValue& selector) const {
        if (selector.width() > width() && selector.shr(static_cast<uint64_t>(width()), false).reductionOr()) {
            throw CompilerError(std::format(
                "[BUG] MUX key match: selector 'h{} has bits above the {}-bit key width",
                selector.toHexString(), width()));
        }
        return selector.resized(width(), false).bitwiseAnd(mask).eq(value);
    }
    bool operator==(const DFGMuxKey& other) const {
        return width() == other.width() && value.eq(other.value) && mask.eq(other.mask);
    }
    // "'h<value>" for an exact key, "'h<value>/'h<mask>" otherwise.
    std::string str() const {
        if (isExact()) return "'h" + value.toHexString();
        return "'h" + value.toHexString() + "/'h" + mask.toHexString();
    }
};

// A MUX arm: the data selected when any of its keys matches. keys is non-empty.
struct DFGMuxArm {
    std::vector<DFGMuxKey> keys;
    DFGOutput data;
};

struct DFGInputPayload {};
struct DFGOutputPayload { std::optional<DFGOutput> driver; };
struct DFGSignalPayload { std::optional<DFGOutput> driver; };
// CONST raw bits, at least 64 wide, zero-extended (an int64 keeps its two's-complement pattern).
// constValue() reads them at the node's width, truncated or zero-extended; the DFG has no sign,
// so a signed extension is an explicit op (SLICE repeating the MSB).
struct DFGConstPayload {
    BitVectorValue bits;

    static DFGConstPayload of(int64_t value) {
        return {BitVectorValue::fromI64(value, 64, false)};
    }
    static DFGConstPayload of(const BitVectorValue& value) {
        if (value.isAggregate()) throw CompilerError("CONST payload cannot be an aggregate");
        const int width = std::max(64, value.width());
        return {value.resized(width, false)};
    }
};
struct DFGXPayload {};
struct DFGUnaryPayload { DFGOp op; DFGOutput operand; };
struct DFGBinaryPayload { DFGOp op; DFGOutput lhs; DFGOutput rhs; };
// SLICE: result bit j = source bit bit_indices[j] (0-based from LSB,
// repetition allowed). The result is unsigned, indices.size() bits wide.
struct DFGSlicePayload { DFGOutput source; std::vector<int64_t> bit_indices; };
struct DFGConcatPayload { std::vector<DFGOutput> parts; };
// MUX: the data of the one arm with a matching key, else default_data.
// Arms are order-free: all keys are pairwise disjoint (also within an arm).
// default_data is absent iff the keys cover every selector value.
// Inputs: [0]=selector, [1+i]=arm i, [1+n]=default (if present).
struct DFGMuxPayload {
    DFGOutput selector;
    std::vector<DFGMuxArm> arms;
    std::optional<DFGOutput> default_data;
};

// Throws a CompilerError (located at `where` when given) unless `payload`
// satisfies the MUX invariants: at least 2 data inputs (arms + default), each
// arm at least one key, every key of one width w > 0 with value & ~mask == 0,
// keys pairwise disjoint (within an arm too), and with no default the keys
// cover every selector value: sum of 2^(w - popcount(mask)) == 2^w.
void validateMuxPayload(const DFGMuxPayload& payload, const DFGNode* where,
                        const std::optional<SourceLoc>& loc = std::nullopt);

// Most keys one MUX built from a case (or a vectorize refinement) may hold;
// more is a located resource-limit error.
inline constexpr size_t kMuxKeyBudget = size_t{1} << 16;

// Masked-key algebra over keys of one width.
// Canonical key order: by value, then by mask.
bool muxKeyLess(const DFGMuxKey& a, const DFGMuxKey& b);
// Some value matches both keys: (v1 ^ v2) & m1 & m2 == 0.
bool muxKeysOverlap(const DFGMuxKey& a, const DFGMuxKey& b);
// The values matching both keys; requires muxKeysOverlap(a, b).
DFGMuxKey muxKeyIntersect(const DFGMuxKey& a, const DFGMuxKey& b);
// Appends to `out` disjoint keys whose union is j minus i (at most
// popcount(m_i & ~m_j) keys; j itself when the keys do not overlap).
void muxKeySubtract(const DFGMuxKey& j, const DFGMuxKey& i, std::vector<DFGMuxKey>& out);
// Number of selector values the key matches, 2^(w - popcount(mask)), as a
// (w + 1)-bit unsigned value.
BitVectorValue muxKeyValueCount(const DFGMuxKey& key);

// Case (1'b1) branch keys over an n-bit selector whose bit i is branch i's
// match. Priority (first match): bit i set, bits below it clear. Exactly
// one-hot (unique): bit i set, every other bit clear.
DFGMuxKey muxPriorityOneHotKey(int branch, int width);
DFGMuxKey muxExactOneHotKey(int branch, int width);

// A growing set of pairwise-disjoint keys of one width. claim(key) returns
// the part of `key` no earlier claim covers, as disjoint keys, and adds it to
// the set (first claim wins). The running key count is checked as each piece
// is produced: more than `budget` keys throws `what` at `loc` before the full
// remainder exists.
class MuxKeyClaims {
public:
    MuxKeyClaims(int width, size_t budget, std::optional<SourceLoc> loc, std::string what);
    std::vector<DFGMuxKey> claim(const DFGMuxKey& key);
    // The part of `key` not claimed yet, without claiming it.
    std::vector<DFGMuxKey> unclaimed(const DFGMuxKey& key) const;
    size_t size() const { return exact_.size() + masked_.size(); }
    // The claimed keys cover every selector value.
    bool coversAll() const;

private:
    void checkBudget(size_t pending) const;

    int width_;
    size_t budget_;
    std::optional<SourceLoc> loc_;
    std::string what_;
    std::vector<DFGMuxKey> exact_;
    std::unordered_set<std::string> exactValues_;
    std::vector<DFGMuxKey> masked_;
    BitVectorValue covered_;
};

struct DFGUnaryInputs {
    DFGOutput operand;
};

struct DFGBinaryInputs {
    DFGOutput lhs;
    DFGOutput rhs;
};

using DFGPayload = std::variant<
    DFGInputPayload,
    DFGOutputPayload,
    DFGSignalPayload,
    DFGConstPayload,
    DFGXPayload,
    DFGUnaryPayload,
    DFGBinaryPayload,
    DFGSlicePayload,
    DFGConcatPayload,
    DFGMuxPayload
>;

inline bool isUnaryDFGOp(DFGOp op) {
    switch (op) {
        case DFGOp::UNARY_NEGATE:
        case DFGOp::BITWISE_NOT:
        case DFGOp::REDUCTION_AND:
        case DFGOp::REDUCTION_NAND:
        case DFGOp::REDUCTION_OR:
        case DFGOp::REDUCTION_NOR:
        case DFGOp::REDUCTION_XOR:
        case DFGOp::REDUCTION_XNOR:
            return true;
        default:
            return false;
    }
}

// Equality and the six ordering compares (unsigned LT..GE, signed SLT..SGE).
inline bool isCompareDFGOp(DFGOp op) {
    switch (op) {
        case DFGOp::EQ:
        case DFGOp::LT: case DFGOp::LE: case DFGOp::GT: case DFGOp::GE:
        case DFGOp::SLT: case DFGOp::SLE: case DFGOp::SGT: case DFGOp::SGE:
            return true;
        default:
            return false;
    }
}

inline bool isBinaryDFGOp(DFGOp op) {
    switch (op) {
        case DFGOp::ADD:
        case DFGOp::SUB:
        case DFGOp::MUL:
        case DFGOp::EQ:
        case DFGOp::LT:
        case DFGOp::LE:
        case DFGOp::GT:
        case DFGOp::GE:
        case DFGOp::SLT:
        case DFGOp::SLE:
        case DFGOp::SGT:
        case DFGOp::SGE:
        case DFGOp::SHL:
        case DFGOp::SHR:
        case DFGOp::ASR:
        case DFGOp::BITWISE_AND:
        case DFGOp::BITWISE_OR:
        case DFGOp::BITWISE_XOR:
        case DFGOp::BITWISE_XNOR:
            return true;
        default:
            return false;
    }
};

struct DFGNode {
    uint64_t debug_id = 0;
    std::string name;  // Optional name (empty = anonymous)

    // Hierarchical path set during DFG inlining (empty = top-level node).
    // For inlined sub-module nodes: "inst" or "inst.subinst"
    std::string instance_path;

    // Width-only type (dfgWidthType): unsigned, no dims/enum/struct. Set at construction by the
    // creator; operator nodes get it from the forward rule (dfg_types.cpp).
    std::optional<Type> type;

    // Source location in the original Verilog (set during elaboration)
    std::optional<SourceLoc> loc;

private:
    DFGPayload payload_;
    mutable std::vector<DFGOutput> input_cache_;

public:
    struct ConstructionKey {
    private:
        friend struct DFG;
        ConstructionKey() = default;
    };

    bool hasType() const { return type.has_value(); }

    std::string debugName() const {
        if (instance_path.empty()) return name;
        if (name.empty()) return instance_path;
        return instance_path + "." + name;
    }

    DFGOp kind() const {
        if (std::holds_alternative<DFGInputPayload>(payload_)) return DFGOp::INPUT;
        if (std::holds_alternative<DFGOutputPayload>(payload_)) return DFGOp::OUTPUT;
        if (std::holds_alternative<DFGSignalPayload>(payload_)) return DFGOp::SIGNAL;
        if (std::holds_alternative<DFGConstPayload>(payload_)) return DFGOp::CONST;
        if (std::holds_alternative<DFGXPayload>(payload_)) return DFGOp::X;
        if (auto* p = std::get_if<DFGUnaryPayload>(&payload_)) return p->op;
        if (auto* p = std::get_if<DFGBinaryPayload>(&payload_)) return p->op;
        if (std::holds_alternative<DFGSlicePayload>(payload_)) return DFGOp::SLICE;
        if (std::holds_alternative<DFGConcatPayload>(payload_)) return DFGOp::CONCAT;
        if (std::holds_alternative<DFGMuxPayload>(payload_)) return DFGOp::MUX;
        throw CompilerError("DFGNode: invalid payload", this);
    }

    DFGOp opValue() const { return kind(); }

private:
    const std::vector<DFGOutput>& rawInputs() const {
        input_cache_.clear();
        if (auto* p = std::get_if<DFGOutputPayload>(&payload_)) {
            if (p->driver) input_cache_.push_back(*p->driver);
        } else if (auto* p = std::get_if<DFGSignalPayload>(&payload_)) {
            if (p->driver) input_cache_.push_back(*p->driver);
        } else if (auto* p = std::get_if<DFGUnaryPayload>(&payload_)) {
            input_cache_.push_back(p->operand);
        } else if (auto* p = std::get_if<DFGBinaryPayload>(&payload_)) {
            input_cache_.push_back(p->lhs);
            input_cache_.push_back(p->rhs);
        } else if (auto* p = std::get_if<DFGSlicePayload>(&payload_)) {
            input_cache_.push_back(p->source);
        } else if (auto* p = std::get_if<DFGConcatPayload>(&payload_)) {
            input_cache_ = p->parts;
        } else if (auto* p = std::get_if<DFGMuxPayload>(&payload_)) {
            input_cache_.push_back(p->selector);
            for (const auto& arm : p->arms) input_cache_.push_back(arm.data);
            if (p->default_data) input_cache_.push_back(*p->default_data);
        }
        return input_cache_;
    }

    friend struct DFG;
    friend struct DFGTraversal;
    friend struct MateIRJsonReader;

public:
    std::optional<DFGOutput> driver() const {
        if (const auto* p = std::get_if<DFGOutputPayload>(&payload_)) return p->driver;
        if (const auto* p = std::get_if<DFGSignalPayload>(&payload_)) return p->driver;
        throw CompilerError(std::format("driver: {} is not OUTPUT or SIGNAL", str()), this);
    }

    DFGUnaryInputs unaryInputs() const {
        const auto& p = std::get<DFGUnaryPayload>(payload_);
        return {p.operand};
    }

    DFGBinaryInputs binaryInputs() const {
        const auto& p = std::get<DFGBinaryPayload>(payload_);
        return {p.lhs, p.rhs};
    }

    DFGOutput sliceSource() const {
        return std::get<DFGSlicePayload>(payload_).source;
    }

    const std::vector<int64_t>& sliceIndices() const {
        return std::get<DFGSlicePayload>(payload_).bit_indices;
    }

    // True when the slice reads a contiguous ascending bit range
    // [indices.front() .. indices.back()].
    bool sliceIsContiguous() const {
        const auto& indices = sliceIndices();
        for (size_t j = 1; j < indices.size(); ++j) {
            if (indices[j] != indices[j - 1] + 1) return false;
        }
        return true;
    }

    const std::vector<DFGOutput>& concatParts() const {
        return std::get<DFGConcatPayload>(payload_).parts;
    }

    // The constant's raw bits at this node's width (stored bits truncated or zero-extended to
    // type->width, unsigned); the stored bits when the node is untyped. Callers that need a
    // plain integer use constValue().toInt64(context), which throws when it does not fit.
    BitVectorValue constValue() const {
        const auto& bits = std::get<DFGConstPayload>(payload_).bits;
        if (!type || type->width <= 0) return bits;
        return bits.resized(type->width, false);
    }

    // The CONST payload's raw stored bits (>= 64 wide, zero-extended), not narrowed to the node's
    // width like constValue(). Used by serialization, which must keep the payload exactly.
    const BitVectorValue& constBits() const { return std::get<DFGConstPayload>(payload_).bits; }

    int num_outputs() const { return 1; }

    DFGOutput output(int port = 0) { return {this, port}; }

    bool isMux() const { return opValue() == DFGOp::MUX; }
    const DFGMuxPayload& muxPayload() const { return std::get<DFGMuxPayload>(payload_); }
    DFGOutput muxSelector() const { return muxPayload().selector; }
    size_t muxArmCount() const { return muxPayload().arms.size(); }
    DFGOutput muxArmData(size_t index) const { return muxPayload().arms.at(index).data; }
    const std::vector<DFGMuxKey>& muxArmKeys(size_t index) const {
        return muxPayload().arms.at(index).keys;
    }
    // The default ("others") data, nullptr when the keys cover every value.
    DFGNode* muxDefault() const {
        const auto& p = muxPayload();
        return p.default_data ? p.default_data->node : nullptr;
    }
    // Data inputs: the arms, then the default when present.
    size_t muxDataCount() const { return muxArmCount() + (muxDefault() ? 1 : 0); }
    // Width of the keys (all keys share one width, see validateMuxPayload).
    int muxKeyWidth() const { return muxArmKeys(0).at(0).width(); }

    // Index of the arm with a key matching `selector` (read as a raw pattern
    // at the key width), or -1 when none matches (the default is selected).
    int muxSelectIndex(const BitVectorValue& selector) const {
        const auto& arms = muxPayload().arms;
        for (size_t i = 0; i < arms.size(); ++i) {
            for (const auto& key : arms[i].keys) {
                if (key.matches(selector)) return static_cast<int>(i);
            }
        }
        return -1;
    }

    // The data selected for `selector`: the matching arm, else the default;
    // nullptr when neither exists.
    DFGNode* muxDataForValue(const BitVectorValue& selector) const {
        const int index = muxSelectIndex(selector);
        return index >= 0 ? muxArmData(static_cast<size_t>(index)).node : muxDefault();
    }
    DFGNode* muxDataForValue(uint64_t selector) const {
        const int width = muxKeyWidth();
        if (width < 64 && selector >> width != 0) {
            throw CompilerError(std::format(
                "muxDataForValue: value {} does not fit the {}-bit keys of {}", selector, width, str()),
                this);
        }
        return muxDataForValue(BitVectorValue::fromU64(selector, 64, false));
    }

    // Arms in a canonical order independent of construction order: keys
    // sorted within each arm, arms sorted by their smallest key (disjoint
    // keys make that a total order).
    std::vector<DFGMuxArm> canonicalMuxArms() const;

    void setMuxSelector(DFGOutput sel) {
        std::get<DFGMuxPayload>(payload_).selector = sel;
    }

    // Swap only the data of data slots a and b (slot i < muxArmCount() is
    // arm i, slot muxArmCount() is the default); the keys stay in place.
    // Use this when inverting the selector (e.g. MUX(!s,...) -> MUX(s,...)).
    void swapMuxData(size_t a, size_t b) {
        auto& p = std::get<DFGMuxPayload>(payload_);
        auto slot = [&](size_t i) -> DFGOutput& {
            if (i < p.arms.size()) return p.arms[i].data;
            if (i == p.arms.size() && p.default_data) return *p.default_data;
            throw CompilerError(std::format("swapMuxData: slot {} out of range", i), this);
        };
        std::swap(slot(a), slot(b));
    }

    // A 1-bit selector with exactly 2 data inputs, in any shape: one arm plus
    // a default, or two exact arms {0} and {1}. Read the data through
    // muxDataForValue(0/1), never by position.
    bool isBinaryMux() const {
        if (opValue() != DFGOp::MUX || muxDataCount() != 2) return false;
        const DFGNode* sel = muxSelector().node;
        if (sel->type && sel->type->width != 1) return false;
        return muxKeyWidth() == 1;
    }

    DFGNode(ConstructionKey, DFGPayload payload) : payload_(std::move(payload)) {}
    DFGNode(ConstructionKey, DFGPayload payload, std::string nodeName)
        : name(std::move(nodeName)), payload_(std::move(payload)) {}

    void setDriver(DFGOutput driver) {
        if (auto* p = std::get_if<DFGOutputPayload>(&payload_)) {
            p->driver = driver;
            return;
        }
        if (auto* p = std::get_if<DFGSignalPayload>(&payload_)) {
            p->driver = driver;
            return;
        }
        throw CompilerError(std::format("setDriver: target {} is not OUTPUT or SIGNAL", str()), this);
    }

    void clearDriver() {
        if (auto* p = std::get_if<DFGOutputPayload>(&payload_)) {
            p->driver.reset();
            return;
        }
        if (auto* p = std::get_if<DFGSignalPayload>(&payload_)) {
            p->driver.reset();
            return;
        }
        throw CompilerError(std::format("clearDriver: target {} is not OUTPUT or SIGNAL", str()), this);
    }

    void rewriteToConst(const BitVectorValue& value) {
        payload_ = DFGConstPayload::of(value);
        name.clear();
    }

    void rewriteToUnary(DFGOp newOp, DFGOutput operand) {
        if (!isUnaryDFGOp(newOp)) throw CompilerError("rewriteToUnary: op is not unary", this);
        payload_ = DFGUnaryPayload{newOp, operand};
    }

    void rewriteToBinary(DFGOp newOp, DFGOutput lhs, DFGOutput rhs) {
        if (!isBinaryDFGOp(newOp)) throw CompilerError("rewriteToBinary: op is not binary", this);
        payload_ = DFGBinaryPayload{newOp, lhs, rhs};
    }

    void replaceInputAt(size_t index, DFGOutput replacement) {
        if (auto* p = std::get_if<DFGOutputPayload>(&payload_)) {
            if (index != 0 || !p->driver) throw CompilerError("replaceInputAt: OUTPUT index out of range", this);
            p->driver = replacement; return;
        }
        if (auto* p = std::get_if<DFGSignalPayload>(&payload_)) {
            if (index != 0 || !p->driver) throw CompilerError("replaceInputAt: SIGNAL index out of range", this);
            p->driver = replacement; return;
        }
        if (auto* p = std::get_if<DFGUnaryPayload>(&payload_)) {
            if (index != 0) throw CompilerError("replaceInputAt: unary index out of range", this);
            p->operand = replacement; return;
        }
        if (auto* p = std::get_if<DFGBinaryPayload>(&payload_)) {
            if (index == 0) p->lhs = replacement;
            else if (index == 1) p->rhs = replacement;
            else throw CompilerError("replaceInputAt: binary index out of range", this);
            return;
        }
        if (auto* p = std::get_if<DFGSlicePayload>(&payload_)) {
            if (index != 0) throw CompilerError("replaceInputAt: SLICE index out of range", this);
            p->source = replacement;
            return;
        }
        if (auto* p = std::get_if<DFGConcatPayload>(&payload_)) {
            p->parts.at(index) = replacement; return;
        }
        if (auto* p = std::get_if<DFGMuxPayload>(&payload_)) {
            if (index == 0) p->selector = replacement;
            else if (index - 1 < p->arms.size()) p->arms[index - 1].data = replacement;
            else if (index - 1 == p->arms.size() && p->default_data) p->default_data = replacement;
            else throw CompilerError("replaceInputAt: MUX index out of range", this);
            return;
        }
        throw CompilerError("replaceInputAt: node has no inputs", this);
    }

    void replaceInputNode(DFGNode* oldNode, DFGOutput replacement) {
        const auto snapshot = rawInputs();
        for (size_t i = 0; i < snapshot.size(); ++i) {
            if (snapshot[i].node == oldNode) replaceInputAt(i, replacement);
        }
    }

    void setConcatParts(const std::vector<DFGOutput>& parts) {
        payload_ = DFGConcatPayload{parts};
    }

    void appendConcatPart(DFGOutput part) {
        std::get<DFGConcatPayload>(payload_).parts.push_back(part);
    }

    std::string str() const {
        std::string result = to_string(opValue());
        if (!instance_path.empty()) result += "@" + instance_path;
        if (!name.empty()) result += "(" + name + ")";
        if (opValue() == DFGOp::CONST) result += "['h" + constValue().toHexString() + "]";
        result += "#" + std::to_string(debug_id);
        return result;
    }
};

inline std::string dfgInputRole(const DFGNode& node, size_t index) {
    switch (node.kind()) {
        case DFGOp::MUX:
            if (index == 0) return "selector";
            if (index - 1 < node.muxArmCount()) return "arm[" + std::to_string(index - 1) + "]";
            if (index - 1 == node.muxArmCount() && node.muxDefault()) return "default";
            break;
        case DFGOp::SLICE:
            if (index == 0) return "source";
            break;
        case DFGOp::CONCAT:
            return "part[" + std::to_string(index) + "]";
        default:
            break;
    }
    return std::to_string(index);
}

// Short edge label for MUX input `index` (dot, debug dumps): "sel", "dflt",
// "k=<key>" for a single-key arm, else "a[i]".
inline std::string dfgMuxEdgeLabel(const DFGNode& node, size_t index) {
    if (index == 0) return "sel";
    if (index - 1 < node.muxArmCount()) {
        const auto& keys = node.muxArmKeys(index - 1);
        if (keys.size() == 1) return "k=" + keys.front().str();
        return "a[" + std::to_string(index - 1) + "]";
    }
    if (index - 1 == node.muxArmCount() && node.muxDefault()) return "dflt";
    return "";
}

// Affine view of a slice's index pattern: lane i, bit j reads source bit
// offset + stride*i + j, for lane_count lanes of lane_width bits each.
// A contiguous range is the lane_count == 1 case. Backends use this to pick
// an efficient lowering (shift for contiguous, strided loop for lanes,
// per-bit gather otherwise); synthesis treats any pattern as wiring.
struct SliceAffinePattern {
    int64_t offset = 0;
    int64_t stride = 1;
    int64_t lane_width = 1;
    int64_t lane_count = 1;
};

inline std::optional<SliceAffinePattern> sliceAffinePattern(
        const std::vector<int64_t>& indices) {
    if (indices.empty()) return std::nullopt;
    // Lane width: length of the first consecutive ascending run.
    size_t lane_width = 1;
    while (lane_width < indices.size() &&
           indices[lane_width] == indices[lane_width - 1] + 1) {
        ++lane_width;
    }
    if (indices.size() % lane_width != 0) return std::nullopt;
    const size_t lane_count = indices.size() / lane_width;
    const int64_t stride =
        lane_count > 1 ? indices[lane_width] - indices[0] : static_cast<int64_t>(lane_width);
    if (stride < 1) return std::nullopt;
    for (size_t i = 0; i < lane_count; ++i) {
        for (size_t j = 0; j < lane_width; ++j) {
            if (indices[i * lane_width + j] !=
                indices[0] + stride * static_cast<int64_t>(i) + static_cast<int64_t>(j)) {
                return std::nullopt;
            }
        }
    }
    return SliceAffinePattern{
        .offset = indices[0],
        .stride = stride,
        .lane_width = static_cast<int64_t>(lane_width),
        .lane_count = static_cast<int64_t>(lane_count),
    };
}

struct DFGTraversal {
    template<typename Fn>
    static void forEachInput(const DFGNode* node, Fn&& fn) {
        const auto& inputs = node->rawInputs();
        for (size_t i = 0; i < inputs.size(); ++i) {
            fn(i, inputs[i]);
        }
    }

    static bool hasInputs(const DFGNode* node) {
        return !node->rawInputs().empty();
    }

};

inline CompilerError::CompilerError(const std::string& msg, const DFGNode* node)
    : std::runtime_error(node && node->loc ? node->loc->str() + ": " + msg : msg),
      loc(node ? node->loc : std::nullopt),
      errorNode(node) {}

} // namespace mate

template<>
struct std::formatter<mate::DFGNode> : std::formatter<std::string> {
    auto format(const mate::DFGNode& node, std::format_context& ctx) const {
        return std::formatter<std::string>::format(node.str(), ctx);
    }
};

template<>
struct std::formatter<mate::DFGNode*> : std::formatter<std::string> {
    auto format(const mate::DFGNode* node, std::format_context& ctx) const {
        if (!node) return std::formatter<std::string>::format("null", ctx);
        return std::formatter<std::string>::format(node->str(), ctx);
    }
};

namespace mate {

// Build-time type for a freshly created operator node (dfg_types.cpp): the forward rule's
// result when it derives one from the already-typed operands, nullopt otherwise (the creator
// then authors the type itself).
std::optional<Type> dfgBuildTimeType(const DFGNode& node);

struct DFG {
    std::vector<std::unique_ptr<DFGNode>> nodes;

    // Graph-boundary lookup (nullptr if absent)
    DFGNode* getGraphInput(const std::string& instance_path, const std::string& name) const {
        auto it = inputs.find(nodeKey(instance_path, name)); return it != inputs.end() ? it->second : nullptr;
    }
    DFGNode* getGraphOutput(const std::string& instance_path, const std::string& name) const {
        auto it = outputs.find(nodeKey(instance_path, name)); return it != outputs.end() ? it->second : nullptr;
    }
    bool hasGraphInput(const std::string& instance_path, const std::string& name) const {
        return inputs.count(nodeKey(instance_path, name)) > 0;
    }
    bool hasGraphOutput(const std::string& instance_path, const std::string& name) const {
        return outputs.count(nodeKey(instance_path, name)) > 0;
    }
    template<typename Fn>
    void forEachGraphInput(Fn&& fn) const {
        for (const auto& [key, node] : inputs) fn(key, node);
    }
    template<typename Fn>
    void forEachGraphOutput(Fn&& fn) const {
        for (const auto& [key, node] : outputs) fn(key, node);
    }

    const std::map<std::string, DFGNode*>& getConstantsMap() const { return constants; }

    // Create a GraphOutput placeholder node with no driver yet.
    DFGNode* createGraphOutput(const std::string& instance_path, const std::string& name) {
        auto n = makeNode(DFGOutputPayload{}, name);
        n->instance_path = instance_path;
        nodes.push_back(std::move(n));
        auto result = outputs.insert({nodeKey(instance_path, name), nodes.back().get()});
        if (!result.second) {
            throw CompilerError(std::format("Output {} already exists", name));
        }
        return nodes.back().get();
    }
    // Create an anonymous SIGNAL placeholder node with no driver.
    // Not inserted in named maps, so it is not rooted by DCE.
    DFGNode* placeholderSignal(const std::string& instance_path = "") {
        auto n = makeNode(DFGSignalPayload{}, "");
        n->instance_path = instance_path;
        nodes.push_back(std::move(n));
        return nodes.back().get();
    }

    // Update all internal map pointers from oldNode to newNode (used by constant_fold / condition_normalization)
    void replaceNodeInMaps(DFGNode* oldNode, DFGNode* newNode) {
        for (auto& [k, v] : constants) if (v == oldNode) v = newNode;
        for (auto& [k, v] : inputs)    if (v == oldNode) v = newNode;
        for (auto& [k, v] : outputs)   if (v == oldNode) v = newNode;
    }

    // Redirect all consumers of oldNode to replacement, and update named maps.
    void redirectConsumers(DFGNode* oldNode, DFGOutput replacement) {
        for (auto& node : nodes) {
            node->replaceInputNode(oldNode, replacement);
        }
        replaceNodeInMaps(oldNode, replacement.node);
    }

    void redirectConsumers(DFGNode* oldNode, DFGNode* newNode) {
        redirectConsumers(oldNode, DFGOutput(newNode));
    }

    // Adopt an existing node into the graph-input map (for DFG inlining).
    // The node must already be in this DFG's nodes vector.
    // Map key is computed from node->instance_path + node->name.
    void adoptGraphInput(DFGNode* node) {
        inputs[nodeKey(node->instance_path, node->name)] = node;
    }

    // Adopt an existing node into the graph-output map (for DFG inlining).
    // The node must already be in this DFG's nodes vector.
    // Map key is computed from node->instance_path + node->name.
    void adoptGraphOutput(DFGNode* node) {
        outputs[nodeKey(node->instance_path, node->name)] = node;
    }

    // The debug_id the next created node gets (serialized with the graph).
    uint64_t nextDebugId() const { return next_debug_id_; }

    // Positions in `nodes` are the stable node identity: debug_id restarts per
    // DFG and survives inlining, so it is not unique in a flattened graph, and
    // addresses depend on allocation. `nodes` order is creation order.
    std::unordered_map<const DFGNode*, size_t> nodePositions() const {
        std::unordered_map<const DFGNode*, size_t> position;
        position.reserve(nodes.size());
        for (size_t i = 0; i < nodes.size(); ++i) position.emplace(nodes[i].get(), i);
        return position;
    }

    // Roots in an address-ordered set, returned in creation order. Throws if a
    // root is not owned by this graph.
    std::vector<DFGNode*> sortedByCreationOrder(const std::unordered_set<DFGNode*>& roots) const {
        const auto position = nodePositions();
        std::vector<std::pair<size_t, DFGNode*>> keyed;
        keyed.reserve(roots.size());
        for (DFGNode* node : roots) {
            if (!node) continue;
            auto it = position.find(node);
            if (it == position.end()) {
                throw CompilerError("DFG::sortedByCreationOrder: root is not a node of this graph");
            }
            keyed.emplace_back(it->second, node);
        }
        std::sort(keyed.begin(), keyed.end());
        std::vector<DFGNode*> result;
        result.reserve(keyed.size());
        for (auto& [_, node] : keyed) result.push_back(node);
        return result;
    }

    // Remove map entries whose node is not in the alive set (used by DCE)
    void pruneByAliveSet(const std::unordered_set<DFGNode*>& alive) {
        std::erase_if(constants, [&alive](const auto& kv) { return !alive.count(kv.second); });
        std::erase_if(inputs,    [&alive](const auto& kv) { return !alive.count(kv.second); });
        std::erase_if(outputs,   [&alive](const auto& kv) { return !alive.count(kv.second); });
    }

private:
    friend struct MateIRJsonReader;

    template<typename... Args>
    std::unique_ptr<DFGNode> makeNode(Args&&... args) {
        auto node = std::make_unique<DFGNode>(DFGNode::ConstructionKey{}, std::forward<Args>(args)...);
        node->debug_id = next_debug_id_++;
        return node;
    }

    static std::string nodeKey(const std::string& ip, const std::string& name) {
        return ip.empty() ? name : ip + "." + name;
    }

    // Quick access named nodes — use accessor methods from outside this class
    std::map<std::string, DFGNode*> constants;
    std::map<std::string, DFGNode*> inputs;
    std::map<std::string, DFGNode*> outputs;
    uint64_t next_debug_id_ = 1;

public:

    // INPUT nodes, they have no inputs.

    DFGNode* createGraphInput(const std::string& instance_path, const std::string& name) {
        nodes.push_back(makeNode(DFGInputPayload{}, name));
        nodes.back()->instance_path = instance_path;
        auto result = inputs.insert({nodeKey(instance_path, name), nodes.back().get()});
        if (!result.second) {
            // Key already exists - insertion failed
            throw CompilerError(std::format("Input {} already exists", name));
        }
        return nodes.back().get();
    }
    DFGNode* named_constant(int64_t v, const std::string& instance_path, const std::string& name) {
        return named_constant(BitVectorValue::fromI64(v, 64, false), instance_path, name);
    }
    DFGNode* named_constant(const BitVectorValue& v, const std::string& instance_path,
                            const std::string& name) {
        nodes.push_back(makeNode(DFGConstPayload::of(v), name));
        nodes.back()->instance_path = instance_path;
        nodes.back()->type = Type::makeInteger(32, false);
        constants[nodeKey(instance_path, name)] = nodes.back().get();
        return nodes.back().get();
    }

    DFGNode* constant(int64_t v) {
        return constant(BitVectorValue::fromI64(v, 64, false));
    }
    DFGNode* constant(const BitVectorValue& v) {
        nodes.push_back(makeNode(DFGConstPayload::of(v)));
        nodes.back()->type = Type::makeInteger(32, false);
        return nodes.back().get();
    }

    DFGNode* x(const Type& type, const std::string& name = "") {
        auto n = name.empty()
            ? makeNode(DFGXPayload{})
            : makeNode(DFGXPayload{}, name);
        n->type = dfgWidthType(type);
        nodes.push_back(std::move(n));
        return nodes.back().get();
    }

    // Create a named signal placeholder (for internal signals, not ports)
    DFGNode* signal(const std::string& instance_path, const std::string& name) {
        nodes.push_back(makeNode(DFGSignalPayload{}, name));
        nodes.back()->instance_path = instance_path;
        return nodes.back().get();
    }

    // Create a SLICE node reading the given source bits (LSB-first,
    // repetition allowed). Typed at build: unsigned, indices.size() bits.
    DFGNode* slice(DFGNode* source, std::vector<int64_t> bit_indices,
                   const std::string& name = "") {
        if (!source) throw CompilerError("slice: null source");
        if (bit_indices.empty()) throw CompilerError("slice: empty bit_indices", source);
        for (int64_t bit : bit_indices) {
            if (bit < 0) throw CompilerError(std::format("slice: negative bit index {}", bit), source);
        }
        auto n = name.empty()
            ? makeNode(DFGSlicePayload{DFGOutput(source), std::move(bit_indices)})
            : makeNode(DFGSlicePayload{DFGOutput(source), std::move(bit_indices)}, name);
        n->type = dfgBuildTimeType(*n);
        nodes.push_back(std::move(n));
        return nodes.back().get();
    }

    // Contiguous-range sugar: source[high:low], both bounds internal-space
    // bit positions. Dynamic indexing must be lowered to MUX instead.
    DFGNode* slice(DFGNode* source, int64_t high, int64_t low, const std::string& name = "") {
        if (high < low) {
            throw CompilerError(std::format("slice: invalid range high={} low={}", high, low),
                                source);
        }
        std::vector<int64_t> bit_indices;
        bit_indices.reserve(static_cast<size_t>(high - low + 1));
        for (int64_t bit = low; bit <= high; ++bit) bit_indices.push_back(bit);
        return slice(source, std::move(bit_indices), name);
    }

    // Transitional sugar for the CONST-index-node call sites: reads the
    // constant range and stores it in the payload; the passed CONST nodes are
    // no longer inputs of the slice (they orphan and DCE away).
    DFGNode* slice(DFGNode* source, DFGNode* high, DFGNode* low, const std::string& name = "") {
        if (!high || high->kind() != DFGOp::CONST || !low || low->kind() != DFGOp::CONST) {
            throw CompilerError("slice: high/low must be CONST nodes", source);
        }
        return slice(source, high->constValue().toInt64("slice high bound"),
                     low->constValue().toInt64("slice low bound"), name);
    }

    // Create a CONCAT node: concatenation of parts, MSB-first
    DFGNode* concat(const std::vector<DFGNode*>& parts, const std::string& name = "") {
        std::vector<DFGOutput> inputs;
        inputs.reserve(parts.size());
        for (auto* p : parts) inputs.emplace_back(p);
        return concat(inputs, name);
    }

    DFGNode* concat(const std::vector<DFGOutput>& parts, const std::string& name = "") {
        auto n = name.empty()
            ? makeNode(DFGConcatPayload{parts})
            : makeNode(DFGConcatPayload{parts}, name);
        nodes.push_back(std::move(n));
        return nodes.back().get();
    }

    // Low-level: connect a single driver to an OUTPUT or SIGNAL node.
    void connectDriver(DFGNode* target, DFGOutput driver) {
        if (!target || (target->kind() != DFGOp::OUTPUT && target->kind() != DFGOp::SIGNAL))
            throw CompilerError(std::format(
                "connectDriver: target {} is not OUTPUT or SIGNAL", target ? target->str() : "null"));
        target->setDriver(driver);
    }

    // Connect a driver to an existing graph-output node.
    void connectGraphOutput(const std::string& instance_path, const std::string& name, DFGOutput driver) {
        auto it = outputs.find(nodeKey(instance_path, name));
        if (it == outputs.end()) {
            throw CompilerError(std::format("Output {} not found", name));
        }
        connectDriver(it->second, driver);
    }
    DFGNode* add(DFGNode* a, DFGNode* b, const std::string& name = "") {
        return binaryOp(DFGOp::ADD, a, b, name);
    }

    DFGNode* sub(DFGNode* a, DFGNode* b, const std::string& name = "") {
        return binaryOp(DFGOp::SUB, a, b, name);
    }

    DFGNode* mul(DFGNode* a, DFGNode* b, const std::string& name = "") {
        return binaryOp(DFGOp::MUL, a, b, name);
    }

    DFGNode* eq(DFGNode* a, DFGNode* b, const std::string& name = "") {
        return binaryOp(DFGOp::EQ, a, b, name);
    }

    DFGNode* lt(DFGNode* a, DFGNode* b, const std::string& name = "") {
        return binaryOp(DFGOp::LT, a, b, name);
    }

    DFGNode* le(DFGNode* a, DFGNode* b, const std::string& name = "") {
        return binaryOp(DFGOp::LE, a, b, name);
    }

    DFGNode* gt(DFGNode* a, DFGNode* b, const std::string& name = "") {
        return binaryOp(DFGOp::GT, a, b, name);
    }

    DFGNode* ge(DFGNode* a, DFGNode* b, const std::string& name = "") {
        return binaryOp(DFGOp::GE, a, b, name);
    }

    DFGNode* slt(DFGNode* a, DFGNode* b, const std::string& name = "") {
        return binaryOp(DFGOp::SLT, a, b, name);
    }

    DFGNode* sle(DFGNode* a, DFGNode* b, const std::string& name = "") {
        return binaryOp(DFGOp::SLE, a, b, name);
    }

    DFGNode* sgt(DFGNode* a, DFGNode* b, const std::string& name = "") {
        return binaryOp(DFGOp::SGT, a, b, name);
    }

    DFGNode* sge(DFGNode* a, DFGNode* b, const std::string& name = "") {
        return binaryOp(DFGOp::SGE, a, b, name);
    }

    DFGNode* shl(DFGNode* a, DFGNode* b, const std::string& name = "") {
        return binaryOp(DFGOp::SHL, a, b, name);
    }

    DFGNode* shr(DFGNode* a, DFGNode* b, const std::string& name = "") {
        return binaryOp(DFGOp::SHR, a, b, name);
    }

    DFGNode* asr(DFGNode* a, DFGNode* b, const std::string& name = "") {
        return binaryOp(DFGOp::ASR, a, b, name);
    }

    // MUX over `arms` (disjoint keys) with an optional default; throws
    // unless the payload satisfies validateMuxPayload.
    DFGNode* mux(DFGNode* sel, std::vector<DFGMuxArm> arms,
                 std::optional<DFGOutput> defaultData = std::nullopt,
                 const std::string& name = "",
                 const std::optional<SourceLoc>& loc = std::nullopt) {
        DFGMuxPayload payload{DFGOutput(sel), std::move(arms), defaultData};
        validateMuxPayload(payload, nullptr, loc);
        auto n = name.empty()
            ? makeNode(std::move(payload))
            : makeNode(std::move(payload), name);
        n->type = dfgBuildTimeType(*n);
        nodes.push_back(std::move(n));
        return nodes.back().get();
    }

    // Binary mux: arms {1 -> t}, {0 -> f}, no default; inputs [sel, t, f].
    DFGNode* mux(DFGNode* sel, DFGNode* t, DFGNode* f, const std::string& name = "") {
        return mux(sel,
                   {{{DFGMuxKey::exact(BitVectorValue::fromU64(1, 1, false))}, DFGOutput(t)},
                    {{DFGMuxKey::exact(BitVectorValue::fromU64(0, 1, false))}, DFGOutput(f)}},
                   std::nullopt, name);
    }

    // Helper for unary operations (single input)
    DFGNode* binaryOp(DFGOp op, DFGNode* a, DFGNode* b, const std::string& name = "") {
        if (!isBinaryDFGOp(op))
            throw CompilerError(std::format("binaryOp: {} is not a binary op", to_string(op)));
        auto n = name.empty()
            ? makeNode(DFGBinaryPayload{op, DFGOutput(a), DFGOutput(b)})
            : makeNode(DFGBinaryPayload{op, DFGOutput(a), DFGOutput(b)}, name);
        nodes.push_back(std::move(n));
        return nodes.back().get();
    }

    DFGNode* unaryOp(DFGOp op, DFGNode* a, const std::string& name = "") {
        if (!isUnaryDFGOp(op))
            throw CompilerError(std::format("unaryOp: {} is not a unary op", to_string(op)));
        auto n = name.empty()
            ? makeNode(DFGUnaryPayload{op, DFGOutput(a)})
            : makeNode(DFGUnaryPayload{op, DFGOutput(a)}, name);
        nodes.push_back(std::move(n));
        return nodes.back().get();
    }

    DFGNode* unaryNegate(DFGNode* a, const std::string& name = "") {
        return unaryOp(DFGOp::UNARY_NEGATE, a, name);
    }

    DFGNode* bitwiseNot(DFGNode* a, const std::string& name = "") {
        return unaryOp(DFGOp::BITWISE_NOT, a, name);
    }

    DFGNode* bitwiseAnd(DFGNode* a, DFGNode* b, const std::string& name = "") {
        return binaryOp(DFGOp::BITWISE_AND, a, b, name);
    }
    DFGNode* bitwiseOr(DFGNode* a, DFGNode* b, const std::string& name = "") {
        return binaryOp(DFGOp::BITWISE_OR, a, b, name);
    }
    DFGNode* bitwiseXor(DFGNode* a, DFGNode* b, const std::string& name = "") {
        return binaryOp(DFGOp::BITWISE_XOR, a, b, name);
    }
    DFGNode* bitwiseXnor(DFGNode* a, DFGNode* b, const std::string& name = "") {
        return binaryOp(DFGOp::BITWISE_XNOR, a, b, name);
    }

    DFGNode* reductionAnd(DFGNode* a, const std::string& name = "") {
        return unaryOp(DFGOp::REDUCTION_AND, a, name);
    }

    DFGNode* reductionNand(DFGNode* a, const std::string& name = "") {
        return unaryOp(DFGOp::REDUCTION_NAND, a, name);
    }

    DFGNode* reductionOr(DFGNode* a, const std::string& name = "") {
        return unaryOp(DFGOp::REDUCTION_OR, a, name);
    }

    DFGNode* reductionNor(DFGNode* a, const std::string& name = "") {
        return unaryOp(DFGOp::REDUCTION_NOR, a, name);
    }

    DFGNode* reductionXor(DFGNode* a, const std::string& name = "") {
        return unaryOp(DFGOp::REDUCTION_XOR, a, name);
    }

    DFGNode* reductionXnor(DFGNode* a, const std::string& name = "") {
        return unaryOp(DFGOp::REDUCTION_XNOR, a, name);
    }

    // Validate that every node with inputs has the correct count for its op.
    // Nodes with 0 inputs are always allowed (orphans cleaned up by DCE).
    void validate() const {
        for (const auto& node : nodes) {
            int expected = expectedInputs(node->kind());
            int actual = static_cast<int>(node->rawInputs().size());

            if (actual == 0) {
                if (node->kind() != DFGOp::INPUT &&
                    node->kind() != DFGOp::CONST &&
                    node->kind() != DFGOp::X &&
                    node->kind() != DFGOp::OUTPUT &&
                    node->kind() != DFGOp::SIGNAL) {
                    throw CompilerError(std::format(
                        "DFG validate: {} has no inputs but is not INPUT, CONST, OUTPUT, or SIGNAL",
                        node->str()), node.get());
                }
                continue;
            }

            if (expected >= 0 && actual != expected) {
                throw CompilerError(std::format(
                    "DFG validate: {} expects {} inputs, has {}",
                    node->str(), expected, actual), node.get());
            }

            // All DFGOutput entries must have non-null node and valid port
            for (const auto& input : node->rawInputs()) {
                if (!input.node)
                    throw CompilerError(std::format(
                        "DFG validate: node {} has null input node", node->str()), node.get());
                if (input.port < 0 || input.port >= input.node->num_outputs())
                    throw CompilerError(std::format(
                        "DFG validate: node {} references port {} of {} (has {} outputs)",
                        node->str(), input.port, input.node->str(),
                        input.node->num_outputs()), node.get());
            }

            // SIGNAL has at most one driver
            if (node->kind() == DFGOp::SIGNAL && actual > 1)
                throw CompilerError(std::format(
                    "DFG validate: SIGNAL {} has {} inputs (expected 0 or 1)",
                    node->name, actual), node.get());

            // Variable-count ops with specific constraints
            if (node->kind() == DFGOp::OUTPUT && actual > 1) {
                throw CompilerError(std::format(
                    "DFG validate: OUTPUT {} has {} inputs (expected 0 or 1)",
                    node->name, actual), node.get());
            }
            if (node->kind() == DFGOp::MUX) {
                if (actual < 3) {
                    throw CompilerError(std::format(
                        "DFG validate: MUX {} has {} inputs (expected selector + at least 2 data inputs)",
                        node->str(), actual), node.get());
                }
                validateMuxPayload(node->muxPayload(), node.get());
                auto* selector = node->muxSelector().node;
                if (!selector->hasType()) {
                    continue;
                }
                const int width = selector->type->width;
                if (width <= 0 || width != node->muxKeyWidth()) {
                    throw CompilerError(std::format(
                        "DFG validate: MUX {} has {}-bit keys for selector width {}",
                        node->str(), node->muxKeyWidth(), width), node.get());
                }
            } else if (node->kind() == DFGOp::SLICE) {
                const auto& indices = node->sliceIndices();
                if (indices.empty()) {
                    throw CompilerError(std::format(
                        "DFG validate: SLICE {} has no bit indices", node->str()), node.get());
                }
                DFGNode* source = node->sliceSource().node;
                if (!source->hasType()) {
                    continue;  // type not yet propagated; bounds check deferred
                }
                if (source->type->width <= 0) {
                    throw CompilerError(std::format(
                        "DFG validate: SLICE {} source has invalid width {}",
                        node->str(), source->type->width), node.get());
                }
                for (int64_t bit : indices) {
                    if (bit < 0 || bit >= source->type->width) {
                        throw CompilerError(std::format(
                            "DFG validate: SLICE {} reads bit {} outside source width {}",
                            node->str(), bit, source->type->width), node.get());
                    }
                }
            }
        }
    }

    // Call after DCE. Rejects shapes that must not survive to the live DFG:
    // - any non-INPUT/CONST node with zero inputs (undriven or tombstoned)
    // - any node still carrying unpacked_dims (arrays must be leaf-bound)
    void validateStrictLiveDFG() const {
        for (const auto& node : nodes) {
            if (node->rawInputs().empty() &&
                node->kind() != DFGOp::INPUT &&
                node->kind() != DFGOp::CONST &&
                node->kind() != DFGOp::X) {
                throw CompilerError(std::format(
                    "DFG validateStrict: node {} has no inputs but is not INPUT or CONST",
                    node->str()), node.get());
            }
            if (node->type.has_value() && !node->type->unpacked_dims.empty()) {
                throw CompilerError(std::format(
                    "DFG validateStrict: node {} still carries unpacked_dims",
                    node->str()), node.get());
            }
            if (node->kind() == DFGOp::SLICE) {
                if (!node->sliceSource().node->hasType()) {
                    throw CompilerError(std::format(
                        "DFG validateStrict: SLICE {} source has no type",
                        node->str()), node.get());
                }
            }
        }
    }

    // Check that no node that requires inputs has 0.
    // Run after DCE — orphan nodes should have been removed by then.
    void validateNoOrphans() const {
        for (const auto& node : nodes) {
            int expected = expectedInputs(node->kind());
            int actual = static_cast<int>(node->rawInputs().size());
            if (expected > 0 && actual == 0) {
                throw CompilerError(std::format(
                    "DFG validateNoOrphans: {} expects {} inputs, has 0",
                    node->str(), expected), node.get());
            }
        }
    }

    std::string toDot(const std::string& graphName = "DFG",
                      const std::set<const DFGNode*>& errorNodes = {}) const;
    std::string toDotCone(const DFGNode* root,
                          const std::string& graphName = "DFG") const;
    std::string toJson(int indent = 0) const;
    std::string toJsonCone(const DFGNode* root, int indent = 0) const;

private:
    std::string renderDot(const std::string& graphName,
                          const std::set<const DFGNode*>& errorNodes,
                          const std::set<const DFGNode*>* filter) const;
    std::string renderJson(int indent,
                           const std::set<const DFGNode*>* filter) const;
};

} // namespace mate
