#pragma once

#include "util/bit_vector_value.h"

#include <cstdint>
#include <cstdlib>
#include <ostream>
#include <stdexcept>
#include <memory>
#include <string>
#include <variant>
#include <vector>

namespace mate {

struct Type;

struct Dimension {
    int left = 0;
    int right = 0;

    int size() const { return std::abs(left - right) + 1; }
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
    // The member's value at the enum's base type: Type::width bits, EnumInfo::is_signed
    // (IEEE 1800-2023 6.19).
    BitVectorValue value;
};

struct EnumInfo {
    std::string                type_name;
    std::vector<EnumMember>    members;
    // width lives on Type::width, not here
    bool is_signed = true;  // the base integral type's sign (a plain `enum` is int)
};

struct StructField {
    std::string name;
    std::shared_ptr<Type> type;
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
    TypeKind kind = TypeKind::Integer;
    int width = 0;
    TypeMetadata metadata;
    std::vector<Dimension> packed_dims;
    std::vector<Dimension> unpacked_dims;

    void print(std::ostream& os) const;

    static Type makeInteger(int width, bool is_signed,
                            std::vector<Dimension> packed_dims = {},
                            std::vector<Dimension> unpacked_dims = {});

    static Type makeEnum(std::string type_name, int width,
                         std::vector<EnumMember> members, bool is_signed);

    static Type makeStruct(std::string type_name,
                           std::string type_identity,
                           bool is_packed,
                           std::vector<StructField> fields);

    // The sign the value has once it becomes its base integral type: an enum's base sign
    // (IEEE 1800-2023 §6.19.3), else isSigned(). isSigned() stays false for an enum.
    bool integralSigned() const {
        if (std::holds_alternative<EnumInfo>(metadata)) return std::get<EnumInfo>(metadata).is_signed;
        return isSigned();
    }

    bool isSigned() const {
        if (std::holds_alternative<IntegerInfo>(metadata)) {
            return std::get<IntegerInfo>(metadata).is_signed;
        }
        return false;
    }

    // A packed array of enums (`state_e [3:0]`) is an integral vector, not an
    // enum value; it keeps kind Enum so selecting an element yields the enum.
    bool isEnum() const { return kind == TypeKind::Enum && packed_dims.empty(); }
    bool isStruct() const { return kind == TypeKind::Struct; }
    bool isUnion() const {
        return kind == TypeKind::Union && packed_dims.empty() && unpacked_dims.empty();
    }
    bool isPackedStruct() const { return isStruct() && structInfo().is_packed; }
    // One unpacked struct (not an array of them): no bit pattern and no width of its own.
    bool isUnpackedStruct() const {
        return isStruct() && !structInfo().is_packed && unpacked_dims.empty();
    }
    // Struct with no packed and no unpacked dimensions.
    bool isSingleStruct() const {
        return isStruct() && packed_dims.empty() && unpacked_dims.empty();
    }
    // True when the type is an array whose elements are separate leaves:
    // any unpacked array, or a packed array of structs.
    bool hasElementLeaves() const {
        return !unpacked_dims.empty() || (isStruct() && !packed_dims.empty());
    }
    // The outermost array dimension: first unpacked dim if any, else first
    // packed dim.
    const Dimension& outerDim() const {
        if (!unpacked_dims.empty()) return unpacked_dims.front();
        if (!packed_dims.empty()) return packed_dims.front();
        throw std::logic_error("Type::outerDim: type has no dimensions");
    }
    // The type with its outermost array dimension stripped. Stripping a
    // packed dim divides the width by that dim's size.
    Type elementType() const {
        Type elem = *this;
        if (!unpacked_dims.empty()) {
            elem.unpacked_dims.erase(elem.unpacked_dims.begin());
            return elem;
        }
        if (!packed_dims.empty()) {
            const int count = packed_dims.front().size();
            if (count <= 0 || width % count != 0) {
                throw std::logic_error(
                    "Type::elementType: width is not a multiple of the outer packed dimension");
            }
            elem.width = width / count;
            elem.packed_dims.erase(elem.packed_dims.begin());
            return elem;
        }
        throw std::logic_error("Type::elementType: type has no dimensions");
    }

    bool isAggregate() const { return isStruct() || !unpacked_dims.empty(); }

    const EnumInfo& enumInfo() const {
        return std::get<EnumInfo>(metadata);
    }

    const StructInfo& structInfo() const {
        return std::get<StructInfo>(metadata);
    }

    const UnionInfo& unionInfo() const {
        return std::get<UnionInfo>(metadata);
    }
};

} // namespace mate
