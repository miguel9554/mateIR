# mate-replay: offline reconstruction of MATE_DPI_RECORD recordings

Input: a recording (`src/abi/dpi_recording_format.md`) and the MateIR the model was generated from. Output: a VCD
or an FST (`mate-replay fst`, see "FST output") that is a serialization of the MateIR (see "Names").
Plan and rationale: `docs/scratch/plan_dpi_recording.md`, `docs/scratch/plan_vcd_canonical.md`.

## Getting the model: one binary per design

The evaluator must be the generated model itself (no second evaluator), and the model is compiled C++
(`mate --dpi-lib`). So `mate-replay` is a small driver (`src/replay/`, `libmate-replay.a`) linked with the
design's generated archive `<top>_dpi.a` by the per-test make flow:

    make -C tests/<name>/work/verilator simulate DPI=1 PLUSARGS=+MATE_DPI_RECORD=run.rec
    make -C tests/<name>/work/verilator replay    DPI=1      # -> tests/<name>/rtl/generated/mate-replay
    IR=tests/<name>/rtl/generated/<top>.mateir.json                    # the IR the model was generated from
    mate-replay vcd run.rec --ir $IR -o run.vcd [--threads N] [--from T --to T]
    mate-replay fst run.rec --ir $IR -o run.fst [--threads N] [--from T --to T]   # the same waveform as an FST, see below
    mate-replay query run.rec --ir $IR --signals a,b --from 100ns --to 200ns     # window query, see below
    mate-replay list  run.rec --ir $IR '*regfile*'                              # variable names

The archive carries the native ABI (instance, region evaluators), so the
driver only adds the record reader, the index, the engine and the writer. A recording made with
`DPI_OBSERVABLES=0` (`--dpi-no-observables`) is replayed by a second archive generated from the same IR with
observables on (built into `rtl/generated/replay/` by `make replay`); layout and offsets are identical, which
the header check proves.

## The IR file and the names

`--ir <file>` is required by `vcd`, `fst`, `query`, `list` and `compare` (`index` and `info` only read the recording). Its FNV-1a hash (the one `mate --ir`
records) must equal the recording header's `ir_hash`: a different file or a missing one is an error naming both hashes. The
replay builds one **name table** from the IR
(`src/replay/name_table.cpp`) and maps it onto the model's observables by their full paths.

Every declared variable of the VCD comes from the IR (scope path, name, declared range, width, value source). Root scope =
the IR's top module name. Rules (all derived from the IR; none copies Verilator's shape):

| what | how it is written | IR source |
|---|---|---|
| module hierarchy | one scope per instance (`instance_name`); an instance inside a generate block (`g[0].u`) is one scope per part | `Module::instance_name` |
| generate scope of a signal | `g[0].x` is scope `g[0]`, variable `x` | dotted node / flop-declaration name |
| interface instance | scope `bus`, its members and parameters inside. An array `bus[2][3]` (or `[3:0]`) is one scope per element, `bus[0][1]`, in the declared index order; parameters appear under every element | `sv.interface_instance` (`array_dims`, member / param bindings); the members' leading unpacked dimensions are the array |
| interface port | the same shape as an instance, with one scope per array element | `sv.interface_port` (`array_dims`, member / param bindings) |
| unpacked array | one variable per element, `mem[3]`, a negative index keeps its sign (`smem[-3]`) | the type's unpacked dimensions |
| unpacked struct | a scope per struct with one entry per member | the type |
| packed struct / packed array of structs | ONE vector, fields MSB first (the first field is the MSB, the array element at the left index is the MSB) | the leaf plan of the type |
| output port that is also a flop | one variable (both names are the same value) | alias root |
| external (black-box) module | its port nodes, in the instance scope | `Module::external` |
| parameters, localparams | one constant at `#0` | `Module::parameters / localparams` |
| flop D pins | never written | |

Declared range: a single packed dimension that describes the width keeps its declared range (`[7:0]`, `[0:15]`, `[3:-4]`);
a scalar has none; every other packed value (several packed dimensions, struct, enum, `int`-like atom types) is one vector
written `[W-1:0]`. A scalar and `[0:0]` are one and the same in the IR (class C4).

### Value sources, alias roots and ids

