# Plan: run real programs on ibex_top (DPI vs Verilator)

Status: DONE (2026-12-05). Branch `ibex-top-programs`.
Side plan of `docs/scratch/plan_frontend_semantics.md`.

## Why
`tests/ibex_top` has only ever been compiled (`work/static`). Its `tb/uut_tb.sv` is an empty
stub (no clock, reset, or `$finish`), and it is not in `tests/regression_tests.txt`. Every
"ibex_top pass" in `docs/scratch/plan-external-clocks.md` is a static compile pass. `tests/ibex_core`
does simulate, but with LFSR instruction/data, so it never executes a real program. Nothing
checks at runtime the gated-clock, derived-clock and external-module (`prim_ram_1p`,
`prim_clock_gating`) work on a real core.

## Approach
Reproduce upstream Ibex `examples/simple_system` inside `tests/ibex_top/tb/uut_tb.sv`: memory
map, program loading, and end of test. Programs come from `external/ibex/examples/sw`. They
are built in a separate RISC-V GCC docker image and the resulting `.vmem` files are checked
in, so the test does not need the toolchain.

Upstream facts (`external/ibex`, upstream HEAD eede2fbb plus local untracked additions):
- Memory map (`examples/simple_system/rtl/ibex_simple_system.sv:113-118`): RAM at
  `0x100000` (1 MB), sim_ctrl at `0x20000`, timer at `0x30000`. `boot_addr_i = 0x100000`,
  and the first instruction is at boot_addr + 0x80.
- sim_ctrl (`examples/sw/simple_system/common/simple_system_regs.h`): +0x0 is OUT (one ASCII
  char per write), +0x8 is CTRL (writing 1 halts). Timer: MTIME +0x0/+0x4, MTIMECMP +0x8/+0xC.
  `irq_timer_i = mtime >= mtimecmp`.
- Software build (`examples/sw/simple_system/common/common.mk`): `CC = riscv32-unknown-elf-gcc`,
  `ARCH ?= rv32imc`, `-mabi=ilp32`. The vmem comes from
  `srec_cat ... -binary -offset 0x0000 -byte-swap 4 -o X.vmem -vmem`, which gives 32-bit
  words at word offsets relative to the RAM base, loadable with `$readmemh` into
  `logic [31:0] mem[]`. The link script puts code at 0x100000 (192 kB) and the stack at
  0x130000 (32 kB).
- Programs: `hello_test` (about 480 cycles; uses timer interrupts), `coremark`
  (`examples/sw/benchmarks/coremark`, long), `pmp_smoke_test` (needs PMPEnable=1),
  `dit_test` and `dummy_instr_test` (SecureIbex features).
- Upstream recommends the lowRISC prebuilt toolchain (`lowrisc-toolchain-gcc-rv32imcb`,
  GitHub releases of lowRISC/lowrisc-toolchains). It also needs `srecord`.

Known risk: `tests/ibex_top/rtl/ibex_top.sv` has `ICache = 1'b1`, and `prim_ram_1p` is an
external module (`tests/ibex_top/rtl/prim_ram_1p.external.yaml`). This test is the first DPI
run of ibex_top, so the DPI build may fail or mismatch. That is a finding: stop and report it.
Do not fix the compiler inside this plan.

## Rules
Same as `docs/scratch/plan_frontend_semantics.md` Rules: heavy runs go through `scripts/remote.sh`, no sanitized runs,
PASS is the `PASS: 100% match` sentinel, and every simulation must reach `$finish`. Don't
touch `external/ibex` (untracked vendored copy) beyond reading it.

## Step 1: RISC-V toolchain image and checked-in programs
Goal: a separate docker image with RISC-V GCC and srecord, plus a script that builds the
upstream programs into `.vmem` files committed under `tests/ibex_top/sw/`.
Files:
- `Dockerfile.riscv`: Ubuntu base with the lowRISC prebuilt `rv32imcb` toolchain at a
  pinned release (verify a sha256), plus `srecord`, `make` and `python3`. It must not be
  based on mate-dev.
- `scripts/build_riscv_image.sh`, which builds image `mate-riscv:latest` (follow
  `scripts/build_verilator_image.sh` style). Don't add it to `scripts/docker-build.sh`.
- `scripts/riscv-run.sh`: same contract as `scripts/docker-run.sh` (uid/gid, bind-mount the
  repo at the same path, `-w $(pwd)`), using `mate-riscv:latest`.
- `tests/ibex_top/sw/build.sh`: for each program in a list, copy it from
  `external/ibex/examples/sw` to a scratch dir under `build/`, run the upstream make with
  `ARCH=rv32imc`, and write `tests/ibex_top/sw/<prog>.vmem`. Never build inside
  `external/ibex`. Initial list: `hello_test`, `coremark` (with the smallest iteration
  count; record its cycle count from upstream's Verilator simple system, if quick, in
  `tests/ibex_top/sw/README.md`).
- `tests/ibex_top/sw/README.md`: provenance (upstream commit, toolchain release, ARCH), and
  how to rebuild.
Acceptance: `scripts/build_riscv_image.sh && scripts/riscv-run.sh tests/ibex_top/sw/build.sh`
exits 0. The `.vmem` files exist and start with `@00000000`. Rerunning gives byte-identical
output. `hello_test.vmem` matches `external/ibex/examples/sw/simple_system/hello_test/hello_test.vmem`
(a local upstream build) or the difference is explained.

