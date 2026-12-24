#include "frontends/systemverilog/elaboration/select_path.h"
#include "mateir/type_rules.h"

#include "frontends/systemverilog/elaboration/expr_build.h"

#include <algorithm>
#include <format>
#include <limits>

using namespace slang::syntax;

namespace mate {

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

// The dimension a selector indexes and the flat bits per element of it. A type without stored
// packed dimensions uses the flat [width-1:0] view.
struct IndexedDim {
    Dimension dim;
    int64_t stride;
};

static IndexedDim indexedDim(const Type& cur, const std::optional<SourceLoc>& loc) {
    if (cur.hasUnpackedStructBase() || cur.packedElementWidth() <= 0) {
        throw CompilerError("Select on an expression without a known width is not supported", loc);
    }
    const bool plain = cur.packedDimensions().empty();
    const auto dim = indexRange(cur, loc);
    if (!plain && cur.packedElementWidth() % dim.size(loc) != 0) {
        throw CompilerError("Packed type width is not a multiple of its packed dimensions");
    }
    return IndexedDim{dim, plain ? 1 : cur.arrayElementType().packedElementWidth()};
}

void validateRangeDirection(const Dimension& dim, int64_t left, int64_t right,
                            const std::optional<SourceLoc>& loc) {
    if ((left < right && dim.left > dim.right) || (left > right && dim.left < dim.right)) {
        throw CompilerError(std::format(
            "Select [{}:{}] has the opposite direction to declared range [{}:{}]",
            left, right, dim.left, dim.right), loc);
    }
}


SelectStep packedStepFromConstant(const Type& cur, ConstSelectKind kind, int64_t a, int64_t b,
                                  const std::optional<SourceLoc>& loc) {
    const IndexedDim base = indexedDim(cur, loc);
    SelectStep step;
    if (kind == ConstSelectKind::Element) {
        step.after = indexedType(cur, loc);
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
    const auto low = static_cast<int>(lowIdx);
    const auto high = static_cast<int>(highIdx);
    const Dimension range = base.dim.left >= base.dim.right ? Dimension{high, low} : Dimension{low, high};
    step.after = slicedType(cur, range, indexed, loc);
    return step;
}

std::optional<Place> resolvePlace(const Type& root, std::span<const AccessStep> steps,
                                  const IndexEval& evaluate, std::vector<Place>* prefixes,
                                  bool writeTarget, bool runtime) {
    Place place{root, 0, mate::width(root, steps.empty() ? std::nullopt : steps.front().loc)};
    const auto update = [&](Place selected) {
        selected.dynamic = std::move(place.dynamic);
        place = std::move(selected);
        if (prefixes) prefixes->push_back(place);
    };
    using Kind = AccessStep::Kind;
    for (const auto& step : steps) {
        const Type& type = place.type;
        if (step.kind == Kind::Member) {
            const auto& selected = fieldType(type, step.member, step.loc);
            int64_t offset = 0;
            if (!type.isUnion()) {
                offset = place.width;
                for (const auto& field : type.structInfo().fields) {
                    offset -= width(*field.type, step.loc);
                    if (field.name == step.member) break;
                }
            }
            update({selected, place.lowBit + offset, width(selected, step.loc)});
            continue;
        }

        const auto a = evaluate(step.first, step.kind == Kind::Range);
        const auto b = step.second ? evaluate(step.second, true) : std::optional<int64_t>(0);
        if (!b || (!a && (!runtime || step.kind == Kind::Range))) return std::nullopt;
        if (!a) {
            const bool unpacked = !type.unpackedDimensions().empty();
            if (!unpacked && type.isUnpackedStruct()) {
                throw CompilerError(step.kind == Kind::Index
                    ? "Packed bit-select on aggregate-valued expression"
                    : "Range-select of an unpacked struct is not allowed", step.loc);
            }
            const auto base = unpacked
                ? IndexedDim{indexRange(type), mate::width(indexedType(type, step.loc), step.loc)}
                : indexedDim(type, step.loc);
            const auto op = step.kind == Kind::Index ? SelectOp::Element
                          : step.kind == Kind::IndexedUp ? SelectOp::IndexedUp
                                                        : SelectOp::IndexedDown;
            const int64_t count = op == SelectOp::Element ? 1 : *b;
            if (count <= 0) throw CompilerError("Indexed part-select width must be positive", step.loc);
            if (base.stride <= 0 || count > std::numeric_limits<int>::max() / base.stride ||
                ((writeTarget || unpacked) && count > base.dim.size())) {
                throw CompilerError("Dynamic indexed part-select has invalid width", step.loc);
            }
            const int64_t width = count * base.stride;
            const int last = static_cast<int>(count - 1);
            const Dimension range = base.dim.left <= base.dim.right
                ? Dimension{0, last} : Dimension{last, 0};
            Type after = op == SelectOp::Element
                ? indexedType(type, step.loc) : slicedType(type, range, true, step.loc);
            place.dynamic.push_back({step.first, op, base.dim, base.stride, count,
                                     place.lowBit, unpacked});
            update({std::move(after), place.lowBit, width, !unpacked});
            continue;
        }

        if (!type.unpackedDimensions().empty()) {
            const auto dim = indexRange(type);
            const auto element = indexedType(type, step.loc);
            const int64_t stride = mate::width(element, step.loc);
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
            const auto minIndex = static_cast<int>(std::min(*a, end));
            const auto maxIndex = static_cast<int>(std::max(*a, end));
            const Dimension range = dim.left <= dim.right
                ? Dimension{minIndex, maxIndex} : Dimension{maxIndex, minIndex};
            Type after = step.kind == Kind::Index ? element : slicedType(type, range, false, step.loc);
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
    if (type.usesElementLeaves()) {
        return indexRange(type).size() * storageLeafCount(type.arrayElementType());
    }
    if (!type.hasStructBase()) return 1;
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
        if (type.usesElementLeaves()) {
            const auto dim = indexRange(type);
            const Type element = type.arrayElementType();
            const int64_t stride = mate::width(element);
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
        if (type.hasStructBase()) {
            for (const auto& field : type.structInfo().fields) {
                const int64_t fieldLow = high - mate::width(*field.type);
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
    visit(visit, root, 0, mate::width(root), 0, baseName);
    return out;
}


}  // namespace mate
