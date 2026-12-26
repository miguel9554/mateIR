#include "mateir/type_rules.h"

#include <format>

namespace mate {

int arrayWidth(int elementWidth, Dimension range, const std::optional<SourceLoc>& loc) {
    return checkedTypeWidth(static_cast<int64_t>(elementWidth) * range.size(loc), loc);
}

int width(const Type& type, const std::optional<SourceLoc>&) {
    return type.width();
}

Dimension indexRange(const Type& type, const std::optional<SourceLoc>& loc) {
    if (type.hasUnpackedDimensions()) return type.outerRange();
    if (type.hasPackedDimensions()) return type.outerRange();
    if (type.isEnum()) return indexRange(Type(type.enumInfo().base), loc);
    if (type.hasUnpackedStructBase() || type.packedElementWidth() <= 0)
        throw CompilerError("Select on an expression without a known width is not supported", loc);
    // Array queries view a scalar as having bounds [0:0].
    return {type.packedElementWidth() - 1, 0};
}

Type indexedType(const Type& type, const std::optional<SourceLoc>& loc) {
    (void)indexRange(type, loc);
    if (type.hasUnpackedDimensions()) return type.arrayElementType();
    if (type.hasPackedDimensions()) return type.arrayElementType();
    if (type.isEnum()) return indexedType(Type(type.enumInfo().base), loc);
    if (type.baseKind() == TypeKind::Integer)
        throw CompilerError("Cannot index a scalar", loc);
    return Type::makeInteger(1, false);
}

Type slicedType(const Type& type, Dimension range, bool indexed,
                const std::optional<SourceLoc>& loc) {
    if (type.hasUnpackedDimensions()) return type.withOuterSlice(range, loc);
    const Type element = indexedType(type, loc);
    const auto* packed = element.packed();
    // Vector part-selects and indexed part-selects use a flat range starting at zero.
    if (indexed || std::holds_alternative<Scalar>((*packed)->shape)) {
        const int bits = arrayWidth(element.width(), range, loc);
        return Type::makeInteger(bits, false, {{bits - 1, 0}});
    }
    return Type::makeArray(range, element, true, loc);
}

std::optional<size_t> findField(const TypeFields& fields, std::string_view name) {
    for (size_t i = 0; i < fields.size(); ++i) {
        if (fields[i].name == name) return i;
    }
    return std::nullopt;
}

Type fieldType(const Type& type, std::string_view name, const std::optional<SourceLoc>& loc) {
    const bool isUnion = type.isUnion();
    if (!isUnion && !type.isStructType())
        throw CompilerError("Member access on non-struct expression", loc);
    const auto fields = isUnion ? type.unionInfo().members : type.structInfo().fields;
    if (const auto index = findField(fields, name)) return fields[*index].type;
    throw CompilerError(std::format("Unknown {} '{}' on {} type '{}'",
                        isUnion ? "member" : "field", name, isUnion ? "union" : "struct",
                        isUnion ? type.unionInfo().type_name : type.structInfo().type_name), loc);
}

bool isSigned(const Type& type) {
    return type.integralSigned();
}

bool sameType(const Type& lhs, const Type& rhs) {
    if (const auto* packed = lhs.packed()) {
        if (!rhs.packed()) return false;
        if (*packed == *rhs.packed()) return true;
        if ((*packed)->shape.index() != (*rhs.packed())->shape.index() ||
            (*packed)->is_signed != (*rhs.packed())->is_signed) return false;
    } else {
        if (!rhs.unpacked()) return false;
        if (*lhs.unpacked() == *rhs.unpacked()) return true;
        if ((*lhs.unpacked())->shape.index() != (*rhs.unpacked())->shape.index()) return false;
    }

    if (lhs.hasUnpackedDimensions() || lhs.hasPackedDimensions()) {
        return lhs.outerRange() == rhs.outerRange() &&
               sameType(lhs.arrayElementType(), rhs.arrayElementType());
    }
    const auto* name = lhs.baseName();
    return !name || name->type_identity == rhs.baseName()->type_identity;
}

bool equivalent(const Type& lhs, const Type& rhs) {
    if (lhs.packed() && rhs.packed() && !lhs.isEnum() && !rhs.isEnum()) {
        return lhs.width() == rhs.width() && isSigned(lhs) == isSigned(rhs);
    }
    if (lhs.hasUnpackedDimensions() && rhs.hasUnpackedDimensions()) {
        return lhs.outerRange().size() == rhs.outerRange().size() &&
               equivalent(lhs.arrayElementType(), rhs.arrayElementType());
    }
    return sameType(lhs, rhs);
}

void checkAssign(const Type& target, const Type& source,
                 const std::optional<SourceLoc>& loc, std::string_view message) {
    if (target.packed() && source.packed() && !target.isEnum()) return;
    if (equivalent(target, source)) return;
    if (!message.empty()) throw CompilerError(std::string(message), loc);
    if (target.packed() && target.isEnum()) {
        throw CompilerError(std::format("assignment to enum '{}' requires an explicit cast "
                                        "(IEEE 1800-2023 6.19.3)",
                                        target.enumInfo().type_name), loc);
    }
    throw CompilerError("assignment requires equivalent unpacked types (IEEE 1800-2023 7.6)", loc);
}

} // namespace mate
