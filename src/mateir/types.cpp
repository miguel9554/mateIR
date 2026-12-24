#include "mateir/types.h"
#include "mateir/type_rules.h"

#include <utility>

namespace mate {

Type Type::makeInteger(int width, bool is_signed,
                       std::vector<Dimension> packed_dims,
                       std::vector<Dimension> unpacked_dims) {
    return fromSerializedType(TypeKind::Integer, width, IntegerInfo{is_signed},
                              std::move(packed_dims), std::move(unpacked_dims));
}

Type Type::makeEnum(std::string type_name, int width,
                    std::vector<EnumMember> members, bool is_signed) {
    return fromSerializedType(TypeKind::Enum, width,
                              EnumInfo{std::move(type_name), std::move(members), is_signed}, {}, {});
}

Type Type::makeStruct(std::string type_name,
                      std::string type_identity,
                      bool is_packed,
                      std::vector<StructField> fields,
                      const std::optional<SourceLoc>& loc) {
    int width = 0;
    if (is_packed) {
        for (const auto& field : fields) {
            width = checkedTypeWidth(static_cast<int64_t>(width) + field.type->packedElementWidth(), loc);
        }
    }
    return fromSerializedType(TypeKind::Struct, width,
                              StructInfo{std::move(type_name), std::move(type_identity),
                                         is_packed, std::move(fields)}, {}, {});
}

Type Type::fromSerializedType(TypeKind kind, int width, TypeMetadata metadata,
                             std::vector<Dimension> packed_dims,
                             std::vector<Dimension> unpacked_dims) {
    Type result;
    result.kind = kind;
    result.metadata = std::move(metadata);
    result.packed_element_width = width;
    result.packed_dims = std::move(packed_dims);
    result.unpacked_dims = std::move(unpacked_dims);
    return result;
}

Type Type::makeUnion(int width, UnionInfo info) {
    return fromSerializedType(TypeKind::Union, width, std::move(info), {}, {});
}

Type Type::withPackedDimensions(const std::vector<Dimension>& outer,
                                const std::optional<SourceLoc>& loc) const {
    Type result = *this;
    // Commit C gives each packed dimension its own sign.
    for (const auto& dim : outer) {
        result.packed_element_width = arrayWidth(result.packed_element_width, dim, loc);
    }
    result.packed_dims.insert(result.packed_dims.begin(), outer.begin(), outer.end());
    return result;
}

Type Type::withUnpackedDimensions(const std::vector<Dimension>& outer) const {
    Type result = *this;
    result.unpacked_dims.insert(result.unpacked_dims.begin(), outer.begin(), outer.end());
    return result;
}

Type Type::withoutUnpackedDimensions() const {
    Type result = *this;
    result.unpacked_dims.clear();
    return result;
}

Type Type::withOuterSlice(Dimension range, const std::optional<SourceLoc>& loc) const {
    if (!unpacked_dims.empty()) {
        Type result = *this;
        result.unpacked_dims.front() = range;
        return result;
    }
    Type result = arrayElementType();
    return result.withPackedDimensions({range}, loc);
}

Type Type::withSign(bool is_signed) const {
    Type result = *this;
    if (kind == TypeKind::Integer) result.metadata = IntegerInfo{is_signed};
    return result;
}

bool Type::integralSigned() const {
    if (const auto* e = std::get_if<EnumInfo>(&baseMetadata())) return e->is_signed;
    return isSigned(*this);
}

Type Type::integerWithSign(bool is_signed) const {
    // Commit C makes sign casts return flat vectors.
    return makeInteger(packedElementWidth(), is_signed, packed_dims, unpacked_dims);
}

void Type::print(std::ostream& os) const {
    switch (kind) {
        case TypeKind::Integer:
            os << "Integer";
            break;
        case TypeKind::Enum:
            os << "Enum(" << enumInfo().type_name << ")";
            break;
        case TypeKind::Struct:
            os << "Struct(" << structInfo().type_name << ")";
            break;
        case TypeKind::Union:
            os << "Union(" << unionInfo().type_name << ")";
            break;
    }
    if (!packed_dims.empty()) {
        for (const auto& dim : packed_dims) {
            os << "[" << dim.left << ":" << dim.right << "]";
        }
    } else {
        os << "[" << packedElementWidth() << "]";
    }
    if (const auto* intInfo = std::get_if<IntegerInfo>(&baseMetadata())) {
        os << (intInfo->is_signed ? " signed" : " unsigned");
    }
}

} // namespace mate
