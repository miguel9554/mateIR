#!/bin/bash
# Static-only (not in regression until Step 3). usage: check.sh <mate-binary>
#  1. infer -> emit -> yaml round trip gives an identical hierarchy.json
#  2. yaml mode with the committed domains files (gated clock independent)
#     gives the same hierarchy.json as infer mode
#  3. yaml mode where the sidecar says clk_o carries clk_i's clock: flops
#     clocked by the external output (direct or aliased) are in clk's domain,
#     so the registry has exactly one clock
set -e
MATE=$(realpath "$1"); here=$(cd "$(dirname "$0")" && pwd); top=$(basename "$here")
"$here/../common/hierarchy_roundtrip.sh" "$MATE" "$here"
w=$(mktemp -d); trap 'rm -rf "$w"' EXIT
mkdir "$w/a" "$w/b"; cp -r "$here/rtl" "$w/a/rtl"; cp -r "$here/rtl" "$w/b/rtl"
(cd "$w/a" && "$MATE" --analyze --top $top --domains rtl/$top.domains.yaml rtl/*.sv > log.txt 2>&1) \
    || { cat "$w/a/log.txt"; exit 1; }
(cd "$w/b" && "$MATE" --analyze --top $top --infer-top-domains rtl/*.sv > /dev/null 2>&1) \
    || { echo "infer run failed"; exit 1; }
diff "$w/a/debug_output/$top/hierarchy.json" "$w/b/debug_output/$top/hierarchy.json" \
    || { echo "yaml-mode and infer-mode hierarchy.json differ"; exit 1; }
mkdir "$w/c"; cp -r "$here/rtl" "$w/c/rtl"
cat > "$w/c/rtl/ext_clkgate.domains.yaml" <<'YAML'
module_name: ext_clkgate
clock_domains:
  clk_i:
    source: clk_i
    polarity: posedge
    outputed_at:
    - clk_o
    inputs_outputs:
    - en_i
YAML
cat > "$w/c/rtl/$top.domains.yaml" <<YAML
module_name: $top
resets:
  rst_n:
    polarity: negative
clock_domains:
  clk:
    source: clk
    polarity: posedge
    inputs_outputs:
    - en
    - d
    - dg
    - qi
    - qd
    - qa
YAML
(cd "$w/c" && "$MATE" --analyze --top $top --domains rtl/$top.domains.yaml rtl/*.sv > log.txt 2>&1) \
    || { cat "$w/c/log.txt"; exit 1; }
python3 - "$w/c/debug_output/$top/hierarchy.json" <<'PY'
import json, sys
h = json.load(open(sys.argv[1]))
assert len(h['clock_domains']) == 1, h['clock_domains']
for f in h['top']['flops']:
    assert f['clock_domain'] == 0, f
print("same-source variant OK: one clock, all flops on it")
PY
echo "check OK"
