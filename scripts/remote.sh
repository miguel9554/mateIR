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
# Workspaces (several agents may use the server concurrently, each in its own dir):
#   server dir = <base>/ws/<name>; name = $MATE_REMOTE_WS, else <repo-dirname>-<hash of repo realpath>.
#   Sync + foreground commands + --job start hold a per-workspace flock; a sync is refused (exit 3)
#   while a detached job runs in the same workspace. --no-sync, --wait, --log, --jobs never sync.
#   scripts/remote.sh --jobs --all                 jobs of every workspace
#   scripts/remote.sh --workspaces                 list workspaces (size, last use, job running)
#   scripts/remote.sh --rm-workspace <name>        delete a workspace (refuses while a job runs)
#   scripts/remote.sh --migrate-shared             one-shot: copy ref/ + fuzz refs of the legacy dir
#                                                  into the shared state (never modifies the legacy dir)
# Shared (all workspaces) state: <base>/shared/{ref,fuzz} exported as MATE_SHARED_DIR; ccache.
#
# Env: MATE_REMOTE_HOST (default miguel@192.168.0.10),
#      MATE_REMOTE_WS   (workspace name; default derived from the local checkout path),
#      MATE_REMOTE_BASE (default /mnt/ssd/build/mate-ws),
#      MATE_REMOTE_DIR  (full override of the workspace dir),
#      MATE_REMOTE_SHARED_DIR (default <base>/shared; exported as MATE_SHARED_DIR there),
#      MATE_REMOTE_LEGACY_DIR (default /mnt/ssd/build/mateir; only read by --migrate-shared),
#      MATE_REMOTE_CCACHE_DIR (default /mnt/ssd/build/ccache; exported as MATE_CCACHE_DIR there)
set -euo pipefail

HOST="${MATE_REMOTE_HOST:-miguel@192.168.0.10}"
BASE="${MATE_REMOTE_BASE:-/mnt/ssd/build/mate-ws}"
SHARED="${MATE_REMOTE_SHARED_DIR:-$BASE/shared}"
LEGACY="${MATE_REMOTE_LEGACY_DIR:-/mnt/ssd/build/mateir}"
CCACHE_REMOTE="${MATE_REMOTE_CCACHE_DIR:-/mnt/ssd/build/ccache}"
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
# Workspace name: explicit, else readable dirname + short hash of the checkout's real path
# (different clones / worktrees never collide).
if [[ -n "${MATE_REMOTE_WS:-}" ]]; then
    WS="$MATE_REMOTE_WS"
else
    WS="$(printf '%s' "$(basename "$ROOT")" | tr -c 'A-Za-z0-9._-' '_' | sed 's/^[._-]*//')-$(printf '%s' "$(realpath "$ROOT")" | sha256sum | cut -c1-8)"
fi
[[ "$WS" =~ ^[A-Za-z0-9_-][A-Za-z0-9._-]*$ ]] || { echo "remote.sh: bad workspace name '$WS' (use [A-Za-z0-9._-], not starting with '.')" >&2; exit 2; }
DIR="${MATE_REMOTE_DIR:-$BASE/ws/$WS}"
while [[ "$DIR" == */ && "$DIR" != / ]]; do DIR="${DIR%/}"; done   # LOCK must be a sibling, not inside the rsync --delete target
[[ -n "$DIR" && "$DIR" != / ]] || { echo "remote.sh: bad workspace dir '$DIR'" >&2; exit 2; }
LOCK="$DIR.lock"
# rsync: system one, else the user-space copy in build/tools-local (dev container has no root).
RSYNC="${MATE_RSYNC:-$(command -v rsync || echo "$ROOT/build/tools-local/rsync")}"
[[ -x "$RSYNC" ]] || { echo "remote.sh: rsync not found (install it or set MATE_RSYNC)" >&2; exit 1; }

SSH_OPTS=(-o BatchMode=yes -o ServerAliveInterval=30 -o ServerAliveCountMax=10)

# Server-side shell function, pasted into the remote scripts below: is job dir $1 really running?
# status==running AND its pid is alive AND that pid's cmdline is this job's run.sh (a stale pid reused
# by an unrelated process after a reboot / hard kill does not count).
JOB_ALIVE_FN='job_alive() {
    local j="$1" p
    [ "$(cat "$j/status" 2>/dev/null)" = running ] || return 1
    p=$(cat "$j/pid" 2>/dev/null) || return 1
    [ -n "$p" ] && kill -0 "$p" 2>/dev/null || return 1
    tr "\0" " " < "/proc/$p/cmdline" 2>/dev/null | grep -qF "/build/jobs/$(basename "$j")/run.sh"
}'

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

