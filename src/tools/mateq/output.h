#pragma once

// The mateq/1 response envelope and its JSON / text renderings.

#include "util/source_loc.h"

#include <nlohmann/json.hpp>

#include <optional>
#include <string>

namespace mateq {

using json = nlohmann::ordered_json;

struct Envelope {
    std::string sha256;
    int format_version = 0;
    std::string mate_version;
    std::string top;
    json query;
    json result;
    bool truncated = false;
    bool max_reached = false;   // emitted only when true
    size_t total = 0;
    size_t limit = 200;
    size_t offset = 0;
    std::string ssa;     // expr: SSA text body
    json other_ir;       // diff: second IR identity ("other_ir" in the envelope), null otherwise
};

// One line per response: the envelope as compact JSON.
std::string renderJson(const Envelope& env);
// The same result for humans (header, then an indented rendering of result, then a truncation note).
std::string renderText(const Envelope& env);
// expr --format ssa: the text header, the SSA body, the same trailer.
std::string renderSsa(const Envelope& env);

// "basename(file):line" or null: no absolute paths in output.
json locJson(const std::optional<mate::SourceLoc>& loc);

} // namespace mateq
