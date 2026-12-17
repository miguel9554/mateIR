#!/usr/bin/env bash
# ibex_top coremark sim speed: RTL with and without VCD, DPI with and without recording.
# Three interleaved runs per configuration.
# Run on the build server: scripts/remote.sh --job ibexperf scripts/perf_ibex_sim.sh
# then once: scripts/remote.sh --wait ibexperf --timeout 3400
# Results: build/ibexperf/summary.csv + per-run logs (server workspace).
# The job log prints the per-run CSV (no medians), coremark lines and per-run console md5s.
# A missing IBEX_HALT is only a WARN line: check it, and that all md5s match, before using the numbers.
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"
export V=tests/ibex_top/work/verilator
W="$ROOT/build/ibexperf"; rm -rf "$W"; mkdir -p "$W"
PA="+PROG=../../sw/coremark.vmem +MAX_CYCLES=1000000"
SEED=1
CPU=2
SUM="$W/summary.csv"
norm() { perl -0pe 's/\[PROGRESS \d+\][^\n]*\n//g' "$1" | grep -avE 'SIM SPEED|^WALL|speed=|walltime|cpu '; }
die() { echo "IBEXPERF FATAL: $*"; exit 1; }
export DR="scripts/docker-run.sh"
if head_rev=$(git rev-parse HEAD 2>/dev/null); then
  echo "HEAD $head_rev"
  git status --short | head -5
fi
el() { awk -v a="$1" -v b="$2" 'BEGIN{printf "%.2f", b-a}'; }

find tests/ibex_top -name '*.vcd' -print -delete

dmake() { $DR make -C $V DPI_BUILD_TARGET=noop "$@"; }
export -f dmake

scripts/job_phase.sh build_mate bash -c 'find src -name "*.cpp" -exec touch {} + && scripts/docker-run.sh make dev' > "$W/build_mate.log" 2>&1 || { tail -30 "$W/build_mate.log"; die "make dev failed"; }

build_cfg() {
  local id=$1 name=$2; shift 2
  local s=$(date +%s.%N)
  rm -rf $V/obj_dir
  dmake "$@" obj_dir/Vtb > "$W/build_$id.log" 2>&1 || { tail -30 "$W/build_$id.log"; die "build cfg$id failed"; }
  local e=$(date +%s.%N)
  mkdir -p "$W/cfg$id"
  cp $V/obj_dir/Vtb "$W/cfg$id/Vtb"
  cp tests/ibex_top/tb/generated/tb.sv "$W/cfg$id/tb.sv"
  echo "$id $name $(el $s $e)" >> "$W/build_times.txt"
  echo "build cfg$id ($name): $(el $s $e) s"
}
check_tb() { # id rtl dpi
  local f="$W/cfg$1/tb.sv"
  grep -q "INCLUDE_SOURCE_RTL = $2;" $f && grep -q "INCLUDE_DPI_MODULE = $3;" $f || die "cfg$1 tb.sv localparams wrong"
  if [ "$3" = 0 ]; then ! grep -qE "checker_dpi" $f || die "cfg$1 rtl-only tb.sv has checker"; echo "NOTE cfg$1: g_dpi block present but dead (guarded by INCLUDE_DPI_MODULE=0)"; else ! grep -qE "checker_dpi|uut_tb uut_tb" $f || die "cfg$1 dpi-only tb.sv has rtl/checker"; fi
  grep -E "INCLUDE_(SOURCE_RTL|DPI_MODULE) =" $f
}

GEN3="$W/gen3"; GEN4="$W/gen4"
build_cfg 3 dpi-off DPI=1 TB_VARIANT=dpi-only WAVES_ENABLE=0 DPI_OBSERVABLES=0 DPI_GEN_DIR=$GEN3 || exit 1
check_tb 3 0 1
grep -n "dpi_tb\|if (INCLUDE\|checker" "$W/cfg3/tb.sv" | head

(cd $V && "$W/cfg3/Vtb" $PA +verilator+seed+$SEED) > "$W/gate_dpionly.log" 2>&1
echo "gate1 IBEX_HALT count: $(norm "$W/gate_dpionly.log" | grep -c IBEX_HALT)"; norm "$W/gate_dpionly.log" | tail -8
norm "$W/gate_dpionly.log" | grep -q IBEX_HALT || { tail -20 "$W/gate_dpionly.log"; die "GATE1: dpi-only run has no IBEX_HALT"; }
norm "$W/gate_dpionly.log" | grep -qi coremark || { tail -20 "$W/gate_dpionly.log"; die "GATE1: dpi-only run has no coremark line"; }
echo GATE1 ok

