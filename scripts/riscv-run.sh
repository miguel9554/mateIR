#!/usr/bin/env bash
set -e

docker_args=(
  --network=host
  --rm
)

if [ -t 0 ] && [ -t 1 ]; then
  docker_args+=(-it)
fi

docker run "${docker_args[@]}" \
  --user "$(id -u):$(id -g)" \
  -e HOME=/tmp \
  -v "$(pwd)":"$(pwd)" \
  -w "$(pwd)" \
  mate-riscv:latest \
  "${@:-bash}"
