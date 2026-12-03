#!/bin/bash
# Static infer -> emit -> yaml round trip: compile <test dir>/rtl in infer mode
# emitting the inferred top domains file, then compile again in yaml mode using
# that file as the top's domains yaml and the test's committed external sidecars
# (mate infers only the top). The two runs must produce a byte-identical
# debug_output/<top>/hierarchy.json (same clock registry, same ClockIds, same
# per-port and per-flop domains). Not part of regression.
# usage: hierarchy_roundtrip.sh <mate-binary> <test-dir>
set -e
MATE=$(realpath "$1"); dir=$(realpath "$2"); top=$(basename "$dir")
w=$(mktemp -d); trap 'rm -rf "$w"' EXIT
mkdir "$w/infer" "$w/yaml"
cp -r "$dir/rtl" "$w/infer/rtl"
mkdir "$w/yaml/rtl"
cp "$dir"/rtl/*.sv "$dir"/rtl/*.external.yaml "$w/yaml/rtl/"
for f in "$dir"/rtl/*.domains.yaml; do
    [ "$(basename "$f")" = "$top.domains.yaml" ] || cp "$f" "$w/yaml/rtl/"
done
(cd "$w/infer" && "$MATE" --analyze --top "$top" --infer-top-domains \
    --emit-inferred-domains "rtl/$top.inferred.domains.yaml" rtl/*.sv > log.txt 2>&1) \
    || { cat "$w/infer/log.txt"; echo "roundtrip: infer run failed"; exit 1; }
cp "$w/infer/rtl/$top.inferred.domains.yaml" "$w/yaml/rtl/$top.domains.yaml"
(cd "$w/yaml" && "$MATE" --analyze --top "$top" --domains "rtl/$top.domains.yaml" rtl/*.sv > log.txt 2>&1) \
    || { cat "$w/yaml/log.txt"; echo "roundtrip: yaml run failed"; exit 1; }
if ! diff "$w/infer/debug_output/$top/hierarchy.json" "$w/yaml/debug_output/$top/hierarchy.json" > "$w/diff.txt"; then
    head -40 "$w/diff.txt"; echo "roundtrip: hierarchy.json DIFFERS"; exit 1
fi
echo "roundtrip OK: hierarchy.json identical"
