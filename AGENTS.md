# Project Instructions

## Project

Synchronous Verilog/SystemVerilog compiler that lowers RTL into `MateIR`.

Top-level sidecar metadata lives in:
- `.domains.yaml` for top input clock/reset/sync/async classification
- `.cdc.yaml` for intentional synchronizer flops

## Core invariant: MateIR

`MateIR` contains:
- the top `Module` hierarchy
- global clock/reset registries
- source file metadata

`Module` contains:
- inputs, outputs, and internal module nodes
- flops
- DFG
- submodule hierarchy

The DFG is not the source of truth. When iterating ports, signals, or flops,
iterate `Module` data structures and bindings, not DFG maps.

## Working rules

- Prioritize correctness and simplicity.
- Never fail silently; throw immediately on bad states.
- Do only the requested work.
- If testing reveals unrelated failures, stop and ask before fixing them.
- Before designating any file or structure as the source of truth, ask first.

## Canonical environment

The repo provides a canonical Docker environment via `Dockerfile` and
`scripts/docker-run.sh`. Prefer running build, test, and compiler commands
through `scripts/docker-run.sh` unless the current environment is already known
to match the repo's toolchain. The wrapper expects the `mate-dev:latest` image,
which can be built with `scripts/docker-build.sh`.

## Slang rules

Allowed:
- `external/slang/include/slang/syntax/SyntaxTree.h`
- `external/slang/include/slang/syntax/SyntaxVisitor.h`
- `external/slang/scripts/syntax.txt` via targeted grep only

Do not read unless explicitly asked:
- generated slang syntax headers
- slang `.cpp`, tests, or docs
- other slang files

## Canonical entry points

Build:
- `make dev`
- `make sanitized`
- `make debug`

Per-test:
- `make -C tests/<name>/work/verilator simulate DPI=1` (Verilator vs DPI model)
- `make -C tests/<name>/work/static stats` (builds the IR, runs `mateq stats` on it)

Regression uses:
- `python tests/regression.py`
- `tests/check_dfg_api_surface.py`
- `tests/check_module_node_api_surface.py`

Regression is DPI-only: every PASS test runs `make simulate DPI=1` in
`tests/<name>/work/verilator`, which builds the generated native DPI model and
compares it against Verilator/RTL. The DPI checker's mismatch signal is a
`$fatal(1)` inside a `final` block, which does not set a non-zero process
exit code, so pass/fail is judged by scanning stdout/stderr for the
`PASS: 100% match` sentinel (or a `DPI and RTL mismatched` line), not the
`make` return code. FAIL tests run a plain `mate` compile and match the
expected error substring.

The DPI build is two mate runs: a frontend run (`mate --emit-ir rtl/generated/<top>.mateir.json
<frontend flags> <sources>`), then `mate --ir <that file> --dpi-lib <codegen flags>`. The IR rule
reruns when the RTL, `DOMAINS_YAML`, mate, or the frontend flags (`FRONTEND_ARGS=...`) change;
the codegen rule reruns when the IR or the DPI link libs change. `make stats` in
`work/static` runs the frontend (with `--emit-ir <top>.mateir.json`) and then `mateq <top>.mateir.json stats`. Regression also round-trips each PASS test's IR (`tests/check_ir_roundtrip.py`) and
checks the language metadata in the IR (`tests/check_lang_metadata.py`).

`--build sanitized` (default `dev`) runs the whole regression — mate, the
generated DPI model, and the final Verilator link — under ASan/UBSan.

`make regression` was removed; run `python tests/regression.py` directly.

## Important files

- `src/main.cpp`: CLI and top-level modes / flags
- `src/frontends/frontend.h`: frontend options
- `src/frontends/systemverilog/systemverilog_pipeline.cpp`: pass order and debug artifact emission
- `src/frontends/systemverilog/domain_facts.h`: domain / CDC fact model
- `src/mateir/module.h`: module / flop / binding invariants
- `src/domains.schema.json`
- `src/cdc.schema.json`

## Debug artifacts

Compiler runs emit under `debug_output/<top>/`, commonly inside per-test work
directories.

Important artifacts:
- per-pass DFG `.json` and `.dot`
- `mateir.json`: the final MateIR (hierarchy, ports, flops, DFGs, clock/reset registries,
  language metadata; schema in `src/mateir/ir_json.h`). Query it with `build/dev/mateq <ir> <command>` (skill `mateq`).
  Consumers load it with `mate --ir <file> --dpi-lib ...` or `mateq <file> ...` instead of recompiling the
  RTL; `--emit-ir <path>` writes an extra copy. mate refuses a file from a different build
  (`mate_version` is a hash of `src/**`).
- flop snapshots around domain / flop passes

