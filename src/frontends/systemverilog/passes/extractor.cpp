#include "frontends/systemverilog/passes/extractor.h"
#include "frontends/systemverilog/syntax_helpers.h"

#include "util/source_loc.h"
#include "util/source_loc_resolve.h"

#include <algorithm>
#include <iostream>
#include <memory>
#include <set>
#include <span>
#include <stdexcept>
#include <vector>

#include "slang/syntax/AllSyntax.h"
#include "slang/syntax/SyntaxKind.h"
#include "slang/syntax/SyntaxTree.h"
#include "slang/syntax/SyntaxVisitor.h"
#include "frontends/systemverilog/unresolved.h"

using namespace slang::syntax;
using namespace mate;

namespace {

class RejectNestedPackageImports : public SyntaxVisitor<RejectNestedPackageImports> {
public:
    RejectNestedPackageImports(const slang::SourceManager& sm, const char* context)
        : sm(sm), context(context) {}

    void handle(const PackageImportDeclarationSyntax& node) {
        throw CompilerError(std::string("Package imports are not supported inside ") + context,
                            resolveSourceLoc(node, sm));
    }

private:
    const slang::SourceManager& sm;
    const char* context;
};

class RejectRuntimeInterfaceCalls : public SyntaxVisitor<RejectRuntimeInterfaceCalls> {
public:
    RejectRuntimeInterfaceCalls(const std::set<std::string>& functions,
                                const slang::SourceManager& sm)
        : functions(functions), sm(sm) {}

    // The extractor rejects generate members before elaborating their constant contexts.
    void handle(const GenerateRegionSyntax&) {}
    void handle(const GenerateBlockSyntax&) {}
    void handle(const IfGenerateSyntax&) {}
    void handle(const CaseGenerateSyntax&) {}
    void handle(const LoopGenerateSyntax&) {}

    void handle(const InvocationExpressionSyntax& call) {
        if (call.left->kind == SyntaxKind::IdentifierName &&
            functions.contains(std::string(call.left->as<IdentifierNameSyntax>().identifier.valueText()))) {
            throw CompilerError("Interface functions can only be called in constant expressions",
                                resolveSourceLoc(call, sm));
        }
        visitDefault(call);
    }

private:
    const std::set<std::string>& functions;
    const slang::SourceManager& sm;
};

// Finds side effects in an expression that simulation executes but a skipped assertion would drop:
// assignments (plain, compound, nonblocking), ++ / --, and system calls that write an argument or
// have state ($cast, $sscanf, $random, $fopen, ...). `<=` is LessThanEqualExpression, not an
// assignment kind. Not detected: calls of USER functions with output arguments or module writes.
class SideEffectFinder : public SyntaxVisitor<SideEffectFinder> {
public:
    SideEffectFinder(const slang::SourceManager& sm, std::vector<CompilerError>& errors)
        : sm(sm), errors(errors) {}

    void handle(const BinaryExpressionSyntax& node) {
        switch (node.kind) {
            case SyntaxKind::AssignmentExpression:
            case SyntaxKind::AddAssignmentExpression:
            case SyntaxKind::SubtractAssignmentExpression:
            case SyntaxKind::MultiplyAssignmentExpression:
            case SyntaxKind::DivideAssignmentExpression:
            case SyntaxKind::ModAssignmentExpression:
            case SyntaxKind::AndAssignmentExpression:
            case SyntaxKind::OrAssignmentExpression:
            case SyntaxKind::XorAssignmentExpression:
            case SyntaxKind::LogicalLeftShiftAssignmentExpression:
            case SyntaxKind::LogicalRightShiftAssignmentExpression:
            case SyntaxKind::ArithmeticLeftShiftAssignmentExpression:
            case SyntaxKind::ArithmeticRightShiftAssignmentExpression:
            case SyntaxKind::NonblockingAssignmentExpression:
                report(node);
                break;
            default:
                break;
        }
        visitDefault(node);
    }
    // System functions / tasks that write an argument or have state: simulation executes them.
    void handle(const InvocationExpressionSyntax& node) {
        if (node.left->kind == SyntaxKind::SystemName) {
            const std::string name(
                node.left->as<SystemNameSyntax>().systemIdentifier.valueText());
            static const std::set<std::string> exact = {
                "$cast", "$sscanf", "$fscanf", "$sformat", "$fgets", "$fgetc", "$fread",
                "$value$plusargs", "$random", "$urandom", "$urandom_range", "$fopen", "$fclose"};
            static const char* const prefixes[] = {"$swrite", "$readmem", "$dist_"};
            bool stateful = exact.contains(name);
            for (const char* prefix : prefixes) {
                if (name.rfind(prefix, 0) == 0) stateful = true;
            }
            if (stateful) report(node, "call of " + name);
        }
        visitDefault(node);
    }
    void handle(const PrefixUnaryExpressionSyntax& node) {
        if (node.kind == SyntaxKind::UnaryPreincrementExpression ||
            node.kind == SyntaxKind::UnaryPredecrementExpression) report(node);
        visitDefault(node);
    }
    void handle(const PostfixUnaryExpressionSyntax& node) {
        if (node.kind == SyntaxKind::PostincrementExpression ||
            node.kind == SyntaxKind::PostdecrementExpression) report(node);
        visitDefault(node);
    }

private:
    const slang::SourceManager& sm;
    std::vector<CompilerError>& errors;
    void report(const SyntaxNode& node, const std::string& what = "assignment, ++ or --") {
        errors.emplace_back(
            "Side effect (" + what + ") in an assertion: the assertion is skipped, so "
            "it would be silently dropped", resolveSourceLoc(node, sm));
    }
};

// Assertions are not supported and not elaborated: every concurrent / immediate assertion
// statement (module item, generate item, procedural statement, function / task body) is skipped
// with one warning at its source location. The scanner runs over the whole syntax tree once, so
// the warning is per assertion node in the source, not per instance, generate iteration or call.
// The pass and failure branches may only call message / stop tasks; anything else is an error
// (collected like the other extraction errors). The assertion's expression is never elaborated;
// only an immediate assertion's expression and the task arguments are checked for side effects
// (a skipped assertion must not drop an assignment or ++ / --). User function calls with output
// arguments or module writes inside an assertion are not detected.
class ExtractionScanner : public SyntaxVisitor<ExtractionScanner> {
public:
    ExtractionScanner(const slang::SourceManager& sm, const std::set<std::string>& externalModules)
        : sm(sm), externalModules(externalModules) {}

