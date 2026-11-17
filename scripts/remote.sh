#!/usr/bin/env bash
# Run a command on the LAN build server inside the synced working tree.
# Syncs the local tree first (uncommitted changes included). See build_server.md.
#
#   scripts/remote.sh <command...>          sync, then run <command> on the server
#   scripts/remote.sh --no-sync <command>   run without syncing
#   scripts/remote.sh --sync-only           sync only
#   scripts/remote.sh --fetch <path>        copy <path> (relative to repo root) back
#
# Detached jobs (logs live only on the server, in build/jobs/<name>/, never synced or deleted):
#   scripts/remote.sh --job <name> <command...>   sync once, start <command> detached; refuses if
#                                                 job <name> is still running
#   scripts/remote.sh --wait <name> [--timeout S] block (one ssh session, reconnects on drops) until
#                                                 the job ends; print phases + log tail; exit with
#                                                 the job's exit code (124 on timeout, job keeps going)
#   scripts/remote.sh --log <name>                print the whole log
#   scripts/remote.sh --jobs                      list jobs and their status
#   scripts/remote.sh --fetch-job <name>          copy build/jobs/<name>/ to the local build/jobs/
#   scripts/remote.sh --tree                      print the local tree hash (first line: TREE <hash>)
# Job files: log, status (running | exit code | lost), start, end, tree, phases, pid. Inside a job,
# `scripts/job_phase.sh <phase> <cmd>` records per-phase durations (MATE_JOB_DIR is set for it).
# The tree hash = HEAD + sha256(git diff HEAD) + untracked files under tests/ and src/ (with hashes).
#
# Env: MATE_REMOTE_HOST (default miguel@192.168.0.10),
#      MATE_REMOTE_DIR  (default /mnt/ssd/build/mateir),
#      MATE_REMOTE_CCACHE_DIR (default /mnt/ssd/build/ccache; exported as MATE_CCACHE_DIR there)
set -euo pipefail

HOST="${MATE_REMOTE_HOST:-miguel@192.168.0.10}"
DIR="${MATE_REMOTE_DIR:-/mnt/ssd/build/mateir}"
CCACHE_REMOTE="${MATE_REMOTE_CCACHE_DIR:-/mnt/ssd/build/ccache}"
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
# rsync: system one, else the user-space copy in build/tools-local (dev container has no root).
RSYNC="${MATE_RSYNC:-$(command -v rsync || echo "$ROOT/build/tools-local/rsync")}"
[[ -x "$RSYNC" ]] || { echo "remote.sh: rsync not found (install it or set MATE_RSYNC)" >&2; exit 1; }

SSH_OPTS=(-o BatchMode=yes -o ServerAliveInterval=30 -o ServerAliveCountMax=10)

# Tree identity: first line `TREE <hash>` over everything below it.
tree_info() {
    cd "$ROOT"
    local body
    body="HEAD $(git rev-parse HEAD)
DIFF $(git diff HEAD | sha256sum | cut -d' ' -f1)"
    local f
    while IFS= read -r f; do
        if [[ -L "$f" ]]; then  # symlinks (e.g. tests/*/tb/common -> dir): hash the link target text
            body+=$'\n'"UNTRACKED $f -> $(readlink "$f")"
        else
            body+=$'\n'"UNTRACKED $f $(sha256sum < "$f" | cut -d' ' -f1)"
        fi
    done < <(git ls-files --others --exclude-standard -- tests src | LC_ALL=C sort)
    printf 'TREE %s\n%s\n' "$(printf '%s\n' "$body" | sha256sum | cut -d' ' -f1)" "$body"
}

valid_name() { [[ "${1:-}" =~ ^[A-Za-z0-9_-][A-Za-z0-9._-]*$ ]] || { echo "remote.sh: bad job name '${1:-}' (use [A-Za-z0-9._-], not starting with '.')" >&2; exit 2; }; }

sync_tree() {
    ssh "${SSH_OPTS[@]}" "$HOST" "mkdir -p '$DIR'"
    "$RSYNC" -a --delete \
        --exclude build/ --exclude debug_output/ \
        --exclude '**/obj_dir' --exclude '**/sim_build' \
        "$ROOT"/ "$HOST:$DIR/"
    # build/ is excluded (server keeps its own); probe snippets live in build/snippets/.
    if [[ -d "$ROOT/build/snippets" ]]; then
        "$RSYNC" -a --delete "$ROOT/build/snippets/" "$HOST:$DIR/build/snippets/"
    fi
}


