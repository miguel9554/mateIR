#pragma once

// Internal shared types for the elaboration pass translation units
// (elaboration.cpp, constant_eval.cpp, ...). Not part of the public
// frontend surface; include only from src/frontends/systemverilog/elaboration/.

#include "mateir/constant_value.h"
#include "mateir/types.h"
#include "frontends/systemverilog/domain_facts.h"
#include "frontends/systemverilog/elaboration/elaboration.h"
#include "frontends/systemverilog/elaboration/symbol_table.h"
#include "frontends/systemverilog/unresolved.h"
#include "mateir/dfg.h"
#include "mateir/lang_metadata.h"
#include "mateir/module.h"
#include "util/source_loc.h"

#include <optional>
#include <set>
#include <memory>
#include <unordered_map>
#include <variant>
#include <vector>

#include <cstdint>
#include <map>
#include <string>
#include <utility>

namespace slang::syntax {
struct DataTypeSyntax;
struct FunctionDeclarationSyntax;
}

namespace mate {

// Named type registry: typedef name → Type (enum/struct)
using NamedTypeRegistry  = std::map<std::string, Type>;
// Map from enum member name → its value, typed as its enum
using EnumMemberMap = std::map<std::string, ConstantValue>;
struct ResolutionContext;

// The scope constant evaluation and type resolution resolve names in. Every name (constant,
// enum member, genvar, typedef) is looked up through the symbol table from `scope`: own
// declarations, explicit imports, wildcard imports, then the parent scope (IEEE 1800-2023 23.9,
// 26.3). The values themselves stay in the ParameterContext / PackageEntry the evaluator is
// given; the table decides which name they belong to.
struct ConstScope {
    SymbolTable* symbols;
    ScopeId scope;
    struct ConstantFrame* frame = nullptr;
    struct ConstantBudget* budget = nullptr;
    bool allowFunctionCalls = true;
    const SourceLoc* moduleConstantCall = nullptr;
    bool checkSelfDeterminedOperands = false;
    const ResolutionContext* inlineContext = nullptr;

    ConstScope withoutFunctionCalls() const {
        ConstScope result = *this;
        result.allowFunctionCalls = false;
        return result;
    }

