# Plan: DPI recording + offline waveform reconstruction  [APPROVED 2026-12-14; skeptic findings folded in]

Pointer from docs/scratch/plan_frontend_semantics.md. Context: docs/scratch/dpi_perf_status.md (tracing cfg4 is ~57x slower than
Verilator waves), docs/scratch/dpi_glue_explained.html. Inspiration: github.com/muzafferkal/wzv (records
inputs + checkpoints, replays); we can do better because mate knows the state (flops) and the
clock-domain contract, so every timestep is reconstructible without replay.

## Measurements (2026-12-14, ibex_top coremark, 50k cycles, job meas1; artifacts server
build/meas_m/, scripts build/snippets/meas_m/)
- Flops: 133 / 2432 bits; changed per cycle mean 44 bits (p99 119), mean 13.7 signals.
- Inputs (top + black-box outputs): 570 bits; changed per cycle mean 17 bits (p99 68); all data
  input changes happen at posedge timesteps.
- Naive delta record ~64-112 B/cycle vs current trace VCD ~6360 B/cycle (57-100x smaller).
- One full eval (OUT+D) ~0.62 us (estimated). Current tracer costs ~226 us/cycle: tracing cost is
  the dump, not eval. Reconstruction speed will be bound by the waveform writer.

## Recording model (user decisions 2026-12-14)
Cycle-based (RTL) recording: final settled values, never the time evolution of comb logic.
- Every signal is sync (to one clock domain) or async (clocks incl. generated/gated, resets, async
  data inputs), per the IR domain registries / .domains.yaml. Mixed async/sync cones are demoted to
  async by domains_propagate_and_check (user; step 1 confirms in the IR).
- Sync values are observed only at a committing edge of their domain. Definition (user, skeptic
  B2): a sync input's frame value is the value the model sampled at that edge (what the committing
  edge call received and committed with). TBs that drive with blocking assigns at the edge race
  exactly as in RTL; not our problem. Mid-cycle values of sync signals are irrelevant, unchecked.
- ONE GLOBAL STREAM (user, skeptic B1): a single file of records in the order things happen in the
  model, not one sub-stream per domain. Reading from the start (or from a post-processing keyframe) gives the
  complete state (all domains' Q, all inputs, async values) at every record, so cross-domain reads
  (gated clock domain reading root-domain Q, CDC synchronizers) need no special handling.
- Record kinds, each written when it happens:
  - INIT: right after mate_instance_init: full state + init flags + random-init seed (skeptic S1).
    It is keyframe 0.
  - EDGE(t, domain): at a committing edge call, the sync inputs (all data inputs, global diff)
    that changed since the last record. Q is not recorded here: the state at this record (inputs as
    sampled + Q from earlier records) is exactly the pre-edge state, from which every observable
    sampled at this edge is evaluated.
  - COMMIT(t, domain): when a domain's pending is applied (syncApply / applyClockDomainN), the Q
    slots that changed, stamped with the time of the edge that created the pending (stored in the
    pending in record mode). Uses the applied pending's changed slots, not a full Q diff (skeptic
    S4: memories).
  - RESET(t, reset, value): when a reset/set pending is applied, the Q slots that changed to their
    reset/set constants, stamped with the reset edge time. syncApply applies clock commits first
    and resets after, so stream order = apply order and reset dominance replays correctly (skeptic
    B3). Deassertion: (t, value) only.
  - ASYNC(t, signal, value): clock/reset/async data input change, as in VCD.
  - No keyframes in the recorder (user 2026-12-14): the recording is INIT + change records only.
    Keyframes (full state every N cycles) are built by an indexing pass in post-processing
    (step 2), cached next to the recording; segments start at keyframes (parallel, seek).
- Because COMMIT and RESET carry their own times, no flush frames are needed: a reset in the middle
  of a cycle, the last edge before the end of sim, and a clock that stops forever are all covered
  (skeptic S2). Display: Q changes at their COMMIT/RESET time; a sampled sync input is shown from
  its domain's previous edge (the cycle it was valid in).
- Same-timestep ordering is stream order; async observables at an edge timestep are evaluated from
  the state at their position in the stream (skeptic S3).
- Comparison semantics: sync observables are compared only at EDGE records (pre-edge state), never
  at intra-cycle times.
- Anything else that changes Q (backdoor/write-state, preload, re-init) throws in record mode until
  it emits its own record (skeptic S5).