A variable's value is that of the DFG node(s) bound to its leaves. Starting at a leaf node the table follows the driver
through SIGNAL / OUTPUT nodes of equal width to the **alias root**: the IR proves the values identical. A leaf is shown with
the observable of its root (a flop's Q, a top input, a named signal, or, for an unnamed operator root, the first named user);
the root's stream is therefore the leaf's stream (a name that aliases a flop Q is written when Q commits). All variables whose
leaves resolve to the same cells share ONE VCD id (parameters: one id per parameter; an interface array's parameter is one
parameter). Values are never compared to decide this. `compare --verbose` lists the leaves shown with another stream than
their own (`STREAM-OVERRIDE`); in the test suite every one is a sync name that aliases a flop Q.

### Vectors of several cells

A packed struct (or packed array of structs) is one VCD variable but several cells (one per leaf), possibly in different
streams, which are written at different times. Their cells write "piece" lines (`<piece> <bits>`) into their stream's groups;
the merge keeps the current bits of each such vector and writes it once per time step, after all groups of that step, with the
current value of every piece (pieces never written yet are `x`). A window run (`--from/--to`) seeds the pieces with the
values written before the window, so a window equals the same cut of the full run.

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
| EDGE(C, t_k) | sync cells of domain C (sampled inputs and synchronous combinational signals) | t_{k-1} = C's previous EDGE (INIT time for the first) |
| EDGE / COMMIT / RESET / ASYNC | async cells | the record's time |
| COMMIT / RESET (stamped t_e) | flop Q cells | t_e |

Values evaluated at EDGE k are valid for the cycle (t_{k-1}, t_k]. A Q cell is every cell of a flop Q slot
(aliases included). A synchronous observable whose cone reads
another domain's Q can show the next-edge value of that Q. The observable is evaluated at EDGE k of its
own domain, after the other domain committed, and written at t_{k-1}.

Domains come from the model (`GeneratedObservableMetadata::domain`: sync clock id, async,
static), not from the recording. Each cell belongs to exactly one stream (Q, async, sync of clock c), and each
stream is written in time order (a stream that would go back in time throws).

## Writer

Per segment one text buffer per stream (flat words compared against the stream's last-written words in word
runs, a cell is formatted only when a word differs; one VCD id per cell, aliases share it) and a list of
time groups. Parameter values are written at `#0`.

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

`compare <rec> --ir IR --recon R.vcd --oracle O.vcd --oracle-scope tb.uut` checks the reconstruction
`R` (from `vcd --ir`) against the Verilator VCD under `tb.uut`. No name mapping: a variable is its scope path + name.

1. *Declarations.* The two sets must be equal: same path, same width, same range (a scalar equals `[0:0]`, class C4, counted).
   Excluded classes, each derived from the IR and counted in the output:
   * **C5** variables the oracle declares inside an external (black-box) module's instance scope that the IR does not have
     (the body of the black box; the IR has only its ports). The pins are known to the IR: an oracle name below the instance
     whose first path segment is a pin we declare is NOT excluded (a pin the oracle declares differently is `EXTRA-IN-ORACLE` /
     `SHAPE`, a pin the oracle lacks is `MISSING-IN-ORACLE`); only names with another first segment (internals) are C5;
   * **C6** members and parameters of a top-level interface port (`sv.interface_port` of the top module) that we declare and the
     oracle does not declare under the uut scope. With `--oracle-iface-scope tb._if` (the suite always passes it) each one is
     looked up as `tb._if.<path>` (the testbench's interface instance the generated TB drives): found, it is compared
     like any variable (same declaration, same values, counted `c6-checked`); not found, it stays excluded and is listed as
     `C6-UNVERIFIED` (counted `c6-unverified`; nothing else verifies its value), and with the option given any such path makes `compare` exit nonzero.
   * **C7** a declaration present only in the oracle that is a local of a procedural block or of a static subroutine: below the
     oracle scope, one of its enclosing scope components is exactly `unnamedblk<digits>`, or its variable name (or an
     enclosing scope: the scope Verilator dumps for a struct-typed static variable) contains
     `__Vstatic__` in the generated form `<subroutine>__Vstatic__<var>` (non-empty on both sides). Never applied to a declaration we
     also have, to a missing (ours-only) one, or to a shape mismatch. Counted `excluded-C7`; `--verbose` lists the paths (`C7-EXCLUDED`).
     **Future work:** this is a workaround. The goal is for MateIR to keep procedural block / static subroutine scopes in the
     hierarchy with their internal signals living there, so that they are recorded and compared, and C7 can be removed.
   Anything else missing in the oracle (`MISSING-IN-ORACLE`), extra in the oracle (`EXTRA-IN-ORACLE`) or of another width / range
   (`SHAPE`) fails the run, unless a written `--excuse-decl PATH::REASON` covers it (counted as `excused`).
2. *Values.* Sync variables and flop Q just before every EDGE of their domain (both VCDs sampled at t^-), async variables and
   parameter constants at the end of every time either side changed. A variable stays dirty while the two values differ, even when
   that check was excused (settle window, PATH@PS), so a difference that never changes is re-checked at every later sample
   point. A compared-name that is never compared (`NEVER-CHECKED`) fails the run unless a written `--allow-unchecked`.
   `--ignore PATH::REASON` (PATH, PATH@PS, PATH@<=PS), `--settle-ps`, `--allow-unchecked` and `--excuse-decl` carry the written
   exceptions of `tests/dpi_replay_exceptions.cfg`, each with its reason.

## Window query (`mate-replay query` / `list`)

For an agent (or a person) that wants the values of a few signals in a time window without writing a VCD.
It is a subcommand of the per-test replay binary because it needs the generated evaluator.

    mate-replay query <rec> --ir IR --signals a,b,glob* (--from T0 --to T1 | --around T --cycles N --clock C)
                            [--at-edges CLOCK] [--stats] [--index PATH] [--no-rebuild-index]
    mate-replay list  <rec> --ir IR [glob]

* **Times**: `<number>[fs|ps|ns|us|ms|s]`; no unit = ticks of the recording's time unit (the unit is in the
  output header). A unit finer than a tick must still give a whole number of ticks. `--around T --cycles N
  --clock C` is the window from the N-th EDGE of C before T to the N-th after it (edges are found by scanning
  records, no evaluation). A window partly outside the recording is clamped (note on stderr); fully outside, or
  empty, is an error.
* **Names**: the signal names used in the VCD and their packed member paths, exact or glob (`*` and `?` only; `[` is literal). A leading
  `<top>.` is optional. An unknown name is an error with the five closest names. A variable of several cells (a packed
  struct) is returned as one vector (its value is the concatenation of its cells; `x` until all were written; one change per
  time step). `list` prints `<name> <width> <domain>` (domain: the clock, `async` or `static`; `a,b` for a vector with
  cells in several streams).
* **Changes output**: header lines `# signals: name[width]@domain ...` and `# window ...`, then one line
  `<T0> <signal> <value>` per signal (the value in effect at T0, `x` if never written yet) and one line
  `<time> <signal> <value>` per change in (T0, T1], sorted by time. Values are `0x` + hex (width/4 digits).
  Times and values are those of the VCD (the display rules above; the same engine code replays the records);
  consecutive equal writes (the first scan of a stream) are collapsed. A parameter is not queryable.
* **`--at-edges CLOCK`**: a cycle table instead of changes: `# columns: time sig...`, then one row per EDGE of
  CLOCK in the window with the values the VCD holds just before that time (pre-edge samples: what the model
  sampled at the edge).
* **How it runs**: the index is loaded (or built / rebuilt, message on stderr). Replay starts at the first
  keyframe whose segment can write at a time >= T0 (all earlier segments only wrote before T0, so their
  last-written words are the values before the replay) with the same warm-up as a parallel `vcd` segment, and
  stops at the first record that is past T1 once no domain's next EDGE can still write (lagged) at <= T1. Only the
  streams that hold a requested signal are scanned, and the model is evaluated only for those that need it (Q
  cells are state: no evaluation); the evaluation is the full model, not the cone (cone-only is a later item).
  `--stats` prints setup (model + name tables) / index load / resolve / seek (warm-up) / replay / eval / format times.
* A truncated recording works up to its last complete record; for a window reaching the earliest domain's last EDGE
  a warning says synchronous values are complete only below it.

### Agent usage

    # find names, with width and domain
    ./mate-replay list run.rec --ir $IR '*rf_reg_q*' | head
    # what did two signals do in 100 ns after t = 52 us?
    ./mate-replay query run.rec --ir $IR --signals u_ibex_core.if_stage_i.pc_if_o,'*alu_cmp_result' --from 52us --to 52100ns
    # cycle table: values sampled at each edge of clk_i, 3 edges either side of 52 us
    ./mate-replay query run.rec --ir $IR --signals u_ibex_core.if_stage_i.pc_if_o,u_ibex_core.id_stage_i.instr_valid_i \
        --around 52us --cycles 3 --at-edges clk_i

Output of the last one (ibex_top coremark):

    # signals: u_ibex_core.if_stage_i.pc_if_o[32]@core_clock_gate_i.clk_o u_ibex_core.id_stage_i.instr_valid_i[1]@core_clock_gate_i.clk_o
    # window [51965, 52025] ticks of 1ns (time unit of the recording)
    # edges of clock clk_i (sampled values just before each edge): 7 rows
    # columns: time u_ibex_core.if_stage_i.pc_if_o u_ibex_core.id_stage_i.instr_valid_i
    51965 0x0010119c 0x1
    51975 0x001011a0 0x1
    ...

Measured (ibex_top coremark, 50k cycles, 171 keyframes at interval 2048 records, build server): 1000-cycle
single-signal query = 1.6 ms (sync wire), 0.4 ms (flop Q), 6.9 ms (async wire); the ~5 ms model + name setup and
process start are on top (process wall about 9 to 16 ms). Acceptance: tests/check_dpi_query.py (accept / perf / errors).


## FST output

`mate-replay fst` takes every option of `vcd` (`--threads`, `--from`/`--to`, `--index`, `--interval`, `--no-rebuild-index`) and
writes the same variables, scopes, ranges, parameter constants, timescale, shared alias ids and value changes. There is one
name table, one scope tree (`Replayer::Impl::root`: the VCD header text and the FST declarations are both written from it) and one
time-ordered merge (`Replayer::writeWaveform`): the merge hands its value lines (`b<bits> <id>` / `<bit><id>`) and timestamps to a sink, a
file for the VCD or `FstOutput` (`fst_output.cpp`) for the FST, which decodes the id, looks up the fstapi handle declared for it
(variables sharing an id are one handle plus alias declarations) and calls `fstWriterEmitValueChange`. A VCD run is unchanged.

* **fstapi** is the one shipped with Verilator (`$(verilator --getenv VERILATOR_ROOT)/include/gtkwave/{fstapi,fastlz,lz4}.c`), compiled into
  `libmate-replay.a` with Verilator's own configuration (LZ4 packing, writer thread) and linked with zlib (`-lz`; `tests/common/verilator.mk`
  adds it to the `make replay` link through `build/<preset>/mate-replay.libs`). Nothing is vendored. When `verilator`, one of these files or zlib is
  missing, CMake prints a warning with the reason, `libmate-replay.a` is built with `fst_output_unsupported.cpp` instead, and every command but
  `fst` works as before; `mate-replay fst` then exits nonzero with "built without FST support (<reason>)". fstapi is compiled without
  `FST_REMOVE_DUPLICATE_VC`, so it stores every write verbatim (nothing is dropped or overlaid), which the read-back relies on.
