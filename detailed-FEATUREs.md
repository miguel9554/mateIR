FEATURES-detail-part1.tmp Detailed entries for FEATURES.log lines 1-20
==============================================

## 1. 2026-05-12 feature add: package-scope parameter/localparam declarations and package constant import/scoped lookup

   Description: Packages can now contain parameter/localparam declarations
   whose constant values are resolved during package elaboration and made
   available to other modules either via scoped lookup (pkg::CONSTANT) or via
   import statements. Previously only enum members were stored in the
   PackageEntry; now scalar integer constants are also stored in a new
   `constantMembers` map.  Implementation:
   - In `extractor.cpp`, `handle(ParameterDeclarationStatementSyntax&)` was
     extended: it previously only handled module-scope parameters; now it also
     dispatches to `currentPackage->localparams` when inside a package body
     (and `currentPackage` is set in `handle(ModuleDeclarationSyntax&)` when
     `member->kind == SyntaxKind::ParameterDeclarationStatement`).
   - `PackageEntry` in `elaboration.cpp` gained a `std::map<std::string,
     int64_t> constantMembers` field.
   - `resolvePackages()` iterates over `pkg->localparams`, evaluates each with
     `evaluateConstantExpr`, and stores the result in `entry.constantMembers`.
     Evaluation failures (aggregate-valued params) are silently deferred.
   - In `evaluateConstantExpr()`, the `SyntaxKind::ScopedName` case was
     extended to first check `enumMembers`, then fall through to
     `constantMembers`, throwing only if neither is found.
   - `applyImports()` copies `constantMembers` values into `localCtx.values`
     during wildcard or explicit imports.  Files:
   - src/frontends/systemverilog/passes/extractor.cpp:141-154, 251-265
   - src/frontends/systemverilog/passes/elaboration.cpp:63-70 (PackageEntry),
     7349-7365 (resolvePackages localparams), 1413-1432 (ScopedName eval),
     7474-7507 (applyImports)

## 2. 2026-05-12 feature add: non-enum typedef aliases in packages/modules

   Description: A `typedef` that is not an enum, struct, or union (i.e. a plain
   type alias like `typedef logic [7:0] byte_t;`) can now be declared in
   packages and module bodies. Previously only enum and struct typedefs were
   supported; any other typedef kind would throw "Only enum and struct typedefs
   are supported." Implementation:
   - `UnresolvedTypedef` struct and `aliasTypedefs` vectors were added to both
     `UnresolvedModule` and `UnresolvedPackage` in `unresolved.h`.
   - In `extractor.cpp`, `handle(TypedefDeclarationSyntax&)` was restructured:
     the first branch now checks if the type is NOT an enum/struct/union; if
     so, it creates an `UnresolvedTypedef{name, node.type}` and appends it to
     `currentPackage->aliasTypedefs` or `currentModule->aliasTypedefs`. The old
     catch-all throw was removed.
   - In `elaboration.cpp`, `resolvePackages()` processes `pkg->aliasTypedefs`
     by calling `resolveType(*td.syntax, ...)` and inserting the result into
     `entry.namedTypes`. `resolveModule()` does the same for module-scope alias
     typedefs (line ~7534).  Files:
   - src/frontends/systemverilog/unresolved.h:67, 126
   - src/frontends/systemverilog/passes/extractor.cpp:326-339
   - src/frontends/systemverilog/passes/elaboration.cpp:7372-7377, 7534-7539

## 3. 2026-05-12 feature add: named module end-block labels (`endmodule : name`)

   Description: SystemVerilog allows modules to have an optional name suffix on
   `endmodule`, e.g. `endmodule : my_module`. Previously the extractor threw
   `CompilerError("Can't parse blockName", ...)` when it encountered this. Now
   the label is silently ignored.  Implementation:
   - The `ModuleDeclarationSyntax` node has an optional `NamedBlockClause?
     blockName` field (per `external/slang/scripts/syntax.txt` line 1161).
     Slang parses it without issues.
   - The single line that threw on `node.blockName` was removed from
     `handle(ModuleDeclarationSyntax&)` in `extractor.cpp`. The blockName field
     is not read at all — the compiler only cares about the module's name from
     the header, not the end label.  Files:
   - src/frontends/systemverilog/passes/extractor.cpp:168 (removal of `if
     (node.blockName) throw ...`)

## 4. 2026-05-12 feature add: package imports inside module bodies

   Description: Import declarations (`import pkg::*;` or `import pkg::name;`)
   can now appear inside a module body (as module-level members), not only at
   compilation-unit scope or in module headers. Previously module-body imports
   were described as "not yet supported (deferred)" and were ignored entirely.
   Implementation:
   - In `extractor.cpp`, `SyntaxKind::PackageImportDeclaration` was added to
     the `allowedMembers[]` list so the extractor visitor is permitted to call
     `handle(PackageImportDeclarationSyntax&)` on module members.
   - `handle(PackageImportDeclarationSyntax&)` was refactored to use a lambda
     `appendImports(dest)`. When `currentModule` is set, it appends to
     `currentModule->imports`. At compilation-unit scope it appends to
     `globalImports`.
   - `resolveModule()` already seeds its registries from `unresolved.imports`
     via `applyImports()`, so no further changes were needed in elaboration.
     Files:
   - src/frontends/systemverilog/passes/extractor.cpp:126 (allowedMembers),
     302-323 (handle body)

## 5. 2026-05-12 bug fix: ignore `initial` blocks during analysis extraction

   Description: `initial` blocks should be ignored by the synthesis-oriented
   compiler (they are simulation-only constructs). Previously,
   `SyntaxKind::InitialBlock` was commented out of `allowedMembers[]`, which
   caused a "Disallowed module member" error whenever an initial block was
   present. Now initial blocks are accepted but produce no output.
   Implementation:
   - `SyntaxKind::InitialBlock` was added (uncommented) to the
     `allowedMembers[]` array in the extractor visitor, allowing the member to
     be visited without throwing.
   - `handle(ProceduralBlockSyntax&)` in the extractor already had a `case
     SyntaxKind::InitialBlock: break;` handler (line 428), so the node is
     silently skipped — `visitDefault` is still called but the block body is
     not elaborated.  Files:
   - src/frontends/systemverilog/passes/extractor.cpp:109 (allowedMembers),
     428-429 (InitialBlock handler)

## 6. 2026-05-12 feature add: constant evaluation for unbased unsized literals (`'0`, `'1`)

   Description: Unbased unsized literals (`'0` and `'1`) can now appear in
   constant-folded parameter expressions. They evaluate to 0 (`'0`) or -1 /
   all-ones (`'1`).  Implementation:
   - A new case `SyntaxKind::UnbasedUnsizedLiteralExpression` was added to
     `evaluateConstantExpr()`. It accesses `literal.literal.rawText()[1]` (the
     character after the leading apostrophe) to distinguish `'0` from `'1`,
     returning 0 or -1 respectively. An empty rawText falls back to `'0`.
   - The same literal kind is also handled in the DFG-building path
     (`buildExprDFG`, line ~3675) for use in synthesis contexts.  Files:
   - src/frontends/systemverilog/passes/elaboration.cpp:1402-1407
     (evaluateConstantExpr), 3675-3682 (buildExprDFG)

## 7. 2026-05-12 bug fix: wide based integer literal parsing without `stoll` overflow

   Description: Based integer literals wider than 63 bits (or with hexadecimal
   values that exceed `long long` range) previously caused undefined behavior
   or exceptions from `std::stoll`. The parser now uses a custom digit-by-digit
   accumulation into a `uint64_t`, avoiding `stoll` entirely.  Implementation:
   - Two static helpers were added: `digitValue(char ch)` converts a
     hex/decimal/octal/binary character to its numeric value;
     `parseUnsignedModulo64(text, base)` iterates digits and accumulates into a
     `uint64_t` using wrapping modulo-2^64 arithmetic.
   - `parseIntegerVectorExpression()` was rewritten: instead of calling
     `std::stoll(valueText, nullptr, base)`, it now calls
     `parseUnsignedModulo64(valueText, base)` to get `rawValue`, then applies a
     width mask and sign-extension before casting to `int64_t`.
   - The unsized-width computation also switched from `stoll`-based to the new
     helper.  Files:
   - src/frontends/systemverilog/passes/elaboration.cpp:242-258 (digitValue,
     parseUnsignedModulo64), 261-320 (parseIntegerVectorExpression rewrite)

## 8. 2026-05-12 feature add: predefined integral types (`int`, `integer`, `shortint`, `longint`, `byte`, `time`)

   Description: The compiler now recognizes the SystemVerilog predefined
   integral type keywords — `byte` (8-bit), `shortint` (16-bit),
   `int`/`integer` (32-bit), `longint`/`time` (64-bit) — in type declarations,
   ports, and parameter types. Previously these caused "Unsupported type"
   errors.  Implementation:
   - In `resolveType()`, a combined `case` covering `SyntaxKind::ByteType`,
     `ShortIntType`, `IntType`, `LongIntType`, `IntegerType`, and `TimeType`
     was added. It reads the explicit signing from the syntax node (defaulting
     to signed for all except `time`), then after resolving any explicit packed
     dimensions, applies a fallback to set the canonical bit-width when no
     explicit dimensions are present: `byte→[7:0]`, `shortint→[15:0]`,
     `int`/`integer→[31:0]`, `longint`/`time→[63:0]`.  Files:
   - src/frontends/systemverilog/passes/elaboration.cpp:1839-1875

## 9. 2026-05-12 bug fix: defer non-scalar package parameter constants instead of forcing scalar folding

   Description: Package localparams whose values cannot be evaluated as a
   single scalar (e.g. struct-valued assignment-pattern parameters) previously
   caused `resolvePackages()` to throw, aborting package resolution. Now such
   failures are silently caught and deferred — the constant is simply not added
   to `constantMembers`, and an error is only raised if elaboration later needs
   the value in a scalar context.  Implementation:
   - The `evaluateConstantExpr` call in `resolvePackages()` for each
     `pkg->localparams` entry is wrapped in a `try/catch(CompilerError)` block.
     On failure, the comment "Aggregate-valued package parameters are not
     scalar constants. Leave them unresolved here..." explains the rationale.
     Files:
   - src/frontends/systemverilog/passes/elaboration.cpp:7362-7370

## 10. 2026-05-12 feature add: constant folding for `$clog2(...)`

    Description: The system function `$clog2(n)` can now be evaluated at
    compile time during parameter constant folding. It computes ceil(log2(n)),
    which is the standard use of `$clog2` for address-width calculations.
    Implementation:
    - In `evaluateConstantExpr()`, within the
      `SyntaxKind::InvocationExpression` case, after checking for `$bits`, a
      check for `funcName == "$clog2"` (and plain `"clog2"`) was added. It
      verifies exactly one ordered argument, evaluates it recursively, and then
      computes: if `value <= 1` returns 0; otherwise shifts `(value-1)` right
      until zero, counting shifts. This computes `floor(log2(value-1)) + 1 =
      ceil(log2(value))`.  Files:
    - src/frontends/systemverilog/passes/elaboration.cpp:1448-1464

## 11. 2026-05-12 feature add: explicit parameter data types in parameter/localparam resolution

    Description: When a parameter or localparam declaration has an explicit
    data type (`parameter logic [7:0] X = 8;` rather than the bare `parameter X
    = 8;` form), that type is now resolved and stored in the `Param` struct.
    Previously the type syntax was always ignored and a default 32-bit integer
    was assumed.  Implementation:
    - `resolveParameter()` was updated: it checks `param.type.syntax` and
      whether it is `ImplicitType`. If the type is implicit or absent, a 32-bit
      integer default is used as before. Otherwise,
      `resolveType(*param.type.syntax, localCtx, ...)` is called to fully
      resolve the declared type.
    - After resolving the type, the code checks `isAggregateParam` (struct
      type, non-empty unpacked dims, or explicit declarator dimensions) and
      early-returns a placeholder 0 value for aggregate params.  Files:
    - src/frontends/systemverilog/passes/elaboration.cpp:1602-1624

