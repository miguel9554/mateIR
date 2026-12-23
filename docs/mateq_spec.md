# mateq — MateIR query CLI spec (v2)

Dec 10, 2026 · Miguel Perez Andrade. Supersedes the root-level draft
"mateq — MateIR query CLI spec.md" (v1). Implementation plan: docs/scratch/plan_mateq.md.

## Scope and principles

mateq is a deterministic CLI that loads a serialized MateIR and answers questions about what the
IR contains. It reports stored attributes and graph traversals; interpreting them (enables, FSMs,
whether a crossing is safe, bugs) belongs to the caller (an engineer or an agent through the
mateq skill).

**Main interface: Module objects.** Results are expressed in terms of what a Module stores:
instances, ports (inputs/outputs), internal signals, flops (and their q/d), parameters, and the
global clock/reset registries. Every module node has its own DFG node (one per aggregate leaf), so
the DFG nodes are a superset of the observable nodes.

**DFG nodes are visible, not primary.** The DFG is how the structural relation between module nodes
is stored and it is the basis of the combinational logic. mateq shows DFG operators where they are
the answer (expr, the optional node detail of a path) and accepts node:N refs as input, but never
uses a DFG node as the primary name of a design object.

Rules:

1. Every answer is a stored IR attribute or a traversal of the stored graph. Nothing is
   pattern-matched or classified.
2. Annotations the compiler wrote into the IR (synchronizer flops from .cdc.yaml or
   --infer-synchronizers) are reported as stored, with their origin. mateq never adds its own.
3. Path and dependency results are **structural**: a path in the graph, not a claim that it is
   functionally sensitizable. Output carries "kind": "structural".
4. Words like "equivalent", "enable", "safe", "bug" never appear in output. "Identical canonical
   cone" and "differs" do.

## What the IR stores (grounded, format_version 2)

| Object | Stored | Notes |
| --- | --- | --- |
| Module (instance) | module type name, instance_name, external flag, parameters and localparams (name, type, value), children in elaboration order, instance loc (new in v2) | external modules are black boxes: no logic inside |
| Module node (port / internal signal) | name, role (input/output/internal), full Type (kind, width, packed/unpacked dims, is_signed, enum/struct metadata), aggregate leaves, sync_type, one DFG node per leaf | loc = loc of the bound DFG node |
| sync_type | one of sync(clock k, reset set R), async, clock(k), reset(r), static | one value per module node; aggregates carry one merged domain, not one per element |
| Flop | name (generate-qualified, e.g. g_nzb.x), type, reset_value (async reset only), initial_values, clock_domain, reset_domains (0 or 1 async reset in practice), q/d leaves, synchronizer annotation with origin (new in v2), loc (new in v2) | the clock edge is on the clock registry entry |
| Clock registry | id, display_name, edge, source {instance_path, namespace, name}, derived_from (only set from external-module sidecars) | root = follow derived_from; same root = synchronous (domains.h clocksSynchronous) |
| Reset registry | id, display_name, active_edge, source | every registry reset is an async reset; sync resets do not exist in the IR (they are ordinary d-cone logic) |
| DFG node | position index (identity), op, width-only type, inputs, payload (MUX arms with value/mask keys, SLICE bit_indices LSB-first, CONCAT parts MSB-first, CONST bits), optional name, instance_path, loc, debug_id | debug_id is NOT unique after inlining; mateq never uses it as identity |
| lang_metadata | interface ports/instances, port types | shown on inst |

Facts the compiler already enforces, so mateq never has to report them:

- No logic uses a clock or reset signal as data (flop_resolve.cpp check_logic_no_clock_reset).
- Every flop that samples a non-synchronous domain is a declared or inferred synchronizer
  (cdc_check.cpp); everything else fails compilation.

IR invariants mateq relies on (enforced by the compiler from v2, re-validated on load):

- **Distinct nodes:** no two module-node leaves (ports, internal signals, flop q, flop d, at any
  level of the hierarchy) are bound to the same DFG node.
