#!/bin/bash
# Static-only (not in regression): two instances of one external type used at
# opposite edges. Infer mode emits one per-type sidecar (the union of edges);
# feeding it back as the yaml must give a byte-identical hierarchy.json.
# usage: roundtrip.sh <mate-binary>
exec "$(dirname "$0")/../common/hierarchy_roundtrip.sh" "$1" "$(cd "$(dirname "$0")" && pwd)"
