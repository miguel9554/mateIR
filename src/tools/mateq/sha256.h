#pragma once

#include <string>

namespace mateq {

// Lowercase hex SHA-256 of the given bytes.
std::string sha256Hex(const std::string& data);

} // namespace mateq
