#!/usr/bin/env bash
# A/B DPI simulation speed of two mates on one test, interleaved ABBA.
#
#   scripts/sim_perf_ab.sh --a <rev|work|BIN> --b <rev|work|BIN> [--test ibex_core] [--pairs 4]
#                          [--seed N] [--cpus LIST] [--pass full|dpi|both] [--perf]
#                          [--sim-timeout S] [--build-timeout S]
#
# Side: a git rev (built and cached by scripts/ref_build.sh), `work` (build/dev/mate, must be
# built), or a `mate` binary with the three DPI libs next to it. Both sides' DPI libs are generated
# first (one per side and pass, under build/sim_perf_ab/<pid>/), before any timed run.
# Timed runs go A B B A ... (pairs x 2 runs, default 8). Each run: `rm -rf obj_dir`, build the
# Verilator model (unpinned), wait for a quiet machine (no other mate-dev container, 1-min load <=
# MATE_PERF_MAX_LOAD, default 2.0, up to MATE_PERF_WAIT_TIMEOUT s, default 900), then
# `make simulate DPI=1` pinned with `taskset -c <cpus>` (default 2) and the same verilator seed
# (default 1); the run length is fixed by the test's TB. Every container runs under `timeout` and is
# `docker kill`ed on timeout. Speed is `[SIM SPEED] ... speed=<us/s>`.
# Passes: full = `make simulate DPI=1` as the regression runs it (must print `PASS: 100% match`);
# dpi = the DPI model alone: TB_VARIANT=dpi-only DPI_OBSERVABLES=0 (mate --dpi-no-observables)
# WAVES_ENABLE=0.
# Report per pass: each side's median and spread ((max-min)/median), and the median, min and max
# of the per-pair ratios B/A. Verdict: ACCEPT if the ratio median is >= 0.90 (>= 1.00 with --perf)
# in every pass, else FAIL (exit 1); RERUN (exit 2) if A's spread exceeds 15% in any pass.
# Exit codes: 0 ACCEPT, 1 FAIL (perf), 2 RERUN (A spread), 3 INFRA (build failure, simulation
# failure, busy-machine timeout, missing PASS or [SIM SPEED] line, bad ref/binary, timeout).
# Usage errors also exit 3.
# Runs on the host (docker per step); use scripts/remote.sh on the build server.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"
[ ! -d /opt/slang ] || { echo "sim_perf_ab: run on the host, not inside mate-dev" >&2; exit 3; }

side_a="" side_b="" test=ibex_core pairs=4 seed=1 cpus=2 pass=both perf=0
sim_timeout=900 build_timeout=3600
need() { [ "$2" -ge 2 ] || { echo "sim_perf_ab: $1 needs a value" >&2; exit 3; }; }
while [ $# -gt 0 ]; do
  case "$1" in
    --a) need "$1" $#; side_a="$2"; shift 2 ;;
    --b) need "$1" $#; side_b="$2"; shift 2 ;;
    --test) need "$1" $#; test="$2"; shift 2 ;;
    --pairs) need "$1" $#; pairs="$2"; shift 2 ;;
    --seed) need "$1" $#; seed="$2"; shift 2 ;;
    --cpus) need "$1" $#; cpus="$2"; shift 2 ;;
    --pass) need "$1" $#; pass="$2"; shift 2 ;;
    --sim-timeout) need "$1" $#; sim_timeout="$2"; shift 2 ;;
    --build-timeout) need "$1" $#; build_timeout="$2"; shift 2 ;;
    --perf) perf=1; shift ;;
    -h|--help) sed -n '2,27p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
    *) echo "sim_perf_ab: unknown argument '$1' (see --help)" >&2; exit 3 ;;
  esac
done
[ -n "$side_a" ] && [ -n "$side_b" ] || { echo "sim_perf_ab: --a and --b are required" >&2; exit 3; }
case "$pass" in full) passes=(full) ;; dpi) passes=(dpi) ;; both) passes=(full dpi) ;;
  *) echo "sim_perf_ab: --pass must be full, dpi or both" >&2; exit 3 ;; esac
[[ "$pairs" =~ ^[1-9][0-9]*$ ]] || { echo "sim_perf_ab: --pairs must be a positive integer" >&2; exit 3; }
vdir="$ROOT/tests/$test/work/verilator"
[ -d "$vdir" ] || { echo "sim_perf_ab: no such test dir $vdir" >&2; exit 3; }

work="$ROOT/build/sim_perf_ab/$$"
mkdir -p "$work"
current=""
cleanup() {
  [ -z "$current" ] || docker kill "$current" >/dev/null 2>&1 || true
  rm -rf "$work"/gen-*
}
trap cleanup EXIT

