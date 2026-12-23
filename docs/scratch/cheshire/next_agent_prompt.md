Finish making mate compile the Cheshire SoC, on branch `cheshire-frontend`.

Read first: `CLAUDE.md`, then `docs/scratch/cheshire/HANDOFF.md`. The handoff has the state, the 29 remaining extraction
errors, the approved scopes, design notes, known issues and how to rerun the Cheshire compile. Skills that help:
`verify-change`, `add-testcase`, `testcase-rules`, `run-tests`, `mateq`.

**Goal:** mate compiles Cheshire (`chs_top`) and produces a MateIR file, so that its clock domains can be analyzed with
`mateq`. Mate has never reached elaboration on Cheshire, so expect a second set of errors after the 29.

**Decisions I made (2026-12-17). Don't ask again:**
1. Assertions: skip concurrent and immediate assertions, printing one warning with file and line for each. No assertion
   support. A failure (or pass) branch may only contain message or stop tasks (`$error`, `$fatal`, `$warning`, `$info`,
   `$display`, `$stop`, `$finish`); anything else in it is an error. Besides the 6 in the list of 29,
   `bus_err_unit_bare.sv` has more at lines 38 and 76.
2. `initial` block (`ariane_regfile_fpga.sv:140`, random memory contents): mate keeps rejecting `initial` blocks. Guard
   this one out in the flattened copy of the sources, as a documented step of `docs/scratch/cheshire/probe/flatten.py`, not by hand.
3. Struct members that are never driven: make them an error with file, line and member name. Count first: if no regression
   test and no Cheshire module breaks, go ahead. Otherwise show me the list and ask.

**Work, in this order, one commit per item:**
1. `$bits(x)` must not count as a read of `x` (Known issues). Small.
2. Skip assertions with a warning, guard the `initial` block in the flattened copy, then undriven struct members
   (decisions above; one commit each).
3. Package imports inside packages and modules. Start from `docs/scratch/cheshire/package-imports.rejected.patch`, but fix why it
   was rejected: names must respect the declaration position in the package, and the import position. Add that test.
4. Interfaces: type parameters in the header, value parameters in the body, modports, defaults.
5. Packed unions: untagged, equal width only; reject the others with a clear message.
6. Elaboration tasks `$fatal`, `$error`, `$warning`, `$info` with constant arguments.
7. After each item rerun the Cheshire compile and record the error count and kinds in the handoff. Then work through the
   elaboration errors that appear. For any construct outside the approved scopes, stop and ask me with a recommendation.
8. Once it compiles, propose the clock-domain analysis. The current run uses `--infer-synchronizers`, which hides
   unsynchronized crossings, and the clock gates are external, so it needs reviewed sidecars first.

**Rules:**
- Work in a new worktree on a new branch off `cheshire-frontend`; the main checkout is mine. Ask me before merging back.
- Never push. Never add a co-author line to commits.
- Never fail silently: an unsupported construct is an error with file and line, never ignored without my approval.
- Every item needs PASS and FAIL tests, an Opus review (these are compiler semantics) and, before its commit, a green
  `tests/regression.py` and `tests/regression.py --vcd`. Also run `tools/fuzz/check.py` and `scripts/perf_ibex.sh` once at the end.
- Don't change an expected test result or add a line to `tests/dpi_replay_exceptions.cfg` to get a pass; ask me.
- Builds and tests run only on the build server: `scripts/remote.sh`, one `--job` and one `--wait`, never polling. The
  laptop has no rsync: `export MATE_RSYNC=/home/miguel/dev/asic/compiler/build/tools-local/rsync`. If the server is
  unreachable, run `/usr/local/bin/wake-server`. Touch edited sources inside the job, or make may skip rebuilding them.
- The flattened Cheshire sources are on the server in workspace `cheshire-frontend-gaps`, under
  `build/codex-cheshire-probe/`. Copy them into your own workspace; don't build in that one.
- Submodules don't initialize in a new worktree ("transport 'file' not allowed"): copy the contents of `external/*` from
  the main checkout without their `.git` files, and skip `external/ibex`.
- Keep `docs/scratch/cheshire/HANDOFF.md` updated after every item, so another agent can continue from it.
