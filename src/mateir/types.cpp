#include "mateir/types.h"
#include "mateir/type_rules.h"

#include <array>
#include <utility>

namespace mate {

namespace {

Type packedType(PackedType::Shape shape, bool sign, int bits) {
    return Type(std::make_shared<const PackedType>(PackedType{std::move(shape), sign, bits}));
}

Type unpackedType(UnpackedType::Shape shape, int bits) {
    return Type(std::make_shared<const UnpackedType>(UnpackedType{std::move(shape), bits}));
}

const PT& requirePacked(const Type& type, const std::optional<SourceLoc>& loc = std::nullopt) {
    if (const auto* packed = type.packed()) return *packed;
    throw CompilerError("Packed type cannot contain an unpacked type", loc);
}

const PackedType* packedElement(const PackedType* type) {
    const auto* array = std::get_if<PackedArray>(&type->shape);
    return array ? array->element.get() : nullptr;
}

} // namespace

Type::Type(PT packed) : value(std::move(packed)) {
    if (!*this->packed()) throw std::logic_error("Null packed type");
}

Type::Type(UT unpacked) : value(std::move(unpacked)) {
    if (!*this->unpacked()) throw std::logic_error("Null unpacked type");
}

Type Type::makeInteger(int bits, bool sign, std::vector<Dimension> ranges) {
    static const Type unsignedBit = packedType(Scalar{}, false, 1);
    static const Type signedBit = packedType(Scalar{}, true, 1);
    int leafBits = checkedTypeWidth(bits);
    for (const auto& range : ranges) {
        const int count = range.size();
        if (leafBits % count != 0) {
            throw std::logic_error("Type::elementType: width is not a multiple of the outer packed dimension");
        }
        leafBits /= count;
    }
    if (leafBits == 0) throw CompilerError("Integer width must be positive");
    const auto plainVector = [](int width, bool signedVector) {
        const Type& bit = signedVector ? signedBit : unsignedBit;
        return width == 1 ? bit : packedType(
            PackedArray{{{width - 1, 0}, *bit.packed()}, true}, signedVector, width);
    };
    static const auto smallIntegers = [&] {
        std::array<std::array<PT, 64>, 2> types;
        for (size_t s = 0; s < types.size(); ++s) {
            for (size_t i = 0; i < types[s].size(); ++i) {
                types[s][i] = *plainVector(static_cast<int>(i + 1), s != 0).packed();
            }
        }
        return types;
    }();
    const Type leaf = leafBits <= static_cast<int>(smallIntegers[0].size())
        ? Type(smallIntegers[sign][leafBits - 1]) : plainVector(leafBits, sign);
    return ranges.empty() ? leaf : leaf.withPackedDimensions(ranges);
}

Type Type::makeEnum(TypeName name, const Type& base, std::vector<EnumMember> members) {
    const auto& packed = requirePacked(base);
    return packedType(EnumInfo{std::move(name), packed, std::move(members)},
                      packed->is_signed, packed->width);
}

Type Type::makeStruct(TypeName name, bool packed, std::vector<StructField> fields,
                      const std::optional<SourceLoc>& loc) {
    int bits = 0;
    for (const auto& field : fields) {
        bits = checkedTypeWidth(static_cast<int64_t>(bits) + field.type.width(), loc);
    }
    if (!packed) return unpackedType(TypeStruct<Type>{std::move(name), std::move(fields)}, bits);

    std::vector<TypeField<PT>> packedFields;
    packedFields.reserve(fields.size());
    for (auto& field : fields) {
        packedFields.push_back({std::move(field.name), requirePacked(field.type, loc)});
    }
    return packedType(TypeStruct<PT>{std::move(name), std::move(packedFields)}, false, bits);
}

Type Type::makeUnion(TypeName name, std::vector<StructField> members) {
    if (members.empty() || members.front().type.width() <= 0)
        throw CompilerError("packed union must have a positive width");
    const int bits = members.front().type.width();
    std::vector<TypeField<PT>> packedMembers;
    packedMembers.reserve(members.size());
    for (auto& member : members) {
        const auto& packed = requirePacked(member.type);
        if (packed->width != bits) throw CompilerError("packed union members must have equal widths");
        packedMembers.push_back({std::move(member.name), packed});
    }
    return packedType(TypeUnion<PT>{std::move(name), std::move(packedMembers)}, false, bits);
}

Type Type::makeArray(Dimension range, const Type& element, bool packed,
                     const std::optional<SourceLoc>& loc) {
    const int bits = arrayWidth(element.width(), range, loc);
    if (!packed) return unpackedType(TypeArray<Type>{range, element}, bits);
    const auto& pt = requirePacked(element, loc);
    // Commit C sets the sign on each packed level independently.
    return packedType(PackedArray{{range, pt}}, pt->is_signed, bits);
}

Type Type::withPackedDimensions(const std::vector<Dimension>& outer,
                                const std::optional<SourceLoc>& loc) const {
    Type result = *this;
    for (const auto& range : outer | std::views::reverse) {
        result = makeArray(range, result, true, loc);
    }
    return result;
}

Type Type::withUnpackedDimensions(const std::vector<Dimension>& outer,
                                  const std::optional<SourceLoc>& loc) const {
    Type result = *this;
    for (const auto& range : outer | std::views::reverse) {
        result = makeArray(range, result, false, loc);
    }
    return result;
}

Type Type::withoutUnpackedDimensions() const {
    return unpackedElement();
}

const Type& Type::unpackedElement() const {
    const Type* current = this;
    while (const auto* ut = current->unpacked()) {
        const auto* array = std::get_if<TypeArray<Type>>(&(*ut)->shape);
        if (!array) break;
        current = &array->element;
    }
    return *current;
}

Type Type::withOuterSlice(Dimension range, const std::optional<SourceLoc>& loc) const {
    return makeArray(range, arrayElementType(), !hasUnpackedDimensions(), loc);
}

int Type::width() const {
    return std::visit([](const auto& type) { return type->width; }, value);
}

int Type::packedElementWidth() const {
    const Type& element = unpackedElement();
    // Commit C revisits callers that use zero to represent unpacked structure storage.
    return element.packed() ? element.width() : 0;
}

bool Type::hasUnpackedDimensions() const {
    const auto* ut = unpacked();
    return ut && std::holds_alternative<TypeArray<Type>>((*ut)->shape);
}

bool Type::hasPackedDimensions() const {
    const Type& element = unpackedElement();
    const auto* pt = element.packed();
    const auto* array = pt ? std::get_if<PackedArray>(&(*pt)->shape) : nullptr;
    // Commit C counts the range of integers built from a width alone.
    return array && !array->width_only;
}

std::vector<Dimension> Type::packedRanges() const {
    std::vector<Dimension> ranges;
    const Type& element = unpackedElement();
    const auto* pt = element.packed();
    for (const PackedType* current = pt ? pt->get() : nullptr; current; current = packedElement(current)) {
        const auto* array = std::get_if<PackedArray>(&current->shape);
        // Commit C keeps the range of integers built from a width alone.
        if (!array || array->width_only) break;
        ranges.push_back(array->range);
    }
    return ranges;
}

std::vector<Dimension> Type::unpackedRanges() const {
    std::vector<Dimension> ranges;
    Type element = *this;
    while (element.hasUnpackedDimensions()) {
        ranges.push_back(element.outerRange());
        element = element.arrayElementType();
    }
    return ranges;
}

Dimension Type::outerRange() const {
    if (const auto* ut = unpacked()) {
        if (const auto* array = std::get_if<TypeArray<Type>>(&(*ut)->shape)) return array->range;
    } else if (const auto* array = std::get_if<PackedArray>(&(*packed())->shape)) {
        return array->range;
    }
    throw std::logic_error("Type::outerRange: type has no dimensions");
}

Type Type::arrayElementType() const {
    if (const auto* ut = unpacked()) {
        if (const auto* array = std::get_if<TypeArray<Type>>(&(*ut)->shape)) return array->element;
    } else if (const auto* array = std::get_if<PackedArray>(&(*packed())->shape)) {
        return Type(array->element);
    }
    throw std::logic_error("Type::elementType: type has no dimensions");
}

const PackedType* Type::packedBase() const {
    const Type& element = unpackedElement();
    const auto* pt = element.packed();
    if (!pt) return nullptr;
    const PackedType* current = pt->get();
    while (const auto* child = packedElement(current)) current = child;
    return current;
}

const UnpackedType* Type::unpackedBase() const {
    const Type& element = unpackedElement();
    const auto* ut = element.unpacked();
    return ut ? ut->get() : nullptr;
}

TypeKind Type::baseKind() const {
    if (const auto* pt = packedBase()) {
        if (std::holds_alternative<Scalar>(pt->shape)) return TypeKind::Integer;
        if (std::holds_alternative<EnumInfo>(pt->shape)) return TypeKind::Enum;
        if (std::holds_alternative<TypeStruct<PT>>(pt->shape)) return TypeKind::Struct;
        return TypeKind::Union;
    }
    return std::holds_alternative<TypeStruct<Type>>(unpackedBase()->shape)
        ? TypeKind::Struct : TypeKind::Union;
}

const TypeName* Type::baseName() const {
    if (const auto* pt = packedBase()) {
        if (const auto* e = std::get_if<EnumInfo>(&pt->shape)) return e;
        if (const auto* s = std::get_if<TypeStruct<PT>>(&pt->shape)) return s;
        return std::get_if<TypeUnion<PT>>(&pt->shape);
    }
    const auto& shape = unpackedBase()->shape;
    if (const auto* s = std::get_if<TypeStruct<Type>>(&shape)) return s;
    return std::get_if<TypeUnion<Type>>(&shape);
}

bool Type::hasPackedStructBase() const {
    const auto* pt = packedBase();
    return pt && std::holds_alternative<TypeStruct<PT>>(pt->shape);
}

const EnumInfo& Type::enumInfo() const {
    const auto* pt = packedBase();
    if (!pt) throw std::bad_variant_access{};
    return std::get<EnumInfo>(pt->shape);
}

StructInfo Type::structInfo() const {
    if (const auto* pt = packedBase()) {
        const auto& s = std::get<TypeStruct<PT>>(pt->shape);
        return {s.type_name, s.type_identity, true, TypeFields(s.fields)};
    }
    const auto& s = std::get<TypeStruct<Type>>(unpackedBase()->shape);
    return {s.type_name, s.type_identity, false, TypeFields(s.fields)};
}

UnionInfo Type::unionInfo() const {
    if (const auto* pt = packedBase()) {
        const auto& u = std::get<TypeUnion<PT>>(pt->shape);
        return {u.type_name, u.type_identity, TypeFields(u.members)};
    }
    const auto& u = std::get<TypeUnion<Type>>(unpackedBase()->shape);
    return {u.type_name, u.type_identity, TypeFields(u.members)};
}

size_t TypeFields::size() const {
    return std::visit([](const auto& list) { return list.size(); }, fields);
}

FieldView TypeFields::operator[](size_t i) const {
    return std::visit([i](const auto& list) -> FieldView {
        return {list[i].name, Type(list[i].type)};
    }, fields);
}

Type Type::withSign(bool sign) const {
    // Commit C changes only the outer packed sign and allows non-integers.
    if (baseKind() != TypeKind::Integer || integerSigned() == sign) return *this;
    return integerWithSign(sign);
}

bool Type::integerSigned() const {
    const auto* pt = packedBase();
    return pt && std::holds_alternative<Scalar>(pt->shape) && pt->is_signed;
}

bool Type::integralSigned() const {
    // Commit C reads the packed level's sign rather than the enum's base sign.
    if (baseKind() == TypeKind::Enum) return Type(enumInfo().base).integerSigned();
    return integerSigned();
}

Type Type::integerWithSign(bool sign) const {
    // Commit C makes sign casts return flat vectors.
    return makeInteger(packedElementWidth(), sign, packedRanges())
        .withUnpackedDimensions(unpackedRanges());
}

void Type::print(std::ostream& os) const {
    switch (baseKind()) {
        case TypeKind::Integer: os << "Integer"; break;
        case TypeKind::Enum: os << "Enum(" << enumInfo().type_name << ")"; break;
        case TypeKind::Struct: os << "Struct(" << structInfo().type_name << ")"; break;
        case TypeKind::Union: os << "Union(" << unionInfo().type_name << ")"; break;
    }
    const auto ranges = packedRanges();
    if (ranges.empty()) {
        os << "[" << packedElementWidth() << "]";
    } else {
        for (const auto& range : ranges) os << "[" << range.left << ":" << range.right << "]";
    }
    if (baseKind() == TypeKind::Integer) os << (integerSigned() ? " signed" : " unsigned");
}

} // namespace mate
