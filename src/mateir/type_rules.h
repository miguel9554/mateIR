#pragma once

#include "mateir/types.h"
#include "util/source_loc.h"

#include <string_view>

namespace mate {

Type indexedType(const Type& type, const std::optional<SourceLoc>& loc = std::nullopt);
Type slicedType(const Type& type, Dimension range, bool indexed = false,
                const std::optional<SourceLoc>& loc = std::nullopt);
Type fieldType(const Type& type, std::string_view name,
                      const std::optional<SourceLoc>& loc = std::nullopt);
std::optional<size_t> findField(const TypeFields& fields, std::string_view name);
int width(const Type& type, const std::optional<SourceLoc>& loc = std::nullopt);
int arrayWidth(int elementWidth, Dimension range, const std::optional<SourceLoc>& loc);
Dimension indexRange(const Type& type, const std::optional<SourceLoc>& loc = std::nullopt);
bool isSigned(const Type& type);
bool sameType(const Type& lhs, const Type& rhs);
bool equivalent(const Type& lhs, const Type& rhs);
void checkAssign(const Type& target, const Type& source,
                 const std::optional<SourceLoc>& loc,
                 std::string_view message = {});

} // namespace mate
