# ibex_top test programs

Prebuilt `.vmem` images of upstream Ibex `simple_system` programs, checked in so the test
does not need a RISC-V toolchain. Loadable with `$readmemh` into `logic [31:0] mem[]` (word
offsets relative to the RAM base 0x100000).

Provenance:
- Sources: `external/ibex` at upstream commit eede2fbbef007d53cafbd85d937b897751c40a54
  (`examples/sw/simple_system`, `examples/sw/benchmarks/coremark`, `vendor/eembc_coremark`).
- Toolchain: lowRISC `lowrisc-toolchain-gcc-rv32imcb-x86_64-20250710-1.tar.xz`
  (GCC 10.2.0, crosstool-NG 1.26.0_rc1), sha256
  `7da91ebcef42d60324d58d7b099855debac6c99172244df49d06bf4d9f461f5f`. This is the last
  lowRISC release that ships GCC; later releases are clang-only. Plus srecord (Ubuntu 24.04).
- `ARCH=rv32imc` (hello_test, upstream `common.mk`: `-Os -mabi=ilp32 -mcmodel=medany`).
  coremark uses its own port makefile (`-march=rv32im -O3`, no compressed instructions) with
  `ITERATIONS=1` (upstream default is 10).
- `hello_test.vmem` is byte-identical to the local upstream build in
  `external/ibex/examples/sw/simple_system/hello_test/`.

Rebuild (from the repo root; output is byte-identical on rerun):

    scripts/build_riscv_image.sh && scripts/riscv-run.sh tests/ibex_top/sw/build.sh

Sources are copied to `build/ibex_top_sw/`; `external/ibex` is never modified.

Reference cycle counts, from upstream's Verilator simple system
(`Vibex_simple_system --raminit=<prog>.vmem`, run from a scratch dir):
- hello_test: 477 cycles (pcount), 13268 simulated cycles until exit.
- coremark (ITERATIONS=1): 406393 cycles (pcount), 275426 instructions retired,
  476986 simulated cycles until exit; validation output "Correct operation validated".