# Run "$@" in a named mate-dev container (same mounts as scripts/docker-run.sh) under timeout;
# on timeout the container is killed, not left running.
ccache_dir="$(realpath -m "${MATE_CCACHE_DIR:-$HOME/.cache/mate-ccache}")"
mkdir -p "$ccache_dir"
in_docker() {
  local limit="$1" log="$2"; shift 2
  current="sim_perf_ab-$$-$RANDOM"
  local rc=0
  timeout "$limit" docker run --rm --name "$current" --network=host --cap-add=SYS_PTRACE \
    --user "$(id -u):$(id -g)" -e HOME=/tmp -e CCACHE_DIR=/ccache -v "$ccache_dir":/ccache \
    -v "$ROOT":"$ROOT" -w "$ROOT" mate-dev:latest "$@" >"$log" 2>&1 || rc=$?
  if [ "$rc" -eq 124 ]; then
    docker kill "$current" >/dev/null 2>&1 || true
    echo "sim_perf_ab: TIMEOUT after ${limit}s (container killed); log: $log" >&2
  fi
  current=""
  return "$rc"
}

quiet_machine() {
  local max_load="${MATE_PERF_MAX_LOAD:-2.0}" limit="${MATE_PERF_WAIT_TIMEOUT:-900}" waited=0
  while :; do
    local load busy reason=""
    load="$(cut -d' ' -f1 /proc/loadavg)"
    busy="$(docker ps -q --filter ancestor=mate-dev | wc -l)"
    [ "$busy" -eq 0 ] || reason="$busy other mate-dev container(s) running"
    if awk -v l="$load" -v m="$max_load" 'BEGIN{exit !(l > m)}'; then reason="${reason:+$reason, }1-min load $load > $max_load"; fi
    [ -n "$reason" ] || { guard_load="$load"; return 0; }
    if [ "$waited" -ge "$limit" ]; then
      echo "sim_perf_ab: machine still busy after ${limit}s ($reason); raise MATE_PERF_WAIT_TIMEOUT / MATE_PERF_MAX_LOAD or retry" >&2
      exit 3
    fi
    sleep 10; waited=$((waited + 10))
  done
}

# Resolve a side to a mate binary with its DPI libs and headers.
resolve() {
  local spec="$1" mate
  if [ "$spec" = work ]; then
    mate="$ROOT/build/dev/mate"
  elif [ -f "$spec" ]; then
    mate="$(realpath "$spec")"
  else
    mate="$("$ROOT/scripts/ref_build.sh" "$spec")" || { echo "sim_perf_ab: ref_build.sh $spec failed" >&2; exit 3; }
  fi
  [ -x "$mate" ] || { echo "sim_perf_ab: $mate is not an executable" >&2; exit 3; }
  local dist; dist="$(dirname "$mate")"
  [ "$(basename "$mate")" = mate ] || { echo "sim_perf_ab: binary must be named 'mate': $mate" >&2; exit 3; }
  for l in libmate-abi-native.a libmate-tracer.a libmate-vcd-tracer.a; do
    [ -f "$dist/$l" ] || { echo "sim_perf_ab: $dist/$l missing (DPI libs must sit next to the binary)" >&2; exit 3; }
  done
  echo "$dist"
}
dist_a="$(resolve "$side_a")"
dist_b="$(resolve "$side_b")"
echo "sim_perf_ab: A=$side_a ($dist_a/mate)  B=$side_b ($dist_b/mate)  test=$test pairs=$pairs seed=$seed cpus=$cpus"

# make variables for one side and pass.
make_vars() {
  local side="$1" p="$2" dist src
  if [ "$side" = A ]; then dist="$dist_a"; else dist="$dist_b"; fi
  src="$ROOT/src"; [ -d "$dist/src" ] && src="$dist/src"
  printf '%s\n' DPI=1 DPI_BUILD_TARGET=noop "PROJECT_ROOT=$ROOT" "BUILD_DIR=$dist" \
    "DPI_INCLUDE_DIRS=$src,$ROOT/external/slang/external/ieee1800,$ROOT/external/cpp-vcd-tracer/src" \
    "DPI_GEN_DIR=$work/gen-$side-$p" "seed=$seed"
  if [ "$p" = dpi ]; then printf '%s\n' TB_VARIANT=dpi-only DPI_OBSERVABLES=0 WAVES_ENABLE=0; fi
}

# 1. Both sides' DPI libs, every pass, before any timed run.
for p in "${passes[@]}"; do
  for side in A B; do
    mapfile -t vars < <(make_vars "$side" "$p")
    log="$work/dpilib-$side-$p.log"
    echo "sim_perf_ab: building DPI lib side=$side pass=$p"
    in_docker "$build_timeout" "$log" make -C "$vdir" "${vars[@]}" "$work/gen-$side-$p/.stamp" || {
      echo "sim_perf_ab: DPI lib build FAILED side=$side pass=$p; log: $log" >&2
      grep -m3 -i "error" "$log" >&2 || tail -3 "$log" >&2; exit 3; }
  done