    std::vector<CompilerError> errors;

    // An external module is extracted header-only: its body is never used.
    void handle(const ModuleDeclarationSyntax& node) {
        if (node.kind == SyntaxKind::ModuleDeclaration &&
            externalModules.contains(std::string(node.header->as<ModuleHeaderSyntax>().name.valueText()))) {
            node.header->visit(*this);
            return;
        }
        visitDefault(node);
    }

    void handle(const StructUnionTypeSyntax& node) {
        using slang::parsing::TokenKind;
        const auto* parent = node.parent;
        while (parent && (parent->kind == SyntaxKind::EqualsTypeClause ||
                          parent->kind == SyntaxKind::TypeAssignment)) {
            parent = parent->parent;
        }
        const bool localparam = parent && parent->kind == SyntaxKind::TypeParameterDeclaration &&
            parent->as<TypeParameterDeclarationSyntax>().keyword.kind == TokenKind::LocalParamKeyword;
        const bool named = localparam || (parent && parent->kind == SyntaxKind::TypedefDeclaration);
        if (!node.dimensions.empty() && parent && !named) {
            const auto* owner = parent->parent;
            const char* context = nullptr;
            if (parent->kind == SyntaxKind::FunctionPrototype) {
                context = "return type";
            } else if (parent->kind == SyntaxKind::FunctionPort && owner && owner->parent &&
                       owner->parent->kind == SyntaxKind::FunctionPrototype) {
                context = "function or task argument";
            } else if (owner && owner->kind == SyntaxKind::PortDeclaration && owner->parent &&
                       (owner->parent->kind == SyntaxKind::FunctionDeclaration ||
                        owner->parent->kind == SyntaxKind::TaskDeclaration)) {
                context = "function or task argument";
            } else if (parent->kind == SyntaxKind::TypeParameterDeclaration) {
                context = "type parameter default";
            } else if (parent->kind == SyntaxKind::NamedParamAssignment ||
                       parent->kind == SyntaxKind::OrderedParamAssignment) {
                context = "type parameter override";
            }
            if (context) {
                const char* kind = node.kind == SyntaxKind::StructType ? "struct" : "union";
                errors.emplace_back(std::string("packed dimensions on an unnamed ") + kind +
                                        " in a " + context + " are not supported",
                                    resolveSourceLoc(node, sm));
                visitDefault(node);
                return;
            }
        }
        if (node.kind == SyntaxKind::StructType) {
            if (!node.dimensions.empty() && named) {
                errors.emplace_back("packed dimensions on a struct declaration are not supported",
                                    resolveSourceLoc(node, sm));
            } else if (node.signing.kind == TokenKind::SignedKeyword) {
                errors.emplace_back(localparam
                                        ? "Explicit struct signing in type localparams is not supported"
                                        : "signed struct declarations are not supported",
                                    resolveSourceLoc(node, sm));
            }
        } else if (node.kind == SyntaxKind::UnionType) {
            const char* message = nullptr;
            if (node.taggedOrSoft.kind == TokenKind::TaggedKeyword) message = "tagged unions are not supported";
            else if (node.taggedOrSoft.kind == TokenKind::SoftKeyword) message = "soft unions are not supported";
            else if (node.packed.kind != TokenKind::PackedKeyword) message = "unpacked unions are not supported";
            else if (node.signing.kind == TokenKind::SignedKeyword) message = "signed unions are not supported";
            else if (!node.dimensions.empty() && named) message = "packed dimensions on a union declaration are not supported";
            if (message) errors.emplace_back(message, resolveSourceLoc(node, sm));
        }
        visitDefault(node);
    }

    void handle(const ConcurrentAssertionStatementSyntax& node) {
        const auto loc = resolveSourceLoc(node, sm);
        switch (node.kind) {
            case SyntaxKind::AssertPropertyStatement:
            case SyntaxKind::AssumePropertyStatement:
            case SyntaxKind::CoverPropertyStatement:
            case SyntaxKind::CoverSequenceStatement:
            case SyntaxKind::RestrictPropertyStatement:
                break;
            default:  // expect: a blocking wait on a property, not a checker
                errors.emplace_back("Unsupported statement: " + std::string(toString(node.kind)) +
                                    " (assertions are skipped, but this one is not an assertion)",
                                    loc);
                return;
        }
        skipped(node.keyword.valueText(), node.propertyOrSequence.valueText(), loc);
        checkActionBlock(*node.action);
    }

    void handle(const ImmediateAssertionStatementSyntax& node) {
        const auto loc = resolveSourceLoc(node, sm);
        std::string form(node.keyword.valueText());
        if (node.delay) form += node.delay->finalKeyword.valid() ? " final" : " #0";
        skipped(form, "", loc);
        SideEffectFinder finder(sm, errors);
        node.expr->visit(finder);
        checkActionBlock(*node.action);
    }

private:
    const slang::SourceManager& sm;
    const std::set<std::string>& externalModules;

    void skipped(std::string_view keyword, std::string_view what, const SourceLoc& loc) {
        std::cerr << "WARNING: " << loc.str() << ": assertion skipped (" << keyword;
        if (!what.empty()) std::cerr << ' ' << what;
        std::cerr << "); assertions are not supported\n";
    }

    void checkActionBlock(const ActionBlockSyntax& action) {
        if (action.statement) checkBranch(*action.statement);
        if (action.elseClause) checkBranch(action.elseClause->clause->as<StatementSyntax>());
    }

    // A branch is message / stop tasks only, possibly in begin/end or empty.
    void checkBranch(const StatementSyntax& stmt) {
        switch (stmt.kind) {
            case SyntaxKind::EmptyStatement:
                return;
            case SyntaxKind::SequentialBlockStatement:
                for (const auto* item : stmt.as<BlockStatementSyntax>().items) {
                    if (item->kind == SyntaxKind::DataDeclaration) reject(*item);
                    else checkBranch(item->as<StatementSyntax>());
                }
                return;
            case SyntaxKind::ExpressionStatement: {
                const ExpressionSyntax* expr = stmt.as<ExpressionStatementSyntax>().expr;
                std::string_view name;
                if (expr->kind == SyntaxKind::InvocationExpression &&
                    expr->as<InvocationExpressionSyntax>().left->kind == SyntaxKind::SystemName) {
                    name = expr->as<InvocationExpressionSyntax>().left->as<SystemNameSyntax>()
                               .systemIdentifier.valueText();
                } else if (expr->kind == SyntaxKind::SystemName) {  // `$stop;`
                    name = expr->as<SystemNameSyntax>().systemIdentifier.valueText();
                }
                static const std::set<std::string_view> allowed = {
                    "$error", "$fatal", "$warning", "$info", "$display", "$stop", "$finish"};
                if (allowed.contains(name)) {
                    SideEffectFinder finder(sm, errors);
                    expr->visit(finder);
                    return;
                }
                reject(stmt);
                return;
            }
            default:
                reject(stmt);
        }
    }

