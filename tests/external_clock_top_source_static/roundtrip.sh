#!/bin/bash
# Static-only (not in regression until Step 3). Top input/output ports in a
# domain whose source is an external instance output (`w.u1.clk_o`); the
# infer -> emit -> yaml round trip must give an identical hierarchy.json, and the
# committed domains files must give the same hierarchy.json as infer mode.
# usage: roundtrip.sh <mate-binary>
set -e
MATE=$(realpath "$1"); here=$(cd "$(dirname "$0")" && pwd); top=$(basename "$here")
"$here/../common/hierarchy_roundtrip.sh" "$MATE" "$here"
w=$(mktemp -d); trap 'rm -rf "$w"' EXIT
mkdir "$w/a" "$w/b"; cp -r "$here/rtl" "$w/a/rtl"; cp -r "$here/rtl" "$w/b/rtl"
(cd "$w/a" && "$MATE" --analyze --top $top --domains rtl/$top.domains.yaml rtl/*.sv > log.txt 2>&1) \
    || { cat "$w/a/log.txt"; exit 1; }
(cd "$w/b" && "$MATE" --analyze --top $top --infer-top-domains rtl/*.sv > log.txt 2>&1) \
    || { cat "$w/b/log.txt"; exit 1; }
diff "$w/a/debug_output/$top/hierarchy.json" "$w/b/debug_output/$top/hierarchy.json" \
    || { echo "yaml-mode and infer-mode hierarchy.json differ"; exit 1; }
echo "committed yaml == infer: OK"