# Per-workspace lock, held on the server by a background ssh until released (or we die).
LKPID=""
acquire_lock() {
    coproc LK { ssh "${SSH_OPTS[@]}" "$HOST" "bash -c $(printf '%q' "mkdir -p $(printf '%q' "$(dirname "$DIR")"); exec 9>>$(printf '%q' "$LOCK"); flock -n 9; rc=\$?; if [ \$rc != 0 ]; then if [ \$rc = 1 ]; then echo BUSY; else echo \"FLOCKFAIL \$rc\"; fi; exit 9; fi; touch $(printf '%q' "$LOCK"); echo LOCKED; cat > /dev/null")"; }
    LKPID=$LK_PID
    local line=""
    read -r line <&"${LK[0]}" || true
    if [[ "$line" == BUSY ]]; then
        echo "remote.sh: workspace '$WS' ($DIR) is busy: another remote.sh call (sync or command) holds its lock; retry when it finishes" >&2
        exit 4
    elif [[ "$line" != LOCKED ]]; then
        echo "remote.sh: could not acquire workspace lock for '$WS' ($DIR): ssh/flock failure (server reply: '${line:-<none>}')" >&2
        exit 5
    fi
    trap release_lock EXIT
}
release_lock() {
    if [[ -n "$LKPID" ]]; then eval "exec ${LK[1]}>&-" 2>/dev/null || true; wait "$LKPID" 2>/dev/null || true; LKPID=""; fi
}

# Refuse (exit 3) while a detached job runs in this workspace: a sync would change its tree.
refuse_if_job_running() {
    local out
    out="$(ssh "${SSH_OPTS[@]}" "$HOST" bash -s <<EOF
$JOB_ALIVE_FN
for st in $(printf '%q' "$DIR")/build/jobs/*/status; do
    [ -f "\$st" ] || continue
    j=\$(dirname "\$st")
    if job_alive "\$j"; then
        echo "\$(basename "\$j") (pid \$(cat "\$j/pid"))"
    fi
done
EOF
)"
    if [[ -n "$out" ]]; then
        echo "remote.sh: refusing to sync workspace '$WS': detached job(s) still running there: $(echo "$out" | tr '\n' ' ')" >&2
        echo "remote.sh: wait for them (--wait <name>), use --no-sync, or use another workspace (MATE_REMOTE_WS)" >&2
        exit 3
    fi
}

sync_tree() {
    refuse_if_job_running
    ssh "${SSH_OPTS[@]}" "$HOST" "mkdir -p '$DIR/build'"
    "$RSYNC" -a --delete \
        --exclude build/ --exclude debug_output/ \
        --exclude '**/obj_dir' --exclude '**/sim_build' \
        "$ROOT"/ "$HOST:$DIR/"
    # build/ is excluded (server keeps its own); probe snippets live in build/snippets/.
    if [[ -d "$ROOT/build/snippets" ]]; then
        "$RSYNC" -a --delete "$ROOT/build/snippets/" "$HOST:$DIR/build/snippets/"
    fi
    echo "remote.sh: workspace $WS ($DIR)" >&2
}