start_job() {
    local name="$1"; shift
    valid_name "$name"
    [[ $# -ge 1 ]] || { echo "remote.sh: --job needs a command" >&2; exit 2; }
    local tree; tree="$(tree_info)"   # before sync, so it describes what is shipped
    # Refuse before syncing (a sync would change the tree under a running job). The launch script
    # re-checks, in case of a race.
    ssh "${SSH_OPTS[@]}" "$HOST" bash -s <<EOF
J=$(printf '%q' "$DIR/build/jobs/$name")
if [ "\$(cat "\$J/status" 2>/dev/null)" = running ] && [ -f "\$J/pid" ] && kill -0 "\$(cat "\$J/pid")" 2>/dev/null; then
    echo "remote.sh: job '$name' is still running (pid \$(cat "\$J/pid"))" >&2; exit 3
fi
EOF
    sync_tree
    local cmd; cmd="$(printf '%q ' "$@")"
    ssh "${SSH_OPTS[@]}" "$HOST" bash -s <<EOF
set -u
DIR=$(printf '%q' "$DIR"); NAME=$(printf '%q' "$name"); CMD=$(printf '%q' "$cmd")
CCACHE=$(printf '%q' "$CCACHE_REMOTE"); TREE=$(printf '%q' "$tree")
J="\$DIR/build/jobs/\$NAME"
if [ -f "\$J/status" ] && [ "\$(cat "\$J/status")" = running ]; then
    if [ -f "\$J/pid" ] && kill -0 "\$(cat "\$J/pid")" 2>/dev/null; then
        echo "remote.sh: job '\$NAME' is still running (pid \$(cat "\$J/pid"))" >&2; exit 3
    fi
fi
rm -rf "\$J"; mkdir -p "\$J"
printf '%s\n' "\$TREE" > "\$J/tree"
echo running > "\$J/status"; date +%s > "\$J/start"
cat > "\$J/run.sh" <<'RUNEOF'
cd "\$DIR" || exit 127
export MATE_CCACHE_DIR="\$CCACHE" MATE_JOB_DIR="\$J" MATE_JOB_NAME="\$NAME"
bash -c "\$CMD" > "\$J/log" 2>&1 < /dev/null
rc=\$?
date +%s > "\$J/end"
echo "\$rc" > "\$J/status.tmp" && mv "\$J/status.tmp" "\$J/status"
RUNEOF
export DIR NAME CMD CCACHE J
setsid nohup bash "\$J/run.sh" > /dev/null 2>&1 < /dev/null &
echo \$! > "\$J/pid"
echo "job '\$NAME' started (pid \$!)"
EOF
}

# Server-side body of --wait (one ssh session): block until final, then print the summary.
wait_once() {
    local name="$1" timeout="$2"
    ssh "${SSH_OPTS[@]}" "$HOST" bash -s <<EOF
J=$(printf '%q' "$DIR")/build/jobs/$(printf '%q' "$name"); T=$timeout
[ -d "\$J" ] || { echo "remote.sh: no such job '$name'" >&2; echo "@@JOBRC 2@@"; exit 0; }
waited=0
while :; do
    st=\$(cat "\$J/status" 2>/dev/null)
    if [ "\$st" = running ]; then
        if [ -f "\$J/pid" ] && ! kill -0 "\$(cat "\$J/pid")" 2>/dev/null && [ "\$(cat "\$J/status")" = running ]; then
            echo lost > "\$J/status"; continue
        fi
    else break; fi
    if [ "\$T" -gt 0 ] && [ "\$waited" -ge "\$T" ]; then
        echo "remote.sh: --wait timed out after \${T}s; job '$name' is still running"; echo "@@JOBRC 124@@"; exit 0
    fi
    sleep 2; waited=\$((waited + 2))
done
s=\$(cat "\$J/start" 2>/dev/null); e=\$(cat "\$J/end" 2>/dev/null)
echo "== job $name: status=\$st secs=\$(( \${e:-\$s} - \${s:-0} ))"
if [ -s "\$J/phases" ]; then echo "== phases"; cat "\$J/phases"; fi
echo "== log tail (\$J/log)"; tail -n 40 "\$J/log"
echo "== recorded \$(head -n1 "\$J/tree")"
case "\$st" in lost) rc=125;; *[!0-9]*|'') rc=125;; *) rc=\$st;; esac
echo "== exit code \$rc"
echo "@@JOBRC \$rc@@"
EOF
}

