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

namespace mate {

enum class SelectOp { Element, IndexedUp, IndexedDown };

struct SelectStep {
    enum class Kind { Static, Dynamic };
    Kind kind = Kind::Static;
    // Static: flat bit offset from the LSB of the selected-from value, and flat width.
    int64_t lowOffset = 0;
    int64_t width = 0;
    // Dynamic: runtime index over `dim`; `stride` flat bits per element; `count` elements
    // selected (1 for Element, the constant width for IndexedUp/IndexedDown).
    SelectOp op = SelectOp::Element;
    const slang::syntax::ExpressionSyntax* index = nullptr;
    Dimension dim;
    int64_t stride = 1;
    int64_t count = 1;
    // Type of the value after this step.
    Type after;
};

struct SelectPath {
    std::vector<SelectStep> steps;
};

// Throws a located CompilerError for out-of-bounds static indices and unsupported selectors.
// Only packed (non-struct-array, non-unpacked) values are handled; callers route aggregates elsewhere.
SelectPath resolveSelectPath(const Type& baseType,
                             const std::vector<const slang::syntax::SelectorSyntax*>& selectors,
                             ResolutionContext& ctx,
                             const std::optional<SourceLoc>& loc);

}  // namespace mate