- **Boundary ports:** every port leaf of every non-top, non-external instance is bound to its own
  named SIGNAL node (instance_path = the instance, name = the leaf name). Bindings therefore never
  alias the parent's driver and never point at a node that CSE/constant_fold/vectorize replaced.

## Determinism contract

Same IR bytes, same mateq version, same argv → byte-identical stdout.

- No ambient state: no timestamps, absolute paths, environment-dependent output, or unordered
  container iteration.
- **One total order** used by every list: instances in elaboration order (pre-order over
  submodules as stored), then object kind (inst, port, sig, flop, param, clock, reset, node), then
  local name (byte-wise), then bit index MSB first. Paths are ordered by their sequence of refs
  under the same order.
- Explicit truncation: --limit (default 200) / --offset; a truncated result sets
  "truncated": true and gives "total". No sampling, no summarizing.
- Exit codes: 0 answered (an empty result is an answer); 2 usage error, bad selector, or ref not
  found; 3 IR rejected (unreadable, format_version unsupported, or validation failed).
- IR versioning: mateq accepts IR by format_version only. mate_version is reported, never checked.
  Any IR schema change (including additive ones; the reader rejects unknown keys) bumps
  format_version.

Envelope (every JSON response):

```json
{"schema": "mateq/1",
 "ir": {"sha256": "…", "format_version": 2, "mate_version": "…", "top": "soc_top"},
 "query": {"cmd": "flops", "under": "inst:soc_top.u_dma", "group_by": ["clock", "reset"]},
 "result": [],
 "truncated": false, "total": 0, "limit": 200, "offset": 0}
```

query is the normalized request after defaults, so the caller sees exactly what was answered.
--format text renders the same result for humans; JSON is the contract.

## Refs

Every object in a result carries a ref string that can be passed back as input.

```
inst:soc_top.u_dma.u_fifo                     # instance path: stored instance_names joined by '.'
port:soc_top.u_dma.u_fifo/wr_data             # '/' separates instance path from local name
sig:soc_top.u_dma.u_fifo/full
sig:soc_top.u_dma/g_lane.tmp                  # generate-qualified local names keep their dots
flop:soc_top.u_dma.u_fifo/wr_ptr              # the register
flop:soc_top.u_dma.u_fifo/wr_ptr:q            # its output
flop:soc_top.u_dma.u_fifo/wr_ptr:d            # its input
param:soc_top.u_dma.u_fifo/DEPTH
port:soc_top.u_bus/req.addr                   # aggregate leaf: struct field
sig:soc_top.u_mem/mem[3]                      # aggregate leaf: unpacked index
sig:soc_top.u_fifo/full@[7:4]                 # bit range suffix '@[hi:lo]' or '@[i]'
clock:3   reset:1                             # registry ids
node:42817                                    # DFG node position index (secondary; valid in one IR only)
```

- Aggregate leaf suffixes (.field, [i]) follow the stored aggregate_leaves path. Bit ranges always
  use the @ suffix, so [i] is never ambiguous.
- Globs: * matches within one segment, ** matches any number of instance segments
  (flop:soc_top.**/wr_ptr*).
- Instance path segments are matched against stored instance names. A path that matches more
  than one way is rejected with exit 2.
- Hierarchy resolution ({"up": k} bindings) is internal; callers never see it.
- Domain filter values: sync(clock:k), async, clock, reset, static.

## Attributes returned by show

| Kind | Fields |
| --- | --- |
| inst | module, instance_name, external, parameters, localparams, children, interfaces, loc |
| port | direction, type (width, signedness, dims), domain, leaves, loc |
| sig | type, domain, leaves, loc |
| flop | type, clock (ref, name, edge, root), reset (ref, name, active_edge) or null, reset_value, initial_values, synchronizer ({"origin": "cdc_yaml" \| "inferred"}) or null, loc |
| param | type, value, loc if stored |
| clock | display_name, edge, source, derived_from, root |
| reset | display_name, active_edge, source |
| node | id, op, width, inputs (node ids + bound module refs), payload, name, instance_path, loc, bound_to (module refs bound to it, if any) |

