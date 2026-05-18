#pragma once

#include <optional>
#include <stdexcept>
#include <string>

namespace slang {
class SourceManager;
namespace syntax {
class SyntaxNode;
}
}

namespace mate {

struct SourceLoc {
    std::string file;
    size_t line;
    size_t column;

    std::string str() const {
        return file + ":" + std::to_string(line) + ":" + std::to_string(column);
    }
};

inline SourceLoc unknownSourceLoc() {
    return SourceLoc{"<unknown>", 0, 0};
}

inline SourceLoc requireSourceLoc(SourceLoc loc) {
    return loc;
}

inline SourceLoc requireSourceLoc(const std::optional<SourceLoc>& loc) {
    return loc.value_or(unknownSourceLoc());
}

struct DFGNode; // forward declare for errorNode

class CompilerError : public std::runtime_error {
public:
    std::optional<SourceLoc> loc;
    const DFGNode* errorNode = nullptr;

    explicit CompilerError(const std::string& msg,
                           std::optional<SourceLoc> loc = std::nullopt)
        : std::runtime_error(loc ? loc->str() + ": " + msg : msg),
          loc(std::move(loc)) {}

    CompilerError(const std::string& msg,
                  const slang::syntax::SyntaxNode& node,
                  const slang::SourceManager& sm);

    CompilerError(const std::string& msg, const DFGNode* node);
};

class DFGInvariantError : public std::runtime_error {
public:
    std::optional<SourceLoc> loc;
    const DFGNode* errorNode = nullptr;

    explicit DFGInvariantError(const std::string& msg,
                               std::optional<SourceLoc> loc = std::nullopt)
        : std::runtime_error(loc ? loc->str() + ": " + msg : msg),
          loc(std::move(loc)) {}

    DFGInvariantError(const std::string& msg, const DFGNode* node);
};

class SimulationError : public std::runtime_error {
public:
    std::optional<SourceLoc> loc;
    const DFGNode* errorNode = nullptr;

    explicit SimulationError(const std::string& msg,
                             std::optional<SourceLoc> loc = std::nullopt)
        : std::runtime_error(loc ? loc->str() + ": " + msg : msg),
          loc(std::move(loc)) {}

    SimulationError(const std::string& msg, const DFGNode* node);
};

} // namespace mate