* **Target**: fstapi needs a seekable file, creates side files and unlinks its output, so `OUT` must be absent or a regular file
  (`/dev/null`, FIFOs, directories and symlinks are rejected before the replay starts). The stream is written to
  `<dir of OUT>/.mate-fst-XXXXXX/trace.fst` and renamed over `OUT` only after it was closed and read back; the directory is removed on every
  failure, on SIGINT/SIGTERM/SIGHUP/SIGXFSZ, on SIGBUS/SIGSEGV/SIGABRT (not under ASan, which keeps its own handlers) and on `exit()` inside
  fstapi (it calls `exit(255)` on some internal failures). The handler only uses async-signal-safe calls (it unlinks the two files fstapi
  leaves there, `trace.fst` and `trace.fst.hier`, and `rmdir`s the directory), a signal that was ignored at start (`nohup`) stays ignored, and a
  crash signal prints "crashed while writing the FST output (possibly because the disk is full)", not a diagnosis. Remaining hole: the
  reader's own transient `.hier_<pid>_<ptr>` file (unlinked by fstapi right after it is opened) can keep the directory if a signal hits that
  window. Make sure the filesystem of `OUT` has room for the result and the `.hier` file (together about the size of the result before
  compression). fstapi's other side files are made with `tmpfile()`, so they live in `$TMPDIR` or `/tmp`, NOT next to `OUT`: a full
  `/tmp` fails the run too (the error says to check both).
