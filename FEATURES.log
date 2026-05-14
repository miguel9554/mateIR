2026-05-12 feature add: package-scope parameter/localparam declarations and package constant import/scoped lookup
2026-05-12 feature add: non-enum typedef aliases in packages/modules
2026-05-12 feature add: named module end-block labels (`endmodule : name`)
2026-05-12 feature add: package imports inside module bodies
2026-05-12 bug fix: ignore `initial` blocks during analysis extraction
2026-05-12 feature add: constant evaluation for unbased unsized literals (`'0`, `'1`)
2026-05-12 bug fix: wide based integer literal parsing without `stoll` overflow
2026-05-12 feature add: predefined integral types (`int`, `integer`, `shortint`, `longint`, `byte`, `time`)
2026-05-12 bug fix: defer non-scalar package parameter constants instead of forcing scalar folding
2026-05-12 feature add: constant folding for `$clog2(...)`
2026-05-12 feature add: explicit parameter data types in parameter/localparam resolution
2026-05-12 feature add: predefined `bit` type
2026-05-12 bug fix: accept aggregate-valued module parameters with placeholder scalar context values
2026-05-12 feature add: parameter declarator array-dimension extraction
2026-05-12 feature add: `$bits(...)` builtin for named types / declared objects
2026-05-12 feature add: constant folding for single-item assignment patterns in parameter defaults
2026-05-12 feature add: constant folding for single-item concatenations in parameter defaults
2026-05-12 feature add: constant folding for ternary conditional expressions
2026-05-12 feature add: imported package struct localparam field constants
2026-05-12 feature add: accept `unique`/`unique0` case modifiers as normal case statements
2026-05-12 feature add: module-scope flop discovery through generate blocks
2026-05-12 feature add: ANSI port declarator array-dimension extraction
2026-05-12 bug fix: ignore simulation-only DPI exports in generate blocks
2026-05-12 bug fix: ignore unused generate-local function/task declarations
2026-05-12 bug fix: type propagation for constant packed range-select DFG slices
2026-05-12 bug fix: case selector width inference for untyped identifier range-selects
2026-05-12 feature add: multiple labels per case item
2026-05-12 bug fix: case selector width inference for concatenations
2026-05-12 feature add: typed constants for enum-valued module parameters
2026-05-12 feature add: binary `casez` wildcard label expansion
2026-05-12 feature add: named argument binding for function calls
2026-05-12 feature add: signed/unsigned cast expression lowering
2026-05-12 feature add: declared types and DFG nodes for scalar function-local variables
2026-05-12 feature add: declared types and DFG nodes for function formal arguments
2026-05-12 feature add: compound procedural assignment lowering for `+=` and `-=`
2026-05-12 bug fix: empty statement no-op handling
2026-05-12 feature add: constant folding for unary logical-not
2026-05-12 bug fix: dynamic procedural `if` fallback when constant predicate evaluation misses runtime signals
2026-05-12 feature add: dynamic one-hot `case (1'b1)` lowering with runtime labels
2026-05-12 feature add: `inside` expression lowering for value-list membership
2026-05-12 bug fix: scalar DFG node retagging for explicit casts
2026-05-12 feature add: constant folding for multi-item concatenations
2026-05-12 bug fix: base-name assignment fallback to flop `.d` nodes for mixed generate branches
2026-05-12 feature add: whole-struct package localparam constants as typed aggregate RHS values
2026-05-12 bug fix: target-typed conditional expressions for untyped aggregate assignment-pattern arms
2026-05-12 bug fix: deferred conditional RHS elaboration until assignment target type is known
2026-05-12 bug fix: ignore statement-level SystemVerilog system tasks during synthesis-oriented elaboration
2026-05-12 feature add: dynamic packed-vector bit-select lowering via selector mux over packed slices
2026-05-12 feature add: generate-scope enum typedef and member registries for selected generate branches
2026-05-12 feature add: `$signed` and `$unsigned` system function lowering by scalar type retagging
2026-05-12 bug fix: generate-local enum members exported into scope parameter context for constant labels
2026-05-12 feature add: scalar target-typed assignment patterns with simple and default fill forms
2026-05-12 feature add: constant evaluation for bitwise binary operators and shifts
2026-05-12 feature add: constant evaluation through explicit signed and typed cast expressions
2026-05-12 bug fix: `$bits` fallback lookup for unique unqualified package type identifiers
2026-05-12 bug fix: `$bits` fallback lookup through package enum member type metadata
2026-05-12 bug fix: package-aware packed dimension constant evaluation for `$bits(type)` ranges
2026-05-12 feature add: packed struct-to-vector assignment by concatenating aggregate leaves
2026-05-12 bug fix: `$bits` fallback lookup through resolved module-local named typedef table
2026-05-12 bug fix: named-type-aware constant evaluation and dimension resolution for module-local `$bits(type)`
2026-05-12 bug fix: concatenation flattening for packed aggregate operands
2026-05-12 bug fix: mixed enum and integer equality allowed when widths match
2026-05-12 feature add: packed vector-to-struct whole assignment by slicing RHS into aggregate leaves
2026-05-12 feature add: dynamic packed-vector LHS element writes via read-modify-write mux lowering
2026-05-12 bug fix: packed aggregate scalarization in generic scalar expression contexts
2026-05-12 feature add: packed struct casts from scalar vectors via leaf slicing
2026-05-12 bug fix: generate-scope localparam statement resolution before declaration elaboration
2026-05-12 bug fix: `$bits` width calculation for module-local packed struct typedefs
2026-05-12 feature add: allow intentionally unconnected named output ports in module instantiations
2026-05-12 bug fix: synthesis-oriented constant evaluation fallback for string literal expressions
2026-05-12 bug fix: boolean-condition lowering reduces scalar predicates to 1-bit truth values
2026-05-12 bug fix: constant-fold mux selector normalization by declared selector width
2026-05-12 bug fix: enum/integer mux branch merging allowed when widths match
2026-05-12 bug fix: generate-scope NBA target scan recovers base flop names from indexed/member LHS forms
2026-05-13 bug fix: generate-loop trigger facts keep module-scope flops unqualified while qualifying generate-local flops
2026-05-13 bug fix: flop-resolve skips conservatively extracted ghost flops when selected generate branches drive plain nodes combinationally
2026-05-13 bug fix: flop-resolve bypasses extracted ghost flops by redirecting `.q` consumers to combinational `.d` drivers when no trigger facts exist
2026-05-13 bug fix: flop-resolve reuses base-array trigger facts for unpacked flop leaves before ghost-flop fallback
2026-05-13 bug fix: named port shorthand `.port` now elaborates as implicit same-name connection, distinct from explicit empty `.port()`
2026-05-13 bug fix: ghost output flops with selected combinational branches now mirror the plain driver onto dormant `.d` nodes