    void reject(const SyntaxNode& node) {
        errors.emplace_back(
            "Unsupported statement in an assertion branch (only $error, $fatal, $warning, $info, "
            "$display, $stop, $finish calls are allowed): " + std::string(toString(node.kind)),
            resolveSourceLoc(node, sm));
    }
};

// Visitor to find flop names (LHS of non-blocking assignments)
class FlopFinderVisitor : public SyntaxVisitor<FlopFinderVisitor> {
public:
    const slang::SourceManager& sm;
    std::set<std::string> flopNames;

    explicit FlopFinderVisitor(const slang::SourceManager& sm) : sm(sm) {}

    // Stop traversal into generate blocks — their flops are discovered during elaboration
    void handle(const LoopGenerateSyntax&) {}
    void handle(const IfGenerateSyntax&) {}
    void handle(const CaseGenerateSyntax&) {}
    void handle(const GenerateRegionSyntax&) {}
    void handle(const GenerateBlockSyntax&) {}
    // Stop traversal into function/task bodies — their assignments are NOT module-level flops
    void handle(const FunctionDeclarationSyntax&) {}
    // Skipped assertions are never looked into (see AssertionScanner)
    void handle(const ConcurrentAssertionStatementSyntax&) {}
    void handle(const ImmediateAssertionStatementSyntax&) {}

    void handle(const BinaryExpressionSyntax& node) {
        if (node.kind == SyntaxKind::NonblockingAssignmentExpression) {
            extractLhsName(node.left);
        }
        visitDefault(node);
    }

private:
    void extractLhsName(const ExpressionSyntax* expr) {
        if (!expr) return;

        switch (expr->kind) {
            case SyntaxKind::IdentifierName: {
                auto& id = expr->as<IdentifierNameSyntax>();
                flopNames.insert(std::string(id.identifier.valueText()));
                break;
            }
            // TODO here we are assuming *all* elements are flops
            // I guess we could catch later with structural checking: all
            // d signals should be assigned.
            case SyntaxKind::IdentifierSelectName: {
                // e.g., arr[i] <= value; or sig[7:0] <= value;
                // Extract the base identifier recursively
                auto& select = expr->as<IdentifierSelectNameSyntax>();
                flopNames.insert(std::string(select.identifier.valueText()));
                break;
            }
            case SyntaxKind::MemberAccessExpression: {
                auto& access = expr->as<MemberAccessExpressionSyntax>();
                extractLhsName(access.left);
                break;
            }
            case SyntaxKind::ScopedName: {
                auto& scoped = expr->as<ScopedNameSyntax>();
                extractLhsName(scoped.left);
                break;
            }
            case SyntaxKind::ConcatenationExpression: {
              auto& concat = expr->as<ConcatenationExpressionSyntax>();
              for (auto* part : concat.expressions) {
                  extractLhsName(part);
              }
                  break;
            }
            default:
                throw CompilerError("Not supported in NB assign: " + std::string(toString(expr->kind)),
                                    resolveSourceLoc(*expr, sm));
        }
    }
};

// Extract the supported interface subset: parameters, input ports, signal
// declarations, and modports. Everything else throws.
class RejectForwardInterfaceTypes : public SyntaxVisitor<RejectForwardInterfaceTypes> {
public:
    RejectForwardInterfaceTypes(const std::set<std::string>& pending,
                                const slang::SourceManager& sm)
        : pending(pending), sm(sm) {}

