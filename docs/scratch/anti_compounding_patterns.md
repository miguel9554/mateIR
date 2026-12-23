# Anti-Compounding Patterns in the Compiler

Status: identified 2026-07-10, not yet addressed.

Context: expanding `tests/taxi_module_scope_initializer_fail` to cross flop
initial values with wide flops, struct flops, unpacked-array flops,
generate-scope flops, and param/literal initializer values required far more
code change than a well-factored cross should. Most of the diff turned out to
be first-contact with untested feature territory (output-port initializers,
file-scope typedefs, >=2^63 constants, array-of-struct ports) plus two latent
silent-wrongness bugs (`reset_value` int truncation for wide flops, output-q
wiring for struct-under-array leaves). But the exercise exposed three
structural patterns that make features multiply in cost instead of
compounding. This document records them for a future cleanup pass.

## 1. Parallel expression evaluators

There are at least four semi-independent expression engines that must each be
taught about any new expression form:

- `evaluateConstantExpr` (`elaboration/constant_eval.cpp`) — scalar int64
  constant evaluation.
- `evaluateConstantValue` (same file) — typed `ConstantValue` evaluation
  (aggregates, structs, patterns).
- `constantExprWidth` (same file) — self-determined width inference, with its
  own per-syntax-kind switch.
- The DFG expression builders (`elaboration/expr_build.cpp`):
  `buildExprDFG` / `buildExprValue` / `buildValueForTargetType` /
  `buildAssignmentPatternExprValueForTarget`.

On top of that, assignment-pattern handling is replicated in at least three
places with independently drifting capabilities:

- `evaluateConstantValue`'s `AssignmentPatternExpression` case (constants),
- the whole-array pattern path in `resolveAssign` (`elaboration.cpp`,
  `elementDrivers` machinery),
- `buildAssignmentPatternExprValueForTarget` (`expr_build.cpp`).

Observed cost: supporting `gi[7:0]` in a constant context required two edits
(value + width); nested 2-D patterns required edits in two of the three
pattern sites; `'{default:}` for arrays existed in one pattern site but not
another.

Direction: make `evaluateConstantValue` the single constant evaluator, with
`evaluateConstantExpr` a thin int64 wrapper over it and width inference
derived from the typed result rather than a parallel switch. Collapse the
three pattern lowerings into one "pattern → per-leaf values/drivers" routine
parameterized by leaf sink (constant vector vs. DFG driver).

## 2. The int64 scalar ceiling

`ConstantBitVector` can represent arbitrary widths, but many funnels force
values through `int64_t` (and until 2026-07-10 one forced through `int`):

- DFG `CONST` nodes store `int64_t`.
- `ParameterContext` consumers call `requireInt64` /
  `requireBitPatternInt64`.
- Literal parsing (`parseIntegerVectorExpression`) parses into an `int64_t`
  (now via `stoull` reinterpret, previously `stoll` which threw on
  `64'hFFFF_FFFF_0000_0000`).
- `FlopInfo::reset_value` was `std::optional<int>` — silently truncating
  64-bit reset values — and is now `int64_t`, which still caps at 64 bits.
- `FlopInfo::initial_values` are per-leaf `int64_t` (leaves are currently
  <= 64 bits, so this is consistent with the leaf model, but inherits the
  same ceiling).

Each time the ceiling is hit, it gets patched locally
(`requireBitPatternInt64` being the latest instance). Constants wider than
64 bits per leaf remain unrepresentable end-to-end.

Direction: decide the representation once. Either commit to "a scalar leaf is
<= 64 bits" as a checked global invariant (and route every conversion through
one bit-pattern accessor), or move DFG constants and downstream plumbing to
`ConstantBitVector`/word vectors.

## 3. Name-based leaf stitching

Aggregates are exploded early into flat, string-named leaves
(`pkt_arr_q[0].a`, `mem_q[2]`, `foo.d`/`foo.q`) and several later passes
re-associate related nodes by *reconstructing those names*. Any site that
rebuilds names from partial knowledge of the shape breaks when a new
aggregate shape appears; sites that walk `collectAggregateLeafPlan` /
`binding.aggregate_leaves` (the authoritative structure, per the CLAUDE.md
invariant "iterate Module data structures and bindings, not DFG maps") do
not.

Observed instance: `flop_resolve`'s output-port-to-`.q` wiring enumerated
`outName + unpackedIndexSuffix` — correct for arrays of vectors, silently
wrong (undriven leaves) for arrays of structs. Fixed by walking
`binding.aggregate_leaves` instead.

Direction: audit remaining sites that enumerate leaves via
`unpackedIndexSuffixes` + string concatenation (or hand-built `".d"`/`".q"`
suffixing) and convert them to leaf-plan walks. Consider making name
reconstruction a private detail of one helper so grep can find violations.

## Related: test-harness silent skips (gen_tb.py)

Not compiler architecture, but the same failure mode: `tools/gen_tb.py`'s
DPI checker silently dropped output ports it could not enumerate (multi-dim
arrays, parameterized dimensions, struct-element arrays), so "PASS: 100%
match" was quietly weaker than it claimed. Fixed 2026-07-10 to enumerate all
of these and to error rather than skip. Rule going forward: harness
generators must fail loudly on ports they cannot cover.

## Suggested follow-up

A cross-matrix sweep like the expanded initializer test, applied to one or
two more feature pairs (e.g. structs x dynamic selects, generate x wide
values), would cheaply measure how much latent untested territory remains
before investing in the consolidations above.
