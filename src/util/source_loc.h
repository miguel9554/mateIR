#pragma once

#include <algorithm>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace mate {

struct SourceLoc {
    std::string file;
    size_t line;
    size_t column;
    // Position of the enclosing declaration member in syntax-tree order: the 1-based member
    // index in the module body, then, for a member nested in generate constructs, the 1-based
    // member index inside each enclosing generate block / region, outermost first. Empty = not a
    // module-body member. Included files are already inlined, so this orders declarations
    // across files where line/column cannot.
    std::vector<uint32_t> member_path;

    std::string str() const {
        return file + ":" + std::to_string(line) + ":" + std::to_string(column);
    }

    // True when `a` is known to be before `b` in source order. Unknown (different files with
    // no member order) is false.
    static bool before(const SourceLoc& a, const SourceLoc& b) {
        // The first differing index within the common prefix orders two members; a member and
        // one nested inside it (prefix) fall through to line/column.
        const size_t common = std::min(a.member_path.size(), b.member_path.size());
        for (size_t i = 0; i < common; ++i) {
            if (a.member_path[i] != b.member_path[i]) return a.member_path[i] < b.member_path[i];
        }
        if (a.file != b.file) return false;
        return a.line != b.line ? a.line < b.line : a.column < b.column;
    }
};

struct DFGNode; // forward declare for errorNode

class CompilerError : public std::runtime_error {
public:
    std::optional<SourceLoc> loc;
    std::vector<std::string> notes;
    const DFGNode* errorNode = nullptr;

    explicit CompilerError(const std::string& msg,
                           std::optional<SourceLoc> loc = std::nullopt,
                           std::vector<std::string> notes = {})
        : std::runtime_error(loc ? loc->str() + ": " + msg : msg),
          loc(std::move(loc)), notes(std::move(notes)) {}

    CompilerError(const std::string& msg, const DFGNode* node);
};

} // namespace mate