    ConstScope withoutInlineValues() const {
        ConstScope result = *this;
        result.inlineContext = nullptr;
        return result;
    }
};

// Package registry: package name → its resolved enum types and members
struct PackageEntry {
    struct Declaration {
        std::string name;
        SymKind kind;
        std::optional<SourceLoc> loc;
    };
    std::vector<std::variant<Declaration, ImportSpec>> members;
    NamedTypeRegistry  namedTypes;
    EnumMemberMap enumMembers;
    std::map<std::string, ConstantValue> constants;
    std::map<std::string, const slang::syntax::FunctionDeclarationSyntax*> functions;
    // The package's constants and enum members as a context: the environment its functions'
    // bodies evaluate constants in (IEEE 1800-2023 26.2: names resolve inside the package).
    ParameterContext paramCtx;
};
using PackageRegistry = std::map<std::string, PackageEntry>;


struct AssignmentGap {
    int64_t low;
    int64_t high;
    std::shared_ptr<const CompilerError> error;
};

struct PartialSliceDriver {
    int64_t low;
    int64_t high;
    DFGNode* expr;
    std::optional<std::string> origin;
    std::optional<SourceLoc> loc;
    // A run may carry a placeholder on one class of paths after a return merge.
    std::shared_ptr<const CompilerError> active_gap = nullptr;
    std::shared_ptr<const CompilerError> returned_gap = nullptr;
};

struct PartialTargetState {
    std::optional<Type> type;
    std::vector<PartialSliceDriver> slices;
    // The materialized value of `slices` as last published, by the block (write origin) that
    // published it: what a read of the target in that block sees (readCurrent). Part of the run
    // state, so a branch baseline restores it with the runs.
    DFGNode* current = nullptr;
    std::string current_origin;
};

// Run state by target (branch baselines and arm deltas): only targets that have runs.
using PartialDriverMap = std::map<TargetKey, PartialTargetState>;

// Bit ranges per target assigned by the branch arm (or block) being elaborated; branch merges
// start each arm empty and fold the arms back into the enclosing one. The case no-match X covers
// exactly these ranges, not the run state (which also holds baseline).
using WrittenRanges = std::map<TargetKey, std::vector<std::pair<int64_t, int64_t>>>;

struct WrittenRange {
    int64_t low;
    int64_t high;
    std::optional<SourceLoc> loc;
};

// Everything the frontend knows about writes to one target (one declared leaf and role). Keyed by
// TargetKey, so two declarations that share a name (a generate local shadowing a module signal,
// the same local of two generate iterations) never share state.
struct WriteState {
    // The runs written so far: disjoint, only bits actually written. A single full-width run
    // materializes as the bare expression, several as one CONCAT; bits no run covers are held
    // (q / the target's storage / X) when materialized. Empty = no live run state.
    PartialTargetState runs;
    std::optional<std::string> full_origin;
    std::optional<SourceLoc> full_loc;
    // Sequential flop targets: bits written by the block being elaborated (union over all
    // branches), consumed at block end.
    std::vector<WrittenRange> block_written;
    // Slices written by finished sequential blocks (the target's owned bits), stamped with each
    // block's origin. Only bits actually written; holds are not recorded.
    std::vector<PartialSliceDriver> committed_slices;
    // Longest static prefixes own these bits independently of assignment runs.
    std::vector<PartialSliceDriver> claimed_slices;
};

// The write environment of one module: shared by every ResolutionContext of the module's
// elaboration (generate scopes, loop iterations, inlined subroutines), so writes made in a child
// are visible to the parent without copying back. Frontend-private: dies with resolveModule.
struct WriteEnv {
    std::map<TargetKey, WriteState> targets;
    WrittenRanges arm_written;
};

struct InlineFormalValues {
    std::set<SymbolId> formalIds;
    // Constant expressions whose value has a non-CONST DFG driver before optimization.
    // Key by the driver as well as the leaf so a write or branch merge cannot reuse old bits.
    std::map<std::pair<TargetKey, const DFGNode*>, ConstantValue> constants;
};

// Elaboration-time view of an interface-typed module port after lowering.
// Members become ModuleNodes named "<port>.<member>"; directions come from the
// declaration-site modport. Interface parameters become qualified module
// Params ("<port>.<param>").
struct IfacePortView {
    std::string interface_name;
    std::string occurrence;
    std::string modport_name;
    std::vector<Dimension> dimensions;
    // member base name -> true if this module drives it (modport output).
    // Interface input ports (e.g. clk) appear as is_output=false.
    std::map<std::string, bool> member_is_output;
};

// Elaboration-time view of an interface instance declared in this module.
// Members become internal ModuleNodes named "<instance>.<member>".
struct IfaceInstanceView {
    std::string interface_name;
    std::string occurrence;
    std::vector<Dimension> dimensions;
    // interface parameter name (unqualified) -> resolved value
    std::map<std::string, ConstantValue> param_values;
    std::set<std::string> member_names;
};

// A registered subroutine. Bodies resolve names and constants in the scope where the
// subroutine is DECLARED (static scoping, IEEE 1800-2023 13 / 23.9), never at the call site.
struct SubroutineInfo {
    struct DeclScope {
        ScopeId scope = InvalidScope;
        const ParameterContext* params = nullptr;
    };
    const slang::syntax::FunctionDeclarationSyntax* decl = nullptr;
    // The scope of the declaring module or package.
    DeclScope decl_scope;
};

// All by-value scope state of a ResolutionContext. Split from the reference
// members (which cannot be reassigned) so a child scope can copy every field.
// One longest static prefix a combinational block writes: the leaf path below the symbol (the
// TargetKey leaf format, "" = the symbol itself; a dynamic index stops the path there) and, for a
// leaf written through constant bit selects, the (high, low) bits of that leaf; nullopt = all of it.
struct BlockWritePrefix {
    std::string leaf;
    std::optional<std::pair<int64_t, int64_t>> bits;
};
using BlockWritePrefixes = std::map<SymbolId, std::vector<BlockWritePrefix>>;

struct ResolutionState {
    Module* thisModule = nullptr;
    bool is_sequential = false;
    // True while building an unevaluated operand ($bits argument): only its type is used, so
    // reading bits not yet assigned is not an error. Inherited by child scopes.
    bool in_unevaluated_operand = false;
    std::vector<EventTriggerFact> triggers;
    FrontendDomainFacts* domain_facts = nullptr;
    ModuleOccurrenceKey occurrence;
    std::string_view top_module_name;  // Root of the hierarchy for elaboration-task %m.