Prefer repo tools over ad hoc scripts:
- `tools/dfg_inspect.py`
- `build/dev/mateq` (MateIR queries: hierarchy, flops, domains, fanin/fanout, paths, crossings, diff)
- `tools/vcd_inspect.py`

Shared workflow skills live under `skills/`. 

## Verilator bugs

Log every possible Verilator bug we run into (wrong value, generated C++ that does not compile, legal code
rejected, illegal code accepted) in `docs/verilator_bugs/README.md`, to be analysed and reported upstream later.
Log it in the same change that finds it, and keep it cheap:
- A suspicion is enough: add an entry with status `possible`, the code or snippet, got versus expected, and
  where it was found. Do not stop the current work to investigate or to look for more.
- `confirmed` needs a repro with Verilator only, without mate (`docs/verilator_bugs/<slug>.sv`), and an expected
  value derived from IEEE 1800-2023. That analysis is done later, when the user asks for it.
- A mismatch is still a possible mate bug: never dismiss it as "Verilator is wrong" unless it is confirmed.
- Subagents and reviewers that do not edit files list the bug in their report, and the main session logs it.
- Do not report anything upstream without the user's permission.

## Verification tools

Run from the host; they wrap docker themselves. Use these instead of hand-built worktrees and
probe tests (details: `skills/verify-change/SKILL.md`).

Heavy runs (build, regression, fuzz, dfg_diff, perf, probes) go to the LAN build server, not the
local machine: prefix the command with `scripts/remote.sh` (syncs the tree incl. uncommitted
changes, runs it there under bash; `--no-sync`, `--sync-only`, `--fetch <path>` to copy results
back). Put probe snippets in `build/snippets/` (the only synced part of `build/`). See `build_server.md`. Each agent/checkout gets its own server workspace (`<base>/ws/<name>`; `MATE_REMOTE_WS=<name>` to
choose, default = checkout dirname + path hash), so several agents may use the server at once. A sync
is refused while a detached job runs in the same workspace (use `--no-sync`/`--wait`). Shared by all
workspaces (`MATE_SHARED_DIR`): `ref/<hash>/` caches, fuzz `ref_*.txt`, ccache. `--workspaces`,
`--rm-workspace <name>`, `--jobs --all`, `--migrate-shared` (one-shot copy from the legacy
`/mnt/ssd/build/mateir`); see `build_server.md`.
Example: `scripts/remote.sh scripts/docker-run.sh python3 tests/regression.py`.
Long runs (regression, fuzz, full acceptance) are jobs, not foreground commands, and agents never
poll: `scripts/remote.sh --job <name> <cmd...>` syncs once and starts `<cmd>` detached (logs in the
server-only `build/jobs/<name>/`, never synced or deleted; refuses if `<name>` still runs); then ONE
`scripts/remote.sh --wait <name> [--timeout S]` blocks, prints phases + log tail and exits with the
job's code. Also `--log`, `--jobs`, `--fetch-job <name>`. Inside a job wrap steps in
`scripts/job_phase.sh <phase> <cmd...>` to record durations. Each job records its tree hash
(HEAD + diff + untracked tests/src files); `scripts/remote.sh --tree` prints the current one.
Reviewer rule: rerun acceptance only if `--tree` differs from the job's recorded tree (`--wait`
says SAME/DIFFERS), and still run your own targeted probes. ccache persists in
`MATE_CCACHE_DIR` (default `~/.cache/mate-ccache`; `/mnt/ssd/build/ccache` on the server).
`perf_ibex.sh` waits for a quiet machine (other mate-dev containers, load > `MATE_PERF_MAX_LOAD`).
- `scripts/ref_build.sh <rev>`: cached dev `mate` + DPI libs of any git rev in `build/ref/<hash>/`.
- `tools/probe.py f.sv --top m [--ref <rev>] [--mate BIN]`: random-stimulus DPI-vs-Verilator on a snippet; one PASS / MISMATCH / MATE_ERROR / BUILD_FAIL line per binary.
- `tools/dfg_diff.py --a BIN --b BIN (--tests t1,t2 | --all-pass)`: per-pass DFG diff between two binaries, pointer names normalized. `--all-pass` is slow (~20 min); use it only for behaviour-neutral refactors or on request, otherwise `--tests <targeted>` / `--tests ibex_core`.
- `tools/fuzz/check.py [--update-ref]`: fuzz seeds 0:100, both configs, vs the refs in `build/fuzz/ref_{all,restricted}.txt`; exits nonzero if a seed leaves PASS.
- `scripts/perf_ibex.sh [--mate BIN] [--runs 3]`: ibex_core `--dpi-lib` compile time, median; accept within 10% of the baseline measured on the same machine (server baseline in
  `docs/scratch/plan_frontend_semantics.md` Rules; laptop 13.34 s).