* **Write errors**: fstapi does not report failed writes, and it writes the hierarchy block last, which a value-change iteration never
  reads: a file cut short can decode as a valid file with zero variables. A full disk typically faults its memory-mapped side files
  (reported as a crash, exit by signal, nothing left behind); otherwise `finish()` decodes the completed file with fstapi's reader
  and requires (1) the hierarchy: scope, variable and alias counts, the declaration sequence (scope and variable names with the range as stored, kind, width, handle, alias) hashed in order,
  the maximum handle and the timescale; (2) every value change handed to the writer to come back: the count and the sum of a hash of
  (time, handle, value) over all of them (order-independent, because the reader orders changes of one timestamp by handle). The check costs
  one decode pass (ibex_top coremark, 50k cycles: FST 1.43 s at 1 thread, 0.94 s at 16, against 1.38 / 0.94 s with a count-only check).
  fstapi's reader is not safe on a damaged file (`fstReaderIterateHier` loops forever when the hierarchy ends inside a name, found by the
  free-space sweep; some paths call `exit(255)`), so the read-back runs in a forked child that reports over a pipe: the hierarchy must be
  answered within 30 s + 20 us per declared variable, the value changes within 10 s + 1 s per 2 MB of file + 1 s per 5 million changes
  (the decoding cost follows the number of changes, not the size of the file: 400M changes in a 981 kB file took 5.6 s); a child that dies,
  exits or is silent for longer fails the run (and is killed); it also dies with the parent (PR_SET_PDEATHSIG), and has no timer of its own.
  tests/fst_readback_test.cpp (run by the selftest) proves that a changed name, range or timescale is refused. The sweep proves the checks: with only the old count check,
  it finds a free-space setting that publishes a file without hierarchy (rc 0).
