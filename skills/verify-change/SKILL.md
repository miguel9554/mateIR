---
name: verify-change
description: Verify a compiler change against HEAD or any git rev without hand-built worktrees or probe tests. Use this for acceptance checks and reviews: build a reference binary, probe a snippet, diff per-pass DFGs, run the fuzz regression check, time the ibex compile.
---

All tools run from the host, wrap docker themselves (they re-exec through
`scripts/docker-run.sh`; inside the container they run directly) and fail loudly with a message.
Each has `--help`. Never use git stash/checkout/reset in the main tree to get a reference build.

**Run them on the build server, not locally**: `scripts/remote.sh <tool> <args>` syncs the tree
(uncommitted changes included) to the LAN server and runs the command there (see
`build_server.md`). E.g. `scripts/remote.sh tools/fuzz/check.py`,
`scripts/remote.sh tools/probe.py build/x/p.sv --top m --ref HEAD`; copy artifacts back with
`scripts/remote.sh --fetch build/<path>`. Probe snippets go in `build/snippets/` (synced by
remote.sh; the rest of `build/` is not). Only one agent may use the server at a time. Perf numbers are only comparable on the
same machine.

## Tools

`scripts/ref_build.sh <rev>` prints `build/ref/<hash>/mate`. `<rev>` is resolved to a 7-char hash;
the build is `git archive` of that rev into `build/ref/src-<hash>/` (external/ symlinked to the main
tree's), `cmake --preset dev`, then artifacts copied out and the source removed. Output dir
`build/ref/<hash>/` holds `mate`, the three DPI libs and that rev's `src/` headers. Cached: a second
call returns in ~0.2 s; `rm -rf build/ref/<hash>` to force a rebuild. First build is minutes.

`tools/probe.py f.sv --top m [--ref REV]... [--mate BIN]... [--cycles N] [--keep]`
Scratch test under `build/probe/run-*` (deleted unless `--keep`): domains yaml (clock `clk`/`clock`,
reset `rst_n`/`rstn`/`reset_n` negative or `rst`/`reset` positive, all other ports in the clock
domain), TB with reset then random inputs from `tb_pkg::next_lfsr`, `$finish` after N cycles
(default 200), Verilator `-Wno-fatal`. Runs the normal DPI flow per binary (default
`build/dev/mate` labelled `work`; `--mate` replaces it, `--ref` adds a rev) and prints
`<label>: PASS | MISMATCH <line> | MATE_ERROR <line> | BUILD_FAIL <line>`; exit 1 unless all PASS.
Top needs a clock port (add an unused `input clk` for combinational snippets); ports must be scalar
or one numeric packed range; other modules in the file are children. Use `--keep` to inspect the
generated RTL/TB or to re-run by hand.

`tools/dfg_diff.py --a BIN --b BIN (--tests t1,t2 | --all-pass) [--jobs 8]`
Takes each test's mate command from its Makefile (`make -n`), drops the `--dpi-*` options, adds
`--dump-passes`, runs both binaries, and compares `debug_output/<top>/*.json|txt` per pass after
normalizing `$anon_enum_<hex>` and `0x<hex>` names. Prints IDENTICAL, or the first differing pass
with op-count deltas and the first differing node (changed fields A vs B). `--all-pass` is every PASS
test in `tests/regression_tests.txt` (~3 min). Exit 1 on any DIFF/MATE_FAIL. Intended differences
(e.g. an added `loc`) show up as DIFF: judge them, do not suppress them.

`tools/fuzz/check.py [--jobs 8] [--update-ref]`
Fuzz seeds 0:100 in both configs (all features; `--disable dynamic,dynpart,struct`), writes
`build/fuzz/last_{all,restricted}.txt`, compares to `build/fuzz/ref_{all,restricted}.txt`, prints
`[config] seed N: OLD -> NEW`. Exit 1 if a seed that was PASS is not. Timeout CRASHes are re-run
alone first. Needs a current `build/dev/mate`. `--update-ref` stores this run as the new reference:
only after the change is accepted (the refs live in gitignored `build/`, so record meaningful
changes in docs/plan.md).

`scripts/perf_ibex.sh [--mate BIN] [--runs 3]`
Times `mate --dpi-lib` on ibex_core using the command from its Makefile; prints every run and the
median; warns when loadavg > cores/2; exit 1 if mate fails. Baseline 13.34 s, accept within 10%.
Compare a rev with `--mate build/ref/<hash>/mate` run back to back with the working tree.

## When to use what

Acceptance check (after every change): `python tests/regression.py` for the touched area, plus the
cheap tools that match the diff. A changed lowering/elaboration path: `tools/probe.py` on a snippet
per behaviour the brief claims, with `--ref HEAD` to show before/after; `tools/dfg_diff.py --a
build/ref/<hash>/mate --b build/dev/mate --tests <affected>` to confirm only the intended nodes
moved. A refactor claimed to be behaviour-neutral: `--all-pass` must be all IDENTICAL.

Full review (public interfaces, concurrency/reset/CDC, compiler semantics, end of a plan step):
all of the above plus `tools/fuzz/check.py` (no PASS may regress) and `scripts/perf_ibex.sh`
(within 10% of baseline, run on a quiet machine, same-session comparison against the ref binary
when the numbers are borderline). Report the actual tool output, not a paraphrase.