## Path facts

Every path-returning command (paths, seqpaths, depends witness, crossings, reset-crossings,
fanin/fanout --paths) reports per path:

- via: the module nodes on the path, in order (refs). Empty means no module node lies between
  the endpoints.
- has_logic: true when any DFG node strictly between the endpoints has an op other than
  SIGNAL, INPUT, OUTPUT. SLICE and CONCAT count as logic (conservative).
- bits: the bit pairs [from_bit, to_bit] the path connects (see bit precision).
- precision: "bit" or "word-conservative".
- With --nodes: the DFG nodes on the path (id, op).

## Bit precision

Traversals are bit-level by default.

- Exact: SIGNAL, INPUT, OUTPUT, SLICE (bit_indices), CONCAT, BITWISE_*, MUX data arms, shifts
  by a CONST amount.
- Exact prefix rule: ADD, SUB, MUL, UNARY_NEGATE — output bit i depends on operand bits 0..i.
- Whole word: comparisons (EQ, LT…, SLT…), REDUCTION_*, MUX selector (every output bit depends
  on every selector bit), shifts by a variable amount.

A path through any whole-word step reports "precision": "word-conservative". --word runs the
same queries at word level (faster on wide datapaths).

## Command surface

```
mateq <ir.json> <command> [refs…] [options] [--format json|text] [--limit N --offset M]

# objects: stored attributes
tree      [--under INST] [--depth N]
show      REF
find      GLOB [--kind inst|port|sig|flop|param]
flops     [--under INST] [--clock CLK] [--reset RST | --no-reset] [--synchronizers]
          [--group-by clock,reset,inst]
ports     INST [--dir in|out] [--domain D]
signals   INST [--domain D]
params    INST
clocks    [--under INST]                    # registry entries used under INST, with root
resets    [--under INST]
stats     [--under INST] [--group-by inst|module|clock] [--resources]

# traversals: structural, bit-level by default
fanin     REF [--scope INST] [--depth N] [--paths]
fanout    REF [--scope INST] [--include-internal] [--paths]
depends   REF --on REF
paths     FROM TO [--max N]                 # combinational, no flop crossed
seqpaths  FROM TO [--max-flops N] [--max N] # through flops, with flop count per path
common-fanout REF REF…                      # module nodes reachable from all given refs

# domain-indexed traversals: stored domains only
crossings       [--under INST] [--from CLK] [--to CLK]
reset-crossings [--under INST] [--from RST] [--to RST|none]

# rendering
expr      REF [--scope INST] [--depth N] [--format ssa|json]

# graph facts
unused    [--under INST] [--transitive]
const     [--under INST]
comb-io   INST
diff      <other.ir.json> [--under INST] [--what cones|ports|domains|flops]
```

Command semantics:

- **Scope** (fanin, fanout, expr). The fanin leaves of scope S are S's input port leaves plus the
  q of every flop in S's subtree (for the top: top inputs plus all flop q). fanout reports S's
  output ports and the flop d's in S's subtree that REF reaches; --include-internal adds the
  internal module nodes on those paths. --scope defaults to the top. It must name the instance
  containing REF or an ancestor; anything else is exit 2. --depth N counts module nodes, not
  DFG nodes.
- **crossings.** For each destination flop F under --under: the sources in F.d's combinational
  fanin (flop q's and top input ports, with their stored domains) whose domain is not
  synchronous with F's clock (same root per derived_from = synchronous; async counts as a
  crossing; static does not). Each result: from {ref, domain}, to {ref, clock}, bits, via,
  has_logic, to_synchronizer (stored annotation or null), kind. In a compiled IR every
  destination is a synchronizer (the compiler enforces it); mateq does not assume that, it
  reports what is stored.
- **reset-crossings.** Pairs (S, D) of flops where S.q reaches D.d combinationally and S's async
  reset set differs from D's (including D with no reset). Each result: from {ref, reset},
  to {ref, reset}, same_clock (bool, from stored clock domains), bits, via, has_logic, kind.
  The compiler does not check this; it is mateq's only domain query with no compile-time
  counterpart.