* **Empty window**: a window without any value change gives a FST with the same declarations as the VCD and no value change of its own.
  fstapi cannot write a file without a value section (a timestamp without changes crashes it in this version): when no timestamp was
  ever written, its close writes, at time 0, the initial value (all `x`) of every variable, and `finish()` expects exactly those
  (one per distinct handle). They are not changes (a variable is `x` before its first write), the comparison with the VCD ignores them.
* **Memory**: the FST path holds what the VCD path holds (the per-segment, per-stream value text of the merge input) plus fstapi's
  buffers (one section of value changes, up to 128 MB, and a second copy in the writer thread). It never holds the formatted VCD of the
  whole run. Peak RSS on ibex_top coremark: 50k cycles 198 MB (VCD) / 326 MB (FST); full run (569k cycles, 1.6 GB of VCD, 43 MB of FST)
  2.19 GB (VCD) / 2.45 GB (FST), at 1 and at 16 threads (`tests/check_fst_replay.py bench`; the 2 GB is the merge input both paths share).
* **Reading**: GTKWave, Surfer and `fst2vcd` (none is in the dev container) open the file; `vcd2fst`-style tools are not needed.
  A variable is `name [hi:lo]` as in the VCD.

## Checks and written exceptions

`python tests/regression.py --vcd` (the VCD flavour; the port regression is the same command without the flag): comparator selftest,
then for every PASS test record -> `make replay` -> `vcd --ir` -> strict `compare` with the Verilator VCD. Long cases are capped (`--vcd-cycles`, default 50000 cycles).
`python tests/check_dpi_replay.py suite|selftest|window|truncate|perf|errors|noobs` and `tests/check_dpi_query.py` run the same pieces.
The suite (and so `regression.py --vcd`) also checks the FST output on `FST_CASES` (structs, interface arrays, packed arrays of structs,
multi-clock, async, wide vectors, parameters, unpacked structs, ibex_top:coremark): `tests/check_fst_replay.py` decodes the FST with a reader
built on the same fstapi (`tests/fst_reader.cpp`) and compares timescale, scopes, declarations (name, kind, width, range), the alias partition and
EVERY value transition with the VCD of the same recording, for 1 and 16 threads (the VCDs must also be byte-identical), a mid-run window and a
recording cut at 60% of its record bytes. Its own self-test (a tampered value, timestamp, alias split, alias merge and range must fail), the
rejected / replaced / failed target checks, the signal checks (SIGHUP and SIGSEGV while writing, SIGHUP ignored at start, `ulimit -f` with
SIGXFSZ default and ignored) run on the first case, an empty window and a free-space sweep run on every / on a small case: the sweep sets the free
space of a dedicated 16 MB tmpfs (`/mate-small`, mounted by `scripts/docker-run.sh`; `MATE_SMALL_TMPFS` overrides) to every page from 0 to
a few pages past the first success, and each run must either fail (nonzero, previous target byte-identical, no temporary directory) or decode to
exactly the VCD. Without that tmpfs the sweep prints `SKIPPED` in the summary. A filtered run (`--test`) checks the selected cases; the tamper
self-test runs on the first selected case that has aliases and ranges and says so when none has. There is no independent FST
reader in the container, so the decoder is fstapi itself (reader and writer share the library, not the code paths).
The selftest tampers a copy of the Verilator VCD. Its candidates are chosen deterministically among the variables the untampered
comparison really compared (`compare --list-compared`), and a tampering that compares clean FAILS the selftest (it never moves on
to another candidate). Each must fail with its own message naming the variable: a wrong value of a toggling sync signal, of a flop Q,
of an async signal, one wrong bit inside a packed struct vector, one wrong name of a shared-id alias group (that name gets its own id in
the tampered file; its un-tampered partners must not be reported), a wrong constant; a missing, an extra, a wrong-range and a never-valued
variable. Extra and duplicate reconstruction declarations are rejected. A difference only inside the settle window passes. The suite runs it
on `apb_gpio` (sync, Q, async, const, alias required) and `struct_top_ports` (packed struct required).

