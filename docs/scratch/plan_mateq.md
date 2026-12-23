# Plan: mateq — MateIR query CLI

Status: DONE (2026-12-11). Base commit 3d43935; final commit 107f2e3.
Spec: docs/mateq_spec.md (v2, authoritative). The root-level "mateq — MateIR query CLI spec.md" is
the superseded v1 draft; do not implement from it.

## Goal

1. Make the IR exact enough to query: every module boundary port gets its own SIGNAL node, and the
   IR stores synchronizer annotations, flop locs and instance locs (format_version 2).
2. Add mateq, a deterministic C++ query CLI over MateIR (docs/mateq_spec.md).
3. Replace mate --analyze and tools/hierarchy_inspect.py with it.

## Decisions (user, 2026-12-10)

- The main interface is Module objects (ports, internal signals, flops, instances, params,
  clock/reset registries). DFG nodes may appear (expr, --nodes, node:N input) but never as the
  primary name of a design object. Don't overcomplicate hiding them.
- Every module boundary port (inputs and outputs) of an inlined child gets its own named
  SIGNAL node.
- Synchronizer info (with origin) goes into the IR.
- Refs use '/' between instance path and local name.
- Bit-level traversal by default, labelled precision; --word opt-out.
- mateq loads by format_version only; mate_version is informational.
- "has_logic" on a path: any DFG node strictly between the endpoints whose op is not
  SIGNAL/INPUT/OUTPUT. SLICE and CONCAT count as logic (conservative).
- Sync resets do not exist in the IR; dropped. domain-fanout dropped (compiler already rejects
  clocks/resets used as data). reset-crossings kept.
- unused: direct by default, --transitive for the fixed point.

- Confirmed (user, 2026-12-10): separate C++ binary mateq linked against mate-mateir (not
  mate --query, not Python); mateq replaces --analyze and hierarchy_inspect.py; dfg_inspect.py
  and dfg_diff.py stay.

## Rules for every step

- Heavy runs (build, regression, fuzz, perf, dfg_diff) go to the build server via
  scripts/remote.sh; long ones as jobs: scripts/remote.sh --job <name> <cmd>, then ONE
  scripts/remote.sh --wait <name>. Exact verification commands: skills/verify-change/SKILL.md.
- Build: scripts/remote.sh scripts/docker-run.sh make dev → build/dev/mate (build/mate is
  stale). Touch edited .cpp files inside the job (rsync keeps mtimes; docker clock skew).
- Regression: scripts/remote.sh --job reg scripts/docker-run.sh python3 tests/regression.py.
  PASS = "PASS: 100% match" sentinel. Must stay fully green. An unrelated failure: stop and
  report, don't fix.
- No sanitized builds or regressions.
- Perf gate: scripts/perf_ibex.sh on the server, median within 10% of the baseline in
  docs/scratch/plan_frontend_semantics.md Rules (server 21.79 s → ≤ 24.0 s).
- Never fail silently: throw CompilerError on bad states (missing binding, unknown flop name,
  ambiguous ref).
- Do not read slang sources. Iterate Module data structures and bindings, not DFG maps, when
  enumerating ports, signals and flops (CLAUDE.md).
- Each step: edit → git diff --stat → reviewer acceptance check (brief + acceptance command) →
  commit. Commit messages carry no Co-Authored-By line. Never push.
- Step labels: FIX = intended behaviour change, list what changes; NEW = new code only.

## Status

