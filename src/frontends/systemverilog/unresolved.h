#pragma once

#include "slang/syntax/AllSyntax.h"
#include "slang/syntax/SyntaxKind.h"
#include "util/source_loc.h"

#include <iosfwd>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

namespace mate {

// ============================================================================
// Package import specification
// ============================================================================

struct ImportSpec {
    std::string package_name;
    std::optional<std::string> item;  // nullopt = wildcard (:*)
    std::optional<SourceLoc> loc;     // the import item, for located import errors
};

struct UnresolvedTypedef {
    std::string name;
    const slang::syntax::DataTypeSyntax* syntax = nullptr;
    // Unpacked dimensions on the typedef (`typedef T name [N];`); null if absent.
    const slang::syntax::SyntaxList<slang::syntax::VariableDimensionSyntax>* dimensions = nullptr;
};

struct UnresolvedFileScopeTypedef {
    UnresolvedTypedef declaration;
    size_t importCount;
};

// ============================================================================
// Unresolved package - typedef enum declarations inside a package body
// ============================================================================

struct UnresolvedPackage {
    std::string name;
    SourceLoc loc;
    // Package declarations must be elaborated in source order because constants
    // can size typedefs and later constants can depend on earlier declarations.
    std::vector<const slang::syntax::MemberSyntax*> members;
    std::vector<UnresolvedTypedef> enumTypedefs;
    std::vector<UnresolvedTypedef> structTypedefs;
    std::vector<const slang::syntax::FunctionDeclarationSyntax*> functions;
};

// ============================================================================
// Unresolved types - store pointers to slang syntax nodes
// Resolution happens in pass 2 when parameter values are known
// ============================================================================

struct UnresolvedType {
    const slang::syntax::DataTypeSyntax* syntax = nullptr;

    void print(std::ostream& os, bool debug) const;
};

struct UnresolvedDimension {
    const slang::syntax::SyntaxList<slang::syntax::VariableDimensionSyntax>* syntax = nullptr;
};

struct UnresolvedSignal {
    std::string name;
    UnresolvedType type;
    UnresolvedDimension dimensions;  // array dimensions (if any)
    // Declaration initializer expression (e.g. `logic q = 1'b0;`).
    // Only supported on signals that resolve to flops; validated during
    // elaboration once flop-ness is known.
    const slang::syntax::ExpressionSyntax* initializer = nullptr;
    // Net declaration assignment (e.g. `wire [3:0] x = a ^ b;`). Equivalent
    // to a continuous assign to the net; kept separate from `initializer`,
    // which is a one-time variable initial value.
    const slang::syntax::ExpressionSyntax* netInitializer = nullptr;
    // Declarator that introduced the signal (source loc of the declaration); null for
    // synthesized signals.
    const slang::syntax::DeclaratorSyntax* declarator = nullptr;
    // An explicit net kind, var keyword or data type completes a non-ANSI port declaration.
    bool hasExplicitNonAnsiPortType = false;

    void print(std::ostream& os) const;
};

struct UnresolvedParam {
    enum class Kind { Value, Type };

    std::string name;
    Kind kind = Kind::Value;
    UnresolvedType type;
    UnresolvedDimension dimensions;
    const slang::syntax::ExpressionSyntax* defaultValue = nullptr;
    const slang::syntax::DataTypeSyntax* defaultType = nullptr;
    std::optional<SourceLoc> typeParamLoc;
    std::optional<SourceLoc> valueParamLoc;
    // Position among the module header's parameter port list declarations
    // (parameters and header localparams interleaved); -1 for body declarations.
    int header_order = -1;
    bool isLocalparam = false;

