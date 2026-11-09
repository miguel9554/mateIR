#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "$0")"

# Bootstrap round trip for a design containing a black box.
#
# behavioral_ram.external.yaml declares the module external. Its rdata is a
# model-boundary source -- a signal whose driver mate cannot see, exactly like
# a top input -- so its domain is inferred from the flops it reaches, and its
# clk pin keeps its clock identity through the wiring that reaches it.
emit_dir="$PWD/emitted"
rm -rf "$emit_dir"
mkdir -p "$emit_dir"

make analyze INFER_TOP_DOMAINS=1 \
    INFERRED_DOMAINS_YAML="$emit_dir/apb_ram.inferred.domains.yaml" 2>&1 | tee infer.log

python3 - <<'PY'
import json, sys

hierarchy = json.load(open("debug_output/apb_ram/hierarchy.json"))
ram = next(s for s in hierarchy["top"]["submodules"] if s["name"] == "behavioral_ram")
ports = {p["name"]: p.get("sync_kind") for p in ram["inputs"] + ram["outputs"]}
if ports.get("rdata") != "sync":
    sys.exit(f"expected behavioral_ram.rdata inferred sync, got {ports.get('rdata')!r}")
if ports.get("clk") != "clock":
    sys.exit(f"expected behavioral_ram.clk to stay a clock, got {ports.get('clk')!r}")
print("ok: black box output inferred, clock pin keeps its identity")
PY

# Everything YAML mode needs was emitted, so the same design now compiles with
# the emitted sidecars.
for f in apb_ram.inferred.domains.yaml behavioral_ram.inferred.domains.yaml; do
    test -f "$emit_dir/$f" || { echo "missing emitted $f"; exit 1; }
done

rtl_copy="$emit_dir/rtl"
mkdir -p "$rtl_copy"
cp ../../rtl/apb_ram.sv ../../rtl/behavioral_ram.sv "$rtl_copy/"
cp ../../rtl/behavioral_ram.external.yaml "$rtl_copy/"
mv "$emit_dir"/*.yaml "$rtl_copy/"

# YAML mode discovers <module>.domains.yaml sidecars, so rename the inferred
# files for the round trip.
for f in "$rtl_copy"/*.inferred.domains.yaml; do
    [ -f "$f" ] || continue
    mv "$f" "${f%.inferred.domains.yaml}.domains.yaml"
done

# 'noop' means "mate is already built"; it maps to the dev build directory.
build_preset="${STATIC_BUILD_TARGET:-dev}"
[ "$build_preset" = noop ] && build_preset=dev

"$(cd ../../../.. && pwd)/build/$build_preset/mate" \
    --top apb_ram --domains "$rtl_copy/apb_ram.domains.yaml" \
    "$rtl_copy/apb_ram.sv" "$rtl_copy/behavioral_ram.sv" > roundtrip.log 2>&1 \
    || { echo "round trip through the emitted YAMLs failed:"; tail -20 roundtrip.log; exit 1; }
echo "ok: emitted YAMLs compile in YAML mode"
