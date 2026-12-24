#pragma once

#include "util/bit_vector_value.h"
#include "util/source_loc.h"

#include <cstdint>
#include <cstdlib>
#include <limits>
#include <ostream>
#include <stdexcept>
#include <memory>
#include <string>
#include <variant>
#include <vector>

namespace mate {

struct Type;

inline int checkedTypeWidth(int64_t bits, const std::optional<SourceLoc>& loc = std::nullopt) {
    if (bits > std::numeric_limits<int>::max())
        throw CompilerError("Type is too wide: more than 2147483647 bits", loc);
    if (bits < 0) throw CompilerError("Type width cannot be negative", loc);
    return static_cast<int>(bits);
}

struct Dimension {
    int left = 0;
    int right = 0;

    int size(const std::optional<SourceLoc>& loc = std::nullopt) const {
        return checkedTypeWidth(std::abs(static_cast<int64_t>(left) - right) + 1, loc);
    }
    bool operator==(const Dimension&) const = default;
};

enum class TypeKind {
    Integer,
    Enum,
    Struct,
    Union,
};

enum class SyncKind {
    Sync,   // belongs to a clock domain, advances on clock edges
    Clock,  // is itself a clock signal (async)
    Reset,  // is itself a reset signal (async)
    Async,  // purely async data, no clock domain (e.g. UART rxd)
    Static, // compile-time/static value, independent of any clock domain
};

struct IntegerInfo {
    bool is_signed = false;
};

struct EnumMember {
    std::string    name;
    // The member's value at the enum's base width and sign
    // (IEEE 1800-2023 6.19).
    BitVectorValue value;
};

struct EnumInfo {
    std::string                type_name;
    std::vector<EnumMember>    members;
    bool is_signed = true;  // the base integral type's sign (a plain `enum` is int)
};

struct StructField {
    std::string name;
    std::shared_ptr<const Type> type;
};

struct StructInfo {
    std::string type_name;
    std::string type_identity;
    bool is_packed = false;
    std::vector<StructField> fields;
};

struct UnionInfo {
    std::string type_name;
    std::string type_identity;
    std::vector<StructField> members;
};

using TypeMetadata = std::variant<
    std::monostate,
    IntegerInfo,
    EnumInfo,
    StructInfo,
    UnionInfo
>;

struct Type {
    Type() = default;

    // The flat representation's innermost kind and ranges in declaration order.
    TypeKind baseKind() const { return kind; }
    const TypeMetadata& baseMetadata() const { return metadata; }
    const std::vector<Dimension>& packedDimensions() const { return packed_dims; }
    const std::vector<Dimension>& unpackedDimensions() const { return unpacked_dims; }
    // Width after dropping all unpacked dimensions. An unpacked struct has no packed width.
    int packedElementWidth() const { return packed_element_width; }

    // MateIR's existing wire format stores the packed element width and flat metadata.
    static Type fromSerializedType(TypeKind kind, int packed_element_width, TypeMetadata metadata,
                                   std::vector<Dimension> packed_dims,
                                   std::vector<Dimension> unpacked_dims);
    static Type makeUnion(int width, UnionInfo info);
    Type withPackedDimensions(const std::vector<Dimension>& outer,
                              const std::optional<SourceLoc>& loc = std::nullopt) const;
    Type withUnpackedDimensions(const std::vector<Dimension>& outer) const;
    Type withoutUnpackedDimensions() const;
    Type withOuterSlice(Dimension range, const std::optional<SourceLoc>& loc = std::nullopt) const;
    Type withSign(bool is_signed) const;
    Type integerWithSign(bool is_signed) const;

    void print(std::ostream& os) const;

    static Type makeInteger(int width, bool is_signed,
                            std::vector<Dimension> packed_dims = {},
                            std::vector<Dimension> unpacked_dims = {});

    static Type makeEnum(std::string type_name, int width,
                         std::vector<EnumMember> members, bool is_signed);

    static Type makeStruct(std::string type_name,
                           std::string type_identity,
                           bool is_packed,
                           std::vector<StructField> fields,
                           const std::optional<SourceLoc>& loc = std::nullopt);

    // The sign the value has once it becomes its base integral type: an enum's base sign
    // (IEEE 1800-2023 §6.19.3), else isSigned().
    bool integralSigned() const;

    // A packed array of enums (`state_e [3:0]`) is an integral vector, not an
    // enum value; it keeps kind Enum so selecting an element yields the enum.
    bool isEnum() const { return kind == TypeKind::Enum && packed_dims.empty(); }
    bool hasStructBase() const { return kind == TypeKind::Struct; }
    bool hasStructBaseWithoutUnpackedDimensions() const {
        return hasStructBase() && unpacked_dims.empty();
    }
    bool isUnion() const {
        return kind == TypeKind::Union && packed_dims.empty() && unpacked_dims.empty();
    }
    bool hasPackedStructBase() const { return hasStructBase() && structInfo().is_packed; }
    bool hasUnpackedStructBase() const { return hasStructBase() && !structInfo().is_packed; }
    // One unpacked struct (not an array of them).
    bool isUnpackedStruct() const {
        return hasUnpackedStructBase() && unpacked_dims.empty();
    }
    // Struct with no packed and no unpacked dimensions.
    bool isStructType() const {
        return hasStructBase() && packed_dims.empty() && unpacked_dims.empty();
    }
    bool isArrayOfStructs() const { return hasStructBase() && !isStructType(); }
    // True when the type is an array whose elements are separate leaves:
    // any unpacked array, or a packed array of structs.
    bool usesElementLeaves() const {
        return !unpacked_dims.empty() || isArrayOfStructs();
    }
    // Structural element used for storage and assignment patterns.
    // Commit C makes its sign agree with the expression returned by indexedType.
    Type arrayElementType() const {
        Type elem = *this;
        if (!unpacked_dims.empty()) {
            elem.unpacked_dims.erase(elem.unpacked_dims.begin());
            return elem;
        }
        if (!packed_dims.empty()) {
            const int count = packed_dims.front().size();
            if (packed_element_width % count != 0) {
                throw std::logic_error(
                    "Type::elementType: width is not a multiple of the outer packed dimension");
            }
            elem.packed_element_width = packed_element_width / count;
            elem.packed_dims.erase(elem.packed_dims.begin());
            return elem;
        }
        throw std::logic_error("Type::elementType: type has no dimensions");
    }

    bool usesAggregateStorage() const { return hasStructBase() || !unpacked_dims.empty(); }

    const EnumInfo& enumInfo() const {
        return std::get<EnumInfo>(baseMetadata());
    }

    const StructInfo& structInfo() const {
        return std::get<StructInfo>(baseMetadata());
    }

    const UnionInfo& unionInfo() const {
        return std::get<UnionInfo>(baseMetadata());
    }

private:
    TypeKind kind = TypeKind::Integer;
    int packed_element_width = 0;
    TypeMetadata metadata;
    std::vector<Dimension> packed_dims;
    std::vector<Dimension> unpacked_dims;
};

} // namespace mate
