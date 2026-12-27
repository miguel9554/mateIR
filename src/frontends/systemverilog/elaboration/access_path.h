#pragma once

#include "util/source_loc.h"

#include <map>
#include <optional>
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
struct ParameterContext;
struct ConstScope;
struct PackageEntry;
using PackageRegistry = std::map<std::string, PackageEntry>;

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

// `base[i].param`: every element of an interface array has the same parameters, so the index
// selects nothing. If the first member step of `path` follows indices and names a parameter of
// the interface `base`, checks them against the array's range, makes "base.param" the root and
// drops those steps; a select after the member stays. Returns whether it did.
bool joinInterfaceArrayParameter(AccessPath& path, const ParameterContext& params,
                                 const PackageRegistry* packages, const ConstScope& scope,
                                 const slang::SourceManager* sm);

}  // namespace mate
