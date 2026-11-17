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

docker run "${docker_args[@]}" \
  --cap-add=SYS_PTRACE \
  --user "$(id -u):$(id -g)" \
  -e HOME=/tmp \
  -e CCACHE_DIR=/ccache \
  -v "$ccache_dir":/ccache \
  -v "$(pwd)":"$(pwd)" \
  -w "$(pwd)" \
  mate-dev:latest \
  "${@:-bash}"
