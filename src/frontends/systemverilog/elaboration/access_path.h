#pragma once

#include "util/source_loc.h"

#include <string>
#include <vector>

namespace slang {
class SourceManager;
namespace syntax {
struct ExpressionSyntax;
struct SelectorSyntax;
}
}

namespace mate {

struct ResolutionContext;

struct AccessStep {
    enum class Kind { Member, Index, Range, IndexedUp, IndexedDown };

    Kind kind;
    std::optional<SourceLoc> loc;
    std::string member;
    const slang::syntax::ExpressionSyntax* first = nullptr;
    const slang::syntax::ExpressionSyntax* second = nullptr;
    const slang::syntax::SelectorSyntax* selector = nullptr;
    const slang::syntax::ExpressionSyntax* owner = nullptr;
};

struct AccessRoot {
    const slang::syntax::ExpressionSyntax* expression = nullptr;
    std::optional<SourceLoc> loc;
    std::string name;
    std::string package;
    std::string interfaceBase;
    std::string interfaceMember;
};

struct AccessPath {
    AccessRoot root;
    std::vector<AccessStep> steps;
};

AccessPath parseAccessPath(const slang::syntax::ExpressionSyntax& expr,
                           const slang::SourceManager* sm);
inline AccessPath parseAccessPath(const slang::syntax::ExpressionSyntax& expr,
                                  const slang::SourceManager& sm) {
    return parseAccessPath(expr, &sm);
}
AccessPath parseAccessPath(const slang::syntax::ExpressionSyntax& expr, ResolutionContext& ctx);

}  // namespace mate
