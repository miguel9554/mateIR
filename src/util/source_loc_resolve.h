#pragma once

#include "util/source_loc.h"
#include "slang/syntax/AllSyntax.h"
#include "slang/syntax/SyntaxNode.h"
#include "slang/text/SourceManager.h"

namespace mate {

// 1-based index of the module-body member containing `node`; 0 when there is none.
inline size_t moduleMemberOrder(const slang::syntax::SyntaxNode& node) {
    const slang::syntax::SyntaxNode* cur = &node;
    while (cur->parent) {
        if (cur->parent->kind == slang::syntax::SyntaxKind::ModuleDeclaration) {
            const auto& members = cur->parent->as<slang::syntax::ModuleDeclarationSyntax>().members;
            for (size_t i = 0; i < members.size(); ++i) {
                if (members[i] == cur) return i + 1;
            }
            return 0;
        }
        cur = cur->parent;
    }
    return 0;
}

inline SourceLoc resolveSourceLoc(const slang::syntax::SyntaxNode& node,
                                  const slang::SourceManager& sm) {
    auto loc = node.sourceRange().start();
    return SourceLoc{
        .file = std::string(sm.getFileName(loc)),
        .line = sm.getLineNumber(loc),
        .column = sm.getColumnNumber(loc),
        .member_order = moduleMemberOrder(node),
    };
}

} // namespace mate