- [x] Step 1 — boundary-port SIGNAL nodes + distinct-node invariant (FIX: IR shape) — 1b02a30
- [x] Step 2 — IR v2: synchronizer, flop loc, instance loc, lenient reader (FIX: IR schema) — c8dbb37
- [x] Gate A — regression, IR roundtrip, fuzz, perf_ibex, dfg_diff (targeted) — PASS 2026-12-10
- [x] Step 3 — mateq core: binary, loader, refs, envelope, object commands, test harness, fixture test (NEW) — f39df15
- [x] Step 4 — traversals: fanin, fanout, depends, paths, seqpaths, common-fanout (NEW) — 4ae1848
- [x] Step 5 — crossings, reset-crossings, expr, unused, const, comb-io, diff, stats --resources (NEW) — b0168f8
  (Opus review fixes applied: --max overrun in crossings/reset-crossings, expr-only node renumbering in
  check_mateq.py, diff lists every object with status and has no --all flag. The fixes passed check_mateq (185) on the
  server; reviewer acceptance pass on them: accept (2026-12-11). apb_gpio crossings has_logic is
  true (clock-enable hold mux before r_gpio_sync0), so the plan's "has_logic: false" expectation was wrong.)
- [x] Step 6 — remove --analyze, retire hierarchy_inspect.py, skills and docs (FIX: CLI) — 107f2e3
  (work/static target renamed analyze -> stats; 3 stale static Makefiles made symlinks to common/static.mk;
  untracked skills/static-analysis moved to build/retired/skills-static-analysis, not deleted;
  src/mateir/debug.h DebugNodePathSpec now unused, left in place.)
- [x] Gate B — regression + mateq goldens + determinism — PASS 2026-12-11 (job gateB, tree 107f2e3: regression 428/428 incl. mateq_check; check_mateq 185 cases incl. determinism rerun)

Record findings, deviations and commit hashes under each step below as work proceeds.

---

## Step 1 — boundary-port SIGNAL nodes (FIX: IR shape, simulation unchanged)

**Goal.** After dfg_inline, every port leaf of every non-top, non-external instance is bound to its
own named SIGNAL node: instance_path = that instance's path, name = the port leaf name,
type = the leaf's DFG width type, driven by exactly one input. No two module-node leaves anywhere in
the hierarchy share a DFG node.

**Why.** Today a child input leaf is rewritten to the parent's driver node
(dfg_inline.cpp:~55-86), so port:top.u.a aliases the parent net. Later cse, constant_fold and
vectorize replace unnamed nodes through DFG::redirectConsumers (dfg.h:890), which never updates
Module bindings, so a binding can be left on a live node nobody reads. SIGNAL nodes are never
merged or folded (cse.cpp:59, constant_fold.cpp:134), so they make bindings exact.

**Files.** src/frontends/systemverilog/passes/dfg_inline.cpp, src/mateir/dfg.h (builder API only
if needed), src/mateir/module.{h,cpp} or the IR validators (invariant check),
src/mateir/ir_json.cpp (call the validator on load).

**Facts (from analysis, verify while implementing).**
- Inputs, today: for each connected input of a non-external child, every sub node's use of
  subInputNode is replaced by driver, and the binding leaf (and aggregate_leaves leaf) is set to
  driver.node; fixDescendants (:71-86) repeats this for grandchildren.
- Change for inputs: create sub->dfg->signal("", leafName) before Step 3's instance_path
  prefixing (:107-113 prefixes every sub node with instanceName, so "" becomes the child path).
  Copy the type from the sub INPUT node. connectDriver(sig, driver). Replace subInputNode uses
  with sig, and set the binding leaf (and aggregate leaf) to sig. Grandchild port SIGNALs already
  live in sub->dfg, so check whether fixDescendants is still needed and remove it if not.
- Outputs, today: the child output leaf stays the child's own OUTPUT node, and the parent
  placeholder's consumers are redirected to it (:92-101). It is not adopted into the parent's
  outputs map.
- Change for outputs: bind the output leaf to a SIGNAL node instead. Create a SIGNAL with the same
  name, instance_path and type, driven by the OUTPUT node's driver. Redirect the placeholder's
  consumers to the SIGNAL and set the binding leaf to it. Leave the old OUTPUT unbound so DCE
  removes it (check that the sub outputs map no longer roots it after inlining). If removing the
  child OUTPUT breaks something, record it and bring options; don't work around it.
- Excluded: external children (:41-49, direction-reversed nodes), unconnected inputs (no
  driver; validateStrictLiveDFG at dfg.h:1346 throws on driverless SIGNALs, so they get no
  SIGNAL), and the top module's own ports.
- Matchers that must keep working:
  - global_domain_resolve.cpp:100-131 transparentAliasStep and its twin
    clock_reset_demands.cpp:49-80. Inside the child path the walk now takes the
    next = source->name branch, so the SIGNAL's name must equal the module input name that
    findInputNode resolves. This is verified for scalars only; check aggregate/struct ports
    (tests dpi_comb_struct_port, ibex).
  - flop_resolve.cpp nodeForTrigger/triggerSelects/isClockResetAlias/check_logic_no_clock_reset
    walk SIGNAL/OUTPUT chains.
  - sync_domain_propagate isIdentityOp includes SIGNAL.
  - DPI sinkDriver and runtime_metadata walk SIGNAL with count==1.
- Invariant validator (new, throws CompilerError naming both module-node refs): walk the
  hierarchy and collect every leaf of inputs, outputs, internal nodes, flop q and flop d. Fail on
  any DFG node bound twice. For each non-top, non-external instance, fail on any port leaf that
  is not a named SIGNAL with the instance's path and the leaf name. Run it at the end of the
  pipeline (before the IR is written) and in readMateIRJson's validateLoaded.
- DPI cost: a SIGNAL is a const local copy in codegen (dpi_codegen.cpp:3163/3495, cost 1).
  With observables on, each child port gets its own storage slot and store (runtime_metadata
  collectModuleMetadata/assignStorageSlot), where today it shares the driver's slot. Measure
  it at Gate A. If perf exceeds the gate, stop and bring options (e.g. codegen aliasing of
  single-driver SIGNALs). Don't optimize preemptively.

**Acceptance.**
- Build on the server.
- tests/dpi_comb_struct_port, tests/ibex_core and tests/axi_spi_slave: make simulate DPI=1 PASS.
- A python check over their mateir.json: every non-top port leaf is a SIGNAL node; no node index
  is bound twice.
- The validator throws when a binding is deliberately duplicated in a scratch copy of an IR,
  loaded with mate --ir.
- Full regression is deferred to Gate A.

**Findings (2026-12-10).**
- Done as designed; fixDescendants removed. Validator: validateBoundLeafInvariants
  (src/mateir/module.{h,cpp}), run at pipeline end and in readMateIRJson.
- Child outputs not listed in output_bindings (unconnected in the parent, e.g. ibex
  u_mepc_csr.rd_error_o) also get a SIGNAL: every output leaf of a non-external child does.
- A flop-driven child output has no driver at inline time; its SIGNAL is left driverless and
  flop_resolve (flop_resolve.cpp:~556) drives it through the binding. A never-assigned child
  output still fails validateStrictLiveDFG, as at HEAD (no X fallback).
- Unconnected child inputs (port omitted) keep the child INPUT node as their leaf; the validator
  accepts an INPUT there with matching instance_path/name. Same behaviour as HEAD (frontend accepts,
  DPI codegen rejects with an internal-looking error). Possible later improvement: an elaboration
  error for omitted non-external input ports (user decision).
- Struct/clock-in-struct ports: dpi_comb_struct_port has no children; boundary structs covered by
  external_struct_ports, dfg_inline_struct_dq_port, ibex_core (all PASS). Clock/reset carried in a
  struct port was already unsupported at HEAD (same error).
- Side note: when dfg_inline throws midway, the pass-dump renderer (dfg.cpp:~409) fails with
  map::at and hides the real message (not fixed, out of scope).
- Acceptance: make dev; axi_spi_slave, dpi_comb_struct_port, ibex_core, external_struct_ports,
  dfg_inline_struct_dq_port PASS DPI=1; build/snippets/check_ports.py OK; duplicated binding
  rejected on --ir load. Opus full review: approve.

## Step 2 — IR format_version 2 (FIX: IR schema)

**Goal.** Store per flop the synchronizer annotation with its origin and a source loc, and store
the instance loc per module instance. Add a reader mode that checks format_version but not
mate_version.

**Files.** src/mateir/module.h, src/mateir/ir_json.{h,cpp},
src/frontends/systemverilog/systemverilog_pipeline.cpp,
src/frontends/systemverilog/elaboration/{generate_elaboration.cpp,elaboration.cpp,hierarchy_elaboration.cpp},
the unresolved-flop struct (unresolved.h:61-76), tools/hierarchy_inspect.py (version constant only),
tests/check_ir_roundtrip.py (only if it needs to know the version).

**Design.**
- FlopInfo gains std::optional<SourceLoc> loc and std::optional<SynchronizerOrigin> synchronizer,
  with enum class SynchronizerOrigin { CdcYaml, Inferred }.
- Module gains std::optional<SourceLoc> instance_loc (null for the top).
- Flop loc:
  - generate_elaboration.cpp:~347 already has decl and calls resolveSourceLoc nearby.
  - elaboration.cpp:~4568 (addResolvedFlop from unresolved.flops) has no loc. Add a loc field to
    the unresolved signal struct where unresolved flops are created, and plumb it through.
  - After elaboration, every non-external flop must have a loc. Throw otherwise.
- Instance loc: set the child Module's instance_loc where ModuleInstanceBinding::loc is set
  (hierarchy_elaboration.cpp:~1232). instance_bindings is cleared by dfg_inline (:~198), so the
  binding alone is not enough.
- Synchronizers:
  - Origin is the mode. The pipeline runs loadCdcAnnotations with the cdc.yaml paths, or with
    none under --infer-synchronizers (systemverilog_pipeline.cpp:~403). cdc_check.cpp's
    inferSynchronizer inserts into moduleFacts.cdc.synchronizer_flops.
  - After domains_propagate_and_check and before writeMateIRJson (:~493), walk the hierarchy with
    InstancePath. Look up FrontendDomainFacts::modules[{path, module.name}].cdc.synchronizer_flops
    and set flop.synchronizer on the matching FlopInfo by name; names are generate-qualified.
  - Throw if a name matches no flop.
  - Annotate the MateIR object itself, so --emit-ir (main.cpp:375-378, which writes the returned
    MateIR) carries it too.
- JSON:
  - Flop keys "loc" (null or loc object) and "synchronizer" (null or {"origin": "cdc_yaml" |
    "inferred"}). Module key "instance_loc" (null or loc object).
  - Always write them so the round trip stays byte-identical (check_ir_roundtrip.py does
    filecmp).
  - Add them to checkKeys: the flop reader at :1176, the module key list at :1219.
- Version: kMateIRFormatVersion = 2 (ir_json.h:41) and update the header comment.
  tools/hierarchy_inspect.py IR_FORMAT_VERSION = 2 (it is retired in Step 6).
- Lenient reader: readMateIRJson(std::istream&, const MateIRReadOptions&) with
  check_mate_version = true by default. The current overload keeps its behaviour. The version
  gate is at ir_json.cpp:~1265-1274. All validators still run in lenient mode.

**Acceptance.**
- Build.
- tests/apb_gpio IR: flop meta has synchronizer.origin "cdc_yaml".
- A test built with --infer-synchronizers that infers one (grep cdc_infer: in a test's mate.log
  to find it) has "inferred".
- ibex_top and axi_spi_slave IRs: every flop has a non-null loc, and every non-top module has a
  non-null instance_loc.
- mate --ir on a v2 file whose mate_version was edited is still rejected (default mode).

**Findings (2026-12-10).**
- Unresolved flops: UnresolvedSignal gained a declarator pointer (not a loc field); FlopInfo.loc is
  resolved from it in elaboration.cpp. flop_resolve copies FlopInfo per leaf, so loc survives splits.
- requireFlopLocs runs before and after the pipeline; annotateSynchronizers throws on a name matching
  no flop and on a facts entry with synchronizers that the hierarchy walk never visited.
- --infer-synchronizers and cdc.yaml are exclusive per run, so origin = run mode.
- No regression test runs --infer-synchronizers; "inferred" was checked by running mate on apb_gpio
  with --infer-synchronizers directly.
- The lenient reader (check_mate_version=false) has no caller until mateq (Step 3).
- ibex_top "no PASS line" was a misread: the sentinel follows IBEX_HALT with an ANSI prefix
  (ref 3d43935, 1b02a30 and Step 2 all PASS).
- Acceptance: apb_gpio meta cdc_yaml; ibex_top 133 flops / axi_spi_slave 53 flops all with loc, all
  non-top instances with instance_loc; edited mate_version rejected; roundtrip identical
  (apb_gpio, axi_spi_slave, ibex_top); apb_gpio/axi_spi_slave/ibex_core PASS. Opus review: accept.

## Gate A (after Steps 1-2)

All three as server jobs:
- Full regression (includes IR roundtrip and lang-metadata checks).
- tools/fuzz/check.py against the refs. The seed set must not leave PASS.
- scripts/perf_ibex.sh, within 10% (≤ 24.0 s).

Also run tools/dfg_diff.py --tests ibex_core,axi_spi_slave,dpi_comb_struct_port against HEAD
before Step 1 (build the ref with scripts/ref_build.sh). Expected: added SIGNAL nodes at child
ports from 01_dfg_inline on, and the IR keys from Step 2. Anything else is a finding to report.

Record perf numbers here.

**Gate A results (2026-12-10, tree c8dbb37).**
- Regression 427/427 PASS (job gateA). Fuzz: 0 seeds left PASS (all 57/100, restricted 100/100,
  same as refs).
- dfg_diff vs 3d43935 (ibex_core, axi_spi_slave, dpi_comb_struct_port): passes 01-11 differ only by
  SIGNAL count (ibex +689, axi +187; dpi_comb_struct_port has no children, identical DFG). From
  12_dce: OUTPUT drops (old child OUTPUTs removed), plus small logic deltas explained by CSE not
  merging across the new port SIGNALs: ibex +7 nodes (SLICE x4, BITWISE_NOT, BITWISE_OR, EQ; each a
  structural twin of a parent node, e.g. cs_registers_i boot_addr_i slices); axi SLICE -1 (an orphan
  duplicate slice that HEAD kept as a bound root). Flops, domains, registries, module nodes identical.
  axi loc_files gains spi_slave_dc_fifo.sv (new flop/instance locs). No semantic change found.
- Perf (job gateA_perf, load 1.98 at start): runs 16.45 / 16.65 / 16.56 s, median 16.56 s ≤ 24.0 s. PASS.
  (Faster than the 21.79 s baseline in docs/scratch/plan_frontend_semantics.md, which predates the DPI speedups.)

## Step 3 — mateq core (NEW)

**Goal.** A build/dev/mateq binary. It loads an IR (lenient mode), builds the object index,
parses refs, prints the envelope, implements the object commands, and has a golden-test harness
in regression.

**Files.**
- New: src/tools/mateq/ (main.cpp, index.{h,cpp}, refs.{h,cpp}, output.{h,cpp},
  commands_objects.cpp, sha256.{h,cpp}).
- CMakeLists.txt: add an executable linked to mate-mateir with mate_configure_project_target.
  nlohmann is PRIVATE to mate-mateir (CMakeLists.txt:189), so add its include dir
  (external/nlohmann) to mateq explicitly, and use nlohmann::ordered_json.
- New: tests/check_mateq.py, tests/mateq/cases.json, tests/mateq/golden/, and the fixture test
  tests/mateq_domains/.
- Wiring in tests/regression.py, next to the IR roundtrip check.

**Design.**
- Index:
  - One pre-order walk of the hierarchy. Per instance: its path, its Module, and its resolved DFG
    (follow {"up": k} by walking up the stack; after inlining all nodes live in the top DFG).
  - Per module node, flop q/d and param: ref → leaves → DFG node.
  - Per DFG node: bound_to → refs.
  - The invariant from Step 1 makes bound_to at most one module leaf.
- Total order as in the spec. Never iterate unordered containers for output.
- Refs:
  - Grammar per the spec: kinds inst/port/sig/flop/param/clock/reset/node, '/' separator, :q/:d,
    aggregate leaf suffixes from stored aggregate_leaves paths, '@[hi:lo]' bit ranges, '*' and
    '**' globs.
  - Instance segments are matched against stored instance names. An ambiguous match is exit 2.
- Output:
  - The envelope with "query" normalized after defaults. sha256 of the raw IR bytes, using a small
    in-tree SHA-256 (no new dependency).
  - --limit/--offset with truncated/total.
  - --format text is a straightforward rendering of the same result.
- Exit codes: 0 answered; 2 usage, bad selector or ref not found; 3 IR rejected (catch
  CompilerError from the reader).
- Commands: tree, show, find, flops (--group-by, --synchronizers, --no-reset), ports, signals,
  params, clocks (with root via derived_from), resets, stats (counts only; --resources comes in
  Step 5).
- Fixture test tests/mateq_domains/: use the add-testcase and testcase-rules skills. It must be a
  normal PASS DPI test. RTL contents:
  - two clocks
  - two async resets
  - a child module with a generate block and a struct port
  - a 2-flop synchronizer declared in .cdc.yaml, with logic (an AND) before the first stage
  - a flop on reset A feeding a flop on reset B on the same clock (RDC)
  - a flop with no reset
  - an unused internal signal
  - a constant internal signal
- Golden harness:
  - check_mateq.py builds each case's IR through the test's work/static IR target (see
    tests/common/static.mk), runs build/dev/mateq, and compares to the golden.
  - It runs every case twice and byte-compares (determinism).
  - --update rewrites goldens.
  - Cases cover tests/mateq_domains, tests/apb_gpio and tests/axi_spi_slave. Keep ibex_top to
    stats and tree only, so goldens stay small.
  - Goldens are hand-checked against the RTL before they are committed; record that in this file.

**Acceptance.**
- Build.
- python tests/check_mateq.py passes, including the determinism rerun.
- A bad ref gives exit 2. A truncated or corrupted IR gives exit 3.
- tree/flops/ports/clocks on ibex_top match tools/hierarchy_inspect.py's information: same
  instances, flop counts, port names and domains.

**Findings (2026-12-10, commit f39df15).**
- Built as 3a (binary), 3b (fixture), 3c (harness). 74 golden cases (mateq_domains 59, apb_gpio 4,
  axi_spi_slave 3, ibex_top 2 + error cases); goldens normalize sha256, mate_version and DFG node ids;
  golden file = "exit=N" line + stdout. regression.py runs check_mateq once (step mateq_check) before
  the test pool, only for cases whose test is selected; it builds IRs from work/static itself.
- Hand-checked against RTL: mateq_domains and apb_gpio goldens (flops, clocks/resets, synchronizer,
  ports, domains). axi_spi_slave/ibex_top goldens checked only for determinism + parity with
  hierarchy_inspect.py (tree paths, per-instance flop/port/signal counts, domains: identical).
- Domain rendering: sync(clock:K) | sync(clock:K,reset:A+B) | clock(clock:K) | reset(reset:K) |
  async | static. --domain also accepts plain clock/reset/sync.
- Port/sig loc = first bound DFG node's loc (top ports null). Params store no loc.
- Spec "Open" item: generate-scope instances are stored as one instance_name with dots/brackets
  (ibex_top: gen_regfile_ff.register_file_i, gen_rams.gen_rams_inner[0]....). Paths are unique on
  ibex_top/axi_spi_slave/apb_gpio; refs resolve by full-path lookup; '*' stays within a dot segment,
  '**' crosses.
- clocks/resets results carry per-entry flops/nodes counts (nodes depends on DFG shape).
- Fix during review: truncated = end < total (was page size vs total).
- fixture: unused_sig is kept as a module node (sync domain, its logic DCE'd); const_sig is static.

## Step 4 — traversals (NEW)

**Goal.** fanin, fanout, depends, paths, seqpaths, common-fanout, as defined in the spec.

**Design.**
- Bit-level engine over the DFG, using the rules in the spec's "Bit precision" section:
  - Exact: SIGNAL/INPUT/OUTPUT/SLICE/CONCAT/BITWISE_*/MUX data/CONST-amount shifts.
  - Prefix: ADD/SUB/MUL/UNARY_NEGATE.
  - Whole word: compares, reductions, MUX selector, variable shifts. These mark the path
    "word-conservative".
- --word runs the same walk per node.
- Memoize per (node, bit). The DFG is acyclic (validateNoCombLoops).
- Path facts on every path:
  - via: bound module nodes in order.
  - has_logic: any interior DFG node whose op is not SIGNAL/INPUT/OUTPUT.
  - bits, precision, kind:"structural".
  - --nodes adds the DFG node list.
- Scope: the leaves are the scope's input-port SIGNAL nodes plus the flop q's in the subtree. The
  outputs are the scope's output-port nodes plus the flop d's in the subtree. Any other --scope is
  exit 2. --depth counts module nodes.
- seqpaths: alternate combinational walks with flop d → the same flop's q, up to --max-flops;
  report the flop count per path. --max bounds enumeration and reports truncation explicitly.

**Acceptance.**
- New goldens on tests/mateq_domains, each hand-checked:
  - a fanin of a flop d through the child struct port
  - a fanout from a child input port that stays inside the child (proves no parent aliasing)
  - depends with a witness
  - a seqpaths count through the 2-flop synchronizer
  - a word-conservative path through an ADD
- An ibex_core fanin of one CSR flop d finishes in under 5 s on the server; record the time.

**Findings (2026-12-11, commit 4ae1848).** Review fixes: Graph wrapper input() renamed inputOf (DFG API guard bans .input(); regression aborted); merged identical paths are word-conservative if any is (||). Independent word-level cross-check vs a python walk: 0 disagreements (mateq_domains 39 queries, axi_spi_slave 447).
- Engine: src/tools/mateq/traversal.{h,cpp} (Graph: per-op bit deps/uses, walks, path enumeration);
  commands: commands_traversal.cpp. ADD/SUB/MUL/UNARY_NEGATE follow the spec's exact prefix rule and stay
  "bit"; word-conservative comes from compares, reductions, MUX selector, variable shifts (and every edge
  under --word). The fixture gained a GT compare in free_q's cone for the word-conservative golden.
- Bare flop ref: d when it is a sink (fanin REF, paths/seqpaths TO, depends REF), q when a source.
  fanin/fanout/paths/common-fanout never cross flops; seqpaths and depends do (default --max-flops 8;
  depends is unbounded and reports the minimum crossing count). Defaults: --max 1000; reaching it sets
  envelope "max_reached": true and "truncated": true (total = enumerated count, a lower bound).
- 44 new goldens (mq_fanin_*, mq_fanout_*, mq_depends_*, mq_paths_*, mq_seqpaths_*, mq_common_fanout*,
  mq_err_*), hand-checked against mateq_domains.sv. ibex_core fanin of cs_registers_i.u_mepc_csr/rdata_q:d: 0.19 s
  (--paths 1.2 s).

## Step 5 — domain queries, rendering, graph facts (NEW)

**Goal.** crossings, reset-crossings, expr (ssa and json), unused (--transitive), const, comb-io,
diff, and stats --resources, as specified.

**Design.**
- crossings:
  - For each flop F under --under, walk F.d's combinational fanin to its sources: flop q's and top
    inputs.
  - A source is a crossing when its stored domain is async, or sync on a clock not synchronous
    with F's clock. Use clocksSynchronous from src/mateir/domains.h; don't reimplement roots.
  - Static sources are skipped.
  - to_synchronizer is flop.synchronizer from Step 2.
- reset-crossings: pairs (S, D) where S.q reaches D.d combinationally and S.reset_domains !=
  D.reset_domains (D may have none). same_clock compares the stored clock domains.
- expr:
  - SSA lines named by bound module node or n<id>.
  - MUX keys rendered with masked bits as '?'.
  - Leaves cut at the scope frontier. --depth counts module nodes.
- unused: module nodes with no path to any flop d or top output. --transitive iterates the fixed
  point over flops.
- const: module nodes whose stored sync_type is static.
- comb-io: input-port bits to output-port bits of INST.
- diff:
  - Load both IRs and pair objects by ref.
  - Ports, flops and domains are compared by attributes.
  - Cones are compared by a canonical hash: leaves by ref, ops by op and payload, no algebraic
    normalization.
- stats --resources: port the content of src/consumers/static_analysis/resources.cpp (per-instance
  compute-op counts, flops, per-node fanout) onto the mateq index, as a result instead of a
  file.

**Acceptance.**
- Goldens, hand-checked:
  - On tests/mateq_domains, crossings reports the synchronizer with has_logic: true and origin
    cdc_yaml, and reset-crossings reports the RDC pair and not the same-reset pairs.
  - On apb_gpio, crossings reports meta with has_logic: false.
  - unused and const report the fixture's two signals.
  - expr of the synchronizer's first stage d shows the AND.
- diff of an IR against itself reports all cones identical.
- diff against the IR of a one-line RTL edit to the fixture (a scratch copy under build/snippets)
  reports exactly the edited cone.

**Findings (Step 5b, uncommitted).** expr, diff, stats --resources (conventions in the file headers of
src/tools/mateq/commands_expr.cpp, commands_diff.cpp, commands_resources.cpp):
- expr: default `--format ssa` (also `text`) prints header comments + SSA body; `--format json` gives the envelope with
  leaves/nodes/aliases. SIGNAL/OUTPUT wires are transparent (no line); lines are named by the root ref, else the own/lowest bound
  module node, else n<id>. --limit/--offset page the operator lines. check_mateq.py renumbers n<id> by first appearance.
- diff: `--what` default = ports, flops, domains, cones; rows only for non-identical (`--all` lists identical too); envelope has
  `other_ir` {sha256, format_version, mate_version, top}; cones hashed with SHA-256 (wires transparent); domains compared by
  clock/reset display name + edge. Second-IR errors are exit 3 ("other IR:").
- stats --resources: result object {top, scope, totals, instances[]}; instances paged, each "nodes" list cut to --limit
  (nodes_total/nodes_truncated). Parity with mate --analyze resources.json: totals, own/full, flops, per-node fanout identical
  on mateq_domains, apb_gpio, axi_spi_slave, ibex_top (0 mismatches).
- No cross-design diff golden (it would need a second fixture IR); the one-line-edit experiment is a manual check.

## Step 6 — replace mate --analyze and hierarchy_inspect.py (FIX: CLI)

**Goal.** One static query tool.

**Files and changes.**
- src/main.cpp: remove --analyze, --debug-node-deps, --debug-node-paths and their parsing and
  usage lines. Lines are approximately :1, 38, 60-61, 100-125, 148, 180-181, 383-398.
- CMakeLists.txt: remove the mate-static-analysis library (:261-266) and the mate link (:272).
- Delete src/consumers/static_analysis/. Delete src/consumers/ir_consumer.h if nothing else uses
  it.
- tests/common/static.mk: replace the analyze target (:51-56, all: analyze at :35) with one that
  builds the IR and runs mateq stats. STATIC_ANALYZER becomes the mateq path.
- tests/common/hierarchy_roundtrip.sh: lines 13-14 and 17 call mate --analyze to compile. Replace
  them with mate --emit-ir, keeping the script's byte-compare semantics. Check its callers
  (tests/external_clock_*_static/roundtrip.sh, check.sh).
- Delete tools/hierarchy_inspect.py.
- Skills:
  - New skills/mateq/SKILL.md, with the content from the spec's "Skill layer" section.
  - Delete skills/static-analysis/ and skills/read-hierarchy/.
  - Update references in skills/run-tests/SKILL.md:20, skills/debug/SKILL.md:13-14,41 and
    skills/debug-domains/SKILL.md:32.
- Project CLAUDE.md: update the canonical entry points, DPI build paragraph, debug-artifacts
  paragraph and "Prefer repo tools" list.
- Leave the stale copies under .claude/worktrees/ alone.

**Acceptance.**
- rg -n "analyze|hierarchy_inspect|debug-node" src tests skills tools CLAUDE.md finds no stale
  references; build/snippets is excluded.
- Build.
- make -C tests/mateq_domains/work/static runs.
- hierarchy_roundtrip callers pass.

## Gate B (end)

- Full regression job, with check_mateq.py wired in and its goldens and determinism passing.
- tools/fuzz/check.py is not needed unless Step 6 touched the frontend.
- Mark the plan DONE and tell the user, so they can /clear.
