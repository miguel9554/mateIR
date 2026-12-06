#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "$0")"

module_name=top_domains_infer_cdc_sidecar_sync_pass
make analyze INFER_TOP_DOMAINS=1 2>&1 | tee mate.log
grep -nF "top input 'async_in' inferred async (sinks: none; synced-into: clk@meta)" mate.log
python3 ../../../common/ir_port_sync_kind.py "debug_output/$module_name/mateir.json" async_in async