    // Per-module symbol table (owned by resolveModule) and the scope this context
    // declares into / looks up from. Shadow-only in step 3b.
    SymbolTable* symbols = nullptr;
    ScopeId current_scope = InvalidScope;
    std::set<SymbolId> flattened_struct_array_symbols;
    InlineFormalValues* inlineFormals = nullptr;

    // The scope constant evaluation and type resolution resolve names in.
    ConstScope constScope() const {
        if (!symbols) throw CompilerError("constScope: no symbol table in this context");
        return ConstScope{symbols, current_scope};
    }

    // Opens a child scope of current_scope and makes it current.
    void enterScope(ScopeKind kind, std::string path) {
        if (!symbols) throw CompilerError("enterScope: no symbol table in this context");
        current_scope = symbols->addScope(current_scope, kind, std::move(path));
    }
    // Declares a symbol in current_scope.
    SymbolId declareSymbol(std::string name, SymKind kind, Type type, SymbolTarget target,
                           std::optional<SourceLoc> loc = std::nullopt) {
        if (!symbols) throw CompilerError("declareSymbol: no symbol table in this context");
        return symbols->declare(current_scope, std::move(name), kind, std::move(type),
                                std::move(target), std::move(loc));
    }
    // Generate-scope fields:
    // instance_path: the generate scope path (e.g. "g_lane[0]") — empty for top-level
    std::string instance_path;
    // local_nodes: baseName → DFG node for internals/flops declared in this generate scope
    // Flops: "name" → q_node, "name.d" → d_node, "name.q" → q_node
    // Wires: "name[i]" → leaf_node (for arrays; no aggregate base-name entry)
    //        "name" → node (for scalars)
    std::map<std::string, DFGNode*> local_nodes;
    // Local aggregate bindings keyed by base declaration name.
    std::map<std::string, ModuleNodeBinding> local_aggregate_bindings;

    // Enum type registry and member map (populated in resolveModule before elaboration)
    // Package registry (for pkg::type and pkg::MEMBER references)
    // Module lookup and global imports (needed for hierarchy instantiation in generate)

    // Current user-originated write scope. Procedural blocks use one shared origin
    // so sequential assignments inside the same block remain legal; continuous
    // assignments and submodule output connections use distinct origins.
    std::string current_write_origin;

    // Per-target write state (runs, ownership, conflict tracking), shared by child scopes. Subroutine
    // locals (formals, return variable, body locals) have a state too, never committed.
    std::shared_ptr<WriteEnv> write_env = std::make_shared<WriteEnv>();

    // Subroutine support. Functions are Function symbols in the symbol table (module and
    // package scopes); this is the environment of the module's own scope.
    const SubroutineInfo::DeclScope* module_decl_scope = nullptr;
    std::set<std::string> currently_inlining = {};  // recursion guard
    bool is_subroutine_scope = false;               // true when elaborating a function body
    bool subroutine_is_static = false;              // that function is static (13.4.2); its keyword-less locals are static
    // The implicit result variable, if any, and the call's internal control state.
    std::string current_return_var = {};
    std::optional<TargetKey> returned_key;
    DFGNode* not_returned = nullptr;
    DFGNode* returned = nullptr;

    // Interface support (set after construction in resolveModule):
    const InterfaceLookup* interfaceLookup = nullptr;
    // This module's interface-typed ports, keyed by port name.
    std::map<std::string, IfacePortView> interface_ports = {};
    // Interface instances declared in this module, keyed by instance name.
    std::map<std::string, IfaceInstanceView> interface_instances = {};
    // Language-metadata sidecar collector (frontend-owned; may be null).
    LangMetadata* lang_meta = nullptr;

    // True while a procedural block is being elaborated. Target writes then land only in
    // the write state's runs (a whole write is one full-width run); the block resolver drives the
    // graph once, at the end of the block (commitBlockDrivers / combineSequentialFlopWrites).
    bool in_procedural_block = false;
    // Combinational block being elaborated: what it assigns, as longest static prefixes (LRM
    // 9.2.2.2) per declared symbol. A read overlapping a prefix before the block has written those
    // bits is a read before assigned; everything else is another driver's and reads its storage.
    std::shared_ptr<const BlockWritePrefixes> block_write_prefixes;

