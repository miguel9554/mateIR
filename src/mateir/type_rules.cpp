#include "mateir/type_rules.h"

#include <format>

namespace mate {

int arrayWidth(int elementWidth, Dimension range, const std::optional<SourceLoc>& loc) {
    return checkedTypeWidth(static_cast<int64_t>(elementWidth) * range.size(loc), loc);
}

int width(const Type& type, const std::optional<SourceLoc>& loc) {
    int bits = type.packedElementWidth();
    if (type.hasStructBase()) {
        bits = 0;
        for (const auto& field : type.structInfo().fields) {
            if (!field.type) throw CompilerError("Cannot determine bit-stream width for type", loc);
            bits = checkedTypeWidth(static_cast<int64_t>(bits) + width(*field.type, loc), loc);
        }
        for (const auto& range : type.packedDimensions()) bits = arrayWidth(bits, range, loc);
    }
    for (const auto& range : type.unpackedDimensions()) bits = arrayWidth(bits, range, loc);
    return bits;
}

Dimension indexRange(const Type& type, const std::optional<SourceLoc>& loc) {
    if (!type.unpackedDimensions().empty()) return type.unpackedDimensions().front();
    if (!type.packedDimensions().empty()) return type.packedDimensions().front();
    if (type.hasUnpackedStructBase() || type.packedElementWidth() <= 0)
        throw CompilerError("Select on an expression without a known width is not supported", loc);
    // Commit C separates scalar logic from a one-bit array and uses the enum base range.
    return {type.packedElementWidth() - 1, 0};
}

Type indexedType(const Type& type, const std::optional<SourceLoc>& loc) {
    (void)indexRange(type, loc);
    if (!type.unpackedDimensions().empty()) return type.arrayElementType();
    if (type.packedDimensions().empty()) return Type::makeInteger(1, false);
    // Commit C gives a selected packed element its own sign.
    return type.arrayElementType().withSign(false);
}

Type slicedType(const Type& type, Dimension range, bool indexed,
                const std::optional<SourceLoc>& loc) {
    if (!type.unpackedDimensions().empty()) return type.withOuterSlice(range, loc);
    (void)indexRange(type, loc);
    const auto stride = type.packedDimensions().empty() ? 1 : type.arrayElementType().packedElementWidth();
    // Commit C keeps the range and shape of indexed and vector part-selects.
    if (indexed || type.packedDimensions().empty() || (stride == 1 && !type.usesElementLeaves()))
        return Type::makeInteger(arrayWidth(stride, range, loc), false);
    return type.withOuterSlice(range, loc).withSign(false);
}

const StructField* findField(const Type& type, std::string_view name) {
    const bool isUnion = type.isUnion();
    if (!isUnion && !type.isStructType()) return nullptr;
    const auto& fields = isUnion ? type.unionInfo().members : type.structInfo().fields;
    for (const auto& field : fields) {
        if (field.name == name && field.type) return &field;
    }
    return nullptr;
}

const Type& fieldType(const Type& type, std::string_view name, const std::optional<SourceLoc>& loc) {
    if (const auto* field = findField(type, name)) return *field->type;
    const bool isUnion = type.isUnion();
    if (!isUnion && !type.isStructType())
        throw CompilerError("Member access on non-struct expression", loc);
    throw CompilerError(std::format("Unknown {} '{}' on {} type '{}'",
                        isUnion ? "member" : "field", name, isUnion ? "union" : "struct",
                        isUnion ? type.unionInfo().type_name : type.structInfo().type_name), loc);
}

bool isSigned(const Type& type) {
    // Commit C takes an enum's sign from its base type.
    const auto* integer = std::get_if<IntegerInfo>(&type.baseMetadata());
    return integer && integer->is_signed;
}

} // namespace mate
