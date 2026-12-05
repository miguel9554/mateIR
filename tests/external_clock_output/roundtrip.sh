#!/bin/bash
# Static-only (not in regression until Step 3): infer -> emit -> yaml round trip
# must give a byte-identical hierarchy.json.
# usage: roundtrip.sh <mate-binary>
exec "$(dirname "$0")/../common/hierarchy_roundtrip.sh" "$1" "$(cd "$(dirname "$0")" && pwd)"
