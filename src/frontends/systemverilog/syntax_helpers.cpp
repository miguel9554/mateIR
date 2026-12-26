#include "frontends/systemverilog/syntax_helpers.h"

#include "util/source_loc.h"
#include "util/source_loc_resolve.h"

#include <stdexcept>
#include <unordered_map>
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

void appendPackageImports(const PackageImportDeclarationSyntax& declaration,
                          std::vector<ImportSpec>& imports, const slang::SourceManager& sm) {
    for (const auto* item : declaration.items) {
        ImportSpec spec;
        spec.package_name = std::string(item->package.valueText());
        if (item->item.kind != TokenKind::Star) spec.item = std::string(item->item.valueText());
        spec.loc = resolveSourceLoc(*item, sm);
        imports.push_back(std::move(spec));
    }
}

std::vector<UnresolvedParam> extractParameter(const ParameterDeclarationBaseSyntax* declaration,
                                             std::vector<UnresolvedParam> params,
                                             const slang::SourceManager& sm,
                                             bool allowTypeParameters) {
    if (declaration->kind == SyntaxKind::TypeParameterDeclaration) {
        if (!allowTypeParameters) {
            throw CompilerError("Type parameters are only supported in module headers",
                                resolveSourceLoc(*declaration, sm));
        }
        const auto& typeDecl = declaration->as<TypeParameterDeclarationSyntax>();
        if (typeDecl.typeRestriction) {
            throw CompilerError("Type parameter restrictions are not supported",
                                resolveSourceLoc(*typeDecl.typeRestriction, sm));
        }
        for (const auto* declarator : typeDecl.declarators) {
            params.push_back(UnresolvedParam{
                .name = std::string(declarator->name.valueText()),
                .kind = UnresolvedParam::Kind::Type,
                .type = {},
                .dimensions = {},
                .defaultType = declarator->assignment ? declarator->assignment->type.get() : nullptr,
                .typeParamLoc = resolveSourceLoc(*declarator, sm),
            });
        }
        return params;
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
            .typeParamLoc = std::nullopt,
            .valueParamLoc = resolveSourceLoc(*declarator, sm)
        });
    }
    return params;
}

