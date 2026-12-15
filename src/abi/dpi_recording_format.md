# MATE_DPI_RECORD recording format (version 1)

Written by a generated DPI model started with `+MATE_DPI_RECORD=<path>` (Verilator only; the
recorder lives in `src/abi/dpi_recorder.{h,cpp}`, the hooks in `src/dpi_codegen/dpi_codegen.cpp`
and `src/abi/abi_native.cpp`). Decoder: `tools/dpi_record_dump.py`. Plan and rationale:
`docs/plan_dpi_recording.md` (local, not tracked).

A recording is ONE global stream: a header, then records in the order things happened in the
model. Reading from the start gives the complete state (every input, every flop Q) at every
record. It is cycle-based: final settled values only, never the time evolution of comb logic.

## Primitives

- `varint`: unsigned LEB128. `svarint`: zigzag (`(v << 1) ^ (v >> 63)`) then varint.
- `str`: varint byte length + UTF-8 bytes. `u64le`: 8 bytes little-endian.
- `value(w)`: the low `ceil(w / 8)` bytes of the signal's little-endian word array (a width-`w`
  signal always takes exactly that many bytes; no index, no padding).
- All multi-byte integers are little-endian (header byte 10 records it; big-endian hosts are
  rejected by the recorder).

## File layout

    magic        8 bytes  "MATEREC\0"
    version      u16 LE   1
    endianness   u8       1 = little-endian
    reserved     u8       0
    body_len     u64 LE   byte length of the header body
    body         body_len bytes (below)
    records      until EOF

