#!/usr/bin/env bash
set -e

docker_args=(
  --network=host
  --rm
)

if [[ "${DOCKER_LSP:-0}" == "1" ]]; then
  docker_args+=(-i)
elif [ -t 0 ] && [ -t 1 ]; then
  docker_args+=(-it)
fi

# Persistent ccache on the host (bind-mounted), so it survives --rm containers.
ccache_dir="${MATE_CCACHE_DIR:-$HOME/.cache/mate-ccache}"
mkdir -p "$ccache_dir"
ccache_dir="$(realpath "$ccache_dir")"

# Shared server-side state (ref builds, fuzz refs): same path inside the container. Set by remote.sh.
shared_args=()
if [[ -n "${MATE_SHARED_DIR:-}" ]]; then
  mkdir -p "$MATE_SHARED_DIR"
  shared_dir="$(realpath "$MATE_SHARED_DIR")"
  shared_args=(-v "$shared_dir":"$shared_dir" -e MATE_SHARED_DIR="$shared_dir"
               -e CCACHE_NOHASHDIR=1)  # cwd differs per workspace; do not hash it
fi
# Workspaces at different paths share ccache hits: paths under the repo root are made relative.
repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

docker run "${docker_args[@]}" \
  "${shared_args[@]}" \
  -e CCACHE_BASEDIR="$repo_root" \
  --cap-add=SYS_PTRACE \
  --tmpfs /mate-small:rw,size=16m,mode=1777 \
  --user "$(id -u):$(id -g)" \
  -e HOME=/tmp \
  -e CCACHE_DIR=/ccache \
  -v "$ccache_dir":/ccache \
  -v "$(pwd)":"$(pwd)" \
  -w "$(pwd)" \
  mate-dev:latest \
  "${@:-bash}"