scripts/job_phase.sh preflight_dual bash -c 'dmake DPI=1 simulate' > "$W/gate_dual.log" 2>&1
n=$(norm "$W/gate_dual.log" | grep -c "IBEX_HALT"); echo "dual IBEX_HALT count=$n"
[ "$n" = 1 ] || { tail -30 "$W/gate_dual.log"; die "GATE2: IBEX_HALT count $n != 1"; }
grep -q "PASS: 100% match" "$W/gate_dual.log" || { tail -30 "$W/gate_dual.log"; die "GATE2: no PASS sentinel"; }
echo GATE2 ok
find tests/ibex_top -name '*.vcd' -delete

build_cfg 1 rtl-off DPI=0 TB_VARIANT=rtl-only WAVES_ENABLE=0 || exit 1
check_tb 1 1 0
build_cfg 2 rtl-on DPI=0 TB_VARIANT=rtl-only WAVES_ENABLE=1 || exit 1
check_tb 2 1 0
build_cfg 4 dpi-record DPI=1 TB_VARIANT=dpi-only WAVES_ENABLE=0 DPI_OBSERVABLES=1 DPI_GEN_DIR=$GEN4 || exit 1
check_tb 4 0 1
cat "$W/build_times.txt"

quiet_machine() {
  local waited=0
  while :; do
    local load busy; load=$(cut -d' ' -f1 /proc/loadavg); busy=$(docker ps -q --filter ancestor=mate-dev | wc -l)
    if [ "$busy" -eq 0 ] && awk -v l="$load" 'BEGIN{exit !(l<=2.0)}'; then QW=$waited; QL=$load; return 0; fi
    [ $waited -lt 1800 ] || die "machine busy after 1800s (busy=$busy load=$load)"
    sleep 10; waited=$((waited+10))
  done
}

echo "run,cfg,wall_s,sim_us,speed_us_s,cycles_s,vcd_bytes,qwait_s,load,rc,record_bytes" > "$SUM"
declare -A WA=([1]="" [2]="+WAVES=waves.vcd" [3]="" [4]="+MATE_DPI_RECORD=perf.rec")
timed_run() {
  local r=$1 c=$2 log="$W/run${r}_cfg$c.log"
  rm -f "$V/waves.vcd" "$V/perf.rec"
  quiet_machine
  $DR bash -c 'ulimit -f 104857600; cd "$1"; shift; s=$(date +%s.%N); timeout -s KILL 1800 taskset -c '$CPU' "$@"; rc=$?; e=$(date +%s.%N); echo "WALL $(awk -v a=$s -v b=$e "BEGIN{printf \"%.3f\", b-a}") RC $rc"' _ "$ROOT/$V" "$W/cfg$c/Vtb" ${WA[$c]} +verilator+seed+$SEED $PA > "$log" 2>&1
  local wall rc sp sim vcd=0 record=0
  wall=$(grep -o "^WALL [0-9.]*" "$log" | awk '{print $2}'); rc=$(grep -o "RC [0-9]*$" "$log" | awk '{print $2}')
  sp=$(grep -o 'speed=[0-9.]* us/s' "$log" | tail -1 | sed 's/speed=//; s/ us\/s//')
  sim=$(grep -o 'sim_time=[0-9.]*' "$log" | tail -1 | sed 's/sim_time=//')
  if [ -f "$V/waves.vcd" ]; then vcd=$(stat -c %s "$V/waves.vcd"); fi
  if [ -f "$V/perf.rec" ]; then record=$(stat -c %s "$V/perf.rec"); fi
  norm "$log" | grep -q IBEX_HALT || echo "WARN run $r cfg $c: no IBEX_HALT"
  echo "$r,$c,$wall,$sim,$sp,$(awk -v s="$sim" -v w="$wall" 'BEGIN{printf "%.0f", s*100/w}'),$vcd,$QW,$QL,$rc,$record" | tee -a "$SUM"
  rm -f "$V/waves.vcd" "$V/perf.rec"
  [ "$rc" = 0 ] || die "run $r cfg $c failed (rc=$rc, log=$log)"
  if [ "$c" = 4 ] && [ "$record" -eq 0 ]; then
    die "run $r cfg $c produced no recording (log=$log)"
  fi
}
for r in 1 2 3; do for c in 1 2 3 4; do timed_run $r $c; done; done
echo "=== results ==="; cat "$SUM"
echo "=== coremark lines (run1) ==="
for c in 1 2 3 4; do echo "-- cfg$c"; norm "$W/run1_cfg$c.log" | grep -aiE "coremark|iterations|ticks|correct|seed|crc|IBEX_HALT" ; done
echo "=== console md5 (minus timing), all runs ==="
for r in 1 2 3; do for c in 1 2 3 4; do echo "run$r cfg$c $(norm "$W/run${r}_cfg$c.log" | md5sum)"; done; done
echo IBEXPERF DONE