### Header body

    str     mate_version         build that generated the model (hash of src/**)
    str     ir_hash              FNV-1a 64 (hex) of the MateIR JSON the model was generated from
                                 (the --ir file's bytes, or the serialization of the compiled IR)
    str     layout_hash          FNV-1a 64 (hex) of the "layout section" below (names, widths,
                                 word offsets, domain tables): a replayer must reproduce it
    str     top                  top module
    str     top_params           --params as given to the frontend run ("K=V,..."); empty when the
                                 model was built from an IR file (the param table below has the
                                 effective values either way)
    svarint time_unit_exp        $timeunit of the wrapper (unit = 10^exp s); every record time is
                                 an integer count of this unit ($time)
    svarint time_precision_exp   $timeprecision
    u8      observables_enabled  0 for a --dpi-no-observables model
    u8      flops_initial_mode   MateFlopsInitial (1 = zero; the DPI wrapper's only mode)
    u8      use_initial_values   1: flops with a declaration initializer start at it
    u8      strict_flop_init     0/1 = --strict-flop-init off/on, 2 = unknown (built from --ir)
    layout section (hashed):
      varint n_inputs; each input (id = position = the ABI input id):
        str leaf_name; str full_path ("input:" + leaf_name); varint width; u8 signed;
        u8 kind (0 async data, 1 sync data, 2 clock, 3 reset); svarint clock_id (-1 none);
        svarint reset_id; varint word_offset (word index in the instance word buffer)
      varint n_clocks; each clock domain (id = position = ABI clock id; one per clock signal+edge):
        str display_name; varint source_input_id; u8 active_edge (1 pos, 2 neg);
        varint n, n x varint sync input ids sampled by this domain;
        varint n, n x varint Q slot ids owned by this domain
      varint n_resets; each reset domain (id = position):
        str display_name; varint source_input_id; u8 active_edge;
        varint n, n x varint Q slot ids its apply writes (reset / set constants)
      varint n_qslots; each recorded flop Q slot (id = position):
        varint width; u8 signed; varint word_offset; svarint clock_id (-1: not in a clock block);
        varint n_names, n x (str full_path, str leaf_name)  -- every observable name aliasing the slot
      varint n_params; each: str module_path; str leaf_name; varint width; u8 signed;
        varint nwords; nwords x u64le

### Signal naming

`full_path` / `leaf_name` are exactly the strings the MATE_DPI_TRACE tracer sees
(`mate_observable_full_path` / `mate_observable_leaf_name`): `full_path` is
`<kind>:<module_path>.<leaf_name>` (`<kind>:<leaf_name>` for the top). The hierarchical and
`MATE_DPI_TRACE_FLAT` VCD names are derived from the pair by `parseFullPath` /
`parseFullPathFlat` in `src/tracer/vcd_backend.cpp`; a replay tool uses the same functions, so
names match the tracer by construction. Inputs are named by `leaf_name` (their only observable
is `input:<leaf_name>`). Q slots list all their aliases; the first is the owner.

## Records

Each record: one byte `kind | (len << 3)` for payload length `len < 31`; otherwise
`kind | (31 << 3)` followed by `varint len`; then `len` payload bytes. Records are therefore
self-delimiting without the header: a reader skips unknown kinds by length.

Every payload starts with `svarint dt`: the record's time minus the previous record's time
(the first record counts from 0). COMMIT and RESET carry the time of the EDGE that created
them, so `dt` may be negative; stream order, not time order, is the order of effects.

| kind | name   | payload after `dt` |
|------|--------|--------------------|
| 0 | INIT   | `varint seed; u8 flops_initial_mode; u8 use_initial_values;` then `value(width)` of EVERY input (id order) and EVERY Q slot (id order). Written right after `mate_instance_init`: keyframe 0 |
| 1 | EDGE   | `varint clock_id;` then entries `(varint input_id, value(width))` for each SYNC data input whose stored value changed since the previous EDGE |
| 2 | COMMIT | `varint clock_id;` then entries `(varint q_id, value(width))` for each Q slot the apply changed |
| 3 | RESET  | `varint reset_id; u8 value;` then entries as COMMIT (slots changed to their reset/set constants). `value` is the reset's active level (1 = active-high) |
| 4 | ASYNC  | `varint v`: `input_id = v >> 1`; for a width-1 signal the value is `v & 1` and nothing follows, otherwise `value(width)` follows |
| 5 | END    | (nothing) written at normal teardown with `dt = 0` (its time is the last record's time, not the end of simulation) |

Semantics (see the plan for the full model):

- INIT holds the state AFTER the power-up reset: any reset reading active at init is applied by
  `mate_instance_init`, and no separate RESET record is emitted for it.

- EDGE is written at a committing edge call, AFTER every earlier COMMIT/RESET of earlier edges
  has been applied (their records precede it) and BEFORE this edge's own pending is created. So
  "state at this EDGE record" (INIT + all earlier records) is exactly the pre-edge state; the
  sync inputs in it are the values the model sampled at this edge. An EDGE with no entries is
  still written (it marks the sampling instant). Reset edge calls write no EDGE; sync input
  changes they store are reported by the next EDGE.
- COMMIT is written where the domain's pending is applied: by the first call that syncs after the
  edge's NBA region (the wrapper's output-group calls wake on every gen change, so with outputs
  that is the edge's own timestep; for a design without output groups the wrapper's `rec_sync`
  process does the same), or by the next edge call. It is stamped with the time of the edge that
  created the pending. An apply that changes no Q slot writes no COMMIT.
- RESET is written when a reset's pending is applied (always, even with no changed slot).
  Clock pendings of the same sync are applied first, so stream order = apply order and reset
  dominance replays correctly.
- ASYNC: every clock edge (committing or not) and reset edge records the new level of the signal
  (after the EDGE / commit of that call); async data inputs are recorded at their own change time
  by a record-mode SV change block (X/Z on them is fatal in record mode).
- Same-timestep ordering is stream order.

## Robustness

Records are buffered and written with `write(2)` at record boundaries only (every 4096
records or 256 KiB, at INIT, at END, on a DPI failure and at `atexit`). A run killed by
`kill -9` therefore leaves a file that decodes cleanly up to its last flushed record (no END
record); a torn final record (writer interrupted inside a write) is detectable by its length.
A keyframe index, if any, is a separate rebuildable file.

## Record mode restrictions

While recording is active any other path that changes Q throws: `mate_instance_init` (re-init)
is the only such ABI entry (there is no write-state / preload / backdoor entry in the ABI). A
model started with both `+MATE_DPI_RECORD` and `+MATE_DPI_TRACE` / `+MATE_DPI_EVAL_LOG`, or under
a non-Verilator simulator, fails at start.