- **expr.** SSA rendering of the stored cone of REF, one line per DFG node, cut at the scope's
  fanin leaves. Lines are named by the module node bound to the DFG node when there is one,
  otherwise n<id>. Operators and payloads are printed verbatim (MUX keys show masked bits as ?).
  --format json returns nodes as objects (id, op, width, inputs, payload, name, bound_to, loc).

```
$ mateq soc.ir.json expr flop:soc_top.u_fifo/wr_ptr:d --scope inst:soc_top.u_fifo
leaves:
  wr_ptr:q   flop[3:0]  sync(clock:0)
  rd_ptr:q   flop[3:0]  sync(clock:0)
  push       port[0]    sync(clock:0)
n19   = ADD(wr_ptr:q, 4'h1)
full  = EQ(n19, rd_ptr:q)
n17   = BITWISE_NOT(full)
n18   = BITWISE_AND(push, n17)
wr_ptr:d = MUX(n18) { 1'b1: n19, default: wr_ptr:q }
```

- **unused.** Module nodes (ports, signals, flops) with no path to any flop d or top output.
  --transitive iterates to a fixed point: a flop whose q reaches only unused objects is unused.
- **const.** Module nodes whose stored domain is static.
- **comb-io INST.** (input port bit, output port bit) pairs of INST connected by a combinational
  path inside INST.
- **diff.** Pairs objects between two IRs by ref (never by node id). --what ports|flops|domains
  compares stored attributes. --what cones compares each flop d and output port cone by a
  canonical form: the DAG from the object to its leaves, leaves named by ref, operators by op and
  payload, no commutativity or algebraic normalization. Results: "identical canonical cone" or
  "differs", plus objects present on one side only.
- **stats --resources** replaces mate --analyze's resources.json: per-instance compute-op counts,
  flop counts, per-node fanout.

## Output examples

### flops --group-by clock,reset

```json
{"result": [
  {"clock": {"ref": "clock:0", "name": "clk", "edge": "posedge", "root": "clock:0"},
   "reset": {"ref": "reset:0", "name": "rst_n", "active_edge": "negedge"},
   "flops": [
     {"ref": "flop:soc_top.u_fifo/rd_ptr", "width": 4, "reset_value": "4'h0", "synchronizer": null, "loc": "fifo.sv:41"},
     {"ref": "flop:soc_top.u_fifo/wr_ptr", "width": 4, "reset_value": "4'h0", "synchronizer": null, "loc": "fifo.sv:37"}]},
  {"clock": {"ref": "clock:0", "name": "clk", "edge": "posedge", "root": "clock:0"},
   "reset": null,
   "flops": [
     {"ref": "flop:soc_top.u_fifo/mem_q", "width": 32, "reset_value": null, "synchronizer": null, "loc": "fifo.sv:52"}]}]}
```

### crossings

```json
{"result": [
  {"from": {"ref": "flop:soc_top.u_a/req:q", "domain": "sync(clock:0)"},
   "to": {"ref": "flop:soc_top.u_b/req_s0:d", "clock": "clock:2"},
   "bits": [[0, 0]], "via": ["port:soc_top.u_b/req_in"], "has_logic": false,
   "precision": "bit",
   "to_synchronizer": {"origin": "cdc_yaml"},
   "kind": "structural"}]}
```

### reset-crossings

```json
{"result": [
  {"from": {"ref": "flop:soc_top.u_a/a:q", "reset": "reset:0"},
   "to": {"ref": "flop:soc_top.u_b/b:d", "reset": "reset:1"},
   "same_clock": true, "bits": [[0, 0]], "via": [], "has_logic": false,
   "precision": "bit", "kind": "structural"}]}
```

### depends

```json
{"result": {"depends": true,
  "witness": {"from": "port:soc_top/cfg_mode@[1]", "to": "port:soc_top/irq",
              "via": ["sig:soc_top.u_irq/mask"], "has_logic": true, "precision": "bit"},
  "crosses_flops": 0, "kind": "structural"}}
```

## Questions answerable by composition

