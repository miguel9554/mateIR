#!/bin/bash
# Static-only (not in regression until Step 3). usage: check.sh <mate-binary>
# Top domain sourced at an `outputed_at` external output: yaml mode must succeed,
# the registry must hold exactly one clock (clk), and the flop on the gated
# clock must be in it.
set -e
MATE=$(realpath "$1"); here=$(cd "$(dirname "$0")" && pwd); top=$(basename "$here")
w=$(mktemp -d); trap 'rm -rf "$w"' EXIT
cp -r "$here/rtl" "$w/rtl"
(cd "$w" && "$MATE" --analyze --top $top --domains rtl/$top.domains.yaml rtl/*.sv > log.txt 2>&1) \
    || { cat "$w/log.txt"; exit 1; }
python3 - "$w/debug_output/$top/hierarchy.json" <<'PY'
import json, sys
h = json.load(open(sys.argv[1]))
clocks = h['clock_domains']
assert len(clocks) == 1 and clocks[0]['display_name'] == 'clk', clocks
flops = {f['name']: f['clock_domain'] for f in h['top']['flops']}
assert flops.get('qg') == clocks[0]['id'], flops
print("carried source: OK")
PY
