# Functions

How mate handles calls of user functions. Clause numbers refer to IEEE 1800-2023.

**Status: implemented.** Update this file in the same commit that changes the behaviour.

## Two contexts

The context of a call decides what happens to it, not the function.

| Context | Who handles the call |
|---|---|
| A constant is required (11.2.1): parameter, localparam, dimension, enum value, generate condition, replication count, cast width, part-select width, parameter override | The constant interpreter (`elaboration/constant_function.cpp`) |
| Everything else | Hardware: the call is inlined into the DFG, also when every argument is a constant |

Loop bounds, conditions in unrolled loops, case selectors, static indices and inlined actuals are hardware code
that needs a value while the DFG is built. Elaboration evaluates them separately from the inlined logic.

## Constant calls (13.4.3)

A function is another scope of the interpreter. It reads its formals, its locals, and the parameters, enum members,
types and functions visible from its declaration. Nothing decides in advance whether a function is a constant
function: reading a signal, or a parameter declared after the call, is a located error when the read is reached.

Supported: `if`, `case` (also `casez`, `casex`, `inside`), `for`, `while`, `repeat`, `do ... while`, `break`, `continue`,
`return`, recursion (at most 256 calls deep), arguments by name.

Not supported: `output`, `inout` and `ref` formals, `foreach`, system functions other than `$clog2`, `$bits`, `$high`,
`$signed` and `$unsigned`, `real` and `string`. A formal may declare a default, but every argument must be given.

## Hardware calls

Every call is inlined. The builder creates nodes and does not fold them; the `constant_fold` pass simplifies them.

Not supported: recursion, `while`, `repeat`, `do ... while`, `break`, `continue`, `casex`, system calls as statements
(`$info`), `$countones` and the other system functions the builder does not lower. An omitted argument is an error,
also when its formal has a default.

## `/`, `%` and `**`

The DFG has no nodes for these operators. In hardware the builder builds both operands as for `+` and reads the
operand nodes (`constantNodeValue` in `expr_build.cpp`):

| Operands | Result |
|---|---|
| Both constant | A constant node, computed with the interpreter's arithmetic |
| `/` or `%` with a constant positive power-of-two divisor | Shift or mask |
| Anything else | Located error |

The operands of `/` and `%` and the base of `**` are context-determined; the exponent is self-determined (11.6.1).

A constant zero divisor is an error. Both arms of a `?:` are built, so an error in the unselected arm counts, as in
`w % (N ? 32 / N : 4)` with `N = 0` (known limit, until the builder takes types from the table).

An `'x` operand in a chain is read as 0 today (known bug).

A function that the inliner cannot build cannot be used in hardware, also not as an operand of `/ % **`; assign it
to a `localparam` first.

A node is constant if everything it depends on is. Inputs, signals and `x` are not. A MUX depends on its selector and
on the selected arm only. Nothing else short-circuits: in `8'd2 ** (1'b1 || s)` the exponent depends on `s`, so it is
not constant.

## Lifetime (13.4.2)

A static function or variable is accepted only if it behaves like an automatic one, since mate does not infer storage.
A static variable with an initializer is an error, in constant calls and in hardware calls.

For hardware calls, whatever their arguments, nothing may be read before it is written in the same call.

A constant call does not check this: every local starts at 0 on each call. That is right for 2-state types
(Table 6-7). For 4-state types IEEE gives x, and mate reads 0 (known bug).

## Assertions

Assertions in a function are skipped in both contexts.
