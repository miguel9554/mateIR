# Immediate TODOs

* SV frontend
    * Full pass of taxi testcases
    * Run actual programs on IBEX
    * Improve word operators "spilling" into bit level ops
        * Part select can maybe be remerged?
        * See the `taxi_apb_ram.sv` example
        * Claude mentioned something similar _may_ be happening in APB GPIO
    * Run sv tests?
* IR
    * Internally generated clock/reset
        * This creates more complexity regarding CDC
        * We have to handle "families" of clocks
        * Clock MUX is particularly challenging
    * Variable clock and reset domains
        * Clock MUX is the simplest case
        * Mux between same and different domains
    * Power domains
    * "External" modules: physical cells, RAM macros, etc
    * Z values
    * Evaluate removal of structs and use sidecar for them
        * This means removing from DFG, I think they are?
* Agents
    * Implement skill to inspect via static result
    * Wave DB probe
* Simulator
    * Define probing mechanism
        * FST probing
        * do FST
        * Then cleanup VCD to generate flat
        * Then do comparison to validate observability
    * Runtime performance
        * Can probably explore graph partitioning
    * Implement https://github.com/muzafferkal/wzv
    * Define "force" and introspection methods?
        * Should support the standard ones?
    * Clock domain crossing semantics
        * Simulate scenario of 2F sync to observe random delay
* VHDL frontend
    * Create some basic FE?
    * Can probably create a sub-IR for "behavioral event-style language"
* Synthesis
    * Connect to yosys?

# Arch/high level TODOs

## Operations and operators

We should have operators "parametrizable" by type. Currently everything is
custom made.

For example: the slicing operation, or static/dynamic indexing, part select.
They are made particularly for: packed/unpacked array, struct, integer, etc

## True Word level netlist

Analyze if the DFG is true word level or if we have structs enums and so on
spilling

## Simulator performance

Currently we are _flattening_ the DFG into a _linear_ structure with a
topo-sort. I think we can get _much_ more perfomance by
* Exploiting the "parallel" nature of the graph. Graph partitioning?
* Avoiding recomputing _all_ nodes on each iteration
    * Specially true since update events come one at a time.
* Doing more optimization passes?

## Constant folding: skipped bit-width-dependent optimizations

The constant folding pass (`src/passes/constant_fold.cpp`) skips the following
optimizations because bit-width information is not yet available in the DFG:

* **Reduction ops on 1-bit signals**: `REDUCTION_AND(1-bit x) → x`,
  `REDUCTION_OR(1-bit x) → x`, `REDUCTION_XOR(1-bit x) → x`,
  `REDUCTION_NAND(1-bit x) → ~x`, `REDUCTION_NOR(1-bit x) → ~x`,
  `REDUCTION_XNOR(1-bit x) → ~x`.
* **Shift amount range validation**: `SHL`/`ASR` with shift amount ≥ bit-width
  should be flagged or clamped. Currently only constant-folds when both
  operands are constant.
* **Constant masking/sign-extension**: Folded constants are stored as raw
  `int64_t` without truncation to the signal's actual bit-width.

These should be revisited once the DFG carries proper type/width annotations.

## More normalization + constant folding simplification

We have just 4 rules, are missing much more.
Many that are in constant folding (x+0, x\*1, etc) are actually *normalization*.
Should move them from constant folding, that pass should just be an eval of pure
constant nodes.