## 12. 2026-05-12 feature add: predefined `bit` type

    Description: The SystemVerilog `bit` keyword (a 2-state, 1-bit by default
    unsigned integer type, optionally with packed dimensions) is now recognized
    in `resolveType()`. Previously it fell through to the "Unsupported type"
    default.  Implementation:
    - `SyntaxKind::BitType` was added as an explicit case in `resolveType()`,
      adjacent to the existing `LogicType`/`RegType` cases. It extracts
      `packedDimensionsSyntax` and `is_signed` from the `IntegerTypeSyntax`
      node. Without explicit dimensions, a single 1-bit width results (the
      `packedDimensions` vector will be empty, giving `width = 1` via the
      product loop default).  Files:
    - src/frontends/systemverilog/passes/elaboration.cpp:1825-1831

## 13. 2026-05-12 bug fix: accept aggregate-valued module parameters with placeholder scalar context values

    Description: When a module is instantiated with a parameter that resolves
    to an aggregate type (struct or unpacked array), elaboration previously
    tried to evaluate the parameter as a scalar and threw. Now aggregate
    parameters are detected early and given a placeholder value of 0 in
    `localCtx`, allowing scalar parameters that follow to be evaluated
    correctly.  Implementation:
    - In `resolveParameter()`, after resolving the parameter type, the flag
      `isAggregateParam` is computed as `hasParamDimensions ||
      resolved.type.isStruct() || !resolved.type.unpacked_dims.empty()`. If
      true, `resolved.value = 0` and `localCtx.values[param.name] = 0` are set
      immediately and the function returns early, skipping the scalar constant
      evaluation entirely.  Files:
    - src/frontends/systemverilog/passes/elaboration.cpp:1617-1624

## 14. 2026-05-12 feature add: parameter declarator array-dimension extraction

    Description: Parameter declarations with array dimensions on the declarator
    (`parameter logic [3:0] FOO [7:0];`) now have those declarator dimensions
    extracted and stored in the `UnresolvedParam.dimensions` field. Previously
    `dimensions` was hardcoded to `{}` (empty).  Implementation:
    - In `extractParameter()` in `syntax_helpers.cpp`, after extracting the
      name and default value from each `declarator`, a new block checks
      `declarator->dimensions.empty()`; if non-empty, `dimensions.syntax` is
      pointed at `&(declarator->dimensions)`. This `UnresolvedDimension` is
      then placed in the `UnresolvedParam` struct instead of `{}`.  Files:
    - src/frontends/systemverilog/syntax_helpers.cpp:35-38

## 15. 2026-05-12 feature add: `$bits(...)` builtin for named types / declared objects

    Description: The `$bits(T)` system function can now be evaluated at compile
    time during parameter constant folding. It accepts a named type identifier
    (resolved through the module's `namedTypeRegistry`, through imported
    packages, or through enum type metadata) or a package-scoped type
    (`pkg::T`) and returns the total bit width.  Implementation:
    - `evalBitsBuiltin()` is a new static function (line ~2067). It accepts an
      `InvocationExpressionSyntax`, optional `ResolutionContext*`,
      `NamedTypeRegistry*`, and `PackageRegistry*`. For an `IdentifierName`
      argument it searches: (1) `lookupDeclaredType` in the live resolution
      context, (2) `thisModule->named_types`, (3) the `namedTypeRegistry`, (4)
      all package `namedTypes`, (5) enum member type metadata in packages. For
      a `ScopedName` it does a direct package + type name lookup. Struct widths
      are computed by summing leaf widths via `collectAggregateLeafPlan`.
    - `evaluateConstantExpr()` calls `evalBitsBuiltin()` in its
      `InvocationExpression` case before attempting `$clog2`.  Files:
    - src/frontends/systemverilog/passes/elaboration.cpp:2067-2147
      (evalBitsBuiltin), 1443-1447 (call in evaluateConstantExpr)

## 16. 2026-05-12 feature add: constant folding for single-item assignment patterns in parameter defaults

    Description: Assignment patterns used as parameter defaults (e.g.
    `parameter T X = '{value}`) are now constant-foldable when the pattern has
    exactly one item. The single item's value is unwrapped and returned
    directly.  Implementation:
    - A new `SyntaxKind::AssignmentPatternExpression` case was added to
      `evaluateConstantExpr()`. It casts to
      `AssignmentPatternExpressionSyntax`, checks that the inner pattern is
      `SimpleAssignmentPattern` with exactly one item, and recurses on that
      item. Multi-item patterns still throw.  Files:
    - src/frontends/systemverilog/passes/elaboration.cpp:1470-1480

## 17. 2026-05-12 feature add: constant folding for single-item concatenations in parameter defaults

    Description: Concatenation expressions used as parameter defaults are now
    partially constant-foldable. A single-item concatenation `{expr}` is
    transparently unwrapped. Multi-item concatenations are also evaluated by
    shifting and ORing each part into a `uint64_t` accumulator, using the known
    bit-width of each part (from `IntegerVectorExpression`,
    `UnbasedUnsizedLiteralExpression`, or nested concatenations).
    Implementation:
    - A `SyntaxKind::ConcatenationExpression` case was added to
      `evaluateConstantExpr()`. For single-item: recurses. For multi-item:
      iterates parts, determines each part's `width` (checking its syntax
      kind), evaluates the part value, then does `result = (result << width) |
      (value & mask)`. Result is returned as `int64_t`.  Files:
    - src/frontends/systemverilog/passes/elaboration.cpp:1482-1511

## 18. 2026-05-12 feature add: constant folding for ternary conditional expressions

    Description: Ternary expressions (`cond ? a : b`) in parameter defaults and
    localparam initializers can now be constant-folded. If the condition
    evaluates to a non-zero constant, the true branch value is returned;
    otherwise the false branch value.  Implementation:
    - A `SyntaxKind::ConditionalExpression` case was added to
      `evaluateConstantExpr()`. It casts to `ConditionalExpressionSyntax`,
      validates that there is exactly one predicate condition and no `matches`
      clause, evaluates `conditions[0]->expr`, and uses C++ ternary evaluation
      to recurse on `conditional.left` or `conditional.right`.  Files:
    - src/frontends/systemverilog/passes/elaboration.cpp:1513-1524

## 19. 2026-05-12 feature add: imported package struct localparam field constants

    Description: A package can define a localparam of a struct type with a
    structured-assignment-pattern default value. The per-field constants from
    that struct localparam are now extracted during package resolution and made
    available as a `StructConstantRegistry` entry, which can then be imported
    into modules and used as aggregate RHS values.  Implementation:
    - `StructConstantField` and `StructConstantValue` structs were added (line
      ~49). `StructConstantRegistry = std::map<std::string,
      StructConstantValue>` maps localparam names to their resolved struct
      constants.
    - `PackageEntry` gained a `structConstantMembers` field of type
      `StructConstantRegistry`.
    - In `resolvePackages()`, after processing enum/alias/struct typedefs, each
      `pkg->localparams` entry that has an explicit struct type and a
      `StructuredAssignmentPattern` default is processed: field expressions are
      mapped by name and each field's constant value is evaluated. The result
      is stored in `entry.structConstantMembers[param.name]`.
    - `applyImports()` copies `structConstantMembers` entries into the
      module-level `structConstantFields` registry on both wildcard and
      explicit imports.
    - `ResolutionContext` was extended with a `const StructConstantRegistry&
      structConstantFields` member, and `structConstantToExprValue()` converts
      a stored `StructConstantValue` to an `ExprValue` with one DFG constant
      node per struct leaf.  Files:
    - src/frontends/systemverilog/passes/elaboration.cpp:49-58 (structs), 64-66
      (PackageEntry field), 7405-7452 (resolvePackages), 7465-7507
      (applyImports), 349-394 (structConstantToExprValue)

## 20. 2026-05-12 feature add: accept `unique`/`unique0` case modifiers as normal case statements

    Description: SystemVerilog `unique case` and `unique0 case` modifiers are
    hints to the synthesis tool and simulator that case items are mutually
    exclusive. Previously the compiler threw `CompilerError("unique/unique0
    modifiers are not supported on case", ...)`. Now they are silently accepted
    and the case statement is elaborated as a normal case.  Implementation:
    - The block that checked `caseStatement->uniqueOrPriority` for
      `UniqueKeyword` or `Unique0Keyword` and threw in
      `resolveCaseStatementInPlace()` was removed entirely. The
      `uniqueOrPriority` token on the `CaseStatementSyntax` (defined in
      `external/slang/scripts/syntax.txt` line 817) is simply not read — the
      case is elaborated identically to a plain `case`.  Files:
    - src/frontends/systemverilog/passes/elaboration.cpp:5696-5709
      (resolveCaseStatementInPlace, guard removed) 21. 2026-05-12 feature add:
      module-scope flop discovery through generate blocks

  Description: The flop-finding pass (which classifies registers by looking for
  non-blocking assignment targets) previously did not traverse into generate
  blocks. This meant signals assigned inside `if generate` or `loop generate`
  bodies were not discovered as flops. The feature extends `FlopFinderVisitor`
  to traverse through generate blocks by default, so any module-scope signal
  assigned non-blockingly inside a generate conditional is still correctly
  classified as a flop. Generate-local declarations that have no module-scope
  counterpart are filtered out afterward.  Implementation: In `extractor.cpp`,
  `FlopFinderVisitor` is a `SyntaxVisitor<FlopFinderVisitor>` that overrides
  `handle(BinaryExpressionSyntax&)` to detect non-blocking assignments. It
  calls `visitDefault(node)` at the end, which causes the visitor to recurse
  into all children including generate blocks. A
  `handle(FunctionDeclarationSyntax&)` override stops traversal into function
  bodies so their assignments are not mistaken for module-level flops. The
  comment at line 32 explicitly states: "Traverse generate blocks so
  module-scope signals assigned inside generate conditionals are still
  classified as flops. Generate-local declarations are filtered out later when
  they are not found in module-scope signals." When a flop name is discovered,
  the extractor at line 199 checks whether it exists in
  `currentModule->signals` or `currentModule->outputs`; if neither, it is
  silently skipped (filtering out generate-local names).  Files:
  src/frontends/systemverilog/passes/extractor.cpp:24-87,
  src/frontends/systemverilog/passes/extractor.cpp:183-219

## 22. 2026-05-12 feature add: ANSI port declarator array-dimension extraction

  Description: ANSI port declarations in SystemVerilog allow array dimensions
  to be placed on the port declarator itself (e.g., `input logic [3:0] foo
  [7:0]`), where `[3:0]` is the packed type width and `[7:0]` is an unpacked
  dimension on the declarator. Previously, the module-header extractor did not
  capture these declarator-level dimensions, meaning ports declared with
  unpacked array dimensions would lose their dimensionality.  Implementation:
  In `syntax_helpers.cpp`, `extractModuleHeader()` processes each
  `ImplicitAnsiPortSyntax` member. For both `VariablePortHeaderSyntax` and
  `NetPortHeaderSyntax` port headers, the code now checks
  `port.declarator->dimensions` and, if non-empty, assigns `dimensions.syntax =
  &(port.declarator->dimensions)`. This captured `UnresolvedDimension` is
  stored in the `UnresolvedSignal::dimensions` field and later resolved in
  `resolveModuleNode()` via `ResolveDimensions()` into
  `resolved.type.unpacked_dims`.  Files:
  src/frontends/systemverilog/syntax_helpers.cpp:85-138