    void handle(const NamedTypeSyntax& type) {
        const auto& name = *type.name;
        std::string identifier;
        if (name.kind == SyntaxKind::IdentifierName) {
            identifier = name.as<IdentifierNameSyntax>().identifier.valueText();
        } else if (name.kind == SyntaxKind::IdentifierSelectName) {
            identifier = name.as<IdentifierSelectNameSyntax>().identifier.valueText();
        }
        if (pending.contains(identifier)) {
            throw CompilerError("Typedef '" + identifier + "' is used before its declaration",
                                resolveSourceLoc(name, sm));
        }
        visitDefault(type);
    }

private:
    const std::set<std::string>& pending;
    const slang::SourceManager& sm;
};

UnresolvedInterface extractInterface(const ModuleDeclarationSyntax& node,
                                     const slang::SourceManager& sm) {
    auto headerInfo = extractModuleHeader(*node.header, sm, /*allowTypeParameters=*/true);

    UnresolvedInterface iface;
    iface.name = std::move(headerInfo.name);
    iface.headerImports = std::move(headerInfo.headerImports);
    iface.parameters = std::move(headerInfo.parameters);
    // Interfaces keep header localparams in the parameter list (header order preserved).
    for (auto& lp : headerInfo.localparams) {
        lp.isLocalparam = true;
        iface.parameters.push_back(std::move(lp));
    }
    std::stable_sort(iface.parameters.begin(), iface.parameters.end(),
                     [](const UnresolvedParam& a, const UnresolvedParam& b) {
                         return a.header_order < b.header_order;
                     });
    iface.input_ports = std::move(headerInfo.inputs);

    if (!headerInfo.outputs.empty()) {
        throw CompilerError(
            "Interface '" + iface.name + "': output ports on interfaces are not "
            "supported (only input ports, e.g. a clock)",
            resolveSourceLoc(node, sm));
    }
    if (!headerInfo.interfacePorts.empty()) {
        throw CompilerError(
            "Interface '" + iface.name + "': interface-typed ports inside an "
            "interface are not supported",
            resolveSourceLoc(node, sm));
    }

    std::set<std::string> pendingTypedefs;
    std::set<std::string> functionNames;
    for (const auto* member : node.members) {
        if (member->kind == SyntaxKind::TypedefDeclaration)
            pendingTypedefs.emplace(member->as<TypedefDeclarationSyntax>().name.valueText());
        if (member->kind == SyntaxKind::FunctionDeclaration)
            functionNames.insert(getFuncName(member->as<FunctionDeclarationSyntax>()));
    }
    RejectForwardInterfaceTypes checkTypes(pendingTypedefs, sm);
    for (const auto& input : iface.input_ports) input.type.syntax->visit(checkTypes);

    auto extractSignals = [&](const auto& declSyntax) {
        declSyntax.type->visit(checkTypes);
        const auto type = extractDataType(*declSyntax.type);
        for (auto* declarator : declSyntax.declarators) {
            if (declarator->initializer) {
                throw CompilerError(
                    "Interface '" + iface.name + "': signal initializers are not supported",
                    resolveSourceLoc(*declarator, sm));
            }
            iface.signal_decls.push_back(UnresolvedSignal{
                .name = std::string(declarator->name.valueText()),
                .type = type,
                .dimensions = {&(declarator->dimensions)},
                .declarator = declarator,
            });
        }
    };

    for (auto* member : node.members) {
        switch (member->kind) {
            case SyntaxKind::ElabSystemTask:
                throw CompilerError("Elaboration system tasks are not supported in interfaces",
                                    resolveSourceLoc(*member, sm));
            case SyntaxKind::DataDeclaration:
                extractSignals(member->as<DataDeclarationSyntax>());
                iface.body_decls.push_back(member);
                break;
            case SyntaxKind::NetDeclaration: {
                auto& net = member->as<NetDeclarationSyntax>();
                if (net.strength) throw CompilerError(
                        "Strength not allowed.", resolveSourceLoc(net, sm));
                if (net.delay) throw CompilerError(
                        "Delay not allowed.", resolveSourceLoc(net, sm));
                extractSignals(net);
                iface.body_decls.push_back(member);
                break;
            }
            case SyntaxKind::ParameterDeclarationStatement:
                iface.body_decls.push_back(member);
                break;
            case SyntaxKind::TypedefDeclaration:
                pendingTypedefs.erase(
                    std::string(member->as<TypedefDeclarationSyntax>().name.valueText()));
                iface.body_decls.push_back(member);
                break;
            case SyntaxKind::ModportDeclaration: {
                auto& modportDecl = member->as<ModportDeclarationSyntax>();
                for (auto* item : modportDecl.items) {
                    UnresolvedModport modport;
                    modport.name = std::string(item->name.valueText());
                    for (auto* portMember : item->ports->ports) {
                        if (portMember->kind != SyntaxKind::ModportSimplePortList) {
                            throw CompilerError(
                                "Interface '" + iface.name + "', modport '" + modport.name +
                                "': only simple input/output port lists are supported (got " +
                                std::string(toString(portMember->kind)) + ")",
                                resolveSourceLoc(*portMember, sm));
                        }
                        auto& simpleList = portMember->as<ModportSimplePortListSyntax>();
                        bool isOutput;
                        if (simpleList.direction.kind == slang::parsing::TokenKind::OutputKeyword) {
                            isOutput = true;
                        } else if (simpleList.direction.kind == slang::parsing::TokenKind::InputKeyword) {
                            isOutput = false;
                        } else {
                            throw CompilerError(
                                "Interface '" + iface.name + "', modport '" + modport.name +
                                "': only input/output directions are supported",
                                resolveSourceLoc(*portMember, sm));
                        }
                        for (auto* port : simpleList.ports) {
                            if (port->kind != SyntaxKind::ModportNamedPort) {
                                throw CompilerError(
                                    "Interface '" + iface.name + "', modport '" + modport.name +
                                    "': only named modport ports are supported",
                                    resolveSourceLoc(*port, sm));
                            }
                            modport.member_is_output.emplace_back(
                                std::string(port->as<ModportNamedPortSyntax>().name.valueText()),
                                isOutput);
                        }
                    }
                    iface.modports.push_back(std::move(modport));
                }
                break;
            }
            case SyntaxKind::EmptyMember:
                break;
            case SyntaxKind::FunctionDeclaration: {
                RejectNestedPackageImports check(sm, "a function body");
                member->visit(check);
                iface.functions.push_back(&member->as<FunctionDeclarationSyntax>());
                break;
            }
            default:
                if (!functionNames.empty()) {
                    RejectRuntimeInterfaceCalls check(functionNames, sm);
                    member->visit(check);
                }
                throw CompilerError(
                    "Interface '" + iface.name + "': unsupported interface member: " +
                    std::string(toString(member->kind)),
                    resolveSourceLoc(*member, sm));
        }
    }

    // Validate modports: every entry names a declared signal (or an interface
    // input port, which may only be listed as input), no duplicates, and every
    // signal is assigned a direction in every modport.
    std::set<std::string> signalNames;
    for (const auto& sig : iface.signal_decls) signalNames.insert(sig.name);
    std::set<std::string> inputNames;
    for (const auto& sig : iface.input_ports) inputNames.insert(sig.name);

    for (const auto& modport : iface.modports) {
        std::set<std::string> seen;
        for (const auto& [name, isOutput] : modport.member_is_output) {
            if (!seen.insert(name).second) {
                throw CompilerError(
                    "Interface '" + iface.name + "', modport '" + modport.name +
                    "': member '" + name + "' listed more than once",
                    resolveSourceLoc(node, sm));
            }
            if (inputNames.contains(name)) {
                if (isOutput) {
                    throw CompilerError(
                        "Interface '" + iface.name + "', modport '" + modport.name +
                        "': interface input port '" + name + "' cannot be a modport output",
                        resolveSourceLoc(node, sm));
                }
                continue;
            }
            if (!signalNames.contains(name)) {
                throw CompilerError(
                    "Interface '" + iface.name + "', modport '" + modport.name +
                    "': unknown signal '" + name + "'",
                    resolveSourceLoc(node, sm));
            }
        }
        for (const auto& sigName : signalNames) {
            if (!seen.contains(sigName)) {
                throw CompilerError(
                    "Interface '" + iface.name + "': signal '" + sigName +
                    "' is not assigned a direction in modport '" + modport.name + "'",
                    resolveSourceLoc(node, sm));
            }
        }
    }

    return iface;
}

// Visitor class that builds our custom IR from slang syntax tree
class IRBuilderVisitor : public SyntaxVisitor<IRBuilderVisitor> {
public:
    const slang::SourceManager& sm;
    std::vector<std::unique_ptr<UnresolvedModule>> modules;
    std::vector<std::unique_ptr<UnresolvedPackage>> packages;
    std::vector<std::unique_ptr<UnresolvedInterface>> interfaces;
    std::vector<ImportSpec> globalImports;
    // Compilation-unit scope typedefs, visible in every module declared after
    // them.
    std::vector<UnresolvedFileScopeTypedef> fileScopeTypedefs;
    UnresolvedModule* currentModule = nullptr;
    UnresolvedPackage* currentPackage = nullptr;

