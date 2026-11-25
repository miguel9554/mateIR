#!/bin/bash
# Static-only (not in regression until Step 3). A wrapper whose clock and reset
# inputs feed only an external module: hoisted from the external's declared
# inputs (yaml mode), and the infer -> emit -> yaml round trip must give an
# identical hierarchy.json.
# usage: roundtrip.sh <mate-binary>
exec "$(dirname "$0")/../common/hierarchy_roundtrip.sh" "$1" "$(cd "$(dirname "$0")" && pwd)"
