#!/usr/bin/env bash
# Build the dev `mate` for a git revision, cached under build/ref/<short-hash>/ (or, when
# MATE_SHARED_DIR is set -- remote.sh does -- under $MATE_SHARED_DIR/ref/<short-hash>/, shared by all
# server workspaces; concurrent callers for the same rev serialize on a flock and build once).
#
#   scripts/ref_build.sh <rev>        # prints <cache root>/ref/<short-hash>/mate on stdout
#
# Output dir (ref/<hash>/ under the cache root above) holds: mate, libmate-abi-native.a, libmate-tracer.a,
# libmate-vcd-tracer.a (the DPI link libs) and src/ (that rev's headers, which the
# generated DPI code includes). If <cache root>/ref/<hash>/mate already exists nothing is
# rebuilt: delete the dir to force a rebuild.
#
# Method: `git archive <rev>` into build/ref-src/src-<hash>/ (workspace-local; no worktree registered, main
# tree untouched), submodule dirs replaced by a symlink to the main tree's external/,
# `cmake --preset dev` + build, artifacts copied out, source tree removed.
#
# Runs inside the mate-dev docker image; from the host it re-execs itself through
# scripts/docker-run.sh. Progress goes to stderr; only the final path is on stdout.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
if [ ! -d /opt/slang ]; then  # /opt/slang exists only inside the mate-dev image
  exec "$ROOT/scripts/docker-run.sh" "$ROOT/scripts/ref_build.sh" "$@"
fi
[ $# -eq 1 ] || { echo "usage: scripts/ref_build.sh <rev>" >&2; exit 2; }
cd "$ROOT"

hash="$(git rev-parse --verify --short=7 "$1^{commit}")" || { echo "ref_build: unknown rev '$1'" >&2; exit 1; }
if [ -n "${MATE_SHARED_DIR:-}" ]; then
  refdir="$MATE_SHARED_DIR/ref"   # absolute; the same path inside and outside docker
else
  refdir="$ROOT/build/ref"
fi
mkdir -p "$refdir"
out="$refdir/$hash"
if [ -x "$out/mate" ]; then
  echo "ref_build: cached $out/mate" >&2
  echo "$out/mate"
  exit 0
fi
# One builder per rev; others wait here, then find the finished cache.
exec 8>>"$refdir/$hash.lock"
flock 8
if [ -x "$out/mate" ]; then
  echo "ref_build: cached $out/mate (built by a concurrent call)" >&2
  echo "$out/mate"
  exit 0
fi

# Scratch tree stays in the workspace (external/ symlink is workspace-relative); only the finished
# artifacts are published to $out, via a temp dir on the same filesystem and an atomic rename.
src="build/ref-src/src-$hash"
tmpout="$out.tmp.$$"
trap 'rm -rf "$tmpout"' EXIT   # no-op after the final mv; cleans the shared dir on any failure
rm -rf "$src" "$tmpout"
mkdir -p "$src" "$tmpout" "$ROOT/build/ref-src"
echo "ref_build: exporting $hash to $src" >&2
git archive "$hash" | tar -x -C "$src"
rm -rf "$src/external"
ln -s "$ROOT/external" "$src/external"

echo "ref_build: building $hash (cmake dev preset)" >&2
log="$ROOT/build/ref-src/build-$hash.log"
if ! { (cd "$src" && cmake --preset dev && cmake --build --preset dev --parallel) >"$log" 2>&1; }; then
  echo "ref_build: BUILD FAILED for $hash; log: $log" >&2
  grep -m5 -n "error" "$log" >&2 || tail -5 "$log" >&2
  exit 1
fi
b="$src/build/dev"
for f in mate libmate-abi-native.a libmate-tracer.a libmate-vcd-tracer.a; do
  [ -f "$b/$f" ] || { echo "ref_build: $b/$f missing after build" >&2; exit 1; }
  cp "$b/$f" "$tmpout/$f"
done
cp -r "$src/src" "$tmpout/src"
rm -rf "$src"
rm -rf "$out"   # only a broken partial (no mate) can be here: we hold the lock
mv -T "$tmpout" "$out"
rm -f "$log"
echo "$out/mate"