    const std::set<std::string>* externalModules = nullptr;

    // Extraction errors collected instead of aborting at the first one. Each
    // carries a location (attached at the catch site when the throw had none).
    std::vector<CompilerError> errors;

    // Record `e`, attaching the location of `fallback` if it has none.
    void recordError(const CompilerError& e, const slang::syntax::SyntaxNode& fallback) {
        if (e.loc) errors.push_back(e);
        else errors.emplace_back(e.what(), resolveSourceLoc(fallback, sm));
    }

    explicit IRBuilderVisitor(const slang::SourceManager& sm,
                              const std::set<std::string>& externalModules)
        : sm(sm), externalModules(&externalModules) {}

    bool isExternalModule(const std::string& name) const {
        return externalModules->contains(name);
    }

    // Module members we support and will visit
    static constexpr SyntaxKind allowedMembers[] = {
        SyntaxKind::DataDeclaration,
        SyntaxKind::NetDeclaration,
        SyntaxKind::PortDeclaration,
        SyntaxKind::ParameterDeclarationStatement,
        SyntaxKind::GenvarDeclaration,
        SyntaxKind::EmptyMember,
        // SyntaxKind::ProceduralBlock,
        // SyntaxKind::InitialBlock,
        // SyntaxKind::FinalBlock,
        SyntaxKind::AlwaysBlock,
        SyntaxKind::AlwaysCombBlock,
        SyntaxKind::AlwaysFFBlock,
        // SyntaxKind::AlwaysLatchBlock,
        SyntaxKind::GenerateRegion,
        SyntaxKind::LoopGenerate,
        SyntaxKind::IfGenerate,
        SyntaxKind::CaseGenerate,
        // SyntaxKind::GenerateBlock,
        // SyntaxKind::TimeUnitsDeclaration,
        SyntaxKind::HierarchyInstantiation,
        SyntaxKind::FunctionDeclaration,
        SyntaxKind::TaskDeclaration,
        SyntaxKind::ContinuousAssign,
        SyntaxKind::ConcurrentAssertionMember,
        SyntaxKind::ImmediateAssertionMember,
        SyntaxKind::TypedefDeclaration,
        SyntaxKind::PackageImportDeclaration,
        // SyntaxKind::DefParam,
        SyntaxKind::ElabSystemTask,
        // SyntaxKind::LocalVariableDeclaration,
    };

    static bool isInList(SyntaxKind kind, std::span<const SyntaxKind> list) {
        return std::find(list.begin(), list.end(), kind) != list.end();
    }

    // Walk each compilation-unit member independently so one failure does not
    // hide errors in later declarations.
    void handle(const CompilationUnitSyntax& node) {
        for (auto* member : node.members) {
            try {
                member->visit(*this);
            } catch (const CompilerError& e) {
                recordError(e, *member);
                currentModule = nullptr;
                currentPackage = nullptr;
            }
        }
    }

    // A class body is walked as if at file scope; report it once (first error).
    void handle(const ClassDeclarationSyntax& node) {
        try {
            visitDefault(node);
        } catch (const CompilerError& e) {
            recordError(e, node);
        }
    }

    void handle(const ModuleDeclarationSyntax& node) {
        if (node.kind == SyntaxKind::InterfaceDeclaration) {
            try {
                auto iface = extractInterface(node, sm);
                iface.unitImports = globalImports;
                iface.fileScopeTypedefs = fileScopeTypedefs;
                interfaces.push_back(std::make_unique<UnresolvedInterface>(std::move(iface)));
            } catch (const CompilerError& e) {
                recordError(e, node);
            }
            return;
        }
        if (node.kind == SyntaxKind::PackageDeclaration) {
            auto pkg = std::make_unique<UnresolvedPackage>();
            auto& pkgHeader = node.header->as<ModuleHeaderSyntax>();
            pkg->name = std::string(pkgHeader.name.valueText());
            pkg->loc = resolveSourceLoc(pkgHeader, sm);
            currentPackage = pkg.get();
            for (auto* member : node.members) {
                if (member->kind == SyntaxKind::ElabSystemTask) {
                    errors.emplace_back("Elaboration system tasks are not supported in packages",
                                        resolveSourceLoc(*member, sm));
                } else if (member->kind == SyntaxKind::TypedefDeclaration ||
                    member->kind == SyntaxKind::ParameterDeclarationStatement ||
                    member->kind == SyntaxKind::PackageImportDeclaration ||
                    member->kind == SyntaxKind::FunctionDeclaration ||
                    member->kind == SyntaxKind::TaskDeclaration ||
                    member->kind == SyntaxKind::EmptyMember) {
                    pkg->members.push_back(member);
                    try {
                        member->visit(*this);
                    } catch (const CompilerError& e) {
                        recordError(e, *member);
                    }
                } else
                    errors.emplace_back(
                        "Unsupported package member: " + std::string(toString(member->kind)),
                        resolveSourceLoc(*member, sm));
            }
            packages.push_back(std::move(pkg));
            currentPackage = nullptr;
            return;
        }

        try {
            handleModule(node);
        } catch (const CompilerError& e) {
            recordError(e, node);
            currentModule = nullptr;
        }
    }