- Values are 2-state: X inputs are already fatal on the 4-state (_full) path; record mode must
  also check async data inputs (skeptic nit).

## Format requirements (spec: src/abi/dpi_recording_format.md, tracked; docs/ is gitignored)
- Header: format version, endianness, mate_version, IR hash, layout hash, top + params, codegen
  flags that change semantics (--flops-ignore-initial-values, --strict-flop-init, ...), canonical
  signal names matching MATE_DPI_TRACE (hierarchical and flat naming).
- Self-delimiting records, written incrementally (buffered, flushed every N records and at exit):
  a run that dies on $fatal / crash / kill is readable up to its last complete record (skeptic B4).
  The keyframe index is a separate, rebuildable file produced by post-processing.
- Replay binding: the replay tool loads a model built from the same IR with observables enabled
  (recording from a --dpi-no-observables run is fine; the replay model differs only in observables);
  any header mismatch throws (skeptic S7). How the replay gets the model (rebuild from IR vs dlopen
  the DPI lib) is decided in step 2.

## Steps (each: edit + diff-only reviewer acceptance + commit; one full gate at the end)

### Step 0 — facts + overhead check (before step 1 is committed)
- analyst: (a) confirm derived/gated-clock domains and CDC synchronizers read other domains' Q
  (skeptic B1, informs probes); (b) which sources can reach resetEdge, incl. internally generated
  async resets and black-box outputs (skeptic S6); (c) confirm mixed cones are demoted to async.
- FACTS (analyst 2026-12-14, verified in code + mateq on ibex_top IR):
  (a) cross-domain reads are real: a derived clock and its root are "synchronous" and merge into
  one Sync domain under the root (sync_domain_propagate.cpp ~352 mergeSyncTypes, cdc_check.cpp ~75);
  ibex_top: clock:0 clk_i (1 flop), clock:1 core_clock_gate_i.clk_o derived_from clock:0 (132
  flops), crossings=0. Synchronizer flops (.cdc.yaml / inferred) read other domains' values from
  instance storage at their edge. Confirms the global stream.
  (b) only top-level input ports reach resetEdge (collectEdgeProcesses dpi_codegen.cpp:1288-1305).
  Black-box-output resets and internally generated resets are compile errors (flop_resolve.cpp
  :634-648, :643; global_domain_resolve.cpp:300, :1032). A reset sampled as data is Async and needs
  a synchronizer. So RESET records only come from top-input reset edge processes.
  (c) mixed cones: any async input makes the node Async (mergeSyncTypes "sawAsync"); feeding a sync
  flop D without a synchronizer is a compile error (cdc_check.cpp ~100-118), or an inferred
  synchronizer in infer mode.
- OVERHEAD PROTOTYPE (2026-12-14, jobs rec0/rec0q, scripts build/snippets/rec0/, server build/rec0w/;
  patched copy of generated ibex_top model, coremark full run 569,406 cycles, 5 interleaved runs,
  output identical): E (time arg + EDGE records of changed input words) +8.2%, 87 B/cycle;
  Q (E + COMMIT via a separate diff of the 133 Q slots each edge) +25.1%, 277 B/cycle (~14.5
  changed Q words/cycle at 12 B each). /dev/shm vs SSD: no difference. Upper bound: the real
  recorder should reuse the XORs that apply_kDataIn and applyClockDomainN already compute instead
  of separate diffs, and use a tighter encoding than u32 index + u64 value.
  (First run diffed the whole storage region, 2170 words incl. internal nodes: +142%, invalid.)
- Measure record-mode call overhead: edge calls with a time argument + async-change calls per clock
  period on ibex_top, against cfg3 measured on the same machine (skeptic S9).

### Step 1 — recorder in the generated DPI model
Goal: +MATE_DPI_RECORD=<path> writes the stream above; off by default with zero hot-path cost when
off (no extra calls, no extra args on the Verilator fast path).
Where: dpi_codegen.cpp (wrapper + per-design C++), src/abi/ (syncApply / applyClockDomainN for
COMMIT and RESET records, clockEdge/resetEdge store the edge time in the pending in record mode).
Record-mode variants of the committing edge entry points carry time (not the slow *_full path).
Async signals via a record-mode SV change block with $time.
Acceptance: regression 427/427 with recording off; the whole PASS regression also runs with
recording on (records written, no throws); ibex_top 50k cycles record-on wall time within 10% of
cfg3 (same machine) and file within 2x of the measured estimate. Probes: two domains with a 2-flop
synchronizer (c2_twodom.sv based); ibex_top gated domain; reset asserted mid-cycle; reset and clock
in the same timestep in both process orders; async set; reset at t=0 before any edge with random
init; clock stopped until end of sim; external comb loop through a black box; a design with a
flop memory (overhead check); a run killed mid-sim still readable.