## 23. 2026-05-12 bug fix: ignore simulation-only DPI exports in generate blocks

  Description: SystemVerilog modules that use DPI (Direct Programming
  Interface) exports (`export "DPI-C" ...`) inside generate blocks caused the
  compiler to throw an "unsupported member inside generate block" error, even
  though DPI exports are purely simulation/EDA-tool artifacts with no hardware
  dataflow meaning.  Implementation: In `resolveGenerateMemberInPlace()` in
  `elaboration.cpp`, the `switch` on `member->kind` now includes a `case
  SyntaxKind::DPIExport:` that simply breaks (no-op), with the comment
  "Simulation-only DPI exports do not contribute hardware dataflow." This
  allows generate blocks that contain DPI export declarations to be processed
  without errors.  Files:
  src/frontends/systemverilog/passes/elaboration.cpp:7287-7289

## 24. 2026-05-12 bug fix: ignore unused generate-local function/task declarations

  Description: Functions and tasks declared inside generate blocks (used as
  generate-local helper subroutines) caused the compiler to throw an
  "unsupported member inside generate block" error when encountered during
  elaboration, because the generate-member dispatcher did not handle them.
  Since these declarations are only looked up by name if actually called,
  unrecognized ones in generate scope should be silently ignored.
  Implementation: In `resolveGenerateMemberInPlace()` in `elaboration.cpp`, the
  `switch` statement now includes cases for `SyntaxKind::FunctionDeclaration`
  and `SyntaxKind::TaskDeclaration` that simply break (no-op), with the comment
  "Generate-local helper subroutines are ignored unless referenced." This is
  consistent with how module-level functions are handled — they are stored in a
  registry and only elaborated on demand.  Files:
  src/frontends/systemverilog/passes/elaboration.cpp:7291-7294

## 25. 2026-05-12 bug fix: type propagation for constant packed range-select DFG slices

  Description: When a SLICE DFG node indexed into a packed-dimension type
  (e.g., a 2D packed signal like `logic [3:0][7:0] foo` being range-selected as
  `foo[2]`), type propagation failed to compute the correct output type. The
  packed_dims case was not implemented, so SLICE nodes on packed types got no
  type, causing downstream failures.  Implementation: In
  `type_propagation.cpp`, the `DFGOp::SLICE` case in `inferNodeType()` was
  extended with a packed-dimension branch (lines 305-331). When
  `atype.packed_dims` is non-empty, it reads the high/low CONST inputs,
  validates they are constants (throwing a [BUG] error if not, since dynamic
  packed indexing must have been lowered to MUX during elaboration), then
  computes the result type. A single-element select (`high == low`) peels one
  packed dimension and adjusts width; a range select (`high != low`) produces a
  flat integer of width `|high - low| + 1`. The flat bit-vector path (no packed
  dims) was already handled and remains unchanged below.  Files:
  src/frontends/systemverilog/passes/type_propagation.cpp:292-347

## 26. 2026-05-12 bug fix: case selector width inference for untyped identifier range-selects

  Description: When a `case` statement's selector expression was an identifier
  range-select (e.g., `case (sig[3:1])`) and the DFG node for `sig[3:1]` had
  not yet been typed by type_propagation, the MUX lowering would fail because
  the selector width was unknown. The fix infers the width of the selector
  directly from the syntax before type_propagation runs.  Implementation: In
  `resolveCaseStatementInPlace()` in `elaboration.cpp`, after building the
  selector DFG node, if it has no type, a lambda `inferSelectorType` is invoked
  on the syntax. For `SyntaxKind::IdentifierSelectName` with a single
  `SimpleRangeSelect` selector, it evaluates the left and right bounds as
  constants and returns `Type::makeInteger(|left - right| + 1, false)`. For a
  `BitSelect`, it returns a 1-bit type. The inferred type is assigned directly
  to the untyped selector node.  Files:
  src/frontends/systemverilog/passes/elaboration.cpp:5711-5756

## 27. 2026-05-12 feature add: multiple labels per case item

  Description: SystemVerilog allows a single case item to match multiple values
  using a comma-separated label list (e.g., `2'b00, 2'b01: stmt;`). Previously,
  only the first label expression was used. The feature ensures all label
  expressions in a `StandardCaseItemSyntax` are evaluated and accumulated into
  the case value list for the branch.  Implementation: In
  `resolveCaseStatementInPlace()` in `elaboration.cpp`, the loop over
  `caseStatement->items` processes each `StandardCaseItemSyntax`. The
  `expressions` field is a list of case label expressions. For each expression
  in `caseItem.expressions`, `expandCaseZExpression(caseExpr)` is called and
  the resulting values are appended to `caseValues` via `insert`. This way a
  case item with N labels produces N entries in `caseValues`, all mapping to
  the same branch body (which is executed once). The `casez` wildcard expansion
  also operates per expression in the same loop.  Files:
  src/frontends/systemverilog/passes/elaboration.cpp:5862-5878

## 28. 2026-05-12 bug fix: case selector width inference for concatenations

  Description: When a `case` statement's selector was a concatenation
  expression (e.g., `case ({a, b})`), and the selector node had no type yet,
  the width inference fell through to returning nullopt, causing MUX lowering
  to fail with an unknown-width error. The fix adds concatenation handling to
  the selector type inference lambda.  Implementation: In
  `resolveCaseStatementInPlace()` in `elaboration.cpp`, the `inferSelectorType`
  lambda was extended with a branch for `SyntaxKind::ConcatenationExpression`.
  It recursively calls `inferSelectorType` on each part expression; if any part
  returns nullopt the whole inference returns nullopt. Otherwise it sums the
  widths and returns `Type::makeInteger(totalWidth, false)`. This correctly
  handles nested concatenations as well.  Files:
  src/frontends/systemverilog/passes/elaboration.cpp:5741-5750

## 29. 2026-05-12 feature add: typed constants for enum-valued module parameters

  Description: Module parameters and localparams declared with an enum type
  (e.g., `parameter op_t DEFAULT_OP = OP_NOP`) previously had their DFG
  constant nodes created without enum type information, meaning enum-equality
  checks (which require matching types) and case-label matching against
  enum-typed selectors would fail.  Implementation: In `resolveModule()` in
  `elaboration.cpp`, after pre-populating DFG nodes for module parameters (line
  7698) and localparams (line 7709), the code checks `parameter.type.isEnum()`.
  If true, it sets `parameter.dfg_node->type = parameter.type` and inserts the
  parameter name into `enumMemberValues` with its value and enum type. This
  ensures that when the parameter name is referenced in a DFG expression (via
  `buildExprDFG` lookup in the enum registry at line 3779), it returns a
  properly-typed CONST node rather than an untyped integer.  Files:
  src/frontends/systemverilog/passes/elaboration.cpp:7698-7716

## 30. 2026-05-12 feature add: binary `casez` wildcard label expansion

  Description: `casez` allows labels with wildcard bits (`?` or `z`/`Z`) that
  match any value in that bit position. The compiler previously only handled
  plain `case`; `casez` labels with wildcards would either fail to parse or be
  treated as integer values without wildcard expansion, producing incorrect MUX
  structures.  Implementation: In `resolveCaseStatementInPlace()` in
  `elaboration.cpp`, when `isCaseZ` is true, the lambda `expandCaseZExpression`
  (lines 5817-5853) handles `IntegerVectorExpressionSyntax` labels with binary
  base. It extracts the raw pattern string, strips underscores, then iterates
  all `candidate` values from 0 to `numValues-1` (where `numValues =
  2^selector_width`). For each bit position, if the pattern character is `?`,
  `z`, or `Z`, the bit is a wildcard (always matches); otherwise the bit must
  match exactly. All matching candidate values are returned as a vector.
  Non-binary or non-casez expressions fall through to normal constant
  evaluation. The resulting value list is used to populate the `caseValues` for
  the branch, so all wildcard-expanded values map to the same body.  Files:
  src/frontends/systemverilog/passes/elaboration.cpp:5817-5853

## 31. 2026-05-12 feature add: named argument binding for function calls

  Description: SystemVerilog functions can be called with named arguments
  (e.g., `f(.x(a), .y(b))`) instead of positional arguments. Previously only
  positional (ordered) arguments were supported; named arguments caused an
  "unsupported function argument kind" error.  Implementation: In
  `inlineSubroutineCall()` in `elaboration.cpp`, the loop that builds the
  actual argument list (lines 5447-5462) now handles both
  `SyntaxKind::OrderedArgument` (pushed to `actuals` vector) and
  `SyntaxKind::NamedArgument` (inserted into `namedActuals` map keyed by formal
  name). Later, the helper lambda `nextActual()` (line 5496) first checks
  `namedActuals` for the current formal name, then falls back to positional
  `actuals[argIdx++]`. This means calls can mix positional and named arguments.
  Files: src/frontends/systemverilog/passes/elaboration.cpp:5446-5503

## 32. 2026-05-12 feature add: signed/unsigned cast expression lowering

  Description: SystemVerilog has explicit `signed'(expr)` and `unsigned'(expr)`
  cast syntax (the `SignedCastExpression` node in slang) that reinterprets an
  expression's signedness without changing its bit width. Previously this
  syntax was unhandled in the DFG builder.  Implementation: In
  `buildScalarExprValue()` in `elaboration.cpp`, the
  `SyntaxKind::SignedCastExpression` case (line 3140) calls
  `buildScalarExprValue` on the inner expression, then creates a new type with
  `Type::makeInteger(inner.type.width, signing==SignedKeyword,
  inner.type.packed_dims)`. The `castExpr.signing.kind` token determines
  whether the result is signed. The helper `retagConstOrReturnValue()` is
  called to either rewrite the constant's value tag or just update the node's
  type in place. The same case also appears in `buildExprDFG()` (line 4523) by
  delegating to `buildScalarExprValue`.  Files:
  src/frontends/systemverilog/passes/elaboration.cpp:3140-3149, 4523-4525

## 33. 2026-05-12 feature add: declared types and DFG nodes for scalar function-local variables

  Description: Functions can declare local variables in their body (e.g., `int
  x; logic [7:0] y;`). Previously these declarations were not handled during
  function body elaboration, so assigning to a local variable would fail with
  an "undeclared signal" error.  Implementation: In `inlineSubroutineCall()` in
  `elaboration.cpp`, the loop over function body items (line 5545) checks for
  `SyntaxKind::DataDeclaration`. For each declarator, the type is resolved via
  `resolveType()` and unpacked dimensions via `ResolveDimensions()`. For scalar
  (non-struct, non-array) types, a DFG SIGNAL node is created via
  `sub.graph.signal("", localName)`, its type is set, and it is inserted into
  `sub.local_nodes` and `sub.local_declared_types`. For struct/array types,
  `declareLocalAggregateValue()` is called. The local name is also inserted
  into `sub.subroutine_locals` so assignment tracking treats it as a local
  rather than a module signal.  Files:
  src/frontends/systemverilog/passes/elaboration.cpp:5545-5566

## 34. 2026-05-12 feature add: declared types and DFG nodes for function formal arguments

  Description: Functions with explicitly typed formal arguments (e.g.,
  `function automatic logic [7:0] foo(input logic [3:0] x)`) required that type
  information be recorded for each formal so that index/slice operations on
  those formals, type-checked equality, and aggregate-member access could work
  correctly.  Implementation: In `inlineSubroutineCall()` in `elaboration.cpp`,
  the loop over formal ports (line 5470) uses the lambda `resolveFormalType()`
  (line 5479) for each formal. It resolves the declared type from
  `port.dataType` (if present) or falls back to the actual argument's inferred
  type. Unpacked dimensions from `port.declarator->dimensions` are resolved and
  attached. The result is stored in `sub.local_declared_types[formalName]`. For
  input formals, the actual DFG node's type is set to the formal type, and the
  node is inserted into `sub.local_nodes`. For output formals,
  `resolveFormalType()` is still called to record the type even though there is
  no incoming node.  Files:
  src/frontends/systemverilog/passes/elaboration.cpp:5478-5535

