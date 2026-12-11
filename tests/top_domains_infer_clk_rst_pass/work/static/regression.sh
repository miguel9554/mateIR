#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "$0")"
make stats INFER_TOP_DOMAINS=1
