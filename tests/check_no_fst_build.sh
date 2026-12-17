#!/usr/bin/env bash
# mate-replay without FST support: configure and build in a FRESH build directory with Verilator hidden (PATH without it,
# VERILATOR_ROOT unset). Expected: CMake warns "built WITHOUT FST support", libmate-replay.a (vcd/query/list/compare/index)
# builds, 'mate-replay vcd' of a recording gives the same VCD as the FST-capable build, and 'mate-replay fst' exits nonzero
# saying it was built without FST support (and why), leaving nothing behind.
#
#   tests/check_no_fst_build.sh BUILD_DIR MODEL_ARCHIVE.a REC IR.json REFERENCE.vcd
# (a retained case of tests/check_dpi_replay.py suite: run.rec, model.mateir.json, recon_plain.vcd; the archive is the
# case's <top>_dpi.a). Run inside the dev container (scripts/docker-run.sh).
set -euo pipefail
build=$(realpath -m "${1:?BUILD_DIR}"); model=$(realpath "${2:?MODEL_ARCHIVE}"); rec=$(realpath "${3:?REC}")
ir=$(realpath "${4:?IR}"); ref=$(realpath "${5:?REFERENCE.vcd}")
cd "$(dirname "${BASH_SOURCE[0]}")/.."
[[ ! -e "$build" ]] || { echo "FAIL: $build exists (the build must be fresh)"; exit 1; }
# CMake's find_program also searches the system prefixes (/usr/local/bin...), not only PATH: ignore the directories
# that hold verilator as well
ignore=""
if vexe=$(command -v verilator); then
    ignore="$(dirname "$vexe");$(dirname "$(readlink -f "$vexe")")"
fi
path=""
IFS=: read -ra dirs <<<"$PATH"
for d in "${dirs[@]}"; do [[ -x "$d/verilator" ]] || path="${path:+$path:}$d"; done
export PATH="$path"; unset VERILATOR_ROOT
if command -v verilator >/dev/null; then echo "FAIL: verilator is still visible"; exit 1; fi
cmake --preset dev -B "$build" ${ignore:+-DCMAKE_IGNORE_PATH="$ignore"} 2>&1 | tee "$build.configure.log"
tr -s ' \n' ' ' <"$build.configure.log" | grep -q "built WITHOUT FST support (verilator was not found in PATH)" || { echo "FAIL: no 'WITHOUT FST support' message at configure"; exit 1; }
cmake --build "$build" --target mate-replay --parallel
[[ "$(tr -d '\n' <"$build/mate-replay.libs")" == "" ]] || { echo "FAIL: mate-replay.libs should be empty"; exit 1; }
exe="$build/mate-replay-nofst"
c++ -std=c++20 -O2 -Isrc src/replay/replay_entry.cpp "$build/libmate-replay.a" "$build/libmate-rtl-runtime.a" \
    "$build/libmate-mateir.a" "$build/libmate-bit-vector-value.a" "$model" -pthread -o "$exe"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
"$exe" vcd "$rec" --ir "$ir" -o "$work/out.vcd" --threads 1
cmp "$work/out.vcd" "$ref" || { echo "FAIL: the VCD of the build without FST differs from the reference"; exit 1; }
"$exe" index "$rec" >/dev/null
if "$exe" fst "$rec" --ir "$ir" -o "$work/out.fst" --threads 1 2>"$work/err"; then echo "FAIL: 'fst' succeeded without FST support"; exit 1; fi
grep -q "built without FST support (verilator was not found in PATH)" "$work/err" || { echo "FAIL: unexpected message:"; cat "$work/err"; exit 1; }
[[ -z "$(ls -A "$work" | grep -v -e '^out.vcd$' -e '^err$')" ]] || { echo "FAIL: 'fst' left files behind"; exit 1; }
echo "PASS no-FST build: configured with a warning, vcd identical, 'fst' fails: $(tail -1 "$work/err")"
