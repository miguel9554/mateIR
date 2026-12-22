#pragma once

// SelectPath: the typed result of resolving one or more selectors over a packed value.
// Offsets and result types come only from here; lowering stays per consumer.
//
// Semantics (IEEE 1800 §7.4.5 / §11.5.1 are ambiguous; decided by the project owner):
//   - bit / element select      drops the outer packed dim
//   - range slice  [a:b]        a packed array that keeps the ORIGINAL index numbering
//   - indexed part-select       a flat unsigned vector [w-1:0] with no array dims
//   - a plain vector (no packed dim) is [width-1:0]

#include "frontends/systemverilog/elaboration/elaboration_internal.h"
#include "frontends/systemverilog/elaboration/access_path.h"

#include <functional>
#include <span>

namespace mate {

// A contiguous interval in declaration order. Offsets are measured from the
// low end of the storage, including across unpacked elements.
struct Place {
    Type type;
    int64_t lowBit;
    int64_t width;
    bool packedSelection = false;
};

struct LeafSegment {
    size_t leaf;
    int64_t leafLow;
    int64_t width;
    int64_t valueLow;
};

using IndexEval = std::function<std::optional<int64_t>(const slang::syntax::ExpressionSyntax*, bool)>;

// The callback's second argument is true for an operand that must be constant.
// A nonconstant index or indexed-select base has no static location.
std::optional<Place> resolvePlace(const Type& root, std::span<const AccessStep> steps,
                                  const IndexEval& evaluate,
                                  std::vector<Place>* prefixes = nullptr,
                                  bool writeTarget = false);
std::vector<LeafSegment> segments(const Type& root, const Place& place,
                                  std::vector<AggregateLeafBinding>* bindings = nullptr,
                                  const std::string& baseName = {});

enum class SelectOp { Element, IndexedUp, IndexedDown };

struct SelectStep {
    enum class Kind { Static, Dynamic };
    Kind kind = Kind::Static;
    // Static: flat bit offset from the LSB of the selected-from value, and flat width.
    int64_t lowOffset = 0;
    int64_t width = 0;
    // Dynamic: runtime `index` over a dimension of `elems` elements; `stride` flat bits per
    // element; `count` elements selected (1 for Element, the constant width for
    // IndexedUp/IndexedDown). Lowering needs nothing else.
    SelectOp op = SelectOp::Element;
    const slang::syntax::ExpressionSyntax* index = nullptr;
    int64_t stride = 1;
    int64_t count = 1;
    int64_t elems = 0;
    // Valid index values are indexLo..indexHi (inclusive).
    int64_t indexLo = 0;
    int64_t indexHi = 0;
    // Element offset (from the dimension's LSB end) of index v is `v - indexBase` when
    // indexDescending, else `indexBase - v`.
    int64_t indexBase = 0;
    bool indexDescending = true;
    // Indexed part-select: the element offset of the low element grows with the index
    // (IndexedUp on a descending dim, IndexedDown on an ascending one).
    bool offsetGrows = true;
    // Type of the value after this step.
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

// Check a simple range even on aggregates whose slices cannot be lowered.
void validateArraySliceDirection(const Dimension& dim, const slang::syntax::SelectorSyntax& selector,
                                 ResolutionContext& ctx, const std::optional<SourceLoc>& loc);

// Context-free core of resolveSelectPath for one constant selector over a packed value of type
// `base`: lowOffset, width and `after` (static step). The only place packed offsets are
// computed; resolveSelectPath and the constant evaluator both call it. Throws a located
// CompilerError for out-of-bounds indices and non-positive indexed widths.
SelectStep packedStepFromConstant(const Type& base, ConstSelectKind kind, int64_t a, int64_t b,
                                  const std::optional<SourceLoc>& loc);

struct SelectPath {
    std::vector<SelectStep> steps;
};

// Element offset (from the dimension's LSB end) of a constant index of a dynamic step.
// Precondition: indexLo <= idx <= indexHi.
inline int64_t dynamicElementOffset(const SelectStep& step, int64_t idx) {
    return step.indexDescending ? idx - step.indexBase : step.indexBase - idx;
}

// Throws a located CompilerError for out-of-bounds static indices and unsupported selectors.
// Only packed (non-struct-array, non-unpacked) values are handled; callers route aggregates elsewhere.
SelectPath resolveSelectPath(const Type& baseType,
                             const std::vector<const slang::syntax::SelectorSyntax*>& selectors,
                             ResolutionContext& ctx,
                             const std::optional<SourceLoc>& loc);

}  // namespace mate
