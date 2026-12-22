#include "frontends/systemverilog/elaboration/select_path.h"

#include "frontends/systemverilog/elaboration/constant_eval.h"
#include "frontends/systemverilog/elaboration/expr_build.h"
#include "util/source_loc_resolve.h"

#include "slang/syntax/AllSyntax.h"
#include "slang/syntax/SyntaxKind.h"

#include <algorithm>
#include <format>

using namespace slang::syntax;

namespace mate {

static std::optional<int64_t> tryConstant(const ExpressionSyntax* expr, ResolutionContext& ctx) {
    try {
        return evaluateConstantExpr(expr, ctx.params, ctx.sm, *expr, &ctx.pkgRegistry, ctx.constScope().withoutFunctionCalls());
    } catch (const NotConstant&) {
        return std::nullopt;
    }
}

static int64_t requireConstant(const ExpressionSyntax* expr, ResolutionContext& ctx) {
    return evaluateConstantExpr(expr, ctx.params, ctx.sm, *expr, &ctx.pkgRegistry, ctx.constScope());
}

// IEEE 1800-2023 §11.8.1: bit-select and part-select results are unsigned. Type carries one
// signedness flag for the whole packed array, so an element select cannot see a signed
// element type (§7.4.1) and is unsigned too.
static Type asUnsigned(Type type) {
    if (type.kind == TypeKind::Integer) type.metadata = IntegerInfo{false};
    return type;
}

// Fills the dynamic-index fields of `step` from the dimension being indexed.
static void setDynamicDim(SelectStep& step, const Dimension& dim) {
    step.elems = dim.size();
    step.indexLo = std::min(dim.left, dim.right);
    step.indexHi = std::max(dim.left, dim.right);
    step.indexBase = dim.right;
    step.indexDescending = dim.left >= dim.right;
}

// Element offset (from the dimension's LSB end) of in-bounds index `idx`.
static int64_t packedIndexOffsetFromLsb(const Dimension& dim, int64_t idx,
                                        const std::optional<SourceLoc>& loc) {
    const int64_t lo = std::min(dim.left, dim.right);
    const int64_t hi = std::max(dim.left, dim.right);
    if (idx < lo || idx > hi) {
        throw CompilerError(std::format(
            "Packed index {} out of bounds [{}:{}]", idx, dim.left, dim.right), loc);
    }
    return std::llabs(idx - dim.right);
}

// The dimension a selector indexes and the flat bits per element of it. A type without packed
// dims is a plain [width-1:0] vector of bits. Integer atoms (`int`, `byte`, ...) carry a
// placeholder [0:0] dim (type_resolve.cpp ResolveDimensions) while being wider than one bit:
// that is a plain vector too. (`byte [0:0] x` is indistinguishable.)
struct IndexedDim {
    bool plain;
    Dimension dim;
    int64_t stride;
};

static IndexedDim indexedDim(const Type& cur, const std::optional<SourceLoc>& loc) {
    if (cur.width <= 0) {
        throw CompilerError("Select on an expression without a known width is not supported", loc);
    }
    const bool atomPlaceholder = cur.kind == TypeKind::Integer && cur.packed_dims.size() == 1 &&
                                 cur.packed_dims.front().left == 0 &&
                                 cur.packed_dims.front().right == 0 && cur.width != 1;
    const bool plain = cur.packed_dims.empty() || atomPlaceholder;
    return IndexedDim{
        plain,
        plain ? Dimension{cur.width - 1, 0} : cur.packed_dims.front(),
        plain ? 1 : packedSuffixWidth(cur, 1),
    };
}

// Type after a bit / element select: the dropped-outer-dim element, unsigned.
static Type elementAfter(const Type& cur, const IndexedDim& base) {
    if (base.plain) return Type::makeInteger(1, false);
    Type after = cur;
    after.width = static_cast<int>(base.stride);
    after.packed_dims.erase(after.packed_dims.begin());
    return asUnsigned(after);
}

void validateRangeDirection(const Dimension& dim, int64_t left, int64_t right,
                            const std::optional<SourceLoc>& loc) {
    if ((left < right && dim.left > dim.right) || (left > right && dim.left < dim.right)) {
        throw CompilerError(std::format(
            "Select [{}:{}] has the opposite direction to declared range [{}:{}]",
            left, right, dim.left, dim.right), loc);
    }
}

void validateArraySliceDirection(const Dimension& dim, const SelectorSyntax& selector,
                                 ResolutionContext& ctx, const std::optional<SourceLoc>& loc) {
    if (selector.kind != SyntaxKind::SimpleRangeSelect) return;
    const auto& range = selector.as<RangeSelectSyntax>();
    const auto left = tryConstant(range.left, ctx);
    const auto right = tryConstant(range.right, ctx);
    if (left && right) validateRangeDirection(dim, *left, *right, loc);
}

SelectStep packedStepFromConstant(const Type& cur, ConstSelectKind kind, int64_t a, int64_t b,
                                  const std::optional<SourceLoc>& loc) {
    const IndexedDim base = indexedDim(cur, loc);
    SelectStep step;
    if (kind == ConstSelectKind::Element) {
        step.after = elementAfter(cur, base);
        step.lowOffset = packedIndexOffsetFromLsb(base.dim, a, loc) * base.stride;
        step.width = base.stride;
        return step;
    }

    int64_t idxA = a;
    int64_t idxB = a;
    switch (kind) {
        case ConstSelectKind::Element:
            break;
        case ConstSelectKind::Range:
            validateRangeDirection(base.dim, a, b, loc);
            idxB = b;
            break;
        case ConstSelectKind::IndexedUp:
        case ConstSelectKind::IndexedDown: {
            if (b <= 0) throw CompilerError("Indexed part-select width must be positive", loc);
            const int64_t delta = kind == ConstSelectKind::IndexedUp ? b - 1 : -(b - 1);
            if (__builtin_add_overflow(a, delta, &idxB)) {
                throw CompilerError("Indexed part-select endpoint out of bounds", loc);
            }
            break;
        }
    }
    const bool indexed = kind != ConstSelectKind::Range;
    const int64_t lowIdx = std::min(idxA, idxB);
    const int64_t highIdx = std::max(idxA, idxB);

    const int64_t offA = packedIndexOffsetFromLsb(base.dim, idxA, loc);
    const int64_t offB = packedIndexOffsetFromLsb(base.dim, idxB, loc);
    step.lowOffset = std::min(offA, offB) * base.stride;
    step.width = (std::llabs(offA - offB) + 1) * base.stride;
    if (indexed || base.plain || (base.stride == 1 && !cur.hasElementLeaves())) {
        // Indexed part-selects, and range selects of a bit vector (stride 1: a part-select),
        // are flat unsigned [w-1:0].
        step.after = Type::makeInteger(static_cast<int>(step.width), false);
    } else {
        // A range slice of a multi-dimension packed array keeps the selected index numbering.
        Type narrowed = cur;
        narrowed.width = static_cast<int>(step.width);
        narrowed.packed_dims.front() = base.dim.left >= base.dim.right
            ? Dimension{static_cast<int>(highIdx), static_cast<int>(lowIdx)}
            : Dimension{static_cast<int>(lowIdx), static_cast<int>(highIdx)};
        step.after = asUnsigned(narrowed);
    }
    return step;
}

static SelectStep resolveStep(const Type& cur, const SelectorSyntax& selector,
                              ResolutionContext& ctx, const std::optional<SourceLoc>& loc) {
    if (selector.kind == SyntaxKind::BitSelect) {
        const auto& bitSelect = selector.as<BitSelectSyntax>();
        if (auto idx = tryConstant(bitSelect.expr, ctx)) {
            return packedStepFromConstant(cur, ConstSelectKind::Element, *idx, 0, loc);
        }
        const IndexedDim base = indexedDim(cur, loc);
        SelectStep step;
        step.after = elementAfter(cur, base);
        step.kind = SelectStep::Kind::Dynamic;
        step.op = SelectOp::Element;
        step.index = bitSelect.expr;
        setDynamicDim(step, base.dim);
        step.stride = base.stride;
        step.count = 1;
        return step;
    }

    const auto& rangeSelect = selector.as<RangeSelectSyntax>();
    if (selector.kind == SyntaxKind::SimpleRangeSelect) {
        const int64_t left = requireConstant(rangeSelect.left, ctx);
        const int64_t right = requireConstant(rangeSelect.right, ctx);
        return packedStepFromConstant(cur, ConstSelectKind::Range, left, right,
                                      loc ? *loc : resolveSourceLoc(selector, ctx.sm));
    }

    const bool up = selector.kind == SyntaxKind::AscendingRangeSelect;
    const int64_t width = requireConstant(rangeSelect.right, ctx);
    if (width <= 0) throw CompilerError("Indexed part-select width must be positive", loc);
    const ConstSelectKind kind = up ? ConstSelectKind::IndexedUp : ConstSelectKind::IndexedDown;
    if (auto base = tryConstant(rangeSelect.left, ctx)) {
        return packedStepFromConstant(cur, kind, *base, width, loc);
    }
    const IndexedDim idim = indexedDim(cur, loc);
    SelectStep step;
    step.kind = SelectStep::Kind::Dynamic;
    step.op = up ? SelectOp::IndexedUp : SelectOp::IndexedDown;
    step.index = rangeSelect.left;
    setDynamicDim(step, idim.dim);
    step.offsetGrows = up == step.indexDescending;
    step.stride = idim.stride;
    step.count = width;
    step.width = width * idim.stride;
    step.after = Type::makeInteger(static_cast<int>(width * idim.stride), false);
    return step;
}

static int64_t storageWidth(const Type& type) {
    if (!type.unpacked_dims.empty()) {
        return type.outerDim().size() * storageWidth(type.elementType());
    }
    if (!type.isUnpackedStruct()) return type.width;
    int64_t width = 0;
    for (const auto& field : type.structInfo().fields) width += storageWidth(*field.type);
    return width;
}

std::optional<Place> resolvePlace(const Type& root, std::span<const AccessStep> steps,
                                  const IndexEval& evaluate, std::vector<Place>* prefixes,
                                  bool writeTarget) {
    Place place{root, 0, storageWidth(root)};
    const auto update = [&](Place selected) {
        place = std::move(selected);
        if (prefixes) prefixes->push_back(place);
    };
    using Kind = AccessStep::Kind;
    for (const auto& step : steps) {
        const Type& type = place.type;
        if (step.kind == Kind::Member) {
            if (type.hasElementLeaves() || (!type.isStruct() && !type.isUnion())) {
                throw CompilerError("Member access on non-struct expression", step.loc);
            }
            const auto& fields = type.isUnion() ? type.unionInfo().members : type.structInfo().fields;
            int64_t offset = place.width;
            auto field = fields.begin();
            for (; field != fields.end(); ++field) {
                if (!type.isUnion()) offset -= storageWidth(*field->type);
                if (field->name == step.member) break;
            }
            if (field == fields.end()) {
                const auto& name = type.isUnion() ? type.unionInfo().type_name : type.structInfo().type_name;
                throw CompilerError(std::format("Unknown {} '{}' on {} type '{}'",
                                    type.isUnion() ? "member" : "field", step.member,
                                    type.isUnion() ? "union" : "struct", name),
                                    step.loc);
            }
            const auto& selected = *field->type;
            update({selected, place.lowBit + (type.isUnion() ? 0 : offset), storageWidth(selected)});
            continue;
        }

        const auto a = evaluate(step.first, step.kind == Kind::Range);
        const auto b = step.second ? evaluate(step.second, true) : std::optional<int64_t>(0);
        if (!a || !b) return std::nullopt;

        if (!type.unpacked_dims.empty()) {
            const auto dim = type.outerDim();
            const auto element = type.elementType();
            const int64_t stride = storageWidth(element);
            int64_t end = *a;
            if (step.kind == Kind::Range) {
                end = *b;
                validateRangeDirection(dim, *a, end, step.loc);
            } else if (step.kind != Kind::Index) {
                if (*b <= 0) throw CompilerError("Indexed part-select width must be positive", step.loc);
                const int64_t delta = step.kind == Kind::IndexedUp ? *b - 1 : -(*b - 1);
                if (__builtin_add_overflow(*a, delta, &end)) {
                    throw CompilerError("Indexed part-select endpoint out of bounds", step.loc);
                }
            }
            const auto offset = [&](int64_t i) -> int64_t {
                try {
                    return dim.size() - 1 - linearUnpackedIndex({dim}, {i});
                } catch (const CompilerError& error) {
                    if (writeTarget) {
                        throw CompilerError(std::format("Unpacked index {} out of bounds [{}:{}]",
                                            i, dim.left, dim.right), step.loc);
                    }
                    throw CompilerError(error.what(), step.loc);
                }
            };
            const auto low = offset(*a);
            const auto high = offset(end);
            Type after = step.kind == Kind::Index ? element : type;
            if (step.kind != Kind::Index) {
                after.unpacked_dims.front() = dim.left <= dim.right
                    ? Dimension{static_cast<int>(std::min(*a, end)), static_cast<int>(std::max(*a, end))}
                    : Dimension{static_cast<int>(std::max(*a, end)), static_cast<int>(std::min(*a, end))};
            }
            update({std::move(after), place.lowBit + std::min(low, high) * stride,
                    (std::llabs(high - low) + 1) * stride});
            continue;
        }

        if (type.isUnpackedStruct()) {
            throw CompilerError(step.kind == Kind::Index
                ? "Packed bit-select on aggregate-valued expression"
                : "Range-select of an unpacked struct is not allowed", step.loc);
        }
        const auto kind = step.kind == Kind::Index ? ConstSelectKind::Element
                         : step.kind == Kind::Range ? ConstSelectKind::Range
                         : step.kind == Kind::IndexedUp ? ConstSelectKind::IndexedUp
                                                       : ConstSelectKind::IndexedDown;
        const auto packed = packedStepFromConstant(type, kind, *a, *b, step.loc);
        update({packed.after, place.lowBit + packed.lowOffset, packed.width, true});
    }
    return place;
}

static size_t storageLeafCount(const Type& type) {
    if (type.hasElementLeaves()) {
        return type.outerDim().size() * storageLeafCount(type.elementType());
    }
    if (!type.isStruct()) return 1;
    size_t count = 0;
    for (const auto& field : type.structInfo().fields) count += storageLeafCount(*field.type);
    return count;
}

std::vector<LeafSegment> segments(const Type& root, const Place& place,
                                  std::vector<AggregateLeafBinding>* bindings,
                                  const std::string& baseName) {
    std::vector<LeafSegment> out;
    const int64_t end = place.lowBit + place.width;
    AggregatePath path;
    auto visit = [&](auto&& self, const Type& type, int64_t low, int64_t high,
                     size_t leaf, const std::string& name) -> void {
        if (high <= place.lowBit || low >= end) return;
        if (type.hasElementLeaves()) {
            const auto dim = type.outerDim();
            const Type element = type.elementType();
            const int64_t stride = storageWidth(element);
            const size_t leaves = storageLeafCount(element);
            const int64_t first = (high - std::min(high, end)) / stride;
            const int64_t last = (high - std::max(low, place.lowBit) - 1) / stride;
            for (int64_t i = first; i <= last; ++i) {
                const int64_t index = dim.left + (dim.left <= dim.right ? i : -i);
                const int64_t elementHigh = high - i * stride;
                if (bindings) path.push_back({AggregatePathElemKind::Index, "", index});
                self(self, element, elementHigh - stride, elementHigh, leaf + i * leaves,
                     bindings ? name + "[" + std::to_string(index) + "]" : std::string{});
                if (bindings) path.pop_back();
            }
            return;
        }
        if (type.isStruct()) {
            for (const auto& field : type.structInfo().fields) {
                const int64_t fieldLow = high - storageWidth(*field.type);
                if (bindings) path.push_back({AggregatePathElemKind::Field, field.name, 0});
                self(self, *field.type, fieldLow, high, leaf,
                     bindings ? name + "." + field.name : std::string{});
                if (bindings) path.pop_back();
                leaf += storageLeafCount(*field.type);
                high = fieldLow;
            }
            return;
        }
        const int64_t a = std::max(low, place.lowBit);
        const int64_t b = std::min(high, end);
        if (a < b) {
            out.push_back({leaf, a - low, b - a, a - place.lowBit});
            if (bindings) bindings->push_back({nullptr, name, path, type});
        }
    };
    visit(visit, root, 0, storageWidth(root), 0, baseName);
    return out;
}

SelectPath resolveSelectPath(const Type& baseType,
                             const std::vector<const SelectorSyntax*>& selectors,
                             ResolutionContext& ctx,
                             const std::optional<SourceLoc>& loc) {
    SelectPath path;
    const Type* cur = &baseType;
    for (const SelectorSyntax* selector : selectors) {
        path.steps.push_back(resolveStep(*cur, *selector, ctx, loc));
        cur = &path.steps.back().after;
    }
    return path;
}

}  // namespace mate
