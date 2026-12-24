#pragma once

#include "util/bit_vector_value.h"
#include "util/source_loc.h"

#include <cstdint>
#include <cstdlib>
#include <limits>
#include <ostream>
#include <ranges>
#include <span>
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

struct PackedType;
struct UnpackedType;
using PT = std::shared_ptr<const PackedType>;
using UT = std::shared_ptr<const UnpackedType>;

struct TypeName {
    std::string type_name;
    std::string type_identity;
};

template <class Element>
struct TypeArray {
    Dimension range;
    Element element;
};

template <class Element>
struct TypeField {
    std::string name;
    Element type;
};

template <class Element>
struct TypeStruct : TypeName {
    std::vector<TypeField<Element>> fields;
};

template <class Element>
struct TypeUnion : TypeName {
    std::vector<TypeField<Element>> members;
};

struct EnumMember {
    std::string name;
    // The member's value at the enum base width and sign (IEEE 1800-2023 6.19).
    BitVectorValue value;
};

struct EnumInfo : TypeName {
    PT base;
    std::vector<EnumMember> members;
};

using StructField = TypeField<Type>;
struct StructInfo;
struct UnionInfo;

struct Type {
    explicit Type(PT packed);
    explicit Type(UT unpacked);
    // Copy the immutable handle even when passed as an rvalue. Callers can
    // inspect an expression's type in the same call that consumes the expression.
    Type(const Type&) = default;
    Type& operator=(const Type&) = default;

    const PT* packed() const { return std::get_if<PT>(&value); }
    const UT* unpacked() const { return std::get_if<UT>(&value); }

    TypeKind baseKind() const;
    const TypeName* baseName() const;
    int width() const;
    int packedElementWidth() const;
    bool hasPackedDimensions() const;
    bool hasUnpackedDimensions() const;
    std::vector<Dimension> packedRanges() const;
    std::vector<Dimension> unpackedRanges() const;
    Dimension outerRange() const;

    static Type makeInteger(int width, bool is_signed,
                            std::vector<Dimension> packed_dims = {});
    static Type makePredefinedInteger(int width, bool is_signed);
    static Type makeVector(int width, bool is_signed);
    bool isPredefinedInteger() const { return predefinedInteger; }
    static Type makeEnum(TypeName name, const Type& base, std::vector<EnumMember> members);
    static Type makeStruct(TypeName name, bool is_packed, std::vector<StructField> fields,
                           const std::optional<SourceLoc>& loc = std::nullopt);
    static Type makeUnion(TypeName name, std::vector<StructField> members);
    static Type makeArray(Dimension range, const Type& element, bool packed,
                          const std::optional<SourceLoc>& loc = std::nullopt);

    Type withPackedDimensions(const std::vector<Dimension>& outer,
                              const std::optional<SourceLoc>& loc = std::nullopt) const;
    Type withUnpackedDimensions(const std::vector<Dimension>& outer,
                                const std::optional<SourceLoc>& loc = std::nullopt) const;
    Type withoutUnpackedDimensions() const;
    Type withOuterSlice(Dimension range, const std::optional<SourceLoc>& loc = std::nullopt) const;
    Type withSign(bool is_signed) const;
    Type integerWithSign(bool is_signed) const;
    void print(std::ostream& os) const;

    bool integerSigned() const;
    bool integralSigned() const;
    bool isEnum() const { return baseKind() == TypeKind::Enum && !hasPackedDimensions(); }
    bool hasStructBase() const { return baseKind() == TypeKind::Struct; }
    bool hasStructBaseWithoutUnpackedDimensions() const {
        return hasStructBase() && !hasUnpackedDimensions();
    }
    bool isUnion() const {
        return baseKind() == TypeKind::Union && !hasPackedDimensions() && !hasUnpackedDimensions();
    }
    bool hasPackedStructBase() const;
    bool hasUnpackedStructBase() const { return hasStructBase() && !hasPackedStructBase(); }
    bool isUnpackedStruct() const { return hasUnpackedStructBase() && !hasUnpackedDimensions(); }
    bool isStructType() const {
        return hasStructBase() && !hasPackedDimensions() && !hasUnpackedDimensions();
    }
    bool isArrayOfStructs() const { return hasStructBase() && !isStructType(); }
    bool usesElementLeaves() const { return hasUnpackedDimensions() || isArrayOfStructs(); }
    bool usesAggregateStorage() const { return hasStructBase() || hasUnpackedDimensions(); }
    Type arrayElementType() const;

    const EnumInfo& enumInfo() const;
    StructInfo structInfo() const;
    UnionInfo unionInfo() const;

private:
    const Type& unpackedElement() const;
    const PackedType* packedBase() const;
    const UnpackedType* unpackedBase() const;
    std::variant<PT, UT> value;
    // Declaration provenance used while resolving typedefs, outside the IR type shape.
    bool predefinedInteger = false;
};

struct Scalar {};
using PackedArray = TypeArray<PT>;

struct PackedType {
    using Shape = std::variant<Scalar, EnumInfo, PackedArray, TypeStruct<PT>, TypeUnion<PT>>;
    const Shape shape;
    const bool is_signed;
    const int width;
};

struct UnpackedType {
    using Shape = std::variant<TypeArray<Type>, TypeStruct<Type>, TypeUnion<Type>>;
    const Shape shape;
    const int width;
};

struct FieldView {
    const std::string& name;
    Type type;
};

class TypeFields {
public:
    explicit TypeFields(std::span<const TypeField<PT>> fields) : fields(fields) {}
    explicit TypeFields(std::span<const StructField> fields) : fields(fields) {}

    size_t size() const;
    FieldView operator[](size_t i) const;
    auto values() const {
        return std::views::iota(size_t{0}, size()) |
            std::views::transform([fields = *this](size_t i) { return fields[i]; });
    }

private:
    std::variant<std::span<const TypeField<PT>>, std::span<const StructField>> fields;
};

struct StructInfo {
    const std::string& type_name;
    const std::string& type_identity;
    bool is_packed;
    TypeFields fields;
};

struct UnionInfo {
    const std::string& type_name;
    const std::string& type_identity;
    TypeFields members;
};

} // namespace mate