    // FPGA-style declaration initializers on flops. False = ASIC-strict mode.
    // Set after construction in resolveModule; inherited by child().
    bool allow_flop_initial_values = true;

    // One X node per width in this module's graph, shared by every dynamic read
    // (CSE never merges X nodes). Shared by child scopes: they all build into the same graph.
    std::shared_ptr<std::map<int, DFGNode*>> shared_x = std::make_shared<std::map<int, DFGNode*>>();

    DFGNode* sharedX(DFG& graph, int width) {
        auto [it, inserted] = shared_x->try_emplace(width, nullptr);
        if (inserted) it->second = graph.x(width);
        return it->second;
    }
};

// Restores a state's current_scope on scope exit (including exceptions).
struct ScopeRestore {
    ResolutionState& state;
    ScopeId saved;
    explicit ScopeRestore(ResolutionState& s) : state(s), saved(s.current_scope) {}
    ~ScopeRestore() { state.current_scope = saved; }
    ScopeRestore(const ScopeRestore&) = delete;
    ScopeRestore& operator=(const ScopeRestore&) = delete;
};

// Context struct for resolution - bundles all parameters needed during DFG building.
// Reference members live here; every other field lives in ResolutionState.
struct ResolutionContext : ResolutionState {
    DFG& graph;
    const ParameterContext& params;
    const slang::SourceManager& sm;
    // Package registry (for pkg::type and pkg::MEMBER references)
    const PackageRegistry& pkgRegistry;
    // Module lookup and global imports (needed for hierarchy instantiation in generate)
    const ModuleLookup& moduleLookup;

    ConstScope inlineValueScope() const {
        auto scope = constScope();
        if (inlineFormals) scope.inlineContext = this;
        return scope;
    }

    // Root context (module level). Everything not listed is default-initialized.
    ResolutionContext(DFG& graph_, Module* thisModule_,
                      const ParameterContext& params_, const slang::SourceManager& sm_,
                      FrontendDomainFacts* domain_facts_, ModuleOccurrenceKey occurrence_,
                      const PackageRegistry& pkgRegistry_,
                      const ModuleLookup& moduleLookup_)
        : graph(graph_), params(params_), sm(sm_),
          pkgRegistry(pkgRegistry_), moduleLookup(moduleLookup_) {
        thisModule = thisModule_;
        domain_facts = domain_facts_;
        occurrence = std::move(occurrence_);
    }

    // Child scope: every by-value field is copied from the parent (ResolutionState
    // copy), and every reference member must be listed here (a new one fails to
    // compile), so a field can never be silently dropped. Callers then override
    // only scope-specific fields (instance_path, ...).
    ResolutionContext child(const ParameterContext& childParams) const {
        return ResolutionContext(*this, childParams);
    }

