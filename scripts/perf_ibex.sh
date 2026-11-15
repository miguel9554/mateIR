#!/usr/bin/env bash
# Time `mate --dpi-lib` on tests/ibex_core: prints each run's wall time and the median.
#
#   scripts/perf_ibex.sh [--mate <bin>] [--runs N]     (default: build/dev/mate, 3 runs)
#
# The mate command line (sources, --top, --domains, flags) is taken from the ibex_core test's own
# Makefile via `make -n`, so it cannot drift. Output goes to build/perf/out-<pid>/ (removed
# afterwards), not into tests/ibex_core. --mate BIN must be named `mate` and sit next to the three
# DPI link libs; a src/ next to it (build/ref/<rev>/ has one) supplies the headers, else the
# working tree's. Warns when the 1-minute loadavg exceeds half the core count (noisy timings).
# Exits nonzero if any mate run fails. Reference: 13.34 s at f0e2a9e; accept within 10%.
# Runs from the host (re-executes itself through scripts/docker-run.sh).
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
if [ ! -d /opt/slang ]; then  # /opt/slang exists only inside the mate-dev image
  cd "$ROOT"
  exec "$ROOT/scripts/docker-run.sh" "$ROOT/scripts/perf_ibex.sh" "$@"
fi

mate="$ROOT/build/dev/mate"
runs=3
while [ $# -gt 0 ]; do
  case "$1" in
    --mate) [ $# -ge 2 ] || { echo "perf_ibex: --mate needs a value" >&2; exit 2; }; mate="$(realpath "$2")"; shift 2 ;;
    --runs) [ $# -ge 2 ] || { echo "perf_ibex: --runs needs a value" >&2; exit 2; }; runs="$2"; shift 2 ;;
    -h|--help) sed -n '2,13p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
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
cmd="$(make -n -B -C "$vdir" DPI=1 GENERATE_TB=0 DPI_BUILD_TARGET=noop PROJECT_ROOT="$ROOT" \
        BUILD_DIR="$dist" DPI_INCLUDE_DIRS="$inc" ../../rtl/generated/.stamp \
        | sed -e ':a;/\\$/N;s/\\\n//;ta' | grep -e '--dpi-lib' | head -1)"
[ -n "$cmd" ] || { echo "perf_ibex: no mate --dpi-lib command found in ibex_core's make -n output" >&2; exit 1; }
cmd="${cmd//..\/..\/rtl\/generated/$out}"

echo "mate: $mate  (runs: $runs, load: $load/$cores cores)"
times=()
cd "$vdir"
for i in $(seq 1 "$runs"); do
  s=$(date +%s.%N)
  if ! eval "$cmd" >"$out/run$i.log" 2>&1; then
    echo "perf_ibex: run $i FAILED; first error:" >&2
    grep -m3 -i "error" "$out/run$i.log" >&2 || tail -3 "$out/run$i.log" >&2
    exit 1
  fi
  e=$(date +%s.%N)
  t=$(awk -v s="$s" -v e="$e" 'BEGIN{printf "%.2f", e-s}')
  echo "run $i: ${t}s"
  times+=("$t")
done
median=$(printf '%s\n' "${times[@]}" | sort -n | awk '{a[NR]=$1} END{print (NR%2) ? a[(NR+1)/2] : (a[NR/2]+a[NR/2+1])/2}')
echo "median: ${median}s (reference 13.34s; accept within 10%)"
