#!/usr/bin/env bash
# Run one named phase of a job script and record its duration.
#
#   scripts/job_phase.sh <phase> <command...>
#
# Prints `PHASE <name> start` / `PHASE <name> end rc=<rc> secs=<s>` to stdout (so they land in the
# job log) and, when MATE_JOB_DIR is set (scripts/remote.sh --job sets it), appends the end line to
# $MATE_JOB_DIR/phases, which `remote.sh --wait` prints. Exits with the command's exit code.
set -uo pipefail
[[ $# -ge 2 ]] || { echo "usage: job_phase.sh <phase> <command...>" >&2; exit 2; }
phase="$1"; shift
s=$(date +%s)
echo "PHASE $phase start"
"$@"
rc=$?
line="PHASE $phase end rc=$rc secs=$(( $(date +%s) - s ))"
echo "$line"
[[ -z "${MATE_JOB_DIR:-}" ]] || echo "$line" >> "$MATE_JOB_DIR/phases"
exit "$rc"
