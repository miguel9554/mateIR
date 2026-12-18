#pragma once

#include <algorithm>
#include <vector>

#include "util/source_loc.h"
#include "slang/syntax/AllSyntax.h"
#include "slang/syntax/SyntaxNode.h"
#include "slang/text/SourceManager.h"

namespace mate {

// The member list of a node that holds declaration members: the module body, a generate block
// or a generate region; nullptr for any other node.
inline const slang::syntax::SyntaxList<slang::syntax::MemberSyntax>* declarationMembers(
        const slang::syntax::SyntaxNode& node) {
    using slang::syntax::SyntaxKind;
    switch (node.kind) {
        case SyntaxKind::ModuleDeclaration:
        case SyntaxKind::InterfaceDeclaration:
            return &node.as<slang::syntax::ModuleDeclarationSyntax>().members;
        case SyntaxKind::GenerateBlock:
            return &node.as<slang::syntax::GenerateBlockSyntax>().members;
        case SyntaxKind::GenerateRegion:
            return &node.as<slang::syntax::GenerateRegionSyntax>().members;
        default:
            return nullptr;
    }
}

// SourceLoc::member_path of `node`: 1-based member index in each enclosing member list up to the
// module body, outermost first; empty when `node` is not inside a module body.
inline std::vector<uint32_t> moduleMemberPath(const slang::syntax::SyntaxNode& node) {
    std::vector<uint32_t> path;
    const slang::syntax::SyntaxNode* cur = &node;
    while (cur->parent) {
        if (const auto* members = declarationMembers(*cur->parent)) {
            uint32_t index = 0;
            for (size_t i = 0; i < members->size(); ++i) {
                if ((*members)[i] == cur) { index = static_cast<uint32_t>(i + 1); break; }
            }
            if (index == 0) return {};
            path.push_back(index);
            if (cur->parent->kind == slang::syntax::SyntaxKind::ModuleDeclaration ||
                cur->parent->kind == slang::syntax::SyntaxKind::InterfaceDeclaration) {
                std::reverse(path.begin(), path.end());
                return path;
            }
        }
        cur = cur->parent;
    }
    return {};
}

inline SourceLoc resolveSourceLoc(const slang::syntax::SyntaxNode& node,
                                  const slang::SourceManager& sm) {
    auto loc = node.sourceRange().start();
    return SourceLoc{
        .file = std::string(sm.getFileName(loc)),
        .line = sm.getLineNumber(loc),
        .column = sm.getColumnNumber(loc),
        .member_path = moduleMemberPath(node),
    };
}

} // namespace mate