## 35. 2026-05-12 feature add: compound procedural assignment lowering for `+=` and `-=`

  Description: SystemVerilog procedural compound assignments `x += expr` and `x
  -= expr` are syntactic sugar for `x = x + expr` / `x = x - expr`. These were
  not previously handled in the assignment elaboration, causing a fall-through
  to an unsupported-assignment error.  Implementation: In
  `resolveAssignExprInPlace()` in `elaboration.cpp`, two flags are set at line
  4744: `isAddAssign` (true when kind == `AddAssignmentExpression`) and
  `isSubAssign` (true when kind == `SubtractAssignmentExpression`). When either
  flag is set, both the LHS and RHS are built as scalar expression values via
  `buildScalarExprValue`. An ADD or SUB DFG node is constructed with the LHS
  node and RHS node as inputs, and the result is wrapped in an `ExprValue` that
  becomes `RHSvalue`. The rest of the assignment path then treats this combined
  node exactly as a normal RHS.  Files:
  src/frontends/systemverilog/passes/elaboration.cpp:4744-4767

## 36. 2026-05-12 bug fix: empty statement no-op handling

  Description: An empty statement (just a semicolon, represented as
  `SyntaxKind::EmptyStatement`) inside a procedural block caused the compiler
  to throw "We expect all statements to be expressions" because the statement
  dispatcher's `default:` case was reached.  Implementation: In
  `resolveStatementInPlace()` in `elaboration.cpp`, a `case
  SyntaxKind::EmptyStatement:` was added that simply breaks (no-op). Empty
  statements are legal no-ops in SystemVerilog and carry no dataflow meaning.
  The fix is a one-liner at line 6023.  Files:
  src/frontends/systemverilog/passes/elaboration.cpp:6023-6024

## 37. 2026-05-12 feature add: constant folding for unary logical-not

  Description: The unary logical-not operator (`!expr`) was not previously
  handled in the constant-expression evaluator, so constructs like `if
  (!PARAM)` where `PARAM` is a constant would fail with an "unsupported syntax
  kind" error in `evaluateConstantExpr`. Additionally, even when lowered to DFG
  nodes, the composed REDUCTION_OR + BITWISE_NOT subgraph was not being folded.
  Implementation: Two complementary paths handle this. First, in
  `evaluateConstantExpr()` in `elaboration.cpp`, a `case
  SyntaxKind::UnaryLogicalNotExpression:` (line 1325) evaluates the operand and
  returns `operand ? 0 : 1`, enabling static `if`/`generate` predicates to fold
  logical-not at elaboration time. Second, in the DFG path, `lowerLogicalNot()`
  (line 1040) emits `BITWISE_NOT(lowerTruth(value))`, where `lowerTruth` emits
  `REDUCTION_OR` for multi-bit operands. The constant-fold pass in
  `constant_fold.cpp` handles both `REDUCTION_OR` (line 218, `result = value !=
  0`) and `BITWISE_NOT` (line 187, `result = ~value`) independently, so the
  composed node chain folds to a constant when the input is constant.  Files:
  src/frontends/systemverilog/passes/elaboration.cpp:1027-1047, 1325-1328,
  src/frontends/systemverilog/passes/constant_fold.cpp:187-189, 218-220

## 38. 2026-05-12 bug fix: dynamic procedural `if` fallback when constant predicate evaluation misses runtime signals

  Description: `resolveConditionalStatementInPlace()` first tries to evaluate
  the `if` predicate as a constant expression. If it succeeds, only the
  reachable branch is elaborated (an optimization). However, when the predicate
  referenced a runtime signal that was not in the parameter table,
  `evaluateConstantExpr` threw a `CompilerError` (not a `std::runtime_error`),
  which was not caught, causing the entire compilation to abort instead of
  falling through to structural branch merging.  Implementation: In
  `resolveConditionalStatementInPlace()` in `elaboration.cpp` (lines
  5650-5666), the `try` block that calls `evaluateConstantExpr` now catches
  both `const CompilerError&` and `const std::runtime_error&`. In both cases
  the comment says "Non-constant predicate; fall through to structural branch
  merging." The execution continues past the `try/catch` block to build a DFG
  condition node and call `mergeIfBranches()` for both branches. This ensures
  that predicates involving runtime signals (which throw during constant
  evaluation) are correctly handled as dynamic conditions.  Files:
  src/frontends/systemverilog/passes/elaboration.cpp:5629-5694

## 39. 2026-05-12 feature add: dynamic one-hot `case (1'b1)` lowering with runtime labels

  Description: A common SystemVerilog idiom for priority encoding is `case
  (1'b1)` where each label is a boolean condition (e.g., `case (1'b1) a_valid:
  ... b_valid: ... endcase`). The standard MUX lowering path (which uses a
  numeric selector with indexed arms) cannot represent this pattern because the
  "selector" is the constant `1` and each label is a runtime boolean. The
  feature adds a special lowering path that converts this into a chain of
  `if/else if` branches.  Implementation: In `resolveCaseStatementInPlace()` in
  `elaboration.cpp` (lines 5765-5814), after building the selector node, the
  code attempts to evaluate the selector expression as a constant. If it
  evaluates to `1` and the keyword is plain `case`, `dynamicOneHotCase` is set
  to true. In this path, each `StandardCaseItemSyntax` label expression is
  lowered as a boolean condition via `buildBooleanConditionNode()`. Multiple
  labels per item are OR-ed together using `lowerLogicalBinary`. Each condition
  and its body drivers are collected into a `ConditionalBranch` vector. The
  default item is also handled. Finally `mergeIfBranches()` is called with the
  list of conditional branches, producing a priority-encoded MUX chain
  identical to an if/else-if structure.  Files:
  src/frontends/systemverilog/passes/elaboration.cpp:5765-5814

## 40. 2026-05-12 feature add: `inside` expression lowering for value-list membership

  Description: The SystemVerilog `inside` operator (`expr inside {v1, v2,
  ...}`) tests whether an expression equals any value in a list, returning a
  1-bit boolean. This operator was previously unhandled in `buildExprDFG`,
  causing a compilation error.  Implementation: In `buildExprDFG()` in
  `elaboration.cpp`, `case SyntaxKind::InsideExpression:` (lines 4343-4367)
  handles this. The LHS expression is built as a scalar expression value. For
  each value in `inside.ranges->valueRanges`, range expressions
  (`ValueRangeExpression`) are rejected with an error (only scalar membership,
  not range membership, is supported). For scalar values, an EQ DFG node is
  created comparing LHS to the element. Multiple elements are OR-ed together
  using `lowerLogicalBinary(DFGOp::BITWISE_OR, ...)`. If the value list is
  empty, a constant `0` is returned. The result has type `Type::makeInteger(1,
  false)`. Enum type validation (`validateEnumEquality`) is applied per
  comparison to enforce type safety.  Files:
  src/frontends/systemverilog/passes/elaboration.cpp:4343-4367 41. 2026-05-12
  bug fix: scalar DFG node retagging for explicit casts

  Description: When elaborating an explicit cast expression (e.g. `T'(expr)` or
  `signed'(expr)`) on a scalar DFG node, the prior code failed to update the
  node's type metadata in place, causing downstream type checks to use the
  pre-cast type. The fix ensures that for a cast of a scalar (non-struct) value
  the node's `.type` field is mutated to match the cast target type via
  `retagConstOrReturnValue`.  Implementation: `retagConstOrReturnValue`
  (elaboration.cpp:2975-2983) mutates `value.scalar->type` and `value.type`
  directly to the supplied `targetType` and returns the updated `ExprValue`. It
  is called from both the `CastExpression` path at line 3137 and the
  `SignedCastExpression` path at line 3148 inside `buildExprValue`. The scalar
  path of `CastExpression` (when the cast type is not a struct) calls
  `buildScalarExprValue` on the inner expression, validates enum-cast width,
  then calls `retagConstOrReturnValue`. Similarly, `SignedCastExpression`
  (3140-3148) builds the cast type from the inner expression's width and the
  `signed`/`unsigned` keyword, then calls `retagConstOrReturnValue`. In the
  scalar DFG builder (`buildExprDFG` / `buildScalarExprValue`) the
  `CastExpression` and `SignedCastExpression` cases (lines 4519-4524) delegate
  to `buildScalarExprValue`, which ensures the resulting scalar carries the
  corrected type.  Files:
  src/frontends/systemverilog/passes/elaboration.cpp:2975-2983
  (retagConstOrReturnValue), :3087-3148 (CastExpression and
  SignedCastExpression in buildExprValue), :4519-4525 (in buildExprDFG)

## 42. 2026-05-12 feature add: constant folding for multi-item concatenations

  Description: The constant-expression evaluator (`evaluateConstantExpr`)
  previously only handled single-item concatenations. This feature adds support
  for multi-item concatenations at compile time, enabling constant parameters
  expressed as `{a, b, c}` to be fully evaluated during elaboration.
  Implementation: The `ConcatenationExpression` case in `evaluateConstantExpr`
  (elaboration.cpp:1482-1511) handles both single-item and multi-item cases.
  For single items it recurses directly. For multi-item concatenations it
  iterates over all sub-expressions, determines each part's bit width (from
  `IntegerVectorExpression`, `UnbasedUnsizedLiteralExpression`, or nested
  `ConcatenationExpression`), evaluates each part's integer value, and
  accumulates the result by shift-and-OR: `result = (result << width) | (value
  & mask)`. Nested concatenations accumulate sub-widths by summing.
  Additionally, the DFG-level constant folder (`constant_fold.cpp:86-98`) folds
  `CONCAT` DFG nodes with all-constant inputs by iterating `concatParts()`
  MSB-first, shifting and ORing the `constValue()` of each part.  Files:
  src/frontends/systemverilog/passes/elaboration.cpp:1482-1511
  (evaluateConstantExpr ConcatenationExpression case),
  src/frontends/systemverilog/passes/constant_fold.cpp:86-98 (tryConstantFold
  CONCAT case)

## 43. 2026-05-12 bug fix: base-name assignment fallback to flop `.d` nodes for mixed generate branches

  Description: In generate blocks, a signal may be used as a flop in some
  branches and as a combinational signal in others. When
  `resolveAssignExpression` was called with a bare base name that mapped to a
  flop name but the direct lookup via `lookupTargetNode` found no output node
  (because the node was registered as a flop `.d` leaf, not a plain output),
  the assignment failed with an error about an undeclared target. The fix adds
  a fallback: if the target name is in `flopNames` but no direct target node is
  found, try appending `.d` and connecting to that node.  Implementation: The
  `connectNode` lambda in `resolveAssignExpression` (elaboration.cpp:4586-4606)
  first checks `subroutine_locals`, then `local_nodes`, then calls
  `lookupTargetNode(ctx, outputName)`. If that returns null but
  `ctx.flopNames.contains(outputName)`, it tries `lookupTargetNode(ctx,
  outputName + ".d")` and connects to that `.d` node if found. Only if neither
  path succeeds does it throw `"Cannot assign to undeclared"`.  Files:
  src/frontends/systemverilog/passes/elaboration.cpp:4586-4606 (connectNode
  lambda)