| Pain point | Question | Commands | Judgment left to the caller |
| --- | --- | --- | --- |
| CDC review | Which sources reach each synchronizer, and is there logic before it? | crossings, then expr on each to | Is each crossing safe? |
| Multi-bit CDC | Do separately synchronized bits meet again downstream? | crossings, then common-fanout on the destinations | Is the reconvergence a problem? |
| RDC | Which flops on one async reset feed flops on another or on none? | reset-crossings | Is the reset ordering safe? |
| X propagation | Which flops have no reset, and what do they reach? | flops --no-reset, then fanout | Does it matter after reset? |
| Understanding a register | What exactly drives this flop's d? | expr flop:X:d | What the logic means |
| Spec to RTL review | Is this output fed directly by a flop? Comb path from A to B? | fanin --depth 1, depends, comb-io | Does it match the spec? |
| Integration loops | Which inputs reach which outputs combinationally, per block? | comb-io on each block | Will composing them loop? |
| Scoreboard latency | How many flops on the paths from req_valid to rsp_valid? | seqpaths | Which path is the real latency? |
| Formal setup | Which inputs and flops are in the cone of an assertion's signals? | fanin | What to constrain |
| Impact analysis | What does this config register reach? | fanout | Which features change |
| Dead logic | What reaches no flop or top output? What is constant? | unused, const | Remove or keep? |
| Refactor review | Which flop d cones or ports differ between two revisions? | diff --what cones | Is the change intended? |
| Block overview | Hierarchy, flop counts per domain, ports and domains | tree, stats --group-by clock, ports | None |

## Relation to existing consumers

- mate --analyze (src/consumers/static_analysis) is removed; its report maps to stats, clocks,
  resets, and stats --resources; --debug-node-deps / --debug-node-paths map to fanin and paths.
- tools/hierarchy_inspect.py is retired; every command it has (tree, module, flops, inputs,
  outputs, signals, find, clocks, stats, interfaces) has a mateq equivalent.
- tools/dfg_inspect.py and tools/dfg_diff.py stay: they debug compiler passes on per-pass DFG
  dumps, a different input and audience.

## Engine

A separate C++ executable mateq, linked against the mate-mateir library, loading the IR with
readMateIRJson in format-version-only mode so all IR validators are reused. No Python
reimplementation of binding resolution.

## Skill layer

skills/mateq/SKILL.md, a thin file with no logic. It replaces skills/static-analysis and
skills/read-hierarchy. Contents:

1. How to get an IR: the per-test work/static IR target, or mate --emit-ir <out.json> with the
   frontend flags of the build.
2. The ref grammar and the envelope, one example each.
3. The structural rule: report paths as structural facts; never state that a path is
   functionally active, a crossing is safe, or two cones are equivalent.
4. Recipes as command chains from the composition table: CDC review, RDC review, explain a
   register, refactor review, block overview.
5. Citing: quote loc from results and read the RTL lines before describing intent.

An MCP wrapper may come later as a thin layer over the same CLI. It adds no queries.

## Resolved decisions (v1 open items)

- Scope resolution after inlining: solved in the compiler by the boundary-port SIGNAL invariant.
- Bit precision: bit-level by default, --word opt-out, precision labelled per path.
- Derived clocks in crossings: same rule as the compiler (clocksSynchronous / shared root).
- IR schema stability: format_version only; any schema change bumps it.
- Engine location: separate C++ binary over mate-mateir.
- Node identity across IRs: diff pairs by ref; node ids are valid within one IR only.
- unused: direct definition by default, --transitive for the fixed point.
- Dropped from v1: domain-fanout (compiler rejects clocks/resets used as data), sync resets
  (not represented in the IR).

## Open

- Per-element domains for aggregates are not stored (one merged sync_type per module node).
  mateq reports the stored value; a per-leaf domain would need an IR change.
- Generate-scope instances: confirm how generated instance names are stored (instance_name with
  dots or brackets) and that '.'-joined instance paths stay unambiguous on real designs
  (ibex_top, axi_spi_slave).
