#pragma once

#include <optional>
#include <stdexcept>
#include <string>

namespace mate {

struct SourceLoc {
    std::string file;
    size_t line;
    size_t column;
    // Position of the enclosing module-body member in syntax-tree order (1-based; 0 = not a
    // module-body member). Included files are already inlined, so this orders declarations
    // across files where line/column cannot.
    size_t member_order = 0;

    std::string str() const {
        return file + ":" + std::to_string(line) + ":" + std::to_string(column);
    }

    // True when `a` is known to be before `b` in source order. Unknown (different files with
    // no member order) is false.
    static bool before(const SourceLoc& a, const SourceLoc& b) {
        if (a.member_order != 0 && b.member_order != 0 && a.member_order != b.member_order) {
            return a.member_order < b.member_order;
        }
        if (a.file != b.file) return false;
        return a.line != b.line ? a.line < b.line : a.column < b.column;
    }
};

struct DFGNode; // forward declare for errorNode

class CompilerError : public std::runtime_error {
public:
    std::optional<SourceLoc> loc;
    const DFGNode* errorNode = nullptr;

    explicit CompilerError(const std::string& msg,
                           std::optional<SourceLoc> loc = std::nullopt)
        : std::runtime_error(loc ? loc->str() + ": " + msg : msg),
          loc(std::move(loc)) {}

    CompilerError(const std::string& msg, const DFGNode* node);
};

} // namespace mate