## 44. 2026-05-12 feature add: whole-struct package localparam constants as typed aggregate RHS values

  Description: Package-level `localparam` declarations whose type is a struct
  typedef and whose default value is a structured assignment pattern can now be
  used as a typed aggregate constant on the RHS of an assignment. This allows
  patterns like `foo = MyPkg::MY_STRUCT_CONST;` where `MY_STRUCT_CONST` is a
  struct-typed localparam in a package.  Implementation: During
  `buildPackageRegistry` (elaboration.cpp:7405-7452), each package localparam
  whose syntax type resolves to a struct and whose default value is a
  `StructuredAssignmentPattern` is parsed: field expressions are mapped to
  field names, each field is constant-evaluated via `evaluateConstantExpr`, and
  the result is stored as a `StructConstantValue` in
  `entry.structConstantMembers`. At import time (`applyImports`, line 7485),
  these struct constant entries are copied into `structConstantFields`. During
  expression evaluation (`exprValueFromIdentifier`, line 2178-2180), if a bare
  name matches a `structConstantFields` entry, `structConstantToExprValue`
  (line 357-390) builds an `ExprValue` with per-field CONST DFG nodes as
  aggregate leaves.  Files:
  src/frontends/systemverilog/passes/elaboration.cpp:52-60
  (StructConstantField/StructConstantValue structs), :357-391
  (structConstantToExprValue), :7405-7452 (struct constant member extraction in
  buildPackageRegistry), :7485 (applyImports copying to structConstantFields)

## 45. 2026-05-12 bug fix: target-typed conditional expressions for untyped aggregate assignment-pattern arms

  Description: A ternary expression `cond ? '{a,b} : '{c,d}` where the arms are
  untyped aggregate assignment patterns (no explicit type prefix) previously
  failed because `buildExprValue` tried to elaborate the arms without knowing
  their target type, yielding aggregate leaves with no type information. The
  fix evaluates the ternary arms via `buildValueForTargetType` when the
  assignment target type is known, passing the struct/aggregate target type to
  correctly elaborate each arm.  Implementation:
  `buildConditionalExprValueForTarget` (elaboration.cpp:3465-3522) is the new
  entry point for target-typed conditional elaboration. It takes the
  `ConditionalExpressionSyntax`, the target `Type`, and the
  `ResolutionContext`, calls `buildValueForTargetType` on each arm
  (true/false), verifies aggregate typedef shapes match (line 3485-3487), then
  builds per-leaf MUX nodes (lines 3496-3505) or a single scalar MUX. In
  `buildValueForTargetType` (line 3529-3532), if the expression is a
  `ConditionalExpression` it routes to `buildConditionalExprValueForTarget`.
  The call site in the assignment path (line 5109-5115) uses
  `buildValueForTargetType(right, *assignmentTargetType, ...)` when the RHS is
  a `ConditionalExpression` and `assignmentTargetType` is known.  Files:
  src/frontends/systemverilog/passes/elaboration.cpp:3465-3522
  (buildConditionalExprValueForTarget), :3524-3582 (buildValueForTargetType),
  :5109-5115 (call site in resolveAssignExpression)

## 46. 2026-05-12 bug fix: deferred conditional RHS elaboration until assignment target type is known

  Description: Previously, a `ConditionalExpression` on the RHS of an
  assignment was elaborated eagerly (before the target type was resolved),
  causing type mismatches for aggregate or enum-typed targets. The fix defers
  the elaboration of any RHS `ConditionalExpression` to after the target type
  has been determined, using the type-aware `buildValueForTargetType` path.
  Implementation: In `resolveAssignExpression` (elaboration.cpp:5109-5115),
  after all other RHS forms have been evaluated, there is an explicit check:
  `if (right->kind == SyntaxKind::ConditionalExpression && !RHSexprNode)`. When
  the target type is known, `buildValueForTargetType(right,
  *assignmentTargetType, ...)` is called; otherwise it falls back to the
  generic `buildExprValue(right, ctx)`. This ensures that when the assignment
  target is known to be a struct, enum, or scalar type, the conditional arms
  are elaborated with that context. The `buildValueForTargetType` function
  (line 3529) itself re-dispatches to `buildConditionalExprValueForTarget` for
  the conditional case.  Files:
  src/frontends/systemverilog/passes/elaboration.cpp:5109-5115 (deferred
  conditional RHS in resolveAssignExpression), :3524-3532
  (buildValueForTargetType conditional dispatch)

## 47. 2026-05-12 bug fix: ignore statement-level SystemVerilog system tasks during synthesis-oriented elaboration

  Description: SystemVerilog code often contains simulation-only statements
  such as `$display(...)`, `$monitor(...)`, `$fatal(...)`, etc. expressed as
  expression statements at the procedural block level. The synthesis-oriented
  elaborator previously threw an error when encountering an
  `InvocationExpression` whose callee is a `SystemName` (i.e. a `$`-prefixed
  name) at statement level. The fix silently ignores such calls.
  Implementation: `resolveExpressionStatementInPlace`
  (elaboration.cpp:5599-5627) handles expression statements. At line 5607-5609,
  when the invocation expression's `.left` is a `SyntaxKind::SystemName`, the
  function returns immediately without doing anything (`return;`). Non-system
  invocations (user-defined functions) continue to be handled by
  `inlineSubroutineCall`. Assignment expressions are handled by the following
  code. The check is strictly on `invoc.left->kind == SyntaxKind::SystemName`.
  Files: src/frontends/systemverilog/passes/elaboration.cpp:5599-5611
  (resolveExpressionStatementInPlace)

## 48. 2026-05-12 feature add: dynamic packed-vector bit-select lowering via selector mux over packed slices

  Description: When a packed vector is indexed with a non-constant index (e.g.
  `vec[i]` where `i` is a signal), the elaborator now lowers this into a MUX
  tree. For each possible index value in the dimension, a static slice is
  extracted and made a MUX arm; the selector is truncated to the required
  number of bits to index the MUX.  Implementation: `selectDynamicPacked`
  (elaboration.cpp:2357-2424) is called from `applySelector` when the
  bit-select index cannot be evaluated as a constant (line 2464-2466). It
  computes the dimension range `[lo, hi]`, element width, and number of
  elements `N`. A MUX selector of `S = ceil(log2(N))` bits is derived by
  truncating the (adjusted) selector to `S` bits via a `SLICE` node. For each
  arm `v` in `[0, 1<<S)`, if `v < N` the corresponding static `SLICE(vec, high,
  low)` is added as an arm; out-of-range arms use a zero node. A `MUX` node is
  then built over all arms. The same mechanism is also used for LHS dynamic
  packed writes: `writeDynamicPackedElementTarget` (elaboration.cpp:2638-2716)
  builds a MUX-based scatter: for each index, it compares the runtime selector
  to the index constant, then MUXes between the new value and the old element,
  finally concatenating all updated elements back.  Files:
  src/frontends/systemverilog/passes/elaboration.cpp:2357-2424
  (selectDynamicPacked), :2426-2466 (applySelector dispatch), :2638-2716
  (writeDynamicPackedElementTarget)

## 49. 2026-05-12 feature add: generate-scope enum typedef and member registries for selected generate branches

  Description: Generate blocks can declare `typedef enum` types that are local
  to the selected branch. These types are now registered into the resolution
  context's `namedTypeRegistry` and their member names are registered as
  constants in `enumMemberValues` and `params.values`, making them available to
  subsequent expressions and constant evaluations in the same scope.
  Implementation: `resolveGenerateScopeTypedefs` (elaboration.cpp:6827-6876)
  pre-scans a generate block's member list before any assignments are
  elaborated. For each `TypedefDeclaration` whose type is an `EnumType`, it
  resolves the base type width, evaluates each member's optional initializer
  via `evaluateConstantExpr`, builds a `Type::makeEnum(...)`, inserts it into
  `ctx.namedTypeRegistry[typeName]`, and for each member inserts `{value,
  enumType}` into `ctx.enumMemberValues` and the integer value into
  `ctx.params.values`. If the typedef is a `StructType` a `CompilerError` is
  thrown (not yet supported). It is called from `resolveGenerateMembersInPlace`
  at line 7044, before `resolveGenerateScopeDecls` and the main member loop.
  Files: src/frontends/systemverilog/passes/elaboration.cpp:6827-6876
  (resolveGenerateScopeTypedefs), :7035-7051 (resolveGenerateMembersInPlace
  call sequence)

## 50. 2026-05-12 feature add: `$signed` and `$unsigned` system function lowering by scalar type retagging

  Description: The SystemVerilog system functions `$signed(expr)` and
  `$unsigned(expr)` change the signedness of an expression without altering its
  bit width. These are now lowered into the DFG by retagging the scalar node's
  type: same width, same packed dims, but updated `signed` flag.
  Implementation: In `buildExprDFG` (the scalar DFG builder,
  elaboration.cpp:4527-4550), the `InvocationExpression` case checks whether
  the function name is `"$signed"`, `"$unsigned"`, `"signed"`, or `"unsigned"`.
  It extracts the single ordered argument, calls `buildScalarExprValue` on it,
  constructs a new `Type::makeInteger(value.type.width, isSigned,
  value.type.packed_dims)`, assigns this type directly to `value.scalar->type`,
  and returns the node. This is a pure in-place retag — no new DFG node is
  created.  Files: src/frontends/systemverilog/passes/elaboration.cpp:4527-4550
  (InvocationExpression handling in buildExprDFG)

## 51. 2026-05-12 bug fix: generate-local enum members exported into scope parameter context for constant labels

  Description: Enum members declared inside a generate block's `typedef enum`
  were not previously visible as integer constants for `evaluateConstantExpr`
  calls that happen after the enum is declared (e.g. a localparam that uses the
  enum member as its default value). The fix registers each enum member both in
  `ctx.enumMemberValues` and in `ctx.params.values` so that
  `evaluateConstantExpr` can resolve them as integer constants.
  Implementation: In `resolveGenerateScopeTypedefs`
  (elaboration.cpp:6857-6859), after inserting the `Type::makeEnum` into
  `ctx.namedTypeRegistry`, for each enum member the code inserts
  `{member.value, enumType}` into `ctx.enumMemberValues` and
  `static_cast<int>(member.value)` into `ctx.params.values[member.name]`.
  Because `resolveGenerateScopeTypedefs` is called before
  `resolveGenerateScopeLocalparams` and before the main member loop, any
  localparam or conditional expression that references enum member names will
  find them in the parameter context. Similarly,
  `resolveGenerateScopeLocalparams` (line 6887-6890) exports enum-typed
  localparam values into `ctx.enumMemberValues`.  Files:
  src/frontends/systemverilog/passes/elaboration.cpp:6856-6859 (enum member
  export in resolveGenerateScopeTypedefs), :6878-6892
  (resolveGenerateScopeLocalparams)

## 52. 2026-05-12 feature add: scalar target-typed assignment patterns with simple and default fill forms

  Description: Assignment patterns used in a scalar assignment context (e.g.
  `logic [3:0] x = '{default: y};`) are now elaborated using the known target
  type. Both the `SimpleAssignmentPattern` form (single item) and the
  `StructuredAssignmentPattern` form with a `default` key are supported for
  scalar targets.  Implementation: `buildValueForTargetType`
  (elaboration.cpp:3535-3563) handles the case where the target type is scalar
  (non-struct, no unpacked dims) and the expression is an
  `AssignmentPatternExpression`. For a `SimpleAssignmentPattern` with exactly
  one item, it recursively calls `buildValueForTargetType` on that item. For a
  `StructuredAssignmentPattern`, it scans for a `default` key and recursively
  evaluates the default expression. Any other form or missing default throws a
  `CompilerError`. The function is called from the assignment elaboration path
  when the RHS is an `AssignmentPatternExpression` without an unpacked array
  target (elaboration.cpp:5098-5107).  Files:
  src/frontends/systemverilog/passes/elaboration.cpp:3535-3563 (scalar pattern
  in buildValueForTargetType), :5083-5107 (AssignmentPatternExpression dispatch
  in resolveAssignExpression)

