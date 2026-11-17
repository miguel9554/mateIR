#!/usr/bin/env bash
# Run a command on the LAN build server inside the synced working tree.
# Syncs the local tree first (uncommitted changes included). See build_server.md.
#
#   scripts/remote.sh <command...>          sync, then run <command> on the server
#   scripts/remote.sh --no-sync <command>   run without syncing
#   scripts/remote.sh --sync-only           sync only
#   scripts/remote.sh --fetch <path>        copy <path> (relative to repo root) back
#
# Env: MATE_REMOTE_HOST (default miguel@192.168.0.10),
#      MATE_REMOTE_DIR  (default /mnt/ssd/build/mateir)
set -euo pipefail

HOST="${MATE_REMOTE_HOST:-miguel@192.168.0.10}"
DIR="${MATE_REMOTE_DIR:-/mnt/ssd/build/mateir}"
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
# rsync: system one, else the user-space copy in build/tools-local (dev container has no root).
RSYNC="${MATE_RSYNC:-$(command -v rsync || echo "$ROOT/build/tools-local/rsync")}"
[[ -x "$RSYNC" ]] || { echo "remote.sh: rsync not found (install it or set MATE_RSYNC)" >&2; exit 1; }

sync_tree() {
    ssh -o BatchMode=yes -o ServerAliveInterval=30 -o ServerAliveCountMax=10 "$HOST" "mkdir -p '$DIR'"
    "$RSYNC" -a --delete \
        --exclude build/ --exclude debug_output/ \
        --exclude '**/obj_dir' --exclude '**/sim_build' \
        "$ROOT"/ "$HOST:$DIR/"
    # build/ is excluded (server keeps its own); probe snippets live in build/snippets/.
    if [[ -d "$ROOT/build/snippets" ]]; then
        "$RSYNC" -a --delete "$ROOT/build/snippets/" "$HOST:$DIR/build/snippets/"
    fi
}

case "${1:-}" in
    "")
        echo "usage: scripts/remote.sh [--no-sync] <command...> | --sync-only | --fetch <path>" >&2
        exit 2 ;;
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
cmd="cd $(printf '%q' "$DIR") && $(printf '%q ' "$@")"
exec ssh -o BatchMode=yes -o ServerAliveInterval=30 -o ServerAliveCountMax=10 "$HOST" "bash -c $(printf '%q' "$cmd")"
