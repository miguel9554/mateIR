# Fix: --dpi-lib fails when a parent flop's Q drives a submodule input

Repo: /home/miguel/dev/asic/compiler (mate: SystemVerilog -> MateIR compiler with a generated native DPI model). Branch `external-modules`, HEAD cd27aed. Read CLAUDE.md first and follow its delegation rules: explorer, analyst, implementer, reviewer.

## Bug
`mate --dpi-lib` throws on this design (repro already at `build/snippets/pfq.sv`):

    module pfq (input logic clk, input logic rst_n, input logic en, output logic [7:0] o);
        logic en_q;
        always_ff @(posedge clk or negedge rst_n) if (!rst_n) en_q <= 1'b0; else en_q <= en;
        psub u (.clk(clk), .rst_n(rst_n), .en(en_q), .o(o));
    endmodule
    module psub (...);   // o increments when en

Error (from `src/dpi_codegen/dpi_codegen.cpp:3018`):

    internal observable 'internal:u.en' is bound to INPUT node 'en_q.q' that is not a top-level input leaf

The bug predates the current work: it also reproduces at 4de6191 and 7ffed7a. A submodule input port driven directly by a parent flop's Q is ordinary RTL, so this must compile and simulate.

## Task
1. Reproduce: `tools/probe.py build/snippets/pfq.sv --top pfq` (via the build server, see below). Expect MATE_ERROR with the message above.
2. Root cause: dispatch an analyst (model: opus) to explain:
   - why the submodule input observable `u.en` binds to the flop Q node `en_q.q`;
   - why codegen treats that node as an INPUT node;
   - which invariant is wrong: the observable binding, the node's kind, or the codegen check.
   Bring me the root cause and the proposed fix before editing, if the fix changes MateIR invariants, observable naming, or the ABI.
3. Fix it in the right layer. Don't weaken the check to hide the problem. Never fail silently; throw on bad states.
4. Add a regression PASS test (DPI) built from the repro, e.g. `tests/parent_flop_drives_submodule_input/` (use the add-testcase skill and follow testcase-rules). Also add variants:
   - a flop Q through a port into a two-level-deep submodule;
   - Q also used in the parent;
   - a multi-bit Q.

## Constraints
- Heavy runs (build, regression, fuzz, probes) go to the build server: `scripts/remote.sh ...`. Long runs are jobs: `scripts/remote.sh --job <name> <cmd>`, then ONE `scripts/remote.sh --wait <name>`.
- The server can run a stale binary even when `--tree` says SAME. Inside the job, `touch` the edited sources before `make dev`, and check the log shows them compiling.
- Single tests may run locally: `export MATE_CCACHE_DIR=$PWD/build/.ccache-claude`, then `scripts/docker-run.sh ...`.
- Never delete anything under `build/` (especially `build/snippets/`).
- If testing reveals unrelated failures, stop and ask before fixing them.
- Don't commit or push without asking. No co-author line in commits.

## Acceptance
- `tools/probe.py build/snippets/pfq.sv --top pfq` prints PASS.
- The new tests pass: `make -C tests/<name>/work/verilator simulate DPI=1` shows the `PASS: 100% match` sentinel.
- Server gate:
  - `python3 tests/regression.py` is all green (baseline 413/413 at cd27aed, plus the new tests);
  - `tools/fuzz/check.py` reports 0 transitions;
  - `tools/dfg_diff.py --tests ibex_core` against cd27aed is either identical or each difference is explained.
- Reviewer acceptance check after the change (`git diff --stat`, then the reviewer).

When you're done, report the root cause in 2–3 sentences with file:line, the fix, the tests, and the gate numbers.
