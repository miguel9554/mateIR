#pragma once

// Selector resolution. resolvePlace turns an access path into a Place: the bit interval
// and type it denotes, plus one DynTerm per runtime index. segments splits a Place over
// the leaf bindings it covers. packedStepFromConstant resolves one constant selector
// over a packed value. Offsets and result types come only from here; lowering stays per
// consumer.
//
// Semantics (IEEE 1800 §7.4.5 / §11.5.1 are ambiguous; decided by the project owner):
//   - bit / element select      drops the outer packed dim
//   - range slice  [a:b]        a packed array that keeps the ORIGINAL index numbering
//   - indexed part-select       a flat unsigned vector [w-1:0] with no array dims
//   - a plain vector (no packed dim) is [width-1:0]

#include "frontends/systemverilog/elaboration/elaboration_internal.h"
#include "frontends/systemverilog/elaboration/access_path.h"

#include <algorithm>
#include <functional>
#include <span>

namespace mate {

enum class SelectOp { Element, IndexedUp, IndexedDown };

struct DynTerm {
    const slang::syntax::ExpressionSyntax* index;
    SelectOp op;
    Dimension dimension;
    int64_t stride;
    int64_t count;
    int64_t domainLow;
    bool unpacked;

    bool descending() const { return dimension.left >= dimension.right; }
    int64_t lowIndex() const { return std::min(dimension.left, dimension.right); }
    int64_t highIndex() const { return std::max(dimension.left, dimension.right); }
    bool grows() const { return (op != SelectOp::IndexedDown) == descending(); }
    int64_t indexAt(int64_t lowElement) const {
        const int64_t baseOffset = lowElement + (grows() ? 0 : count - 1);
        return dimension.right + (descending() ? baseOffset : -baseOffset);
    }
};

// A contiguous interval in declaration order. Offsets are measured from the
// low end of the storage, including across unpacked elements.
struct Place {
    Type type;
    int64_t lowBit;
    int64_t width;
    bool packedSelection = false;
    std::vector<DynTerm> dynamic = {};
};

struct LeafSegment {
    size_t leaf;
    int64_t leafLow;
    int64_t width;
    int64_t valueLow;
};

using IndexEval = std::function<std::optional<int64_t>(const slang::syntax::ExpressionSyntax*, bool)>;

// The callback's second argument is true for an operand that must be constant.
// A nonconstant index or indexed-select base has no static location unless
// runtime resolution is requested. Runtime offsets are relative to lowBit.
std::optional<Place> resolvePlace(const Type& root, std::span<const AccessStep> steps,
                                  const IndexEval& evaluate,
                                  std::vector<Place>* prefixes = nullptr,
                                  bool writeTarget = false, bool runtime = false);
std::vector<LeafSegment> segments(const Type& root, const Place& place,
                                  std::vector<AggregateLeafBinding>* bindings = nullptr,
                                  const std::string& baseName = {});

struct SelectStep {
    int64_t lowOffset = 0;
    int64_t width = 0;
    Type after;
};

// Constant selector kinds of packedStepFromConstant.
//   Element:      a = index
//   Range:        a = left, b = right
//   IndexedUp:    a = base, b = width   ([a +: b])
//   IndexedDown:  a = base, b = width   ([a -: b])
enum class ConstSelectKind { Element, Range, IndexedUp, IndexedDown };

void validateRangeDirection(const Dimension& dim, int64_t left, int64_t right,
                            const std::optional<SourceLoc>& loc);

// Resolve one constant selector over a packed value. Throws a located
// CompilerError for out-of-bounds indices and non-positive indexed widths.
SelectStep packedStepFromConstant(const Type& base, ConstSelectKind kind, int64_t a, int64_t b,
                                  const std::optional<SourceLoc>& loc);

}  // namespace mate