### Step 2 — offline reconstruction to VCD
First: an indexing pass (no evaluation, just applies changes to a state buffer) writes a cached
keyframe index next to the recording; interval chosen here.
Goal: a tool (mate --replay <rec> --ir <ir> --vcd out, name TBD) that rebuilds every observable by
replaying the stream into a model instance (same generated evaluation code as the DPI model, no
second evaluator) and writing changes. Parallel by keyframe segment; merged VCD id table and
per-segment initial values when joining. Fast writer (flat words, change detection, no std::map).
FST output is a separate later item (segments cannot be concatenated naively).
Acceptance:
- Every PASS regression test recorded and reconstructed; values at EDGE records equal both the
  MATE_DPI_TRACE waveform and the Verilator RTL VCD sampled just before each committing edge
  (two oracles; MATE_DPI_TRACE alone shares the evaluator, skeptic S8). Same for async signals at
  their change times.
- A window that starts mid-segment and crosses keyframes reconstructs identically to a full run.
- ibex_top 50k cycles (~318 MB VCD) in < 5 s on the server (16 cores); report the 1-core time.

### Step 3 — window query CLI (agent-facing)
Goal: `<tool> query <rec> --ir <ir> --signals a,b --from T0 --to T1` -> compact text table of value
changes; seek to the nearest keyframe, replay only the window. Cone-only evaluation is a later
optimization. Decide with user: part of mateq or a separate tool.
Acceptance: values equal the step-2 waveform for random (signal, window) samples on ibex_top;
1000-cycle single-signal query < 50 ms excluding process start, with the keyframe interval stated.

### Final gate
Regression, fuzz (tools/fuzz/check.py), perf_ibex.sh (compile time within 10%), perf_ibex_sim
cfg1-3 unchanged (recording off), record-on config reported. MATE_DPI_TRACE stays as an oracle;
retiring it is a later user decision.

## Status
- [x] recording model (user 2026-12-14: pre-edge sampling = values the model sampled, no mid-cycle
  checks, compare at edges, mixed cones async, async reset/set at its time, global stream)
- [x] step list approved (2026-12-14) · [x] skeptic review (findings B1-B4, S1-S9 folded in)
- [x] keyframes moved to post-processing (user 2026-12-14)
- step 1 decisions (user 2026-12-15): record-on overhead ~14.7% accepted (target 10% not met;
  recorder buckets ~140 ms, rest likely SV-side extra DPI calls rec_sync/record_trace_inputs:
  later item, e.g. fold into existing edge calls). Reset asserted at t=0 = DPI power-up reset
  (abi_native.cpp:959), recorded inside INIT (Q after power-up reset), no separate RESET record;
  the t0a mismatch is Verilator 2-state no-time-0-edge vs IEEE intent, not a DPI bug; the probe
  asserts reset at >= 1 ns instead.
- [x] step 0 (2026-12-14) · [x] step 1 (860d312 on branch dpi-record, worktree .claude/worktrees/dpi-record; reviewer ACCEPT WITH NITS: orphan mate_dbg comment + unindented rec loop in dpi_codegen.cpp, empty observables_enabled block dpi_recorder.cpp:~79) · [x] step 2 (4cfa8bd; reviewer ACCEPT WITH NITS after a REJECT fix round; open: merge holds all segment text in memory ~VCD size, 1841 RTL names unmapped (packed structs), no generic mate --replay CLI) · [x] step 3 (d5d5a57; mate-replay query/list; reviewer ACCEPT WITH NITS, nits fixed) · [x] gate (2026-12-15: fuzz 0 transitions; perf_ibex +9% vs main (limit 10%, marginal: rec-mode codegen always emitted); cfg3 recording-off +3.4% vs main; record-on +14.4%, 90.9 B/cycle; full coremark: trace 143.2 s / 4.10 GB VCD vs record 2.20 s + replay 11.7 s (16 thr) / 3.79 GB). DONE; branch not merged