    void handleModule(const ModuleDeclarationSyntax& node) {
        std::vector<const MemberSyntax*> bodyMembers(node.members.begin(), node.members.end());
        auto headerInfo = extractModuleHeader(*node.header, sm, /*allowTypeParameters=*/true,
                                              bodyMembers);

        auto module = std::make_unique<UnresolvedModule>();
        module->name = std::move(headerInfo.name);
        module->hasNonAnsiPorts = headerInfo.hasNonAnsiPorts;
        module->fileScopeTypedefs = fileScopeTypedefs;
        module->unitImports = globalImports;
        module->parameters = std::move(headerInfo.parameters);
        module->localparams = std::move(headerInfo.localparams);
        module->inputs = std::move(headerInfo.inputs);
        module->outputs = std::move(headerInfo.outputs);
        module->interfacePorts = std::move(headerInfo.interfacePorts);
        module->headerImports = std::move(headerInfo.headerImports);

        // External modules are extracted header-only: the body is never visited
        // and no flops are discovered. This is required, not merely an
        // optimization -- `allowedMembers` rejects the initial/final blocks and
        // other constructs that realistic external models are written with.
        if (isExternalModule(module->name)) {
            module->is_external = true;
            modules.push_back(std::move(module));
            return;
        }

        // Set current module context
        currentModule = module.get();

        // Visit module members explicitly
        const size_t errorsAtStart = errors.size();
        for (auto* member : node.members) {
            if (isInList(member->kind, allowedMembers)) {
                try {
                    member->visit(*this);
                } catch (const CompilerError& e) {
                    recordError(e, *member);
                }
            } else {
                errors.emplace_back(
                    "Disallowed module member: " + std::string(toString(member->kind)),
                    resolveSourceLoc(*member, sm));
            }
        }
        // Member errors leave the module partially extracted; skip flop discovery.
        if (errors.size() != errorsAtStart) {
            currentModule = nullptr;
            return;
        }

        // Find flops by scanning for non-blocking assignments
        FlopFinderVisitor flopFinder(sm);
        node.visit(flopFinder);

        // Process each found flop
        for (const auto& flopName : flopFinder.flopNames) {
            // Try to find in signals
            auto sigIt = std::find_if(currentModule->signals.begin(),
                                       currentModule->signals.end(),
                                       [&](const auto& s) { return s.name == flopName; });

            // Try to find in outputs
            auto outIt = std::find_if(currentModule->outputs.begin(),
                                       currentModule->outputs.end(),
                                       [&](const auto& o) { return o.name == flopName; });

            if (sigIt == currentModule->signals.end() && outIt == currentModule->outputs.end()) {
                auto ifaceIt = std::find_if(
                    currentModule->interfacePorts.begin(),
                    currentModule->interfacePorts.end(),
                    [&](const auto& ip) { return ip.port_name == flopName; });
                if (ifaceIt != currentModule->interfacePorts.end()) {
                    throw CompilerError(
                        "Non-blocking assignment to a member of interface port '" +
                        flopName + "' is not supported; register the value in a "
                        "local flop and drive the member with a continuous assign",
                        resolveSourceLoc(node, sm));
                }
                throw CompilerError("Flop '" + flopName + "' not found in signals or outputs",
                                    resolveSourceLoc(node, sm));
            }

            // Get the flop's type info from whichever list it was found in
            UnresolvedSignal flopSignal = (sigIt != currentModule->signals.end()) ? *sigIt : *outIt;

            // Add to flops list
            currentModule->flops.push_back(flopSignal);

            // If it was a signal (not output), remove from signals list
            if (sigIt != currentModule->signals.end()) {
                // Need to re-find since we may have invalidated iterator by push_back
                auto removeIt = std::find_if(currentModule->signals.begin(),
                                              currentModule->signals.end(),
                                              [&](const auto& s) { return s.name == flopName; });
                if (removeIt != currentModule->signals.end()) {
                    currentModule->signals.erase(removeIt);
                }
            }
        }

        // Store the completed module
        modules.push_back(std::move(module));
        currentModule = nullptr;
    }

    void handle(const DeclaratorSyntax& node) {
        auto signal = std::make_unique<UnresolvedSignal>();
        signal->name = std::string(node.name.valueText());
    }

    void handle(const NetDeclarationSyntax& node) {
        if (!currentModule) throw CompilerError(
                "Net declaration block must be inside module.", resolveSourceLoc(node, sm));
        if (node.strength) throw CompilerError(
                "Strength not allowed.", resolveSourceLoc(node, sm));
        if (node.delay) throw CompilerError(
                "Delay not allowed.", resolveSourceLoc(node, sm));
        // TODO we shold handle the expansionHint
        const auto type = extractDataType(*node.type);
        std::vector<UnresolvedSignal> signals;
        for (auto declarator : node.declarators){
                signals.push_back(
                    UnresolvedSignal{
                    .name = std::string(declarator->name.valueText()),
                    .type = type,
                    .dimensions = {&(declarator->dimensions)},
                    .netInitializer = declarator->initializer
                        ? declarator->initializer->expr.get()
                        : nullptr,
                    .declarator = declarator,
                });
        }
        std::move(signals.begin(), signals.end(),
                  std::back_inserter(currentModule->signals));
    }

    void handle(const PortDeclarationSyntax& node) {
        if (!currentModule) throw CompilerError(
                "Port declaration must be inside module.", resolveSourceLoc(node, sm));
        if (!currentModule->hasNonAnsiPorts) {
            throw CompilerError(
                "Mixing ANSI and non-ANSI port declarations is not supported",
                resolveSourceLoc(node, sm));
        }
        // Non-ANSI port declarations were already extracted into inputs/outputs
        // when the module header was processed.
    }

    void handle(const ParameterDeclarationStatementSyntax& node) {
        if (currentPackage) return;
        if (!currentModule) throw CompilerError(
            "Parameter declaration must be inside module or package.", resolveSourceLoc(node, sm));
        const bool allowType = node.parameter->keyword.kind == slang::parsing::TokenKind::LocalParamKeyword;
        currentModule->localparams = extractParameter(
            node.parameter, currentModule->localparams, sm, allowType);
    }

    void handle(const DataDeclarationSyntax& node) {
        // A declaration inside a procedural block is a block-local, declared when the block
        // is elaborated; it is not a module signal.
        if (proceduralBlockDepth > 0) return;
        if (!currentModule) throw CompilerError(
                "Variable declaration block must be inside module.", resolveSourceLoc(node, sm));
        const auto type = extractDataType(*node.type);
        std::vector<UnresolvedSignal> signals;
        for (auto declarator : node.declarators){
                // Initializers are recorded here and validated during
                // elaboration, where flop-ness and the initial-value mode
                // are known.
                signals.push_back(
                    UnresolvedSignal{
                    .name = std::string(declarator->name.valueText()),
                    .type = type,
                    .dimensions = {&(declarator->dimensions)},
                    .initializer = declarator->initializer
                        ? declarator->initializer->expr.get()
                        : nullptr,
                    .declarator = declarator,
                });
        }
        std::move(signals.begin(), signals.end(),
                  std::back_inserter(currentModule->signals));
    }