start_job() {
    local name="$1"; shift
    valid_name "$name"
    [[ $# -ge 1 ]] || { echo "remote.sh: --job needs a command" >&2; exit 2; }
    local tree; tree="$(tree_info)"   # before sync, so it describes what is shipped
    acquire_lock
    sync_tree   # refuses while any job runs in this workspace
    local cmd; cmd="$(printf '%q ' "$@")"
    ssh "${SSH_OPTS[@]}" "$HOST" bash -s <<EOF
set -u
DIR=$(printf '%q' "$DIR"); NAME=$(printf '%q' "$name"); CMD=$(printf '%q' "$cmd")
CCACHE=$(printf '%q' "$CCACHE_REMOTE"); TREE=$(printf '%q' "$tree")
SHARED=$(printf '%q' "$SHARED"); WS=$(printf '%q' "$WS")
J="\$DIR/build/jobs/\$NAME"
rm -rf "\$J"; mkdir -p "\$J" "\$SHARED"
printf '%s\n' "\$TREE" > "\$J/tree"
echo "\$WS" > "\$J/workspace"
echo running > "\$J/status"; date +%s > "\$J/start"
cat > "\$J/run.sh" <<'RUNEOF'
cd "\$DIR" || exit 127
export MATE_CCACHE_DIR="\$CCACHE" MATE_SHARED_DIR="\$SHARED" MATE_WORKSPACE="\$WS" MATE_JOB_DIR="\$J" MATE_JOB_NAME="\$NAME"
bash -c "\$CMD" > "\$J/log" 2>&1 < /dev/null
rc=\$?
date +%s > "\$J/end"
echo "\$rc" > "\$J/status.tmp" && mv "\$J/status.tmp" "\$J/status"
RUNEOF
export DIR NAME CMD CCACHE J SHARED WS
setsid nohup bash "\$J/run.sh" > /dev/null 2>&1 < /dev/null &
echo \$! > "\$J/pid"
echo "job '\$NAME' started in workspace \$WS (pid \$!)"
EOF
}

# Server-side body of --wait (one ssh session): block until final, then print the summary.
wait_once() {
    local name="$1" timeout="$2"
    ssh "${SSH_OPTS[@]}" "$HOST" bash -s <<EOF
$JOB_ALIVE_FN
J=$(printf '%q' "$DIR")/build/jobs/$(printf '%q' "$name"); T=$timeout; WS_NAME=$(printf '%q' "$WS")
[ -d "\$J" ] || { echo "remote.sh: no such job '$name'" >&2; echo "@@JOBRC 2@@"; exit 0; }
waited=0
while :; do
    st=\$(cat "\$J/status" 2>/dev/null)
    if [ "\$st" = running ]; then
        if [ -f "\$J/pid" ] && ! job_alive "\$J" && [ "\$(cat "\$J/status")" = running ]; then
            echo lost > "\$J/status"; continue
        fi
    else break; fi
    if [ "\$T" -gt 0 ] && [ "\$waited" -ge "\$T" ]; then
        echo "remote.sh: --wait timed out after \${T}s; job '$name' is still running"; echo "@@JOBRC 124@@"; exit 0
    fi
    sleep 2; waited=\$((waited + 2))
done
s=\$(cat "\$J/start" 2>/dev/null); e=\$(cat "\$J/end" 2>/dev/null)
echo "== job $name (workspace \$WS_NAME): status=\$st secs=\$(( \${e:-\$s} - \${s:-0} ))"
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

# Server-side listing of jobs; args: dirs of workspaces.
list_jobs() {
    local dirs=""
    for d in "$@"; do dirs+=" $(printf '%q' "$d")"; done
    ssh "${SSH_OPTS[@]}" "$HOST" bash -s <<EOF
now=\$(date +%s); any=0
for W in $dirs; do
    [ -d "\$W/build/jobs" ] || continue
    w=\$(basename "\$W")
    for d in "\$W"/build/jobs/*/; do
        d=\${d%/}; [ -f "\$d/status" ] || continue
        s=\$(cat "\$d/start" 2>/dev/null || echo 0); e=\$(cat "\$d/end" 2>/dev/null || echo \$now)
        printf '%-28s %-20s %-8s %6ss  started %s\n' "\$w" "\$(basename "\$d")" "\$(cat "\$d/status")" "\$((e - s))" "\$(date -d @\$s '+%F %T')"
        any=1
    done
done
[ \$any = 1 ] || echo "(no jobs)"
EOF
}

list_workspaces() {
    ssh "${SSH_OPTS[@]}" "$HOST" bash -s <<EOF
$JOB_ALIVE_FN
cd $(printf '%q' "$BASE/ws") 2>/dev/null || { echo "(no workspaces under $BASE/ws)"; exit 0; }
printf '%-32s %8s  %-19s %s\n' WORKSPACE SIZE LAST-USE JOB-RUNNING
for d in */; do
    d=\${d%/}; [ -d "\$d" ] || continue
    sz=\$(du -sh "\$d" 2>/dev/null | cut -f1)
    m=\$(stat -c %Y "\$d.lock" 2>/dev/null || stat -c %Y "\$d")
    run=no
    for st in "\$d"/build/jobs/*/status; do
        [ -f "\$st" ] || continue; j=\$(dirname "\$st")
        if job_alive "\$j"; then run="yes(\$(basename "\$j"))"; fi
    done
    printf '%-32s %8s  %-19s %s\n' "\$d" "\$sz" "\$(date -d @\$m '+%F %T')" "\$run"
done
EOF
}

rm_workspace() {
    local n="$1"; valid_name "$n"
    local d="$BASE/ws/$n"
    ssh "${SSH_OPTS[@]}" "$HOST" bash -s <<EOF
$JOB_ALIVE_FN
d=$(printf '%q' "$d")
[ -d "\$d" ] || { echo "remote.sh: no such workspace '$n' ($d)" >&2; exit 2; }
exec 9>>"\$d.lock"
flock -n 9 || { echo "remote.sh: workspace '$n' is in use (lock held); not removing" >&2; exit 3; }
for st in "\$d"/build/jobs/*/status; do
    [ -f "\$st" ] || continue; j=\$(dirname "\$st")
    if job_alive "\$j"; then
        echo "remote.sh: workspace '$n' has a running job '\$(basename "\$j")'; not removing" >&2; exit 3
    fi
done
rm -rf "\$d" && rm -f "\$d.lock" && echo "removed workspace $n"
EOF
}

# Copy the legacy dir's build/ref/<hash>/ and build/fuzz/ref_*.txt into the shared state if absent
# there. Only reads the legacy dir.
migrate_shared() {
    ssh "${SSH_OPTS[@]}" "$HOST" bash -s <<EOF
set -u
L=$(printf '%q' "$LEGACY"); S=$(printf '%q' "$SHARED")
[ -d "\$L" ] || { echo "remote.sh: legacy dir \$L not found" >&2; exit 2; }
mkdir -p "\$S/ref" "\$S/fuzz"
for r in "\$L"/build/ref/*/; do
    r=\${r%/}; n=\$(basename "\$r")
    case "\$n" in src-*|*.tmp*) continue;; esac
    [ -x "\$r/mate" ] || continue
    if [ -e "\$S/ref/\$n" ]; then echo "ref \$n: already shared, skipped"; continue; fi
    t="\$S/ref/\$n.tmp.\$\$"; rm -rf "\$t"
    cp -a "\$r" "\$t" && mv -T "\$t" "\$S/ref/\$n" 2>/dev/null && echo "ref \$n: copied" || { rm -rf "\$t"; echo "ref \$n: lost race or failed; skipped"; }
done
for f in "\$L"/build/fuzz/ref_*.txt; do
    [ -f "\$f" ] || continue; n=\$(basename "\$f")
    if [ -e "\$S/fuzz/\$n" ]; then echo "fuzz \$n: already shared, skipped"; continue; fi
    cp -n "\$f" "\$S/fuzz/\$n.tmp.\$\$" && mv -n "\$S/fuzz/\$n.tmp.\$\$" "\$S/fuzz/\$n" && echo "fuzz \$n: copied"
done
echo "migrate-shared done (legacy dir untouched)"
EOF
}

# `--no-sync --jobs ...` etc.: --no-sync is implied by those, accept it in front.
if [[ "${1:-}" == --no-sync && "${2:-}" =~ ^--(jobs|log|wait|tree|workspaces|fetch|fetch-job)$ ]]; then shift; fi

case "${1:-}" in
    "")
        echo "usage: scripts/remote.sh [--no-sync] <command...> | --sync-only | --fetch <path> | --job <name> <cmd...> | --wait <name> [--timeout S] | --log <name> | --jobs [--all] | --fetch-job <name> | --tree | --workspaces | --rm-workspace <name> | --migrate-shared" >&2
        exit 2 ;;
    --tree)
        tree_info; echo "WORKSPACE $WS $DIR"; exit 0 ;;
    --workspaces)
        list_workspaces; exit 0 ;;
    --rm-workspace)
        [[ $# -eq 2 ]] || { echo "remote.sh: usage: --rm-workspace <name>" >&2; exit 2; }
        rm_workspace "$2"; exit 0 ;;
    --migrate-shared)
        migrate_shared; exit 0 ;;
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
        if [[ "${2:-}" == --all ]]; then
            mapfile -t wsdirs < <(ssh "${SSH_OPTS[@]}" "$HOST" "bash -c $(printf '%q' "ls -d $(printf '%q' "$BASE")/ws/*/ 2>/dev/null || true")" | sed 's:/$::')
            if [[ ${#wsdirs[@]} -eq 0 ]]; then echo "(no workspaces)"; else list_jobs "${wsdirs[@]}"; fi
        else
            list_jobs "$DIR"
        fi
        exit 0 ;;
    --fetch-job)
        valid_name "${2:-}"
        mkdir -p "$ROOT/build/jobs/$2"
        "$RSYNC" -a "$HOST:$DIR/build/jobs/$2/" "$ROOT/build/jobs/$2/"
        exit 0 ;;
    --sync-only)
        acquire_lock; sync_tree; exit 0 ;;
    --fetch)
        [[ $# -eq 2 ]] || { echo "remote.sh: --fetch needs one path" >&2; exit 2; }
        mkdir -p "$ROOT/$(dirname "$2")"
        "$RSYNC" -a "$HOST:$DIR/$2" "$ROOT/$(dirname "$2")/"
        exit 0 ;;
    --no-sync)
        shift ;;
    *)
        acquire_lock; sync_tree ;;
esac

# The server's login shell is fish; run under bash explicitly.
cmd="cd $(printf '%q' "$DIR") && touch $(printf '%q' "$LOCK") && mkdir -p $(printf '%q' "$SHARED") && export MATE_CCACHE_DIR=$(printf '%q' "$CCACHE_REMOTE") MATE_SHARED_DIR=$(printf '%q' "$SHARED") MATE_WORKSPACE=$(printf '%q' "$WS") && $(printf '%q ' "$@")"
rc=0
ssh "${SSH_OPTS[@]}" "$HOST" "bash -c $(printf '%q' "$cmd")" || rc=$?
exit "$rc"