    ResolutionContext(const ResolutionContext&) = default;

private:
    ResolutionContext(const ResolutionContext& p, const ParameterContext& params_)
        : ResolutionState(p), graph(p.graph), params(params_), sm(p.sm),
          pkgRegistry(p.pkgRegistry),
          moduleLookup(p.moduleLookup) {}
};

// Returns the member-direction view if baseName names an interface port or an
// interface instance in this module; nullptr otherwise. For instances, every
// member is considered drivable by this module (out_is_output == nullptr).
inline const IfacePortView* lookupIfacePortView(const ResolutionContext& ctx,
                                                const std::string& baseName) {
    auto it = ctx.interface_ports.find(baseName);
    return it == ctx.interface_ports.end() ? nullptr : &it->second;
}

inline const IfaceInstanceView* lookupIfaceInstanceView(const ResolutionContext& ctx,
                                                        const std::string& baseName) {
    auto it = ctx.interface_instances.find(baseName);
    return it == ctx.interface_instances.end() ? nullptr : &it->second;
}

inline bool isIfaceBaseName(const ResolutionContext& ctx, const std::string& baseName) {
    return lookupIfacePortView(ctx, baseName) != nullptr ||
           lookupIfaceInstanceView(ctx, baseName) != nullptr;
}

// Validate a member reference on an interface port/instance and return the
// qualified node name ("base.member"). Throws on unknown members. Qualified
// parameters ("base.param") are also accepted; they resolve through ctx.params.
inline std::string resolveIfaceMemberName(const ResolutionContext& ctx,
                                          const std::string& baseName,
                                          const std::string& memberName,
                                          const std::optional<SourceLoc>& loc) {
    const std::string qualified = baseName + "." + memberName;
    if (const auto* port = lookupIfacePortView(ctx, baseName)) {
        if (port->member_is_output.contains(memberName)) return qualified;
        if (ctx.params.values.contains(qualified)) return qualified;
        throw CompilerError(
            "Interface port '" + baseName + "' (interface '" + port->interface_name +
            "') has no member or parameter named '" + memberName + "'", loc);
    }
    const auto* inst = lookupIfaceInstanceView(ctx, baseName);
    if (inst->member_names.contains(memberName)) return qualified;
    if (inst->param_values.contains(memberName) || ctx.params.values.contains(qualified)) {
        return qualified;
    }
    throw CompilerError(
        "Interface instance '" + baseName + "' (interface '" + inst->interface_name +
        "') has no member or parameter named '" + memberName + "'", loc);
}

// ============================================================================
// ExprValue — elaboration-time value that can be scalar or array
// ============================================================================

// Bits of a procedural target's current value that no write of the block covers and that have no
// base value (a subroutine item, a combinational target): the value holds a placeholder there.
// A read that selects any of them is an error; selecting only written bits drops the marker.
struct UnassignedRead {
    std::string name;
    Type type;  // the target's declared type (bit numbering of messages)
    // (high, low), 0-based from the LSB of the value this marker is attached to: the target
    // itself, or a static select of it (then `offset` is that select's low bit in the target).
    std::vector<std::pair<int64_t, int64_t>> ranges;
    int64_t offset = 0;
    std::vector<AssignmentGap> branch_gaps;
};

struct ExprValue {
    Type type;
    DFGNode* scalar = nullptr;      // valid when type.unpacked_dims is empty
    std::vector<DFGNode*> leaves;   // valid when type.unpacked_dims is non-empty
    std::vector<AggregatePath> leaf_paths;
    // The IEEE type of each leaf, parallel to `leaves` (declared struct/array leaf types, merged
    // types for `?:`). DFG node types are width-only, so a leaf's sign/enum/struct identity
    // lives here. Empty exactly when `leaves` is empty.
    std::vector<Type> leaf_types;
    // Set only by an unbased unsized literal ('0/'1/'x/'z): its width is context-determined,
    // so coercion fills the whole target. Any cast clears it.
    bool fill_literal = false;
    // Set only on a value read straight from a target (before the read's selects are applied):
    // the bits of `scalar` (or of each leaf in `leaf_unassigned`, parallel to `leaves`, null =
    // complete) that were never written. Static selects check only the selected bits; every
    // other use needs the value complete (requireAssigned).
    std::shared_ptr<const UnassignedRead> unassigned;
    std::vector<std::shared_ptr<const UnassignedRead>> leaf_unassigned;
    // Read through a range or indexed select: its outer dimension compares by size, and a
    // one-element range of a struct array is also a single struct.
    bool range_value = false;
};

ExprValue scalarizeExprValue(ExprValue value, const std::optional<SourceLoc>& loc,
                             ResolutionContext& ctx);

const slang::syntax::DataTypeSyntax* expressionDataType(
    const slang::syntax::ExpressionSyntax& expr);

// The leaf types of aggregate `type`, in collectAggregateLeafPlan order.
std::vector<Type> aggregateLeafTypes(const Type& type);

// Cross-TU functions defined in elaboration.cpp, used by expr_build.cpp.
void resolveStatementInPlace(
        const slang::syntax::StatementSyntax* statement,
        ResolutionContext& ctx
);
// The value of an inlined call: `scalar` for a scalar return, `aggregate` (leaves + leaf types)
// for a struct return; both empty for a void function.
struct SubroutineResult {
    DFGNode* scalar = nullptr;
    std::optional<ExprValue> aggregate;
};
// `declaredReturn`, when given, receives the declared return type (nullopt for void).
SubroutineResult inlineSubroutineCall(
        const slang::syntax::InvocationExpressionSyntax& invoc,
        ResolutionContext& ctx,
        std::optional<Type>* declaredReturn = nullptr
);
DFGNode* lookupNamedNodeInModule(const ResolutionContext& ctx, const std::string& name);


// Cross-TU functions defined in elaboration.cpp, used by the hierarchy and
// generate elaboration TUs.
InstancePath appendInstancePath(InstancePath path, const std::string& instanceName);
void recordFullWrite(ResolutionContext& ctx,
                     const std::string& targetName,
                     const std::optional<SourceLoc>& writeLoc,
                     const std::string& origin);
DFGNode* lookupTargetNode(ResolutionContext& ctx, const std::string& name);
// The value of a target as the current block has written it so far (its runs, materialized when
// last published); nullptr when this block has not written it, then a read takes the target's
// storage. Covers combinational targets and subroutine locals, shared across inlined calls.
DFGNode* readCurrent(const ResolutionContext& ctx, const TargetKey& key);
// The bits of the value readCurrent returns for `key` that no run covers (they have no base
// value: a sequential flop is never read through its runs); nullptr when all are written.
// `name` is the source name used in messages.
// Which bits count as expected: a subroutine local, all of them; a combinational target, the bits
// the current block assigns (its prefixes; none = nullptr, the block does not write it). Only the
// current block's own runs cover them (other drivers' bits are not this block's to read as
// written). `declType` = the target's declared type (width); nullptr = the run state's.
// `wholeTarget` expects every bit (a dynamic write is a read-modify-write of the whole target).
std::shared_ptr<const UnassignedRead> unassignedBits(const ResolutionContext& ctx,
                                                     const TargetKey& key,
                                                     const std::string& name,
                                                     const Type* declType = nullptr,
                                                     bool wholeTarget = false,
                                                     bool includeReturned = false);
// "bits [h:l] of 'x' read before assigned": `ranges` (high, low) of `read.type`, declared numbering.
[[noreturn]] void throwReadBeforeAssigned(const UnassignedRead& read,
                                          const std::vector<std::pair<int64_t, int64_t>>& ranges,
                                          const std::optional<SourceLoc>& loc);

void writePartialTargetSlice(ResolutionContext& ctx,
                             const std::string& targetName,
                             const Type& targetType,
                             int64_t high,
                             int64_t low,
                             DFGNode* expr,
                             const std::optional<SourceLoc>& loc);
// Drives the lvalue `left` (any form a continuous assign accepts) with an already built
// value; selects and members resolve exactly as on the left of an assignment.
void resolveAssignToTarget(const slang::syntax::ExpressionSyntax* left, const ExprValue& value,
        const SourceLoc& loc, ResolutionContext& ctx);
void resolveAssignInPlace(
        const slang::syntax::ContinuousAssignSyntax* syntax,
        ResolutionContext& ctx);
void resolveProceduralComboInPlace(
        const UnresolvedTypes::ProceduralCombo& statement,
        ResolutionContext& ctx);
void resolveProceduralTimingInPlace(
        const UnresolvedTypes::ProceduralTiming& timingStatement,
        ResolutionContext& ctx);
// Where each #(...) override of an instantiation was written, by parameter name, so an override
// that cannot convert to the child's declared type is reported at the override.
struct ParamOverrideSite {
    SourceLoc loc;
    bool hasExplicitAggregateArm;
};
using ParamOverrideSites = std::map<std::string, ParamOverrideSite>;
using TypeParamOverrides = std::map<std::string, Type>;
using InterfacePortDimensions = std::map<std::string, std::vector<Dimension>>;
using InterfacePortOccurrences = std::map<std::string, std::string>;

struct InstanceParamOverrides {
    ParameterContext valueParams;
    TypeParamOverrides typeParams;
    ParamOverrideSites valueSites;
};

Module resolveModule(const UnresolvedModule& unresolved,
                     const ParameterContext& topCtx,
                     const ModuleLookup& moduleLookup,
                     const InterfaceLookup& interfaceLookup,
                     const slang::SourceManager& sourceManager,
                     const PackageRegistry& pkgRegistry,
                     const InstancePath& occurrencePath,
                     std::string_view topModuleName,
                     FrontendDomainFacts* domainFacts,
                     LangMetadata* langMeta,
                     bool allowFlopInitialValues,
                     const ParamOverrideSites* overrideSites = nullptr,
                     const TypeParamOverrides& typeOverrides = {},
                     InterfacePortDimensions* interfacePortDimensions = nullptr,
                     const InterfacePortOccurrences& interfacePortOccurrences = {});

} // namespace mate