`--ignore PATH` (a whole signal) still compares the signal and reports `(of which mismatching N)` and `IGNORED-MISMATCH`; it only
keeps it out of the verdict.

The suite also runs the `_full` DPI entry points (4-state, time-stamped; what every non-Verilator simulator calls; under Verilator
only `+MATE_DPI_EVAL_LOG=<file>` selects them) on six cases (`EVALLOG_CASES`: external clocks, async reset, external module,
comb outputs, opposite clock edges, ibex capped at 3000 cycles): the normal port check must report `PASS: 100% match` and the log
must hold eval lines.

### Why sync variables are sampled at their own domain's edge

A sync variable is compared just before every EDGE of its own clock domain, not of the top clock. Sampled at the wrong edge, TB-driven
inputs of other domains differ (verified by sampling the Verilator VCD and the reconstruction at the top clock's edges instead):
* `global_domains_opposite_edges`: `b` and `u_neg.d` (inputs of the negedge domain) differ at 19 of the 20 `clk` posedge samples and
  at 0 of the 19 negedge samples.
* `external_clock_edges_static`: `dp` / `la.d` (domain `g1`, posedge of a gated clock) differ at 44 of 400 `clk` posedges (the
  gate skips edges) and `dn` / `lb.d` (domain `g2`, negedge of a gated clock) at 204 of 400 posedges and 46 of 399 negedges;
  at the domain's own edges (303 `g1` posedges, 302 `g2` negedges) all four match (0 differences).
So the scalars that differed in step 0 were wrong-sampling-edge artifacts of a comparison that did not use the domain's own EDGE
records, not a model bug.

Every exception is a line of `tests/dpi_replay_exceptions.cfg` with its reason. Declaration exceptions (`declared PATH reason`):

* `iface_array_dims` (bus2): Verilator rejects multidimensional interface instances ("Unsupported: Multidimensional
  instances/interfaces"); under VERILATOR the test declares `bus2[6]`. mate accepts `bus2[2][3]` and writes the scopes
  `bus2[0][0]` .. `bus2[1][2]`. The suite checks the member and parameter declarations in all six scopes directly (`check_iface_array_vcd`), and
  every `bus2[i][j].data` / `.valid` value of the reconstruction against its slice of `bus2_snapshot` at the end of every time
  group (`check_iface_array_values`; the snapshot is the six elements concatenated MSB first and IS compared with Verilator, so a
  wrong value or id of one `bus2` name is caught). It compares the descending arrays `busd[3:0]` and `busn[5:4]` directly with
  Verilator.

### Open points

* Multi-cell vectors in a window run show `x` for a piece that was never written (cannot happen after the first scan of a full run).