    void handle(const HierarchyInstantiationSyntax& node) {
        if (!currentModule) throw CompilerError(
                "Hierarchy instantiation must be inside module.", resolveSourceLoc(node, sm));
        currentModule->hierarchyInstantiation.push_back(&node);
    }

    void handle(const ContinuousAssignSyntax& node) {
        if (!currentModule) throw CompilerError(
                "Continuous assign must be inside module.", resolveSourceLoc(node, sm));
        currentModule->assignStatements.push_back(&node);
    }

    void handle(const GenvarDeclarationSyntax& node) {
        // Genvars are used by loop generate; no extraction needed
        (void)node;
    }

    void handle(const PackageImportDeclarationSyntax& node) {
        if (currentPackage) return;  // resolved in order from retained package members
        appendPackageImports(node, currentModule ? currentModule->bodyImports : globalImports, sm);
    }

    void handle(const TypedefDeclarationSyntax& node) {
        // Only direct compilation-unit members seed subsequently declared
        // modules. In particular, walking a class must not export its typedefs.
        const bool fileScope = !currentModule && !currentPackage;
        if (fileScope && (!node.parent || node.parent->kind != SyntaxKind::CompilationUnit)) {
            return;
        }
        const std::string typeName(node.name.valueText());
        const UnresolvedTypedef td{.name = typeName, .syntax = node.type,
                                   .dimensions = &node.dimensions};
        if (fileScope) {
            fileScopeTypedefs.push_back({td, globalImports.size()});
            return;
        }
        if (node.type->kind == SyntaxKind::EnumType) {
            if (currentPackage) {
                currentPackage->enumTypedefs.push_back(td);
            } else {
                currentModule->enumTypedefs.push_back(td);
            }
            return;
        }
        if (node.type->kind == SyntaxKind::StructType || node.type->kind == SyntaxKind::UnionType) {
            if (currentPackage) {
                currentPackage->structTypedefs.push_back(td);
            } else {
                currentModule->structTypedefs.push_back(td);
            }
            return;
        }
        // Package members are elaborated in source order from their retained
        // syntax nodes; resolvePackages handles general typedefs there.
        if (currentPackage) return;

        // General module-scope typedef: resolve it during elaboration so
        // parameter-dependent dimensions are known.
        currentModule->typedefs.push_back(td);
    }

    void handle(const ElabSystemTaskSyntax& node) {
        if (!currentModule) throw CompilerError(
                "Elaboration system task must be inside a module", resolveSourceLoc(node, sm));
        currentModule->generateBlocks.push_back(&node);
    }

    void handle(const CaseGenerateSyntax& node) {
        if (!currentModule) throw CompilerError(
                "Case generate must be inside a module", resolveSourceLoc(node, sm));
        RejectNestedPackageImports check(sm, "a generate block");
        node.visit(check);
        currentModule->generateBlocks.push_back(&node);
    }

    void handle(const GenerateRegionSyntax& node) {
        if (!currentModule) throw CompilerError(
                "Generate region must be inside module.", resolveSourceLoc(node, sm));
        RejectNestedPackageImports check(sm, "a generate block");
        node.visit(check);
        currentModule->generateBlocks.push_back(&node);
    }

    void handle(const LoopGenerateSyntax& node) {
        if (!currentModule) throw CompilerError(
                "Loop generate must be inside module.", resolveSourceLoc(node, sm));
        RejectNestedPackageImports check(sm, "a generate block");
        node.visit(check);
        currentModule->generateBlocks.push_back(&node);
    }

    void handle(const IfGenerateSyntax& node) {
        if (!currentModule) throw CompilerError(
                "If generate must be inside module.", resolveSourceLoc(node, sm));
        RejectNestedPackageImports check(sm, "a generate block");
        node.visit(check);
        currentModule->generateBlocks.push_back(&node);
    }

    void handle(const FunctionDeclarationSyntax& node) {
        RejectNestedPackageImports check(sm, "a function body");
        node.visit(check);
        if (currentModule)
            currentModule->functions.push_back(&node);
        else if (currentPackage)
            currentPackage->functions.push_back(&node);
        // Do NOT call visitDefault — we store the raw pointer; body elaborated later
    }

    // Assertions are skipped (AssertionScanner reports them); never visited here.
    void handle(const ConcurrentAssertionStatementSyntax&) {}
    void handle(const ImmediateAssertionStatementSyntax&) {}

    void handle(const ProceduralBlockSyntax& node) {
        if (!currentModule) throw CompilerError(
                "Procedural block must be inside module.", resolveSourceLoc(node, sm));

        // Extract sensitivity list based on block kind
        switch (node.kind) {
            case SyntaxKind::AlwaysFFBlock:
            case SyntaxKind::AlwaysBlock:{
                auto& statement = node.statement;
                // Compare the kind: isKind() is static and tests only its argument, not `statement`.
                if (statement->kind == SyntaxKind::TimingControlStatement) {
                    auto& timingControl = statement->as<TimingControlStatementSyntax>();
                    currentModule->proceduralTimingBlocks.push_back(&timingControl);
                } else {
                    throw CompilerError("Procedural block must have timing control.", resolveSourceLoc(node, sm));
                }
                break;
             }
            case SyntaxKind::AlwaysCombBlock:{
                auto& statement = node.statement;
                if (isInList(statement->kind, synthesizableStatements)) {
                    currentModule->proceduralComboBlocks.push_back(statement);

                } else {
                    throw CompilerError(
                    "Not synthesizable statement: " + std::string(toString(statement->kind)),
                    resolveSourceLoc(node, sm));
                }
                break;
             }
            case SyntaxKind::AlwaysLatchBlock:
                throw CompilerError("Latch not allowed.", resolveSourceLoc(node, sm));
            case SyntaxKind::InitialBlock:
                throw CompilerError("Initial block not synthesizable", resolveSourceLoc(node, sm));
            default:
                throw CompilerError("Unknown procedural block kind", resolveSourceLoc(node, sm));
        }

        struct DepthGuard {
            int& depth;
            explicit DepthGuard(int& d) : depth(d) { ++depth; }
            ~DepthGuard() { --depth; }
        } guard(proceduralBlockDepth);
        visitDefault(node);
    }

