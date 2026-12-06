#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "$0")"

# Bootstrap round trip for a design containing a black box.
#
# behavioral_ram.external.yaml declares the module external, and
# behavioral_ram.domains.yaml (committed, found beside the sources) declares its
# port domains: mate infers only the top. The top is inferred and emitted, then
# the same design compiles in YAML mode with that emitted file.
emit_dir="$PWD/emitted"
rm -rf "$emit_dir"
mkdir -p "$emit_dir"

make analyze INFER_TOP_DOMAINS=1 \
    INFERRED_DOMAINS_YAML="$emit_dir/apb_ram.inferred.domains.yaml" 2>&1 | tee infer.log

python3 - <<'PY'
import json, sys

ir = json.load(open("debug_output/apb_ram/mateir.json"))
ram = next(s for s in ir["top"]["submodules"] if s["name"] == "behavioral_ram")
ports = {n["name"]: n["sync_type"]["kind"] for n in ram["nodes"] if n["role"] in ("input", "output")}
if ports.get("rdata") != "sync":
    sys.exit(f"expected behavioral_ram.rdata sync (from its sidecar), got {ports.get('rdata')!r}")
if ports.get("clk") != "clock":
    sys.exit(f"expected behavioral_ram.clk to stay a clock, got {ports.get('clk')!r}")
print("ok: black box output sync from its sidecar, clock pin keeps its identity")
PY

# Only the top is emitted; the black box's sidecar is the committed one.
test -f "$emit_dir/apb_ram.inferred.domains.yaml" || { echo "missing emitted apb_ram.inferred.domains.yaml"; exit 1; }

rtl_copy="$emit_dir/rtl"
mkdir -p "$rtl_copy"
cp ../../rtl/apb_ram.sv ../../rtl/behavioral_ram.sv "$rtl_copy/"
cp ../../rtl/behavioral_ram.external.yaml ../../rtl/behavioral_ram.domains.yaml "$rtl_copy/"
mv "$emit_dir/apb_ram.inferred.domains.yaml" "$rtl_copy/apb_ram.domains.yaml"

# 'noop' means "mate is already built"; it maps to the dev build directory.
build_preset="${STATIC_BUILD_TARGET:-dev}"
[ "$build_preset" = noop ] && build_preset=dev

"$(cd ../../../.. && pwd)/build/$build_preset/mate" \
    --top apb_ram --domains "$rtl_copy/apb_ram.domains.yaml" \
    "$rtl_copy/apb_ram.sv" "$rtl_copy/behavioral_ram.sv" > roundtrip.log 2>&1 \
    || { echo "round trip through the emitted YAMLs failed:"; tail -20 roundtrip.log; exit 1; }
echo "ok: emitted YAMLs compile in YAML mode"
