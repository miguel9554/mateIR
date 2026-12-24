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
    if (type.hasUnpackedStructBase() || type.packedElementWidth() <= 0)
        throw CompilerError("Select on an expression without a known width is not supported", loc);
    // Commit C separates scalar logic from a one-bit array and uses the enum base range.
    return {type.packedElementWidth() - 1, 0};
}

Type indexedType(const Type& type, const std::optional<SourceLoc>& loc) {
    (void)indexRange(type, loc);
    if (type.hasUnpackedDimensions()) return type.arrayElementType();
    if (!type.hasPackedDimensions()) return Type::makeInteger(1, false);
    // Commit C gives a selected packed element its own sign.
    return type.arrayElementType().withSign(false);
}

Type slicedType(const Type& type, Dimension range, bool indexed,
                const std::optional<SourceLoc>& loc) {
    if (type.hasUnpackedDimensions()) return type.withOuterSlice(range, loc);
    (void)indexRange(type, loc);
    const auto stride = !type.hasPackedDimensions() ? 1 : type.arrayElementType().packedElementWidth();
    // Commit C keeps the range and shape of indexed and vector part-selects.
    if (indexed || !type.hasPackedDimensions() || (stride == 1 && !type.usesElementLeaves()))
        return Type::makeInteger(arrayWidth(stride, range, loc), false);
    return type.withOuterSlice(range, loc).withSign(false);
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
    // Commit C takes an enum's sign from its base type.
    return type.integerSigned();
}

} // namespace mate