## Step 2: ibex_top simple-system testbench
Goal: `tests/ibex_top/tb/uut_tb.sv` runs `hello_test` to completion under
`make simulate DPI=1`.
Files: `tests/ibex_top/tb/uut_tb.sv` only. Don't touch `tb/generated/`, the RTL, the
sidecars, or `tests/common/`. Follow `skills/testcase-rules/SKILL.md` (async initial blocks
per signal, all synchronous driving in `always @(posedge _if.clk_i)` with NBA, reset with an
unasserted→asserted edge as in `tests/ibex_core/tb/uut_tb.sv`).
Contents:
- Clock 10 ns and reset as in `tests/ibex_core/tb/uut_tb.sv`.
- Static inputs: `boot_addr_i = 32'h0010_0000`, `hart_id_i = 0`, `fetch_enable_i = IbexMuBiOn`,
  `test_en_i = 0`, `ram_cfg_* = prim_ram_1p_pkg::RAM_1P_CFG_DEFAULT`,
  `scramble_key_valid_i = 0`, key and nonce 0, `debug_req_i = 0`, all IRQs 0 except
  `irq_timer_i`, `*_err_i = 0`, `*_intg_i = 0`.
- 1 MB word RAM `logic [31:0] mem [0:262143]`, filled by `$readmemh` from the file named by
  plusarg `+PROG=<path>` (default: `hello_test.vmem` in `tests/ibex_top/sw/`; resolve the
  path relative to `work/verilator`).
- Instruction and data ports: grant in the same cycle as the request, rvalid and rdata one
  cycle later (match the upstream bus timing where simple). Data writes honour `data_be_o`.
- sim_ctrl: a write to OUT does `$write("%c")`. A write to CTRL with bit 0 set prints
  `IBEX_HALT` and calls `$finish` a few cycles later.
- Timer: mtime increments every cycle; mtimecmp is writable; `irq_timer_i <= mtime >= mtimecmp`.
- A watchdog `initial` block calls `$finish` after a bound (5x the expected cycles) and
  prints `IBEX_TIMEOUT`. No assertions or `$error` (TBs drive only).
Acceptance (on the server):
`scripts/remote.sh scripts/docker-run.sh make -C tests/ibex_top/work/verilator simulate DPI=1`
prints the hello_test text ("Hello simple system"), then `IBEX_HALT` and
`PASS: 100% match`. A mate error, a DPI build failure, or a mismatch: stop and report the
first error and where it is (expected risk, see above). Don't change the compiler.

## Step 3: regression and coremark
Goal: ibex_top in the gate; coremark run once manually.
- Add `ibex_top PASS` to `tests/regression_tests.txt` next to `ibex_core`.
- `tests/regression.py`: add support for an extra required stdout sentinel for each test (e.g. an
  optional third field or a small dict in regression.py; pick the minimal option that matches the
  file format) and require `IBEX_HALT` for ibex_top. Other tests behave the same as before.
- Manual: `make ... simulate DPI=1 PLUSARGS=+PROG=<coremark.vmem>`, recording wall time and
  the result in Progress. If the time is reasonable (< ~10 min), ask the user whether it
  becomes a regression entry.
Acceptance: full regression job (`scripts/remote.sh --job ...`) is green, including
ibex_top; fuzz `tools/fuzz/check.py` is not needed (no compiler change).

## Decisions (user)
- 2026-12-05: the regression must also require `IBEX_HALT` for ibex_top (a per-test extra
  required sentinel; small `tests/regression.py` change in Step 3). A hang that matches in RTL and DPI
  must fail.

## Progress
- 2026-12-05: plan drafted.
- 2026-12-05: Step 1 DONE (c1af444). Toolchain: lowRISC GCC 20250710-1 (GCC 10.2; later releases are clang-only). hello_test.vmem is identical to the upstream local build. Upstream Verilator simple_system: hello_test 13268 sim cycles (pcount 477), coremark 476986 sim cycles (pcount 406393). Coremark is built by its own Makefile with -march=rv32im -O3. The vmems start with an srecord comment line, then @00000000.
- 2026-12-05: Step 2 TB written (uncommitted). RTL-only run: hello_test prints its text and IBEX_HALT at ~13280 cycles. DPI BLOCKED: Verilator rejects `.Aw(8)` in generated ibex_top_dpi.sv: prim_ram_1p's header `localparam Aw` is stored in Module::parameters (syntax_helpers.cpp:66-69 ignores the keyword) and dpi_codegen.cpp:559-567 emits all of them. Fix A (classify header localparams correctly) is waiting for a user decision. TB TODO: register gnt (it is combinational `always @*` now; this breaks the testcase rules).
- 2026-12-05: Step 2 DONE (d0f2f08), with the localparam fix in the tree (not yet committed). hello_test DPI PASS at 138105 ns. coremark DPI PASS over ~569k cycles, ~35 s wall, "Correct operation validated". Server runs need `scripts/remote.sh scripts/docker-run.sh ...`; strip `[PROGRESS` lines to read program text.
- 2026-12-05: localparam fix committed (32758ae), after an Opus review and a follow-up for keyword-less declarations. dfg_diff ibex_core is IDENTICAL to HEAD. Interface header localparams can still be overridden: existing behaviour, out of scope.
- Step 3 adds coremark as a second regression entry (35 s wall); the user didn't object.
- 2026-12-05: Step 3 DONE (5cbc5c7). Gate: regression 422/422 (job ibtop-gate) including ibex_top and ibex_top:coremark. Negative check: a +MAX_CYCLES=2000 run FAILs on the missing IBEX_HALT. Fuzz: 0 transitions ([all] 57/100, [restricted] 100/100), after `scripts/remote.sh --migrate-shared` copied the legacy fuzz/ref caches into the shared dir.
