#!/usr/bin/env bash
# Time the ibex_core DPI build, `mate` frontend run (--emit-ir) plus `mate --ir ... --dpi-lib`, timed
# together (the former single --dpi-lib run): prints each run's wall time and the median.
#
#   scripts/perf_ibex.sh [--mate <bin>] [--runs N]     (default: build/dev/mate, 3 runs)
#
# The two mate command lines (sources, --top, --domains, flags) are taken from the ibex_core test's own
# Makefile via `make -n`, so it cannot drift. Output goes to build/perf/out-<pid>/ (removed
# afterwards), not into tests/ibex_core. --mate BIN must be named `mate` and sit next to the three
# DPI link libs; a src/ next to it (build/ref/<rev>/ has one) supplies the headers, else the
# working tree's. Warns when the 1-minute loadavg exceeds half the core count (noisy timings).
# Guard (host side, before the container starts): waits up to MATE_PERF_WAIT_TIMEOUT s (default 900)
# while other mate-dev containers run or the 1-min load exceeds MATE_PERF_MAX_LOAD (default 2.0),
# then fails with a clear message. Prints the load at start and records start/end load in the output.
# Exits nonzero if any mate run fails. Reference: 13.34 s at f0e2a9e (one --dpi-lib run from RTL);
# the baseline for the two-step total is whatever this script measures on the base build; accept within 10%.
# Runs from the host (re-executes itself through scripts/docker-run.sh).
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
if [ ! -d /opt/slang ]; then  # /opt/slang exists only inside the mate-dev image
  cd "$ROOT"
  case " $* " in *" -h "*|*" --help "*) ;; *)
    max_load="${MATE_PERF_MAX_LOAD:-2.0}"; limit="${MATE_PERF_WAIT_TIMEOUT:-900}"; waited=0
    while :; do
      load="$(cut -d' ' -f1 /proc/loadavg)"
      busy="$(docker ps -q --filter ancestor=mate-dev | wc -l)"
      reason=""
      [ "$busy" -eq 0 ] || reason="$busy other mate-dev container(s) running"
      if awk -v l="$load" -v m="$max_load" 'BEGIN{exit !(l > m)}'; then reason="${reason:+$reason, }1-min load $load > $max_load"; fi
      [ -n "$reason" ] || break
      if [ "$waited" -ge "$limit" ]; then
        echo "perf_ibex: machine still busy after ${limit}s ($reason); timings would be unreliable. Retry later or raise MATE_PERF_WAIT_TIMEOUT / MATE_PERF_MAX_LOAD." >&2
        exit 1
      fi
      [ "$waited" -gt 0 ] || echo "perf_ibex: waiting for a quiet machine ($reason; limit ${limit}s)" >&2
      sleep 10; waited=$((waited + 10))
    done
    echo "perf_ibex: load at start $load (waited ${waited}s)" ;;
  esac
  exec "$ROOT/scripts/docker-run.sh" "$ROOT/scripts/perf_ibex.sh" "$@"
fi

mate="$ROOT/build/dev/mate"
runs=3
while [ $# -gt 0 ]; do
  case "$1" in
    --mate) [ $# -ge 2 ] || { echo "perf_ibex: --mate needs a value" >&2; exit 2; }; mate="$(realpath "$2")"; shift 2 ;;
    --runs) [ $# -ge 2 ] || { echo "perf_ibex: --runs needs a value" >&2; exit 2; }; runs="$2"; shift 2 ;;
    -h|--help) sed -n '2,15p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
    *) echo "perf_ibex: unknown argument '$1' (see --help)" >&2; exit 2 ;;
  esac
done
[ -x "$mate" ] || { echo "perf_ibex: $mate is not an executable" >&2; exit 1; }
[ "$(basename "$mate")" = mate ] || { echo "perf_ibex: binary must be named 'mate': $mate" >&2; exit 1; }
dist="$(dirname "$mate")"
for l in libmate-abi-native.a libmate-tracer.a libmate-vcd-tracer.a; do
  [ -f "$dist/$l" ] || { echo "perf_ibex: $dist/$l missing (DPI libs must sit next to the binary)" >&2; exit 1; }
done
src="$ROOT/src"; [ -d "$dist/src" ] && src="$dist/src"
inc="$src,$ROOT/external/slang/external/ieee1800,$ROOT/external/cpp-vcd-tracer/src"

cores="$(nproc)"; load="$(cut -d' ' -f1 /proc/loadavg)"
if awk -v l="$load" -v c="$cores" 'BEGIN{exit !(l > c/2)}'; then
  echo "WARNING: 1-min loadavg $load > $((cores / 2)) (half of $cores cores); timings will be noisy" >&2
fi

vdir="$ROOT/tests/ibex_core/work/verilator"
out="$ROOT/build/perf/out-$$"
mkdir -p "$out"
trap 'rm -rf "$out"' EXIT
mk_n="$(make -n -B -C "$vdir" DPI=1 GENERATE_TB=0 DPI_BUILD_TARGET=noop PROJECT_ROOT="$ROOT" \
        BUILD_DIR="$dist" DPI_INCLUDE_DIRS="$inc" ../../rtl/generated/.stamp \
        | sed -e ':a;/\\$/N;s/\\\n//;ta')"
fe_cmd="$(grep -e '--emit-ir' <<<"$mk_n" | head -1)"
cmd="$(grep -e '--dpi-lib' <<<"$mk_n" | head -1)"
[ -n "$fe_cmd" ] || { echo "perf_ibex: no mate --emit-ir (frontend) command found in ibex_core's make -n output" >&2; exit 1; }
[ -n "$cmd" ] || { echo "perf_ibex: no mate --dpi-lib command found in ibex_core's make -n output" >&2; exit 1; }
fe_cmd="${fe_cmd//..\/..\/rtl\/generated/$out}"
cmd="${cmd//..\/..\/rtl\/generated/$out}"

echo "mate: $mate  (runs: $runs, load: $load/$cores cores)"
times=()
cd "$vdir"
for i in $(seq 1 "$runs"); do
  s=$(date +%s.%N)
  if ! { eval "$fe_cmd" && eval "$cmd"; } >"$out/run$i.log" 2>&1; then
    echo "perf_ibex: run $i FAILED; first error:" >&2
    grep -m3 -i "error" "$out/run$i.log" >&2 || tail -3 "$out/run$i.log" >&2
    exit 1
  fi
  e=$(date +%s.%N)
  t=$(awk -v s="$s" -v e="$e" 'BEGIN{printf "%.2f", e-s}')
  echo "run $i: ${t}s"
  times+=("$t")
done
load_end="$(cut -d' ' -f1 /proc/loadavg)"
median=$(printf '%s\n' "${times[@]}" | sort -n | awk '{a[NR]=$1} END{print (NR%2) ? a[(NR+1)/2] : (a[NR/2]+a[NR/2+1])/2}')
echo "median: ${median}s (reference 13.34s; accept within 10%; load at start $load, at end $load_end)"
