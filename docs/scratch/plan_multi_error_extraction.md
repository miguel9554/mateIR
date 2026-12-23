# Plan: report all extraction errors in one run

Status: step 1 done and reviewed (2026-12-14), uncommitted. Includes follow-ups: per compilation-unit-member catch (classes recorded once), buildIR safety net, per-module flop-discovery snapshot. Build server (ws multi-error-extraction, job mee): build OK, regression 435/435 (new test multi_extraction_errors_fail). Cheshire now reports 1010 extraction errors in one run. Open nits: sort comparator with unlocated errors (unreachable today); errors thrown without loc now get a fallback loc prefix (intended).

## Why

`mate` stops at the first `CompilerError`. On a large design (Cheshire SoC) every unsupported construct costs one compile round. All errors hit so far come from the extraction phase (`buildIR`, `src/frontends/systemverilog/systemverilog_frontend.cpp:59`), a syntax walk over every module/interface/package with no name lookup. That makes it safe to collect errors there and stop before elaboration.

Out of scope: collecting errors in elaboration or passes (large, cascade-prone); deferring errors to reachable-from-top modules (option c, possible follow-up); printing slang syntax diagnostics (possible follow-up).

## Step 1 — collect extraction errors, report all, exit before elaboration

Goal: one `mate` run prints every extraction-phase error, each with a source location where one can be determined, and exits non-zero without running elaboration.

Files: `src/frontends/systemverilog/passes/extractor.{cpp,h}` (`IRBuilderVisitor`, `buildIR`), `src/frontends/systemverilog/systemverilog_frontend.cpp`, optionally `src/frontends/systemverilog/syntax_helpers.cpp`. Error type: `CompilerError` in `src/util/source_loc.h:43`; top-level catch `src/main.cpp:401-406`.

Design:
- `IRBuilderVisitor` keeps a `std::vector<CompilerError>` (or messages + locs). Catch `CompilerError` per module member (member loop, `extractor.cpp:~362`), per package member (`~327`), and around module/interface header extraction (ports/params via `syntax_helpers.cpp`). Record and skip that member/definition; continue the walk.
- Errors thrown without a location (e.g. `syntax_helpers.cpp` "Unsupported port direction" `:202`, `:236`, and `:56`, `:109`, `:140`) get the location of the enclosing syntax node attached at the catch site.
- After the walk, if any errors: print each as `ERROR: <loc>: <msg>` (same format as today's single error) in source order, then fail with exit 1 (e.g. throw a final CompilerError summarizing "N extraction errors", or return non-zero through existing flow). Elaboration must not run.
- Do not catch `NotConstant` probes or change any other phase. Error message text must stay unchanged.

Constraints: no behavior change for designs without errors; existing FAIL tests match by substring + non-zero exit (`tests/regression.py:377-415`), keep them passing. Add one FAIL regression test with two independent extraction errors in two modules (e.g. an `initial` block in one, `always_latch` in another) and check both messages appear — follow the repo's add-testcase / testcase-rules skills; if the harness only supports one expected substring, assert the second error appears and note it.

Acceptance:
- `scripts/docker-run.sh make dev` builds.
- `scripts/docker-run.sh python tests/regression.py` passes (or same pass/fail set as on `main` before the change; record baseline first).
- New test passes; a manual run on the new test's RTL shows both errors with locations.
