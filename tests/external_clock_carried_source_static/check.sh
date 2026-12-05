#!/bin/bash
# Static-only (not in regression until Step 3). usage: check.sh <mate-binary>
# Top domain sourced at a DERIVED (`derived_from`) external output: yaml mode must
# succeed, the registry holds two clocks (clk and the gate's own output clock)
# and the flop on the gated clock is on the latter, derived from clk.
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
names = {c['display_name']: c for c in clocks}
assert len(clocks) == 2 and set(names) == {'clk', 'u1.clk_o'}, clocks
assert 'derived_from' not in names['clk'], names['clk']
assert names['u1.clk_o']['derived_from'] == names['clk']['id'], names['u1.clk_o']
flops = {f['name']: f['clock_domain'] for f in h['top']['flops']}
assert flops.get('qg') == names['u1.clk_o']['id'], flops
assert flops.get('qi') == names['clk']['id'], flops
print("derived source: OK")
PY
