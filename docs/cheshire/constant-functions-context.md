# Constant functions: context

Background for the agent that will work on this with the user. It describes the problem, not a solution: scope and design are
still open, and the user wants to decide them together with you. Nothing is implemented.

## Goal

mate (SystemVerilog to MateIR) must compile the Cheshire SoC (`chs_top`) so that its clock domains can be analyzed with `mateq`.
All of Cheshire now gets through extraction. Elaboration stops at the first constant computed by a user function
(`flat/0179_obi_pkg.sv:106:43`):

```systemverilog
localparam obi_cfg_t ObiDefaultConfig = obi_default_cfg(32, 32, 1, ObiMinimalOptionalConfig);
```
```
Unsupported aggregate package constant expression: InvocationExpression
```

Cheshire computes most of its configuration this way, so there is no getting past it with a local workaround in mate. What comes
after it in elaboration is unknown: mate has never got further.

## What Cheshire uses

Read from the sources, not a complete inventory, and not filtered by what `chs_top` really instantiates:

| Kind | Example | What the body does |
|---|---|---|
| Single return | `cf_math_pkg::idx_width` (very common, in parameter defaults and type dimensions) | `return` of an expression with `$clog2` |
| Returns a struct | `obi_default_cfg`, `mux_grow_cfg` (`obi_pkg`) | assigns a pattern to the function name |
| Loops, calls | `fpnew_pkg::max_fp_width`, `super_format` | `for`, `if`, calls to other functions, enum casts, member writes |
| Builds address maps | `gen_axi_in`, `gen_axi_out`, `gen_reg_out` (`cheshire_pkg`) | locals with initializers, `i++`, writes to `ret.map[r]`, positional patterns, loop bounds from the argument |
| Edits a large config | `gen_cva6_cfg` (`cheshire_pkg`), `build_config_pkg::build_config` (about 200 lines) | copies a struct constant, then assigns dozens of members |
| `case` with returns | `gen_cva6_id_map` (`cheshire_pkg`) | `case` with a `return` of nested patterns in each arm, an unpacked local array |

```systemverilog
function automatic axi_in_t gen_axi_in(cheshire_cfg_t cfg);
  axi_in_t ret = '{default: '0};
  int unsigned i = 0;
  for (int j = 0; j < cfg.NumCores; j++) begin ret.cores[i] = i; i++; end
  ret.dbg = i;
  if (cfg.Dma)        begin i++; ret.dma   = i; end
  ...
  return ret;
endfunction
```

The results are used as package constants, localparams, parameter defaults and overrides, type dimensions and generate conditions, so
a wrong value silently changes the hardware that gets built.

## What mate does today

Paths are under `src/frontends/systemverilog/elaboration/`.

- **Constants** are computed by `constant_eval.cpp`, directly on the syntax tree: `ConstEvaluator` for integral values and
  `evaluateConstantValue` for structs and arrays. It evaluates expressions only; it has no statements, local variables or assignments.
  The only calls it accepts are `$clog2` and `$bits`. Any user function is an error, also one returning a plain integer:

  ```cpp
  if (invocation.left->kind != SyntaxKind::SystemName) {
      throwUnsupported("Only $clog2 is supported in constant system-function calls", loc(expr));
  ```
- **Functions in hardware code** are supported, by a separate path: `inlineSubroutineCall` (`elaboration.cpp`) inlines the body into
  the DFG. It handles statements, locals, loops and returns, but it produces DFG nodes and needs a module being elaborated, while
  constants are needed before that (package constants, parameters, types).
  The existing test `iface_instantiated_function_param_fail` expects this error. Changing its expected result needs the user's approval.
- **Function declarations** are already collected: the `functions` map of each package (`elaboration_internal.h`), and
  `lookupSubroutine` for calls in modules.
- **Names** depend on position: an import or declaration after the use does not count, and a function body sees the names of the place
  where it is declared, not where it is called. See `package-imports-design.md`.

## Constraints

- mate owns SystemVerilog semantics over the syntax tree. slang's elaborated tree or constant evaluator is not an option.
- Never fail silently: an unsupported construct is an error with file and line.
- The standard's rules for constant functions are in IEEE 1800-2023, 13.4.3.
- Verilator sometimes deviates from the standard, so the DPI comparison alone does not prove a constant right.

## Where things are

- Branch `cheshire-finish`, worktree `.claude/worktrees/cheshire-finish`. Local only: never push, and no co-author lines in commits.
- `HANDOFF.md`, next to this file: overall state, approved scopes, test and commit rules, known issues, and how to run the Cheshire
  compile. The flattened Cheshire sources are on the build server, workspace `cheshire-finish-49c9f2ab`, `build/cheshire-probe/flat/`.
- Before reaching the error above, the Cheshire run stops at `tc_clk_delay`, which is declared external but has no source. That is a
  problem in the probe setup (`probe/sidecars/`), not in mate, and is not fixed yet. It was bypassed with a stub module.