    void print(std::ostream& os) const;
};

// ============================================================================
// Type traits for unresolved types
// ============================================================================

struct UnresolvedTypes {
    using Type = UnresolvedType;
    using Dimension = UnresolvedDimension;
    using Signal = UnresolvedSignal;
    using Param = UnresolvedParam;
    using ProceduralTiming = const slang::syntax::TimingControlStatementSyntax*;
    using ProceduralCombo = const slang::syntax::StatementSyntax*;
    using Assign = const slang::syntax::ContinuousAssignSyntax*;
    using Hierarchy = const slang::syntax::HierarchyInstantiationSyntax*;
    // Generate construct (IfGenerate, LoopGenerate, GenerateRegion) stored as opaque MemberSyntax*
    using Generate = const slang::syntax::MemberSyntax*;
};

// ============================================================================
// Unresolved Interface structures
// ============================================================================

// One modport declaration: every interface signal must appear exactly once.
struct UnresolvedModport {
    std::string name;
    // signal name -> true if the modport holder drives it (output direction)
    std::vector<std::pair<std::string, bool>> member_is_output;
};

// A SystemVerilog interface restricted to the supported subset:
// parameters, input ports, body declarations, and modports.
struct UnresolvedInterface {
    std::string name;
    std::vector<ImportSpec> unitImports;
    std::vector<UnresolvedFileScopeTypedef> fileScopeTypedefs;
    std::vector<ImportSpec> headerImports;
    std::vector<UnresolvedParam> parameters;
    // The interface's own ports. Only inputs are supported (e.g. a clock).
    std::vector<UnresolvedSignal> input_ports;
    std::vector<UnresolvedSignal> signal_decls;
    std::vector<const slang::syntax::FunctionDeclarationSyntax*> functions;
    // Parameters, typedefs, and signal declarations in source order.
    std::vector<const slang::syntax::MemberSyntax*> body_decls;
    std::vector<UnresolvedModport> modports;
};

// An interface-typed module port. The modport is mandatory and must be
// specified at the port declaration (declaration-site modport only).
struct UnresolvedInterfacePort {
    std::string port_name;
    std::string interface_name;
    std::string modport_name;
    UnresolvedDimension dimensions;
};

// ============================================================================
// Unresolved Module structure
// ============================================================================

struct UnresolvedModule {
    std::string name;
    // Declared external by a `<module>.external.yaml` sidecar: only the header
    // (parameters and ports) is extracted, the body is never visited, and the
    // module is never elaborated.
    bool is_external = false;
    bool hasNonAnsiPorts = false;
    std::vector<UnresolvedTypes::Param> parameters;
    std::vector<UnresolvedTypes::Param> localparams;
    std::vector<UnresolvedTypes::Signal> inputs;
    std::vector<UnresolvedTypes::Signal> outputs;
    // Interface-typed ports (declaration-site modport mandatory).
    std::vector<UnresolvedInterfacePort> interfacePorts;
    std::vector<UnresolvedTypes::Signal> signals;
    std::vector<UnresolvedTypes::Signal> flops;

    // Procedural timing blocks
    // Can be combo @(*)
    // or seq @(posedge/negedge c)
    // Functions from (inputs, flops outputs) -> outputs
    // Functions from (inputs, flops) -> flops inputs
    std::vector<UnresolvedTypes::ProceduralTiming> proceduralTimingBlocks;

    // Procedural combo blocks from always_comb
    // These have no timing.
    std::vector<UnresolvedTypes::ProceduralCombo> proceduralComboBlocks;

    // Assignments
    std::vector<UnresolvedTypes::Assign> assignStatements;

    // TODO a list of instantiated modules.
    // TODO prob. should be a list of pairs of params and modules
    std::vector<UnresolvedTypes::Hierarchy> hierarchyInstantiation;

    // Generate constructs (IfGenerate, LoopGenerate, GenerateRegion) — flattened at elaboration time
    std::vector<UnresolvedTypes::Generate> generateBlocks;

    // Enum typedef declarations (typedef_name → EnumType syntax pointer)
    std::vector<UnresolvedTypedef> enumTypedefs;
    std::vector<UnresolvedTypedef> structTypedefs;
    std::vector<UnresolvedTypedef> typedefs;

    // Compilation-unit scope typedefs declared before this module. Registered
    // ahead of header parameters and ports, which may use them as types.
    std::vector<UnresolvedFileScopeTypedef> fileScopeTypedefs;
    std::vector<ImportSpec> unitImports;

    // Package imports are separated because body imports must not affect the
    // module header namespace (parameters and ports).
    std::vector<ImportSpec> headerImports;
    std::vector<ImportSpec> bodyImports;

    // Automatic function/task declarations
    std::vector<const slang::syntax::FunctionDeclarationSyntax*> functions;

    void print(int indent = 0) const;
};

    // Synthesizable statements
    static constexpr slang::syntax::SyntaxKind synthesizableStatements[] = {
        slang::syntax::SyntaxKind::ConditionalStatement,
        slang::syntax::SyntaxKind::SequentialBlockStatement,
        slang::syntax::SyntaxKind::CaseStatement,
        slang::syntax::SyntaxKind::EmptyStatement,
        slang::syntax::SyntaxKind::LoopStatement,
        slang::syntax::SyntaxKind::ForLoopStatement,
        slang::syntax::SyntaxKind::ForeachLoopStatement,
        slang::syntax::SyntaxKind::TimingControlStatement,
        slang::syntax::SyntaxKind::ExpressionStatement,
        // Skipped assertions (see AssertionScanner): a sole body contributes nothing.
        slang::syntax::SyntaxKind::AssertPropertyStatement,
        slang::syntax::SyntaxKind::AssumePropertyStatement,
        slang::syntax::SyntaxKind::CoverPropertyStatement,
        slang::syntax::SyntaxKind::CoverSequenceStatement,
        slang::syntax::SyntaxKind::RestrictPropertyStatement,
        slang::syntax::SyntaxKind::ImmediateAssertStatement,
        slang::syntax::SyntaxKind::ImmediateAssumeStatement,
        slang::syntax::SyntaxKind::ImmediateCoverStatement,
    };

} // namespace mate