static void extractOnePort(UnresolvedModule& info,
                           const PortHeaderSyntax& header,
                           const DeclaratorSyntax& declarator,
                           const std::string& portName,
                           TokenKind& prevDir,
                           const DataTypeSyntax*& prevType,
                           bool allowInherit) {
    auto resolveInherited = [&](TokenKind dir, const DataTypeSyntax& dt,
                                TokenKind& outDir, const DataTypeSyntax*& outType) {
        outDir = dir;
        outType = &dt;
        if (dir != TokenKind::Unknown) return;

        if (!allowInherit) {
            throw CompilerError(
                "Port '" + portName + "' has no direction. If this is an "
                "interface port, a declaration-site modport is required "
                "(e.g. my_if.master " + portName + ")");
        }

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

    if (header.kind == SyntaxKind::InterfacePortHeader) {
        auto& ifaceHeader = header.as<InterfacePortHeaderSyntax>();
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
            .dimensions = {&(declarator.dimensions)},
        });
    }
    else if (header.kind == SyntaxKind::VariablePortHeader) {
        auto& varHeader = header.as<VariablePortHeaderSyntax>();
        TokenKind dir;
        const DataTypeSyntax* dtSyn;
        resolveInherited(varHeader.direction.kind, *varHeader.dataType, dir, dtSyn);
        prevDir = dir;
        prevType = dtSyn;
        UnresolvedType typeInfo = extractDataType(*dtSyn);

        UnresolvedSignal portInfo{
            .name = portName,
            .type = typeInfo,
            .dimensions = {&(declarator.dimensions)},
            .initializer = declarator.initializer
                ? declarator.initializer->expr.get()
                : nullptr,
            .declarator = &declarator,
            .hasExplicitNonAnsiPortType = !allowInherit &&
                (varHeader.varKeyword || dtSyn->kind != SyntaxKind::ImplicitType),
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
    else if (header.kind == SyntaxKind::NetPortHeader) {
        auto& netHeader = header.as<NetPortHeaderSyntax>();
        TokenKind dir;
        const DataTypeSyntax* dtSyn;
        resolveInherited(netHeader.direction.kind, *netHeader.dataType, dir, dtSyn);
        prevDir = dir;
        prevType = dtSyn;
        UnresolvedType typeInfo = extractDataType(*dtSyn);

        if (declarator.initializer) {
            throw CompilerError(
                "Initializers on net ports are not supported: " + portName);
        }
        UnresolvedSignal portInfo{
            .name = portName,
            .type = typeInfo,
            .dimensions = {&(declarator.dimensions)},
            .declarator = &declarator,
            .hasExplicitNonAnsiPortType = !allowInherit &&
                (netHeader.netType || dtSyn->kind != SyntaxKind::ImplicitType),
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

UnresolvedModule extractModuleHeader(const ModuleHeaderSyntax& header,
                                     const slang::SourceManager& sm,
                                     bool allowTypeParameters,
                                     const std::vector<const MemberSyntax*>& bodyMembers) {
    UnresolvedModule info;
    info.name = std::string(header.name.valueText());

    // A module/interface/program default lifetime (`module automatic`) only changes the default
    // lifetime of its tasks and functions; elaboration reads it from the syntax (see
    // `subroutineIsStatic`).

    for (const auto* importDecl : header.imports) {
        appendPackageImports(*importDecl, info.headerImports, sm);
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
            const size_t before = target.size();
            target = extractParameter(declaration, std::move(target), sm, allowTypeParameters);
            for (size_t i = before; i < target.size(); ++i) target[i].header_order = order++;
        }
    }

    // Extract ports
    if (header.ports) {
        if (header.ports->kind == SyntaxKind::AnsiPortList) {
            auto& ansiPorts = header.ports->as<AnsiPortListSyntax>();
            TokenKind prevDir = TokenKind::Unknown;
            const DataTypeSyntax* prevType = nullptr;
            for (auto* member : ansiPorts.ports) {
                if (member->kind != SyntaxKind::ImplicitAnsiPort) {
                    throw CompilerError("Only implicit ANSI ports supported");
                }

                auto& port = member->as<ImplicitAnsiPortSyntax>();
                std::string portName = std::string(port.declarator->name.valueText());
                extractOnePort(info, *port.header, *port.declarator, portName,
                               prevDir, prevType, /*allowInherit=*/true);
            }
        } else if (header.ports->kind == SyntaxKind::NonAnsiPortList) {
            if (bodyMembers.empty()) {
                throw CompilerError("Only ANSI port lists supported");
            }

            auto& nonAnsiList = header.ports->as<NonAnsiPortListSyntax>();
            std::vector<std::string> headerNames;
            for (auto* member : nonAnsiList.ports) {
                if (member->kind == SyntaxKind::EmptyNonAnsiPort) {
                    throw CompilerError("Empty non-ANSI ports are not supported",
                                        resolveSourceLoc(*member, sm));
                }
                if (member->kind != SyntaxKind::ImplicitNonAnsiPort) {
                    throw CompilerError(
                        "Only simple named non-ANSI ports are supported",
                        resolveSourceLoc(*member, sm));
                }

                auto& port = member->as<ImplicitNonAnsiPortSyntax>();
                if (!port.expr || port.expr->kind != SyntaxKind::PortReference) {
                    throw CompilerError(
                        "Only simple named non-ANSI ports are supported",
                        resolveSourceLoc(*member, sm));
                }

                auto& ref = port.expr->as<PortReferenceSyntax>();
                if (ref.select) {
                    throw CompilerError(
                        "Bit-selects on non-ANSI ports are not supported",
                        resolveSourceLoc(*ref.select, sm));
                }

                headerNames.push_back(std::string(ref.name.valueText()));
            }

            struct BodyPort {
                const PortHeaderSyntax* header;
                const DeclaratorSyntax* declarator;
                bool matched = false;
            };
            std::unordered_map<std::string, BodyPort> bodyPorts;
            for (auto* member : bodyMembers) {
                if (member->kind != SyntaxKind::PortDeclaration) continue;
                auto& portDecl = member->as<PortDeclarationSyntax>();
                for (auto* declarator : portDecl.declarators) {
                    std::string name = std::string(declarator->name.valueText());
                    if (bodyPorts.count(name)) {
                        throw CompilerError(
                            "Duplicate body declaration for port '" + name + "'",
                            resolveSourceLoc(*declarator, sm));
                    }
                    bodyPorts[name] = BodyPort{portDecl.header, declarator, false};
                }
            }

            TokenKind prevDir = TokenKind::Unknown;
            const DataTypeSyntax* prevType = nullptr;
            for (const auto& name : headerNames) {
                auto it = bodyPorts.find(name);
                if (it == bodyPorts.end()) {
                    throw CompilerError(
                        "Non-ANSI port '" + name + "' has no direction declaration in the body");
                }
                it->second.matched = true;
                extractOnePort(info, *it->second.header, *it->second.declarator, name,
                               prevDir, prevType, /*allowInherit=*/false);
            }

            for (const auto& [name, bodyPort] : bodyPorts) {
                if (!bodyPort.matched) {
                    throw CompilerError(
                        "Body port declaration for '" + name +
                        "' does not match any port in the module header",
                        resolveSourceLoc(*bodyPort.declarator, sm));
                }
            }

            info.hasNonAnsiPorts = true;
        } else {
            throw CompilerError("Unsupported port list kind");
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