## 53. 2026-05-12 feature add: constant evaluation for bitwise binary operators and shifts

  Description: The compile-time constant expression evaluator
  (`evaluateConstantExpr`) was extended to support bitwise binary operators
  (`&`, `|`, `^`) and shift operators (`<<`, `>>`, `>>>`) so that constant
  parameters using these operators (e.g. `localparam MASK = 8'hFF & 8'h0F`) can
  be fully resolved during elaboration.  Implementation: Four new cases were
  added to `evaluateConstantExpr` (elaboration.cpp:1366-1395):
  `BinaryAndExpression` (bitwise AND, line 1366-1370), `BinaryOrExpression`
  (bitwise OR, 1372-1376), `BinaryXorExpression` (bitwise XOR, 1378-1382),
  `LogicalShiftLeftExpression` (left shift, 1384-1388), and
  `LogicalShiftRightExpression`/`ArithmeticShiftRightExpression`
  (right/arithmetic shift, 1390-1394). Each case recursively evaluates both
  operands and applies the corresponding C++ operator. The DFG-level constant
  folder (`constant_fold.cpp:190-208`) also handles `BITWISE_AND`,
  `BITWISE_OR`, `BITWISE_XOR`, and `BITWISE_XNOR` nodes when all inputs are
  constants.  Files:
  src/frontends/systemverilog/passes/elaboration.cpp:1366-1394 (bitwise/shift
  cases in evaluateConstantExpr),
  src/frontends/systemverilog/passes/constant_fold.cpp:190-208 (DFG-level
  bitwise constant folding)

## 54. 2026-05-12 feature add: constant evaluation through explicit signed and typed cast expressions

  Description: The compile-time constant expression evaluator now passes
  through `CastExpression` (typed width/enum cast) and `SignedCastExpression`
  (sign cast) by evaluating the inner expression and discarding the cast's type
  annotation, since constant evaluation only needs the integer value.
  Implementation: Two cases in `evaluateConstantExpr`
  (elaboration.cpp:1305-1312): `CastExpression` (line 1305-1308) extracts
  `castExpr.right->expression` and recurses; `SignedCastExpression` (1310-1312)
  extracts `castExpr.inner->expression` and recurses. Both silently strip the
  cast wrapper and return the integer value of the inner expression. This is
  needed so that typed constants like `State'(0)` or `4'(value)` can be used in
  generate conditions and localparam initialisers.  Files:
  src/frontends/systemverilog/passes/elaboration.cpp:1305-1312 (CastExpression
  and SignedCastExpression in evaluateConstantExpr)

## 55. 2026-05-12 bug fix: `$bits` fallback lookup for unique unqualified package type identifiers

  Description: When `$bits(TypeName)` is used with an unqualified type name
  that is not locally declared, the prior code threw immediately. The fix adds
  a fallback that searches all loaded packages for that type name; if it is
  found uniquely across all packages, its bit width is returned. Ambiguity
  (same name, different widths) throws an error.  Implementation: In
  `evalBitsBuiltin` (elaboration.cpp:2112-2133), after checking
  `namedTypeRegistry` (the module-local registry), the code iterates
  `*pkgRegistry` searching every package's `namedTypes` map. If a match is
  found, `candidateWidth` is stored; a second match with a different width
  triggers an ambiguity error. A second loop also searches `entry.enumMembers`
  by checking if the enum type's `type_name` matches the queried name (line
  2123-2131). If any width was found across all packages, it is returned.
  Files: src/frontends/systemverilog/passes/elaboration.cpp:2112-2133 (package
  fallback in evalBitsBuiltin)

## 56. 2026-05-12 bug fix: `$bits` fallback lookup through package enum member type metadata

  Description: Using `$bits` with the name of a `typedef enum` that was
  declared in a package but not imported by name into the current module
  previously failed. The fix makes the `$bits` evaluator also search package
  enum member maps: if any enum member belongs to an enum whose `type_name`
  matches the queried identifier, the enum's width is returned.
  Implementation: The second inner loop in the package-search code of
  `evalBitsBuiltin` (elaboration.cpp:2123-2131) iterates over
  `entry.enumMembers` (the map from member name to `(int64_t, Type)` pair). For
  each entry it checks `enumType.isEnum()` and `enumType.enumInfo().type_name
  == name`. If a match is found the `enumType.width` is returned (with
  ambiguity checking). This allows `$bits(my_enum_t)` to work even when only
  enum members (not the type itself) were imported.  Files:
  src/frontends/systemverilog/passes/elaboration.cpp:2123-2131 (enum member
  type_name search in evalBitsBuiltin)

## 57. 2026-05-12 bug fix: package-aware packed dimension constant evaluation for `$bits(type)` ranges

  Description: `$bits(T)` where `T` is a packed type defined in a package (e.g.
  `logic [N-1:0]` where `N` is a package localparam) failed because the
  dimension constant evaluator did not have access to the package registry when
  resolving the type's dimensions. The fix passes the `pkgRegistry` pointer
  into `resolveType` when called from within `evalBitsBuiltin`, enabling
  package constants to be resolved in packed dimension expressions.
  Implementation: `bitWidthOfType` inside `evalBitsBuiltin`
  (elaboration.cpp:2071-2079) calls `collectAggregateLeafPlan` for structs or
  directly returns `type.width` for scalars; the `Type` was resolved from the
  registry entry which already carries the resolved width. For the qualified
  `ScopedName` path (line 2136-2143), the type is retrieved from
  `pkgIt->second.namedTypes` which was built with full package context by
  `buildPackageRegistry`. The `resolveType` inside `buildPackageRegistry` (line
  7409) is called with both the local `entry.namedTypes` and `&registry` (the
  full package registry), so cross-package dimension constants are resolved at
  registration time.  Files:
  src/frontends/systemverilog/passes/elaboration.cpp:2067-2145
  (evalBitsBuiltin), :7355-7455 (buildPackageRegistry type resolution)

## 58. 2026-05-12 feature add: packed struct-to-vector assignment by concatenating aggregate leaves

  Description: When a packed struct expression is assigned to a plain
  integer/vector target, the struct's aggregate leaves are concatenated into a
  single scalar DFG node. This allows writing `logic [W-1:0] packed_bits =
  my_struct_signal;` where the struct is lowered to its packed bit
  representation.  Implementation: Two places implement this:
  `buildScalarExprValue` (elaboration.cpp:3299-3339) converts any aggregate
  `ExprValue` with a struct type to a scalar by concatenating its leaves (line
  3309-3311): if there is one leaf, use it directly; otherwise call
  `ctx.graph.concat(value.leaves)`. The total width is summed from leaf types.
  The second location is in `resolveAssignExpression` (line 5212-5229): if
  `RHSexprNode` is null (RHS was struct-valued), `assignmentTargetType` is a
  non-struct scalar, and `RHSvalue.leaves` is non-empty, then
  `ctx.graph.concat(RHSvalue.leaves)` (or the single leaf) is used as
  `RHSexprNode`.  Files:
  src/frontends/systemverilog/passes/elaboration.cpp:3299-3339
  (buildScalarExprValue struct-to-vector), :5212-5229 (struct RHS to scalar via
  concat in resolveAssignExpression)

## 59. 2026-05-12 bug fix: `$bits` fallback lookup through resolved module-local named typedef table

  Description: When `$bits(TypeName)` is called with a type name that is a
  module-local typedef (registered in `Module::named_types` during elaboration,
  but not in the live `namedTypeRegistry` context), the prior code missed it.
  The fix adds a lookup into `ctx->thisModule->named_types` before falling
  through to the package search.  Implementation: In `evalBitsBuiltin`
  (elaboration.cpp:2099-2106), when a `ResolutionContext*` (`ctx`) is
  available, after checking `lookupDeclaredType(name, *ctx)` (which covers
  local signal types and local type registry), the code checks
  `ctx->thisModule->named_types.find(name)` (line 2103-2105). If found,
  `bitWidthOfType(moduleTypeIt->second)` is returned. This handles cases where
  a typedef was declared at module scope and stored in `Module::named_types` by
  the elaboration pipeline but not re-injected into the per-context
  `namedTypeRegistry`.  Files:
  src/frontends/systemverilog/passes/elaboration.cpp:2099-2106 (module
  named_types fallback in evalBitsBuiltin)

