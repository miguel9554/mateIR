#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "$0")"

# Infer mode reads no domains sidecar, for an external module any more than for
# the top. behavioral_ram's rdata is a model-boundary source -- a signal whose
# driver mate cannot see, exactly like a top input -- so its domain is inferred
# from the flops it reaches rather than declared.
make analyze INFER_TOP_DOMAINS=1 \
    INFERRED_DOMAINS_YAML="$PWD/apb_ram.inferred.domains.yaml" 2>&1 | tee infer.log

python3 - <<'PY'
import json, sys

hierarchy = json.load(open("debug_output/apb_ram/hierarchy.json"))
ram = next(s for s in hierarchy["top"]["submodules"] if s["name"] == "behavioral_ram")
rdata = next(o for o in ram["outputs"] if o["name"] == "rdata")
if rdata.get("sync_kind") != "sync":
    sys.exit(f"expected behavioral_ram.rdata to be inferred sync, got {rdata.get('sync_kind')!r}")
print("ok: external module output inferred from where it sinks")
PY
