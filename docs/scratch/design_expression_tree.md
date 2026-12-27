# Design: one analysis walk for expressions

Status: approved by the user 2026-12-26 (all steps, revised after a skeptic review). Written 2026-12-26 against the last commit (a902beb9; sources as of 6aac4828). No code exists for it.

## Problem
An expression is walked separately for its type (`ConstEvaluator::selfType`), its value (`at`), and its hardware (`buildExprValueRaw`, `collectContextChain`), plus partial walkers (`constantItemSelfType`, pattern builders, `staticSystemOperandType`). Each has its own switch over syntax kinds and its own rules. Constness is "evaluate or type it and catch `NotConstant`"; `$bits` builds hardware to learn a type.

The rejected attempt added a function returning only a `Type`. Everything else it learned was thrown away, so constness needed a new walk (`hasConstantOperands`), support limits came into typing, and each review found cases one by one.

## Design
Analyse one root expression and keep the facts for every subexpression in a table. No new tree: consumers still walk syntax for structure, but read every fact from the table.

```cpp
struct Facts {
    Type type;             // self-determined; a fill is marked, not sized
    bool constant;         // constant expression, IEEE 11.2.1; not constant propagation
    SymbolRef symbol;      // names, selects, calls: resolved once
};
using Analysis = map<(syntax node, target type), Facts>;   // lives only while this root is processed

Analysis analyze(const ExpressionSyntax&, const Env&, const Type* target = nullptr);
optional<Value> fold(const ExpressionSyntax&, const Analysis&, const Env&);
```

- **analyze** does name lookup, typing and legality, for every operand. It builds nothing, evaluates only what a type needs (replication count, part-select width, cast width, bounds), has no support limits and does not know its caller.
- **Env** answers "what is this name here". Constant functions and hardware each provide one. No mode flag.
- **constant** follows IEEE 1800-2023 11.2.1. Parameters, genvars, unrolled loop variables and literals are constant. Signals and inlined formals and locals are runtime values. An operator requires constant operands, a call constant arguments; whether the function is a constant function is found out by interpreting it where a constant is required. A fixed-type `$bits` or `$high` operand is unevaluated.
- **The context decides, not the function.** Where the language requires a constant, the interpreter evaluates, and a function is another scope. Everything else is hardware: calls are always inlined, the builder creates nodes and `constant_fold` simplifies them. The only exception is `/ % **`, which the DFG has no nodes for: the builder computes them from constant operand nodes, or lowers `/ %` by a power of two to shift and mask.
- **fold** is constant propagation, a separate thing, needed only where hardware code needs a value while it is built: loop bounds, conditions in unrolled loops, case selectors, static indices, inlined actuals for them. Ordinary expressions are left to `constant_fold`. "Unknown" is `nullopt`. Inside, it runs the evaluator and catches `NotConstant`, the only structural place that does (user, 2026-12-27): deciding beforehand would copy the evaluator's short-circuit rules. Errors in known values (division by zero, out of range) still throw. Loop bounds need a value and call the evaluator directly.
- **Range checks** on constant indices stay with evaluate/build, so unused operands keep today's result.
- **target**: the type of an assignment-like context (IEEE 10.8: assignment, port, argument, return, pattern item, cast, parameter). Each of those passes one; operators pass it only through parentheses and `?:` arms. It is part of the key, because one `default:` expression can serve members of different types.
- **Sizing** adds context width and sign in a second pass, over one root or several that share a context (`case`, `inside`, comparisons). Hardware narrowing when there is no right shift or division is a builder optimization applied afterwards.
- "Cannot evaluate X" lives only in the evaluator, "cannot build X" only in the builder.

Why a table and not a tree with its own nodes: a tree needs the evaluator and builder rewritten to consume it, plus a bridge between old and new code during the migration. The table gives the same single place for rules and lets each consumer site move on its own. The cost is that consumers still switch on syntax kind, to lower, not to decide.

Difference from the rejected attempt, which also cached types: that cache held only a type, so deciding whether something was constant needed another walk, and typing branched on `hardware_` and carried support limits.

## Migration
Each step is one commit that passes `tools/gate/gate.sh`, with no behaviour change unless listed and approved.

0. **Declaration order in generate blocks** (separate bug): a generate `localparam` naming a signal of its own block, declared before it, finds an outer name of the same spelling. It must find the block's signal, or give a located error.
1. **analyze and the table, complete for every expression kind, with both Envs.** The constant evaluator reads types from it and `selfType` and `primaryType` are deleted. The builder inlines every call and reads operand nodes for `/ % **`. Runtime `/` and `%` still require a power-of-two divisor, and runtime `**` is an error.
2. **fold replaces the `NotConstant` probes of the structural contexts** (loop bounds, unrolled conditions, case selectors, static indices, inlined actuals for them), the only places that need a value while building.
3. **The builder reads types and constness from the table**, family by family, deleting its own rules: context operators, comparisons, `inside` and `case` together; then the rest; patterns; calls. `$bits` stops building and `in_unevaluated_operand` goes.
4. **Sizing fixes** (`build/snippets/sizing/brief.md`, commit B).

Between 1 and the end of 3 a rule exists twice, in analyze and in a builder family not yet moved. Each moved family asserts that the built type equals the analysed one.

## Acceptance
- Same PASS/FAIL results, C++ identical, DFG differences explained, ibex compile time within 10%, and a loop-heavy constant function timed before and after step 1.
- The probe sets of the four rejected reviews (`build/snippets/sizing/review_a*`, 4,500 probes) give the 6aac4828 result, except listed cases.
- After step 3, types, legality and constness are decided only in analyze.

## Known places where behaviour may change
Each is listed with the tests it affects and approved before its step: optional indices, which today ignore inlined formals; which error is reported first; unused operands that were never checked.

## Risks
- Step 1 replaces the typing of `constant_eval.cpp` and must build the hardware Env at once, because hardware sends predicates and indices through it. It is the largest step.
- A type can differ between analyze and the builder today (struct-array formals take the actual's flattened type). The assertion finds these; each is a decision.
- `SymbolTable::lookup` records references, so analysing more operands can add declaration-order errors.

## Known lookup differences, not fixed here
Interface port shadowed by a local; `#(.P(pkg::ENUM_MEMBER))`; a loop index in `BlockWriteScan`. From reading, not run.

## The parked work
`build/snippets/sizing/commit_a_after_round4.patch` stays as reference. Its tests and probes are reused. Starting step 1 means returning `src/` and `tests/` in the worktree to the last commit.

## Open questions for the user
1. The table (recommended) or a real tree?
2. Do steps 0-4, or stop after step 2 and reassess? After 2 the builder's duplicate rules remain, so it is a checkpoint, not an end.