wait_job() {
    local name="$1" timeout=0; shift
    valid_name "$name"
    if [[ "${1:-}" == --timeout ]]; then
        [[ "${2:-}" =~ ^[0-9]+$ ]] || { echo "remote.sh: --timeout needs seconds" >&2; exit 2; }
        timeout="$2"; shift 2
    fi
    [[ $# -eq 0 ]] || { echo "remote.sh: --wait: unexpected argument(s): $*" >&2; exit 2; }
    local deadline=$(( timeout > 0 ? $(date +%s) + timeout : 0 )) out tries=0 left
    out="$(mktemp)"; trap 'rm -f "$out"' EXIT
    while :; do
        left=0
        if (( deadline )); then left=$(( deadline - $(date +%s) )); (( left < 1 )) && left=1; fi
        wait_once "$name" "$left" > "$out" || true
        if grep -q '^@@JOBRC [0-9]*@@$' "$out"; then break; fi
        tries=$((tries + 1))
        (( tries <= 60 )) || { echo "remote.sh: giving up after $tries ssh reconnects" >&2; exit 255; }
        echo "remote.sh: ssh dropped; reconnecting (job keeps running)" >&2
        sleep 5
    done
    local rc; rc="$(sed -n 's/^@@JOBRC \([0-9]*\)@@$/\1/p' "$out")"
    grep -v '^@@JOBRC' "$out"
    local rec; rec="$(sed -n 's/^== recorded TREE //p' "$out")"
    if [[ -n "$rec" ]]; then
        local cur info; info="$(tree_info)"; cur="${info%%$'\n'*}"; cur="${cur#TREE }"
        if [[ "$rec" == "$cur" ]]; then echo "== local tree: SAME as job's"; else echo "== local tree: DIFFERS from job's ($cur)"; fi
    fi
    exit "$rc"
}

case "${1:-}" in
    "")
        echo "usage: scripts/remote.sh [--no-sync] <command...> | --sync-only | --fetch <path> | --job <name> <cmd...> | --wait <name> [--timeout S] | --log <name> | --jobs | --fetch-job <name> | --tree" >&2
        exit 2 ;;
    --tree)
        tree_info; exit 0 ;;
    --job)
        [[ $# -ge 3 ]] || { echo "remote.sh: usage: --job <name> <command...>" >&2; exit 2; }
        name="$2"; shift 2; start_job "$name" "$@"; exit 0 ;;
    --wait)
        [[ $# -ge 2 ]] || { echo "remote.sh: usage: --wait <name> [--timeout S]" >&2; exit 2; }
        name="$2"; shift 2; wait_job "$name" "$@" ;;
    --log)
        valid_name "${2:-}"
        exec ssh "${SSH_OPTS[@]}" "$HOST" "cat $(printf '%q' "$DIR/build/jobs/$2/log")" ;;
    --jobs)
        ssh "${SSH_OPTS[@]}" "$HOST" bash -s <<EOF
cd $(printf '%q' "$DIR/build/jobs") 2>/dev/null || { echo "(no jobs)"; exit 0; }
now=\$(date +%s)
for d in */; do
    d=\${d%/}; [ -f "\$d/status" ] || continue
    s=\$(cat "\$d/start" 2>/dev/null || echo 0); e=\$(cat "\$d/end" 2>/dev/null || echo \$now)
    printf '%-24s %-8s %6ss  started %s\n' "\$d" "\$(cat "\$d/status")" "\$((e - s))" "\$(date -d @\$s '+%F %T')"
done
EOF
        exit 0 ;;
    --fetch-job)
        valid_name "${2:-}"
        mkdir -p "$ROOT/build/jobs/$2"
        "$RSYNC" -a "$HOST:$DIR/build/jobs/$2/" "$ROOT/build/jobs/$2/"
        exit 0 ;;
    --sync-only)
        sync_tree; exit 0 ;;
    --fetch)
        [[ $# -eq 2 ]] || { echo "remote.sh: --fetch needs one path" >&2; exit 2; }
        mkdir -p "$ROOT/$(dirname "$2")"
        "$RSYNC" -a "$HOST:$DIR/$2" "$ROOT/$(dirname "$2")/"
        exit 0 ;;
    --no-sync)
        shift ;;
    *)
        sync_tree ;;
esac

# The server's login shell is fish; run under bash explicitly.
cmd="cd $(printf '%q' "$DIR") && export MATE_CCACHE_DIR=$(printf '%q' "$CCACHE_REMOTE") && $(printf '%q ' "$@")"
exec ssh "${SSH_OPTS[@]}" "$HOST" "bash -c $(printf '%q' "$cmd")"