    int proceduralBlockDepth = 0;
};

// Does the package define an enum or struct typedef with this name?
bool packageDefinesType(const UnresolvedPackage& package, std::string_view type_name) {
    const auto matches = [&](const UnresolvedTypedef& td) {
        return td.name == type_name;
    };
    return std::any_of(package.enumTypedefs.begin(), package.enumTypedefs.end(), matches) ||
           std::any_of(package.structTypedefs.begin(), package.structTypedefs.end(), matches);
}

// Resolve a bare type name through package imports to a qualified name.
std::optional<std::string> resolveImportedTypeName(
    std::string_view type_name,
    const std::vector<ImportSpec>& global_imports,
    const std::vector<ImportSpec>& header_imports,
    const std::vector<std::unique_ptr<UnresolvedPackage>>& packages) {

    auto find_package = [&](std::string_view package_name) -> const UnresolvedPackage* {
        for (const auto& package : packages) {
            if (package->name == package_name) return package.get();
        }
        return nullptr;
    };

    std::vector<std::string> candidates;
    auto consider_imports = [&](const std::vector<ImportSpec>& imports) {
        for (const auto& spec : imports) {
            if (spec.item && *spec.item != type_name) continue;
            const auto* package = find_package(spec.package_name);
            if (!package) {
                throw CompilerError("externalPortTypeName: unknown package import '" +
                                    spec.package_name + "'");
            }
            if (!packageDefinesType(*package, type_name)) continue;
            const std::string qualified = spec.package_name + "::" + std::string(type_name);
            if (std::find(candidates.begin(), candidates.end(), qualified) == candidates.end()) {
                candidates.push_back(qualified);
            }
        }
    };

    consider_imports(global_imports);
    consider_imports(header_imports);

    if (candidates.empty()) return std::nullopt;
    if (candidates.size() > 1) {
        std::string msg = "externalPortTypeName: type '" + std::string(type_name) +
                          "' is imported from multiple packages:";
        for (const auto& candidate : candidates) msg += " " + candidate;
        throw CompilerError(msg);
    }
    return candidates.front();
}

} // anonymous namespace

namespace mate {

std::optional<std::string> externalPortTypeName(
    const UnresolvedSignal& signal,
    const UnresolvedModule& module,
    const std::vector<ImportSpec>& global_imports,
    const std::vector<std::unique_ptr<UnresolvedPackage>>& packages) {
    const std::vector<ImportSpec>& header_imports = module.headerImports;

    if (!signal.type.syntax || signal.type.syntax->kind != SyntaxKind::NamedType) {
        return std::nullopt;
    }

    const auto& named = signal.type.syntax->as<NamedTypeSyntax>();
    // Packed dimensions after a type name (`T [3:0] p`) parse as selectors on
    // the final name component; the type name is the bare identifier.
    auto identifierText = [](const NameSyntax& name) -> std::optional<std::string> {
        if (name.kind == SyntaxKind::IdentifierName) {
            return std::string(name.as<IdentifierNameSyntax>().identifier.valueText());
        }
        if (name.kind == SyntaxKind::IdentifierSelectName) {
            return std::string(name.as<IdentifierSelectNameSyntax>().identifier.valueText());
        }
        return std::nullopt;
    };
    if (named.name->kind == SyntaxKind::ScopedName) {
        const auto& scoped = named.name->as<ScopedNameSyntax>();
        if (scoped.left->kind != SyntaxKind::IdentifierName) {
            return std::nullopt;
        }
        const auto type_name = identifierText(*scoped.right);
        if (!type_name) return std::nullopt;
        const std::string package_name(
            scoped.left->as<IdentifierNameSyntax>().identifier.valueText());
        return package_name + "::" + *type_name;
    }

    const auto bare_name = identifierText(*named.name);
    if (!bare_name) {
        return std::nullopt;
    }
    const std::string type_name = *bare_name;
    if (module.hasNonAnsiPorts) {
        const auto isBodyTypedef = [&](const UnresolvedTypedef& td) {
            return td.name == type_name;
        };
        if (std::ranges::any_of(module.typedefs, isBodyTypedef) ||
            std::ranges::any_of(module.enumTypedefs, isBodyTypedef) ||
            std::ranges::any_of(module.structTypedefs, isBodyTypedef) ||
            std::ranges::any_of(module.localparams, [&](const UnresolvedParam& param) {
                return param.kind == UnresolvedParam::Kind::Type && param.name == type_name;
            })) {
            return std::nullopt;
        }
    }
    auto imported = resolveImportedTypeName(type_name, global_imports, header_imports, packages);
    if (imported) return imported;
    // Compilation-unit ($unit) scope typedefs are referenceable by their bare
    // name from any file compiled in the same compilation unit.
    if (std::any_of(module.fileScopeTypedefs.begin(), module.fileScopeTypedefs.end(),
                    [&](const auto& td) { return td.declaration.name == type_name; })) {
        return type_name;
    }
    return std::nullopt;
}

ExtractedIR buildIR(const SyntaxTree& tree, const std::set<std::string>& externalModules) {
    IRBuilderVisitor visitor(tree.sourceManager(), externalModules);
    ExtractionScanner scanner(tree.sourceManager(), externalModules);
    tree.root().visit(scanner);
    visitor.errors = std::move(scanner.errors);
    try {
        tree.root().visit(visitor);
    } catch (const CompilerError& e) {
        visitor.recordError(e, tree.root());
    }
    if (!visitor.errors.empty()) {
        auto& errs = visitor.errors;
        std::stable_sort(errs.begin(), errs.end(), [](const CompilerError& a, const CompilerError& b) {
            if (!a.loc || !b.loc) return false;
            if (a.loc->file != b.loc->file) return a.loc->file < b.loc->file;
            return a.loc->line != b.loc->line ? a.loc->line < b.loc->line
                                              : a.loc->column < b.loc->column;
        });
        if (errs.size() == 1) throw errs.front();
        // main prints "ERROR: " before the message; chain the rest the same way.
        std::string msg;
        for (size_t i = 0; i < errs.size(); ++i) {
            if (i) msg += "\nERROR: ";
            msg += errs[i].what();
        }
        msg += "\nERROR: " + std::to_string(errs.size()) + " extraction errors";
        throw CompilerError(msg);
    }
    return ExtractedIR{
        std::move(visitor.modules),
        std::move(visitor.packages),
        std::move(visitor.interfaces)
    };
}

} // namespace mate
