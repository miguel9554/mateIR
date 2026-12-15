# mate-replay: offline reconstruction of MATE_DPI_RECORD recordings

Input: a recording (`src/abi/dpi_recording_format.md`). Output: a VCD with every observable of the DPI
model, with the names and hierarchy of the MATE_DPI_TRACE tracer (`--flat` = MATE_DPI_TRACE_FLAT).
Plan and rationale: `docs/plan_dpi_recording.md` (local).

## Getting the model: one binary per design

The evaluator must be the generated model itself (no second evaluator), and the model is compiled C++
(`mate --dpi-lib`). So `mate-replay` is a small driver (`src/replay/`, `libmate-replay.a`) linked with the
design's generated archive `<top>_dpi.a` by the per-test make flow:

    make -C tests/<name>/work/verilator simulate DPI=1 PLUSARGS=+MATE_DPI_RECORD=run.rec
    make -C tests/<name>/work/verilator replay    DPI=1      # -> tests/<name>/rtl/generated/mate-replay
    mate-replay vcd run.rec --flat -o run.vcd [--threads N] [--from T --to T]

The archive carries the native ABI (instance, region evaluators) and the tracer name functions, so the
driver only adds the record reader, the index, the engine and the writer. A recording made with
`DPI_OBSERVABLES=0` (`--dpi-no-observables`) is replayed by a second archive generated from the same IR with
observables on (built into `rtl/generated/replay/` by `make replay`); layout and offsets are identical, which
the header check proves.

## Header binding

`Recorder::expectedHeader(model, instance, options)` rebuilds the exact header bytes a recording of the linked
model would start with (mate_version, IR hash, layout hash with every input / Q slot / domain table, top,
params, init flags, time units; only `observables_enabled` is taken from the recording). Any difference throws
(`does not match this replay model: <field> differs`).

## Index (`<rec>.idx`, rebuildable cache)

One sequential pass applies the change records to a compact state (all inputs then all Q slots, no
evaluation) and snapshots it every **2048 records** (about 500 ibex cycles; N is `--interval`). A keyframe holds
the state before its record, the file offset, the running time, and per clock domain the time / record
number / offset of its last EDGE. Per segment it stores the min / max event time its records can write
(a window query picks segments from these). Bound to the recording by size, a 64-bit content hash of the whole
file and the header ids (layout hash, IR hash, mate_version) plus a format version and trailer; a missing,
stale or corrupt index is rebuilt (message on stderr) or, with `--no-rebuild-index`, rejected with the reason.
A killed run is indexed up to its last complete record (`truncated` is set; a torn final record is ignored); the
index also keeps each domain's last EDGE time, because a truncated reconstruction is complete only for times
below the earliest of them (the missing EDGE would write at that time).

## Display rules (what is written when)

The state at a record is INIT plus every earlier record: the state at an EDGE is the pre-edge state. After a
record that changes the state the model is evaluated (both regions), then:

| record | evaluated state is written to | at time |
|---|---|---|
| INIT | Q cells, async cells, sync cells of domains that never have an EDGE | INIT time |
| EDGE(C, t_k) | sync cells of domain C (inputs sampled, comb of Q, flop D, ...) | t_{k-1} = C's previous EDGE (INIT time for the first) |
| EDGE / COMMIT / RESET / ASYNC | async cells | the record's time |
| COMMIT / RESET (stamped t_e) | flop Q cells | t_e |

Values evaluated at EDGE k are valid for the cycle (t_{k-1}, t_k]. A Q cell is every cell of a flop Q slot
(aliases included). Consequence: a flop D (or any sync observable) whose cone reads another domain's Q shows the NEXT-edge
value of that Q. The cell is evaluated at EDGE k of its own domain, after the other domain's Q was committed,
and written at t_{k-1}. Example: external_clock_divider_dpi `flops.s.d` (D of a dclk flop reading the clk_i flop
cnt; the divider raises dclk in the NBA region of the clk_i edge, so the model sees the committed cnt). The flat
trace oracle cannot see this (it has no flop_d variables), and the hierarchical trace oracle differs: it dumps D
before the same-timestep commit, so it holds the old cnt. Hence the `ignore trace flops.s.d` exception in
tests/dpi_replay_exceptions.cfg (no time bound: the difference recurs at every dclk edge).

Domains come from the model (`GeneratedObservableMetadata::domain`: sync clock id, async,
static), not from the recording. Each cell belongs to exactly one stream (Q, async, sync of clock c), and each
stream is written in time order (a stream that would go back in time throws).

## Writer

Per segment one text buffer per stream (flat words compared against the stream's last-written words in word
runs, a cell is formatted only when a word differs; one VCD id per cell, aliases share it) and a list of
time groups. The identifiers, `$scope` / `$var` names (sanitized like cpp-vcd-tracer) and the parameter
constants (at `#0`) follow the tracer.

## Parallel segments and merge

Segment s = records [keyframe s, keyframe s+1), one instance and one thread per segment. Change detection must
match a single-threaded run exactly, so before replaying its records a segment recreates the "last written"
words: a sync domain's from its last EDGE (load the keyframe at or before that record, apply records up to it
without evaluating, evaluate once), the Q and async streams' from the segment's own keyframe state (one
evaluation). Cells with no earlier write are written unconditionally, as in the single-threaded run. The merge
is a k-way merge of every (segment, stream) group list by (time, segment, stream): one header, one id table, one
`#t` per distinct time. Window mode (`--from/--to`) runs the segments whose [min,max] event times intersect
the window and writes only the groups with from <= t <= to; this equals the same cut of the full run.

## Comparator (`mate-replay compare`)

Compares a reconstruction (flat, or hierarchical with `--hier` against a hierarchical trace) with an oracle VCD (the
DPI trace, or the Verilator RTL VCD under `tb.uut`): sync signals and flop Q just before every EDGE of their
domain (both VCDs sampled at t^-), async signals and parameter constants at the end of every time either side
changed. A signal stays dirty while the two values differ, even when that check was excused (settle window,
PATH@PS), so a difference that never changes is re-checked at every later sample point. Names are mapped by
scope path + sanitized name (an RTL `g[3].x` also maps to the DPI's flattened `g[3]_x`); signals missing in
the oracle are reported as name-unmapped (coverage). A mapped signal that is never compared fails the run unless
a written `--allow-unchecked`. `--ignore PATH::REASON` (PATH, PATH@PS, PATH@<=PS), `--settle-ps` and
`--allow-unchecked` carry the written exceptions of `tests/dpi_replay_exceptions.cfg`.
