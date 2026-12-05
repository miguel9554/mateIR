#!/usr/bin/env bash
# Build the dev `mate` for a git revision, cached under build/ref/<short-hash>/.
#
#   scripts/ref_build.sh <rev>        # prints build/ref/<short-hash>/mate on stdout
#
# Output dir build/ref/<hash>/ holds: mate, libmate-abi-native.a, libmate-tracer.a,
# libmate-vcd-tracer.a (the DPI link libs) and src/ (that rev's headers, which the
# generated DPI code includes). If build/ref/<hash>/mate already exists nothing is
# rebuilt: delete the dir to force a rebuild.
#
# Method: `git archive <rev>` into build/ref/src-<hash>/ (no worktree registered, main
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
out="build/ref/$hash"
if [ -x "$out/mate" ]; then
  echo "ref_build: cached $out/mate" >&2
  echo "$ROOT/$out/mate"
  exit 0
fi

src="build/ref/src-$hash"
rm -rf "$src" "$out.tmp"
mkdir -p "$src" "$out.tmp"
echo "ref_build: exporting $hash to $src" >&2
git archive "$hash" | tar -x -C "$src"
rm -rf "$src/external"
ln -s "$ROOT/external" "$src/external"

echo "ref_build: building $hash (cmake dev preset)" >&2
log="build/ref/build-$hash.log"
if ! { (cd "$src" && cmake --preset dev && cmake --build --preset dev --parallel) >"$log" 2>&1; }; then
  echo "ref_build: BUILD FAILED for $hash; log: $log" >&2
  grep -m5 -n "error" "$log" >&2 || tail -5 "$log" >&2
  exit 1
fi
b="$src/build/dev"
for f in mate libmate-abi-native.a libmate-tracer.a libmate-vcd-tracer.a; do
  [ -f "$b/$f" ] || { echo "ref_build: $b/$f missing after build" >&2; exit 1; }
  cp "$b/$f" "$out.tmp/$f"
done
cp -r "$src/src" "$out.tmp/src"
rm -rf "$src" "$out"
mv "$out.tmp" "$out"
rm -f "$log"
echo "$ROOT/$out/mate"
