#!/usr/bin/env bash
# Build upstream Ibex simple_system programs into checked-in .vmem files.
# Run inside the mate-riscv image from the repo root:
#   scripts/riscv-run.sh tests/ibex_top/sw/build.sh
# Never builds inside external/ibex: sources are copied to build/ibex_top_sw/.
set -euo pipefail

root="$(cd "$(dirname "$0")/../../.." && pwd)"
ibex="$root/external/ibex"
out="$root/tests/ibex_top/sw"
scratch="$root/build/ibex_top_sw"

rm -rf "$scratch"
# Same relative layout as upstream: coremark's Makefile references
# ../../../../vendor/eembc_coremark and ../../examples/sw/simple_system/common.
mkdir -p "$scratch/examples/sw/simple_system" "$scratch/examples/sw/benchmarks" "$scratch/vendor"
cp -r "$ibex/examples/sw/simple_system/common" "$scratch/examples/sw/simple_system/"
cp -r "$ibex/examples/sw/simple_system/hello_test" "$scratch/examples/sw/simple_system/"
cp -r "$ibex/examples/sw/benchmarks/coremark" "$scratch/examples/sw/benchmarks/"
cp -r "$ibex/vendor/eembc_coremark" "$scratch/vendor/"
# Drop any prebuilt artifacts copied from the vendored tree.
find "$scratch" \( -name '*.o' -o -name '*.d' -o -name '*.elf' -o -name '*.bin' \
  -o -name '*.vmem' -o -name '*.dis' -o -name '*.map' \) -delete

make -C "$scratch/examples/sw/simple_system/hello_test" ARCH=rv32imc
cp "$scratch/examples/sw/simple_system/hello_test/hello_test.vmem" "$out/hello_test.vmem"

# ITERATIONS=1: smallest count the upstream coremark build accepts.
make -C "$scratch/examples/sw/benchmarks/coremark" ITERATIONS=1
cp "$scratch/examples/sw/benchmarks/coremark/coremark.vmem" "$out/coremark.vmem"