done

# 2. Timed runs, ABBA.
order=()
for ((i = 0; i < pairs; i++)); do
  if ((i % 2 == 0)); then order+=(A B); else order+=(B A); fi
done

declare -A speeds
for p in "${passes[@]}"; do
  for ((r = 0; r < ${#order[@]}; r++)); do
    side="${order[$r]}"
    mapfile -t vars < <(make_vars "$side" "$p")
    log="$work/run-$p-$r-$side.log"
    rm -rf "$vdir/obj_dir"
    in_docker "$build_timeout" "$log.build" make -C "$vdir" "${vars[@]}" GENERATE_TB=1 obj_dir/Vtb || {
      echo "sim_perf_ab: Verilator build FAILED pass=$p run=$r side=$side; log: $log.build" >&2
      grep -m3 -i "error" "$log.build" >&2 || tail -3 "$log.build" >&2; exit 3; }
    quiet_machine
    in_docker "$sim_timeout" "$log" bash -c 'command -v taskset >/dev/null || { echo "taskset missing" >&2; exit 3; }; cpus="$1"; shift; exec taskset -c "$cpus" make "$@"' \
      _ "$cpus" -C "$vdir" "${vars[@]}" GENERATE_TB=0 simulate || {
      echo "sim_perf_ab: simulation FAILED pass=$p run=$r side=$side; log: $log" >&2
      grep -m3 -iE "error|fatal|mismatch" "$log" >&2 || tail -3 "$log" >&2; exit 3; }
    if [ "$p" = full ] && ! grep -q "PASS: 100% match" "$log"; then
      echo "sim_perf_ab: no 'PASS: 100% match' in pass=$p run=$r side=$side; log: $log" >&2; exit 3
    fi
    speed="$(grep -o 'speed=[0-9.]* us/s' "$log" | tail -1 | sed 's/speed=//; s/ us\/s//')"
    [ -n "$speed" ] || { echo "sim_perf_ab: no [SIM SPEED] line in $log" >&2; exit 3; }
    speeds["$p,$r"]="$speed"
    echo "pass=$p run=$r side=$side speed=$speed us/s (load at start $guard_load)"
  done
done
rm -rf "$vdir/obj_dir"

# 3. Report and verdict.
threshold=0.90; [ "$perf" -eq 0 ] || threshold=1.00
verdict=ACCEPT
for p in "${passes[@]}"; do
  a=() b=() ratios=()
  for ((r = 0; r < ${#order[@]}; r++)); do
    if [ "${order[$r]}" = A ]; then a+=("${speeds[$p,$r]}"); else b+=("${speeds[$p,$r]}"); fi
  done
  for ((i = 0; i < pairs; i++)); do
    ratios+=("$(awk -v x="${b[$i]}" -v y="${a[$i]}" 'BEGIN{printf "%.4f", x / y}')")
  done
  stats() { printf '%s\n' "$@" | sort -g | awk '{v[NR]=$1} END{m=(NR%2)?v[(NR+1)/2]:(v[NR/2]+v[NR/2+1])/2; printf "%.4f %.4f %.4f %.4f", m, v[1], v[NR], (v[NR]-v[1])/m}'; }
  read -r am amin amax aspread <<<"$(stats "${a[@]}")"
  read -r bm bmin bmax bspread <<<"$(stats "${b[@]}")"
  read -r rmed rmin rmax _ <<<"$(stats "${ratios[@]}")"
  echo "pass=$p A: median=$am us/s min=$amin max=$amax spread=$(awk -v s="$aspread" 'BEGIN{printf "%.1f%%", 100*s}')"
  echo "pass=$p B: median=$bm us/s min=$bmin max=$bmax spread=$(awk -v s="$bspread" 'BEGIN{printf "%.1f%%", 100*s}')"
  echo "pass=$p ratio B/A: median=$rmed min=$rmin max=$rmax (threshold $threshold; per pair: ${ratios[*]})"
  if awk -v s="$aspread" 'BEGIN{exit !(s > 0.15)}'; then
    verdict=RERUN
  elif [ "$verdict" != RERUN ] && awk -v m="$rmed" -v t="$threshold" 'BEGIN{exit !(m < t)}'; then
    verdict=FAIL
  fi
done
echo "sim_perf_ab: $verdict (logs: $work)"
case "$verdict" in ACCEPT) exit 0 ;; FAIL) exit 1 ;; RERUN) exit 2 ;; esac
