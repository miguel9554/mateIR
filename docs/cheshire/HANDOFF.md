# Handoff: compile Cheshire with mate

Written 2026-12-17. Branch `cheshire-frontend`, local only, not pushed.

## Goal

Analyze the clock domains of the Cheshire SoC (`../cheshire`) with `mateq`. Mate cannot compile
Cheshire yet, so the current work is closing the SystemVerilog frontend gaps that block it.

## State

| Commit | Contents |
|---|---|
| `1969841` | `mateq` skill: inputs mate needs |
| `09f6837` | All extraction errors in one run, write-state model for procedural blocks, static functions |
| `1375b2e` | `translate_off` pragmas, non-ANSI ports, typedef aliases, `localparam type` |

Full regression on the source and tests of `1375b2e`: 506/506 (server workspace
`cheshire-frontend-gaps`, job `finish2`). `09f6837` was not run on its own on top of the DPI
recording commits; its frontend passed 496/496 before them.

Cheshire extraction errors: 1010 → 980 → 295 → 130 → **29** (measured 2026-12-17 with the
`1375b2e` sources and `probe/defs.svh`). Part of the drop from 295 comes from the defines
`SYNTHESIS`, `HPDCACHE_ASSERT_OFF` and `COMMON_CELLS_ASSERTS_OFF`, not from compiler changes.
Mate has never reached elaboration on Cheshire, so expect more errors once these are gone.

## The 29 remaining errors

| Count | Construct | Where (flattened name) | Status |
|---:|---|---|---|
| 9 | Parameters in an interface body | `apb_intf`, `axi_intf` | Approved, not started |
| 2 | Type parameters in an interface header | `obi_intf.sv:9,103` | Approved, not started |
| 8 | `union packed` | `riscv_pkg.sv:221,821`, `idma_generated.sv` (6) | Approved, not started |
| 2 | Elaboration `$fatal` / `$error` | `axi_fifo_delay_dyn.sv:279`, `cva6_accel_first_pass_decoder_stub.sv:30` | Approved, not started |
| 1 | Import inside a package | `cheshire_pkg.sv:13` | Draft patch rejected in review, see below |
| 5 | Concurrent assertions | `axi_vga.sv:244,250`, `instr_decoder.sv:86`, `acc_dispatcher.sv:386,431` | **Needs a user decision** |
| 1 | Immediate assertion (`assert final`) | `bus_err_unit_bare.sv:40` | **Needs a user decision** |
| 1 | `initial` block | `ariane_regfile_fpga.sv:140` | **Needs a user decision** |

The last seven have no guard around them in the source. The user does not want assertion support and
expected all of these to be guarded, so ask before choosing between ignoring them, making the modules
external, or something else.

## Scopes the user approved

- **Interfaces:** header type parameters, body value parameters, modports, defaults. Type-parameter
  overrides can come later.
- **Unions:** packed, untagged, equal width only. Reject the others with a clear message.
- **Elaboration tasks:** `$fatal`, `$error`, `$warning`, `$info` with constant arguments. Fatal and
  error stop compilation; warning and info print and continue.
- **Package imports:** `pkg::name` and `pkg::*`, inside packages and modules.
- No class support: the CVA6 tracer classes are guarded out.

## Package imports: why the patch was rejected

`package-imports.rejected.patch` is a starting point, not something to apply as is.
`addPackageImportView` (`symbol_table.cpp`) copies the package's final name table, so a function that
uses a wildcard-imported `Mask` silently binds to a package-local `Mask` declared *after* it. The view
must respect declaration position as well as import position; add a test for that case. The patch was
never built or run. Its `src/` part still applies:
`git apply --exclude=tests/regression_tests.txt docs/cheshire/package-imports.rejected.patch`, then
add the test list entries by hand.

## Elaboration tasks: design notes (from a read-only analysis, not implemented)

- Allow `ElabSystemTask` in `extractor.cpp` and push it into `UnresolvedModule::generateBlocks`.
- Handle it only in `resolveGenerateMemberInPlace`, so it fires only for selected generate branches
  and instantiated modules.
- The CVA6 `$error` string uses backslash-newline, which `constant_eval.cpp` does not handle.
- Both Cheshire uses look unreachable from `chs_top` in the default configuration, so they should not
  fire.

## Known issues

- **Existing bug, not fixed:** a plain `typedef struct { ... }` is recorded as packed
  (`is_packed: true`). `!syntax.packed.isMissing()` is true for an absent keyword, because slang gives
  an empty token, not a missing one. Test the token itself (`if (syntax.packed)`). Places:
  `elaboration/type_resolve.cpp:700`, `elaboration/generate_elaboration.cpp:544`. Fixing it may make
  mate reject designs it accepts now; ask the user first.
- `tools/gen_tb.py` makes top-level ports with a `$unit` typedef 1 bit wide. Keep test top ports
  explicit.
- `tests/nonansi_port_ok/work/*/Makefile` are copies of the shared Makefiles, not symlinks.

## Rerunning the Cheshire compile

Mate takes no include paths or file lists, so a script expands the includes of each source into
numbered files. `probe/` holds what is needed:

- `flatten.py <work dir> <flist>`: writes `<work dir>/flat/` and `flat.txt`. Make the flist in the
  `../cheshire` checkout with `bender script flist-plus -t rtl -t cva6 -t cv64a6_imafdchsclic_sv39_wb`.
  Bender is not installed on the laptop; the local Docker image `cheshire-mate:local` has it.
- `sources.txt`: the flattened files to compile. `stream_intf.sv`,
  `axi_stream_intf.sv` and `pad_functional.sv` are left out.
- `chs_top.sv`: wrapper with `cheshire_pkg::DefaultCfg`. `defs.svh`: the defines.
- `sidecars/`: external-module files for memories and clock cells. Copy them into `flat/`.
- `run.sh <mate> <defs> wrapped`: run it from the work directory.

The flattened sources are already on the build server, in workspace `cheshire-frontend-gaps` under
`build/codex-cheshire-probe/`. The defines file is called `defs_cva6_synth.svh` there. After building
mate in that workspace:

```bash
export MATE_REMOTE_WS=cheshire-frontend-gaps
scripts/remote.sh --no-sync scripts/docker-run.sh bash -c \
  'cd build/codex-cheshire-probe && bash run.sh ../dev/mate defs_cva6_synth.svh wrapped > out.log 2>&1; tail -1 out.log'
```

The run uses `--infer-top-domains` and `--infer-synchronizers`. With the second flag `mateq crossings`
cannot reveal an unsynchronized crossing, and the clock gates are external, so the final domain
analysis needs reviewed sidecars.

## Working rules

- Builds, regressions and probes run only on the build server, through `scripts/remote.sh`.
- Do not push. Do not add a co-author line to commits.
- The other untracked files in the checkout are unrelated to this task.

## Next steps

1. Get the user's decision on the seven unguarded assertions and `initial` block.
2. Fix and land package imports.
3. Interfaces, then packed unions, then elaboration tasks. They overlap in `extractor.cpp`.
4. Rerun the Cheshire compile after each, and deal with the elaboration errors that appear.
5. Run the clock-domain analysis.