## 60. 2026-05-12 bug fix: named-type-aware constant evaluation and dimension resolution for module-local `$bits(type)`

  Description: For module-local type references in `$bits(T)`, the type must be
  resolved through the `namedTypeRegistry` (which holds locally-declared
  typedefs in the current context) before its width can be computed.
  Previously, a locally-declared typedef was not always visible to the `$bits`
  evaluator because the registry pointer was not threaded through to
  `evalBitsBuiltin` in all call paths. The fix passes the `namedTypeRegistry`
  pointer explicitly to `evalBitsBuiltin` so that locally-declared enum and
  struct typedefs are found.  Implementation: `evalBitsBuiltin`
  (elaboration.cpp:2067-2146) accepts both a `const ResolutionContext*` and a
  separate `const NamedTypeRegistry*` pointer. The `namedTypeRegistry` pointer
  is checked at line 2108-2110: if the name is found in the module-level named
  type registry (separate from the module's `named_types` field),
  `bitWidthOfType(it->second)` is returned immediately. This pointer is
  populated by callers: the call in `buildExprDFG` (line 4551) passes
  `&ctx.namedTypeRegistry`, and the constant evaluator's invocation call site
  (line 1444) passes the `namedTypeRegistry` parameter. The `resolveType`
  function used when building the `Type` respects the `namedTypeRegistry` for
  dimension constants (e.g. `logic [MY_TYPEDEF_DIM-1:0]` where `MY_TYPEDEF_DIM`
  comes from a local typedef).  Files:
  src/frontends/systemverilog/passes/elaboration.cpp:2067-2110 (evalBitsBuiltin
  named type registry lookup), :4551 (call site in buildExprDFG), :1444 (call
  site in constant evaluator) 2026-05-12 bug fix: concatenation flattening for
  packed aggregate operands

  Description: When a packed struct or packed-vector expression appeared as an
  operand inside a concatenation expression `{a, b, ...}`, the elaborator
  previously had no path to convert an aggregate ExprValue (one with a
  non-empty `.leaves` vector but no `.scalar`) into a sequence of scalar DFG
  nodes suitable for the CONCAT node.  The fix adds a fallback in the
  ConcatenationExpression handler: after `buildExprValue` returns, if the value
  has no `.scalar` but is a packed aggregate (not unpacked, and has non-empty
  `.leaves`), the code inserts all leaves into the `parts` vector in order,
  effectively flattening the aggregate into the concatenation.  Implementation:
  In `buildExprScalarImpl` / the `ConcatenationExpression` case (around line
  4134), the loop over `concat.expressions` calls `buildExprValue` for each
  operand.  If the returned `ExprValue` has a `.scalar`, it is pushed directly.
  Otherwise the code checks `value.type.unpacked_dims.empty()` (to reject
  unpacked arrays) and then checks `value.leaves.empty()` (to throw for truly
  degenerate nodes), before inserting `value.leaves` into `parts` via
  `parts.insert(parts.end(), value.leaves.begin(), value.leaves.end())`.  The
  same pattern is repeated for `MultipleConcatenationExpression` (line 4165
  area).  Files: src/frontends/systemverilog/passes/elaboration.cpp:4134-4155,
  src/frontends/systemverilog/passes/elaboration.cpp:4163-4184

## 2026-05-12 bug fix: mixed enum and integer equality allowed when widths match

  Description: The compiler previously required both operands of `==` and `!=`
  to be the same enum type (or both plain integers).  Any comparison between an
  enum value and a plain integer—even when they had the same bit-width—threw a
  "Type error: cannot compare" exception.  The fix relaxes the check so that if
  the two operands have equal `.width`, the comparison is permitted regardless
  of whether one side is an enum and the other is a plain integer.
  Implementation: `validateEnumEquality` (elaboration.cpp:2809) checks the pair
  of ExprValues.  After the same-named-enum pass, it now tests `lhs.type.width
  == rhs.type.width` (line 2819) and returns early (allowing the comparison)
  before reaching the error throw at line 2824.  The same logic applies to the
  `InsideExpression` handler which also calls `validateEnumEquality`.  Files:
  src/frontends/systemverilog/passes/elaboration.cpp:2809-2830

## 2026-05-12 feature add: packed vector-to-struct whole assignment by slicing RHS into aggregate leaves

  Description: When the LHS of an assignment is a packed struct and the RHS is
  a plain scalar/packed-vector expression (not itself a struct), the compiler
  can now lower the assignment by treating the scalar RHS as a packed integer
  of the same total bit-width and slicing it into per-leaf DFG SLICE nodes—one
  per struct field leaf—before connecting each slice to its corresponding LHS
  leaf node.  Implementation: In the large assignment lowering block starting
  around line 5117, when `typeContainsStructValue(*assignmentTargetType)` is
  true and `rhsStructAggregate` is false (line 5135), the code computes
  `scalarTargetWidth` by summing leaf widths from the LHS aggregate plan,
  coerces `RHSexprNode` to that width via `coerceAssignmentExprToWidth`, then
  iterates over `lhsPlan` MSB-first.  For each leaf it creates
  `graph.constant(bitOffset + leafWidth - 1)` and `graph.constant(bitOffset)`
  high and low nodes and calls `ctx.graph.slice(RHSexprNode, highNode,
  lowNode)` to produce a typed leaf node (lines 5154-5174).  The resulting
  slices are stored in `rhsLeaves` and then each leaf is connected to its LHS
  output node (line 5184-5203).  Files:
  src/frontends/systemverilog/passes/elaboration.cpp:5117-5209

## 2026-05-12 feature add: dynamic packed-vector LHS element writes via read-modify-write mux lowering

  Description: Adds support for assignments of the form `arr[dyn_idx] <= value`
  where `arr` is a packed vector (e.g. `logic [N*W-1:0]`) and `dyn_idx` is a
  non-constant (runtime) index.  Rather than an error, the compiler emits a
  read-modify-write network: for each possible constant index value in the
  dimension, it generates a 1-bit equality node `(selector == idx)`, then a
  2-way MUX `(sel ? new_elem : old_elem)`, and finally concatenates all updated
  element results back into the full-width target.  Implementation:
  `writeDynamicPackedElementTarget` (elaboration.cpp:2638) receives the target
  name, the packed dimension descriptor, element width, the runtime selector
  `DFGNode*`, and the new-value `DFGNode*`.  It reads the current target value
  from the driver or `.q` node (lines 2649-2663), then calls
  `enumerateIndices(dim)` to iterate all constant index positions.  For each
  index it slices the old value, compares the selector with the constant index
  via `ctx.graph.eq`, produces a MUX node, and collects results.  The final
  `updatedElems` are concatenated and connected back.  Detection of a dynamic
  LHS packed select happens in the assignment parsing block (lines 4931-4991)
  which sets `hasDynamicPackedSelect`, `dynamicPackedSelectDim`, and
  `dynamicPackedSelector`, then calls `writeDynamicPackedElementTarget` at
  lines 5260-5267.  Files:
  src/frontends/systemverilog/passes/elaboration.cpp:2638-2717,
  src/frontends/systemverilog/passes/elaboration.cpp:4931-4991,
  src/frontends/systemverilog/passes/elaboration.cpp:5249-5272

## 2026-05-12 bug fix: packed aggregate scalarization in generic scalar expression contexts

  Description: Many expression contexts (e.g. arithmetic, comparisons, function
  arguments) required a single scalar DFG node.  If the expression resolved to
  a packed struct `ExprValue` (a non-empty `.leaves` vector with no `.scalar`),
  the compiler would throw "Array-valued expression used where scalar
  expression is required" even though a packed struct has a well-defined flat
  bit encoding.  The fix adds a scalarization path in `buildScalarExprValue`:
  if the type is a struct with no unpacked dims and `.leaves` is non-empty, the
  leaves are either returned directly (single-leaf case) or wrapped in a CONCAT
  node to produce a single scalar, and the total width is computed by summing
  leaf widths.  Implementation: `buildScalarExprValue` (elaboration.cpp:3299)
  calls `buildExprValue` first.  If the result has `type.isStruct() &&
  type.unpacked_dims.empty()` (line 3304), it checks that `value.leaves` is
  non-empty (throws otherwise), builds `scalar = leaves.size() == 1 ?
  value.leaves.front() : ctx.graph.concat(value.leaves)` (lines 3309-3311),
  sums widths from leaves (lines 3314-3320, throwing if any leaf lacks a type),
  and returns a new `ExprValue` with the synthesized scalar and a plain integer
  type of that width (line 3323-3328).  Files:
  src/frontends/systemverilog/passes/elaboration.cpp:3299-3339

## 2026-05-12 feature add: packed struct casts from scalar vectors via leaf slicing

  Description: Allows `struct_t'(expr)` where `struct_t` is a packed struct and
  `expr` is a scalar (packed integer) expression.  The scalar is treated as a
  packed bit-vector of width equal to the struct's total bit-width, and each
  struct field leaf is extracted by slicing the appropriate bit range
  (MSB-first field order), producing an `ExprValue` with `.leaves` populated.
  Implementation: In `buildExprValue` for the `CastExpression` case
  (elaboration.cpp:3087), `resolveNamedCastType` determines the target type.
  If `castType.isStruct() && castType.unpacked_dims.empty()` (line 3091),
  `buildScalarExprValue` obtains the inner expression as a scalar and
  `coerceAssignmentExprToWidth` widens/narrows it to the total struct bit-width
  (`scalarTargetType`).  `collectAggregateLeafPlan` enumerates all leaves; for
  each leaf, a SLICE node is created with `bitOffset` computed MSB-first (lines
  3101-3123).  The resulting leaves and paths are returned as an aggregate
  `ExprValue` with `scalar = nullptr` (lines 3128-3133).  Files:
  src/frontends/systemverilog/passes/elaboration.cpp:3087-3133

## 2026-05-12 bug fix: generate-scope localparam statement resolution before declaration elaboration

  Description: In generate blocks, `localparam` declarations could reference
  enum members or other parameters defined earlier in the same generate scope.
  If localparams were not resolved before signal declarations and assignments
  were elaborated, their values were absent from the parameter context, causing
  constant-evaluation failures (e.g.  array-dimension expressions that depend
  on a generate-scope localparam).  The fix adds a dedicated pre-pass
  `resolveGenerateScopeLocalparams` that scans the member list for
  `ParameterDeclarationStatement` nodes and resolves each into `ctx.params`
  before any other elaboration occurs.  Implementation:
  `resolveGenerateScopeLocalparams` (elaboration.cpp:6878) iterates over
  `members`, matches `SyntaxKind::ParameterDeclarationStatement`, calls
  `extractParameter` and then `resolveParameter` with `isLocal=true`, and if
  the resolved param is enum-typed, also injects it into
  `ctx.enumMemberValues`.  It is called from `resolveGenerateMembersInPlace`
  (line 7045) right after typedef resolution and before
  `resolveGenerateScopeDecls`.  Files:
  src/frontends/systemverilog/passes/elaboration.cpp:6878-6893,
  src/frontends/systemverilog/passes/elaboration.cpp:7035-7051

## 2026-05-12 bug fix: `$bits` width calculation for module-local packed struct typedefs

  Description: The `$bits(T)` built-in was previously only able to resolve
  types from the local parameter context, the named-type registry
  (generate-scope typedefs), and the package registry.  Types declared as
  `typedef struct packed {...} T` at module level were registered in
  `module.named_types` but not consulted by `evalBitsBuiltin`, so `$bits(T)`
  would throw "Unsupported $bits identifier" for those types.  The fix adds a
  lookup into `ctx->thisModule->named_types` when a `ResolutionContext` is
  available.  Implementation: `evalBitsBuiltin` (elaboration.cpp:2088) accepts
  an optional `ResolutionContext* ctx`.  After the `lookupDeclaredType` call
  (line 2100), the fix adds: `auto moduleTypeIt =
  ctx->thisModule->named_types.find(name); if (moduleTypeIt !=
  ctx->thisModule->named_types.end()) return
  bitWidthOfType(moduleTypeIt->second);` (lines 2103-2105) before falling
  through to the package search.  Files:
  src/frontends/systemverilog/passes/elaboration.cpp:2088-2147

## 2026-05-12 feature add: allow intentionally unconnected named output ports in module instantiations

  Description: In Verilog, `.output_port()` (empty expression) is the standard
  idiom for intentionally leaving an output port disconnected (e.g. unused
  outputs of arithmetic units).  The compiler previously had no handling for
  this and would fall through to error paths.  The fix adds an early-return
  guard: if the port is an output, is not the implicit-shorthand form (i.e.
  `named.openParen` exists), and has no expression (`!named.expr`), the
  connection is silently skipped.  Implementation: `resolveNamedPortConnection`
  (elaboration.cpp:6397) enters the `else if
  (subOutputNames.contains(portName))` branch (line 6470).  The added check at
  line 6471 is: `if (!implicitSameName && !named.expr) { return; }` — a
  two-line early return that leaves the output port undriven without allocating
  a placeholder node.  Files:
  src/frontends/systemverilog/passes/elaboration.cpp:6397-6492

## 2026-05-12 bug fix: synthesis-oriented constant evaluation fallback for string literal expressions

  Description: Certain SystemVerilog constructs use string-valued parameters as
  informational attributes (e.g. module version strings, synthesis pragmas).
  When `evaluateConstantExpr` encountered a `StringLiteralExpression` node
  during generate condition evaluation or parameter propagation, it had no case
  for it and fell through to the error handler.  The fix adds a synthesis
  fallback that returns `0` for string literals, effectively treating them as a
  numeric zero for constant-evaluation purposes, consistent with how synthesis
  tools typically handle non-synthesizable string constants.  Implementation:
  In `evaluateConstantExpr` (elaboration.cpp, around line 1409), a new `case
  SyntaxKind::StringLiteralExpression:` arm returns `0` with the comment
  "String-valued parameters are not interpreted structurally in synthesis
  elaboration." Files:
  src/frontends/systemverilog/passes/elaboration.cpp:1409-1411

## 2026-05-12 bug fix: boolean-condition lowering reduces scalar predicates to 1-bit truth values

  Description: When conditions are used in `if` statements, ternary
  expressions, or logical operators (`&&`, `||`), Verilog semantics require any
  non-zero value to be treated as true.  A multi-bit signal used directly as a
  condition would previously be passed as-is to MUX selector inputs, which
  expect a 1-bit signal.  The fix wraps all boolean condition nodes in
  `lowerTruth`, which emits a `REDUCTION_OR` node (reducing the operand to a
  single bit) unless the node already has a 1-bit type.  Implementation:
  `lowerTruth` (elaboration.cpp:1027) checks `value->hasType() &&
  value->type->unpacked_dims.empty() && value->type->width == 1` and returns
  `value` unchanged if the condition is already 1-bit.  Otherwise it calls
  `ctx.graph.reductionOr(value)` and tags the result with `Type::makeInteger(1,
  false)`.  `buildBooleanConditionNode` (line 2896) calls `lowerTruth` on the
  scalar result.  `lowerLogicalNot` (line 1040) and `lowerLogicalBinary` (line
  1049) also use it.  Files:
  src/frontends/systemverilog/passes/elaboration.cpp:1027-1038,
  src/frontends/systemverilog/passes/elaboration.cpp:2896-2907

## 2026-05-12 bug fix: constant-fold mux selector normalization by declared selector width

  Description: Case-statement selector expressions that are wider than the
  declared enum or vector type can produce case-item constants with bits set
  above the declared width (e.g. a constant `0x102` used in a `case` on a 2-bit
  selector).  The `normalizeSelectorCode` function masks the evaluated
  case-item constant to the selector's declared width before building the MUX
  tree, preventing out-of-range selector codes that would otherwise cause the
  "Case selector width is unsupported for mux lowering" error or generate
  spurious never-matching branches.  Implementation: `normalizeSelectorCode`
  (elaboration.cpp:1075) calls `selectorCodeCountOrThrow(selectorNode, loc)` to
  obtain `numValues = 1 << width`, then returns `value & (numValues - 1)`.  It
  is called from `expandCaseZExpression` (lines 5819, 5829) whenever a
  case-item constant is evaluated, ensuring all codes are in the range `[0,
  numValues)`.  Files:
  src/frontends/systemverilog/passes/elaboration.cpp:1075-1080,
  src/frontends/systemverilog/passes/elaboration.cpp:1013-1025

## 2026-05-12 bug fix: enum/integer mux branch merging allowed when widths match

  Description: When a ternary `?:` or `if`/`else` statement produces branches
  of different types (one enum, one integer), the `mergeFrontendDataTypes`
  function previously threw "MUX branches have incompatible types" even if both
  sides had the same bit-width.  The fix mirrors the same width-equality escape
  hatch used in `validateEnumEquality`: if the two branch types have equal
  `width`, the enum type is preserved as the result type (the enum branch takes
  priority).  Implementation: `mergeFrontendDataTypes` (elaboration.cpp:2832):
  after the same-named-enum check (line 2836), a new condition `if
  (lhs.type.width == rhs.type.width) { return lhs.type.isEnum() ? lhs.type :
  rhs.type; }` (line 2840-2841) allows the merge before reaching the throw.
  Called from `buildConditionalExprValue` (line 2933) for ternary expressions,
  and from the conditional-branch merge path.  Files:
  src/frontends/systemverilog/passes/elaboration.cpp:2832-2852

## 2026-05-12 bug fix: generate-scope NBA target scan recovers base flop names from indexed/member LHS forms

  Description: The `collectNBAFromStatement` helper scans always-blocks for
  non-blocking assignments to identify which signals should be treated as
  flops.  It previously only handled `IdentifierName` and
  `IdentifierSelectName` LHS forms.  LHS expressions like `arr[i].field`
  (member access after element select) or `s.member` (member access on a
  struct) would not yield a base name, so the relevant signal would not be
  classified as a flop, leading to "NOT a flop and assigned on seq.  block"
  errors.  The fix adds recursive base-name extraction for
  `ElementSelectExpression` and `MemberAccessExpression` nodes.
  Implementation: The `extractBaseName` lambda inside `collectNBAFromStatement`
  (elaboration.cpp:6729) uses a recursive `self`-parameter pattern.  Cases
  added are `SyntaxKind::ElementSelectExpression` (recurse into `.left`, line
  6737) and `SyntaxKind::MemberAccessExpression` (recurse into `.left`, line
  6739).  `SyntaxKind::ScopedName` (line 6740) is also handled.  The resulting
  base name is inserted into the `out` set.  Files:
  src/frontends/systemverilog/passes/elaboration.cpp:6728-6803

## 2026-05-13 bug fix: generate-loop trigger facts keep module-scope flops unqualified while qualifying generate-local flops

  Description: Inside a generate loop, `recordFlopTriggerFact` stores a key in
  `moduleFacts.flop_triggers` that must match the flop name used later by
  `flop_resolve`.  Module-scope flops (declared at module level, not inside the
  generate block) must use their bare name (e.g. `"counter"`), while
  generate-local flops (declared inside the loop body and therefore qualified
  as `"genblk[0].counter"`) must use their qualified path.  Previously both
  classes were keyed the same way, causing either missing trigger facts or
  spurious lookups.  The fix introduces the `flopTriggersKey` lambda that
  qualifies the name only when the base name is in `ctx.local_flop_names` AND
  in `ctx.local_declared_types` (i.e. it was declared locally in this generate
  scope).  Implementation: `flopTriggersKey` (elaboration.cpp:4579) checks
  `ctx.local_flop_names.count(base) && ctx.local_declared_types.count(base)`
  and returns `ctx.instance_path + "." + base` if both conditions hold and
  `ctx.instance_path` is non-empty; otherwise it returns `base` unmodified.
  Called at lines 4654, 4848, 5207, 5270, 5342 wherever `recordFlopTriggerFact`
  is invoked.  Files:
  src/frontends/systemverilog/passes/elaboration.cpp:4578-4583

## 2026-05-13 bug fix: flop-resolve skips conservatively extracted ghost flops when selected generate branches drive plain nodes combinationally

  Description: The extractor's `FlopFinderVisitor` visits all generate branches
  (including unselected ones) to conservatively classify signals as flops.
  When only one branch is selected at elaboration time and that branch assigns
  the signal combinationally (with `=`), the signal ends up with a driver on
  its plain module output node but its `.d` node has no driver (because no
  non-blocking assignment was emitted).  `flop_resolve` previously would throw
  "Flop must have single driver" for these ghost flops.  The fix adds a check
  before the main flop-extraction loop: if the `.d` node is undriven but the
  plain module node has a driver, the `.d` is connected to that driver and the
  `.q` consumers are redirected, after which the loop iteration is skipped.
  Implementation: In `resolveFlopsForModule` (flop_resolve.cpp:461), the
  per-flop-element loop (line 500) first checks `if (dNode &&
  !dNode->driver())` (line 505).  If true, it looks up the plain signal node
  via `findNode(resolved, name)`, fetches its scalar node's driver, calls
  `graph.connectDriver(dNode, *scalarNode->driver())`, and if `qNode` is
  non-null calls `graph.redirectConsumers(qNode, scalarNode->driver()->node)`
  before `continue`-ing past the flop-extract call (lines 505-516).  Files:
  src/frontends/systemverilog/passes/flop_resolve.cpp:499-530

## 2026-05-13 bug fix: flop-resolve bypasses extracted ghost flops by redirecting `.q` consumers to combinational `.d` drivers when no trigger facts exist

  Description: A ghost flop is a flop record created conservatively from
  unselected generate branches; in the selected branch the signal is driven
  combinationally, so its `.d` node has a driver but there are no trigger
  facts.  `flop_resolve` would previously attempt `extractFlopClockAndReset`
  for such flops and throw "missing trigger facts".  The fix adds a second
  guard: if `findFlopTriggerFact` returns null for a flop name and the `.d`
  node has a driver, the code redirects `.q` consumers to the `.d` driver node
  and optionally connects the plain module output node, then skips the flop
  entirely.  Implementation: After the ghost-flop-with-no-d-driver check (line
  505), the next guard is `if (!findFlopTriggerFact(privateFacts, name) &&
  dNode && dNode->driver())` (flop_resolve.cpp:518).  Inside,
  `graph.redirectConsumers(qNode, dNode->driver()->node)` wires all former `.q`
  reads to the combinational value (line 520).  An optional mirror onto the
  plain node (lines 522-527) ensures the plain output port is also driven.  The
  flop is not added to `resolved_flops` (line 529 `continue`).  Files:
  src/frontends/systemverilog/passes/flop_resolve.cpp:518-530

## 2026-05-13 bug fix: flop-resolve reuses base-array trigger facts for unpacked flop leaves before ghost-flop fallback

  Description: When a flop is declared as an unpacked array (e.g. `logic
  [W-1:0] arr [N]` in a generate loop), `flop_resolve` iterates over individual
  leaf names like `"genblk[0].arr[0]"`, `"genblk[0].arr[1]"`, etc.  The trigger
  facts recorded by elaboration use the base name (e.g. `"genblk[0].arr"`), not
  the per-element leaf names.  `findFlopTriggerFact` already handles this by
  extracting the base name via `baseFlopName` (stripping the `[idx]` suffix)
  and performing a second lookup.  This ensures that for each leaf, the array's
  shared trigger facts are found rather than falling through to the ghost-flop
  bypass.  Implementation: `findFlopTriggerFact` (flop_resolve.cpp:64) first
  tries an exact match of `flop_name` in `moduleFacts.flop_triggers` (line 66).
  If not found, it calls `baseFlopName(flop_name)` (line 69) which uses
  `flop_name.find('[')` to strip the index suffix (line 60-62), and retries
  with the base name (lines 70-74).  `baseFlopName` is defined at line 59.
  Files: src/frontends/systemverilog/passes/flop_resolve.cpp:59-76

## 2026-05-13 bug fix: named port shorthand `.port` now elaborates as implicit same-name connection, distinct from explicit empty `.port()`

  Description: SystemVerilog allows two syntactically similar but semantically
  different port connection forms: `.port` (no parentheses, shorthand for
  `.port(port)`) and `.port()` (explicit empty parentheses, intentionally
  disconnected).  The compiler was not distinguishing these: `!named.openParen`
  (shorthand) versus `named.openParen && !named.expr` (explicit disconnect).
  As a result, `.port` was being treated as an unconnected port (for outputs)
  or as requiring an explicit expression (for inputs), causing spurious "Input
  port requires a connection expression" errors for the shorthand form.  The
  fix uses `implicitSameName = !named.openParen` as the gate for the implicit
  same-name lookup path.  Implementation: `resolveNamedPortConnection`
  (elaboration.cpp:6397) sets `implicitSameName = !named.openParen` (line
  6407).  For input ports, the guard `if (!implicitSameName && !named.expr)`
  (line 6412) throws only for explicit-empty, not shorthand.  For the implicit
  path, `exprValueFromIdentifier(portName, implicitLoc, ctx)` (line 6420) looks
  up the same-named signal in the parent scope.  For output ports the parallel
  guard `if (!implicitSameName && !named.expr) { return; }` (line 6471)
  silently skips explicit-empty disconnects while the implicit path proceeds
  normally.  Files:
  src/frontends/systemverilog/passes/elaboration.cpp:6397-6492

## 2026-05-13 bug fix: ghost output flops with selected combinational branches now mirror the plain driver onto dormant `.d` nodes

  Description: When a generate-conditional produces a ghost flop whose `.d`
  node is undriven (no non-blocking assignment in the selected branch) but the
  plain combinational output node is driven, the `.d` node would remain
  disconnected.  Downstream passes that inspect `.d` nodes (e.g. domain
  propagation or CDC checks) would fail because a nominally registered output
  appeared undriven.  The fix connects the plain node's combinational driver
  onto the dormant `.d` node so that the flop's data input is consistent with
  the combinational assignment, and redirects any `.q` consumers to the same
  combinational driver so that feedback paths see the correct value.
  Implementation: The first ghost-flop guard in `resolveFlopsForModule`
  (flop_resolve.cpp:505-516): `if (dNode && !dNode->driver())` — if the `.d`
  node exists but is undriven, the code looks up the plain module output node
  via `findNode(resolved, name)`, retrieves `scalarNode->driver()`, and calls
  `graph.connectDriver(dNode, *scalarNode->driver())` (line 510).  If `qNode`
  is also present, it calls `graph.redirectConsumers(qNode,
  scalarNode->driver()->node)` (line 512) so that `.q`-based feedback is
  replaced with the combinational value.  The `continue` on line 514 then skips
  the flop-registration step entirely.  Files:
  src/frontends/systemverilog/passes/flop_resolve.cpp:499-516
