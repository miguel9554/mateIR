#include "frontends/systemverilog/syntax_helpers.h"

#include "util/source_loc.h"
#include "util/source_loc_resolve.h"

#include <stdexcept>
#include <vector>

#include "slang/syntax/AllSyntax.h"
#include "slang/syntax/SyntaxKind.h"
#include "frontends/systemverilog/unresolved.h"

using namespace slang::syntax;
using namespace slang::parsing;

namespace mate {

UnresolvedType extractDataType(const DataTypeSyntax& syntax) {
    // Simply capture the syntax pointer - resolution happens in pass 2
    return UnresolvedType{&syntax};
}

std::vector<UnresolvedParam> extractParameter(const ParameterDeclarationBaseSyntax* declaration,
                                             std::vector<UnresolvedParam> params,
                                             const slang::SourceManager& sm) {
    if (declaration->kind == SyntaxKind::TypeParameterDeclaration) {
        throw CompilerError("Type parameters are only supported in module headers",
                            resolveSourceLoc(*declaration, sm));
    }
    auto& paramDeclaration = declaration->as<ParameterDeclarationSyntax>();
    UnresolvedType typeInfo = extractDataType(*paramDeclaration.type);

    for (auto* declarator : paramDeclaration.declarators) {
        std::string paramName = std::string(declarator->name.valueText());
        const ExpressionSyntax* defaultValue = nullptr;
        if (declarator->initializer) {
            defaultValue = declarator->initializer->expr;
        }
        params.push_back(UnresolvedParam{
            .name = paramName,
            .type = typeInfo,
            .dimensions = {&(declarator->dimensions)},
            .defaultValue = defaultValue,
            .typeParamLoc = std::nullopt
        });
    }
    return params;
}

UnresolvedModule extractModuleHeader(const ModuleHeaderSyntax& header,
                                     const slang::SourceManager& sm,
                                     bool allowTypeParameters) {
    UnresolvedModule info;
    info.name = std::string(header.name.valueText());

    // A module/interface/program default lifetime (`module automatic`) only changes the default
    // lifetime of its tasks and functions; elaboration reads it from the syntax (see
    // `subroutineIsStatic`).

    for (const auto* importDecl : header.imports) {
        for (const auto* item : importDecl->items) {
            ImportSpec spec;
            spec.package_name = std::string(item->package.valueText());
            bool isWildcard = (item->item.kind == slang::parsing::TokenKind::Star);
            spec.item = isWildcard ? std::nullopt
                                   : std::optional<std::string>(item->item.valueText());
            spec.loc = resolveSourceLoc(*item, sm);
            info.headerImports.push_back(spec);
        }
    }

    // Extract parameters
    if (header.parameters) {
        int order = 0;
        // A `localparam` in the header parameter port list is not overridable. A
        // declaration with no keyword takes the kind of the previous one (LRM 6.20.1).
        bool lastLocal = false;
        for (auto* declaration : header.parameters->declarations) {
            const auto kw = declaration->keyword.kind;
            if (kw == TokenKind::LocalParamKeyword) lastLocal = true;
            else if (kw == TokenKind::ParameterKeyword) lastLocal = false;
            auto& target = lastLocal ? info.localparams : info.parameters;
            if (allowTypeParameters && declaration->kind == SyntaxKind::TypeParameterDeclaration) {
                const auto& typeDecl = declaration->as<TypeParameterDeclarationSyntax>();
                if (typeDecl.typeRestriction) {
                    throw CompilerError("Type parameter restrictions are not supported",
                                        resolveSourceLoc(*typeDecl.typeRestriction, sm));
                }
                for (const auto* declarator : typeDecl.declarators) {
                    target.push_back(UnresolvedParam{
                        .name = std::string(declarator->name.valueText()),
                        .kind = UnresolvedParam::Kind::Type,
                        .type = {},
                        .dimensions = {},
                        .defaultType = declarator->assignment ? declarator->assignment->type.get() : nullptr,
                        .typeParamLoc = resolveSourceLoc(*declarator, sm),
                        .header_order = order++,
                    });
                }
                continue;
            }
            const size_t before = target.size();
            target = extractParameter(declaration, std::move(target), sm);
            for (size_t i = before; i < target.size(); ++i) target[i].header_order = order++;
        }
    }

    // Extract ports
    if (header.ports) {
        if (header.ports->kind != SyntaxKind::AnsiPortList) {
            throw CompilerError("Only ANSI port lists supported");
        }

        auto& ansiPorts = header.ports->as<AnsiPortListSyntax>();
        // IEEE 1800-2023 23.2.2.3: a port with no direction inherits direction
        // (and, if it also has no type, the data type) from the previous port.
        TokenKind prevDir = TokenKind::Unknown;
        const DataTypeSyntax* prevType = nullptr;
        auto resolveInherited = [&](TokenKind dir, const DataTypeSyntax& dt,
                                    const std::string& portName,
                                    TokenKind& outDir, const DataTypeSyntax*& outType) {
            outDir = dir;
            outType = &dt;
            if (dir != TokenKind::Unknown) return;
            // A named type here may be a bare interface port (`my_if p`), which must
            // keep failing; only implicit types (omitted or dims-only) inherit.
            if (!prevType || prevDir == TokenKind::Unknown ||
                dt.kind != SyntaxKind::ImplicitType) {
                throw CompilerError(
                    "Port '" + portName + "' has no direction. If this is an "
                    "interface port, a declaration-site modport is required "
                    "(e.g. my_if.master " + portName + ")");
            }
            outDir = prevDir;
            if (dt.kind == SyntaxKind::ImplicitType) {
                auto& imp = dt.as<ImplicitTypeSyntax>();
                if (!imp.signing && imp.dimensions.empty()) outType = prevType;
            }
        };
        for (auto* member : ansiPorts.ports) {
            if (member->kind != SyntaxKind::ImplicitAnsiPort) {
                throw CompilerError("Only implicit ANSI ports supported");
            }

            auto& port = member->as<ImplicitAnsiPortSyntax>();
            std::string portName = std::string(port.declarator->name.valueText());

            // Get direction and dataType from header
            if (port.header->kind == SyntaxKind::InterfacePortHeader) {
                auto& ifaceHeader = port.header->as<InterfacePortHeaderSyntax>();
                if (ifaceHeader.nameOrKeyword.kind == TokenKind::InterfaceKeyword) {
                    throw CompilerError(
                        "Generic 'interface' ports are not supported; name the interface "
                        "type with a modport (e.g. my_if.master " + portName + ")");
                }
                if (!ifaceHeader.modport) {
                    throw CompilerError(
                        "Interface port '" + portName + "' requires a declaration-site "
                        "modport (e.g. " +
                        std::string(ifaceHeader.nameOrKeyword.valueText()) +
                        ".<modport> " + portName + ")");
                }
                info.interfacePorts.push_back(UnresolvedInterfacePort{
                    .port_name = portName,
                    .interface_name = std::string(ifaceHeader.nameOrKeyword.valueText()),
                    .modport_name = std::string(ifaceHeader.modport->member.valueText()),
                    .dimensions = {&(port.declarator->dimensions)},
                });
            }
            else if (port.header->kind == SyntaxKind::VariablePortHeader) {
                auto& varHeader = port.header->as<VariablePortHeaderSyntax>();
                TokenKind dir;
                const DataTypeSyntax* dtSyn;
                resolveInherited(varHeader.direction.kind, *varHeader.dataType, portName,
                                 dir, dtSyn);
                prevDir = dir;
                prevType = dtSyn;
                UnresolvedType typeInfo = extractDataType(*dtSyn);

                UnresolvedSignal portInfo{
                    .name = portName,
                    .type = typeInfo,
                    .dimensions = {&(port.declarator->dimensions)},
                    .initializer = port.declarator->initializer
                        ? port.declarator->initializer->expr.get()
                        : nullptr,
                    .declarator = port.declarator,
                };

                if (dir == TokenKind::InputKeyword) {
                    if (portInfo.initializer) {
                        throw CompilerError(
                            "Default values on input ports are not supported: " + portName);
                    }
                    info.inputs.push_back(portInfo);
                } else if (dir == TokenKind::OutputKeyword) {
                    info.outputs.push_back(portInfo);
                } else if (dir == TokenKind::Unknown) {
                    throw CompilerError(
                        "Port '" + portName + "' has no direction. If this is an "
                        "interface port, a declaration-site modport is required "
                        "(e.g. my_if.master " + portName + ")");
                } else {
                    throw CompilerError("Unsupported port direction");
                }
            }
            else if (port.header->kind == SyntaxKind::NetPortHeader) {
                auto& netHeader = port.header->as<NetPortHeaderSyntax>();
                TokenKind dir;
                const DataTypeSyntax* dtSyn;
                resolveInherited(netHeader.direction.kind, *netHeader.dataType, portName,
                                 dir, dtSyn);
                prevDir = dir;
                prevType = dtSyn;
                UnresolvedType typeInfo = extractDataType(*dtSyn);

                if (port.declarator->initializer) {
                    throw CompilerError(
                        "Initializers on net ports are not supported: " + portName);
                }
                UnresolvedSignal portInfo{
                    .name = portName,
                    .type = typeInfo,
                    .dimensions = {&(port.declarator->dimensions)},
                    .declarator = port.declarator,
                };

                if (dir == TokenKind::InputKeyword) {
                    info.inputs.push_back(portInfo);
                } else if (dir == TokenKind::OutputKeyword) {
                    info.outputs.push_back(portInfo);
                } else if (dir == TokenKind::Unknown) {
                    throw CompilerError(
                        "Port '" + portName + "' has no direction. If this is an "
                        "interface port, a declaration-site modport is required "
                        "(e.g. my_if.master " + portName + ")");
                } else {
                    throw CompilerError("Unsupported port direction");
                }
            }
        }
    }

    return info;
}


// Extract ExpressionSyntax from a PropertyExpr
// Port connection expressions are: PropertyExpr -> SimplePropertyExpr -> SimpleSequenceExpr -> Expression
const ExpressionSyntax* extractPortExpr(const PropertyExprSyntax& propExpr) {
    if (propExpr.kind != SyntaxKind::SimplePropertyExpr) {
        throw CompilerError(
            "Unsupported port connection expression kind: " + std::string(toString(propExpr.kind)));
    }
    auto& simpleProp = propExpr.as<SimplePropertyExprSyntax>();
    if (simpleProp.expr->kind != SyntaxKind::SimpleSequenceExpr) {
        throw CompilerError(
            "Unsupported port connection expression kind: " + std::string(toString(simpleProp.expr->kind)));
    }
    auto& simpleSeq = simpleProp.expr->as<SimpleSequenceExprSyntax>();
    return simpleSeq.expr;
}

bool isPackageScopedName(const ScopedNameSyntax& scoped) {
    return scoped.separator.rawText() == "::";
}


std::string getFuncName(const FunctionDeclarationSyntax& decl) {
    return std::string(decl.prototype->name->as<IdentifierNameSyntax>().identifier.valueText());
}

} // namespace mate
