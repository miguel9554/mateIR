#!/bin/bash
# Static-only (not in regression): two instances of one external type used at
# opposite edges, with a committed ext_clkgate sidecar declaring both edges. The
# top yaml infer emits, fed back with that sidecar, must give a byte-identical
# hierarchy.json.
# usage: roundtrip.sh <mate-binary>
exec "$(dirname "$0")/../common/hierarchy_roundtrip.sh" "$1" "$(cd "$(dirname "$0")" && pwd)"
