#!/usr/bin/env bash
set -e
# Build the RISC-V toolchain image (mate-riscv:latest) used by tests/ibex_top/sw/build.sh.
# --network=host is required at build time so apt and curl can reach the internet.
# The Dockerfile needs no repo files, so it is sent as the only build context via stdin.
cd "$(dirname "$0")/.."
docker build --network=host -t mate-riscv:latest -f - . < Dockerfile.riscv
