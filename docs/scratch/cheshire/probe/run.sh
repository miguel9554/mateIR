#!/usr/bin/env bash
set -euo pipefail
mate_bin=$1
defs_file=$2
mode=$3
mapfile -t sources < sources.txt
case $mode in
  wrapped) top=chs_top; sources+=(chs_top.sv) ;;
  pi) top=chs_top ;;
  *) exit 2 ;;
esac
exec "$mate_bin" --top "$top" --infer-top-domains --infer-synchronizers --emit-ir "cheshire-${mode}.mateir.json" "$defs_file" "${sources[@]}"
