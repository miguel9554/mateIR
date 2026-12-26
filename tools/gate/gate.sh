#!/usr/bin/env bash
# Acceptance gate for one commit. Run it as a job on the build server:
#
#   git archive --format=tar.gz -o build/snippets/gate/ref-<rev>.tar.gz <rev>
#   scripts/remote.sh --job <name> bash tools/gate/gate.sh --ref <rev> [--changed <file>]
#   scripts/remote.sh --job <name> bash tools/gate/gate.sh --quick       (build and regression only)
#
# --changed: names of the existing tests whose manifest line may change, one per line.
# Exits 1 if the build, the regression, the manifest, the fuzz check or the compile time fails. Differences
# in DFGs, FAIL outputs and generated C++ are listed as REVIEW and do not fail the job: explain each one.
# Review probes do not belong here: run them once, and turn those that find a bug into regression tests.
set -euo pipefail

quick=0 rev='' changed=/dev/null
while [[ $# -gt 0 ]]; do
    case $1 in
        --quick) quick=1; shift ;;
        --ref) rev=$2; shift 2 ;;
        --changed) changed=$2; shift 2 ;;
        *) echo "gate: unknown argument '$1'" >&2; exit 2 ;;
    esac
done
[[ $quick == 1 || -n $rev ]] || { echo "gate: --ref <rev> or --quick is required" >&2; exit 2; }
[[ -r $changed ]] || { echo "gate: cannot read $changed" >&2; exit 2; }

here=tools/gate
docker=scripts/docker-run.sh
logs=$MATE_JOB_DIR
failed=() review=()

phase() { scripts/job_phase.sh "$1" "${@:2}" >"$logs/$1.log" 2>&1; }
check() { phase "$@" || failed+=("$1"); }
compare() { phase "$@" || review+=("$1"); }
finish() {
    [[ ${#review[@]} == 0 ]] || echo "REVIEW (differences to explain): ${review[*]}"
    [[ ${#failed[@]} == 0 ]] || { echo "GATE FAILED: ${failed[*]}"; exit 1; }
    echo "GATE PASSED"
    exit 0
}

# rsync keeps mtimes, so make would miss edited sources.
phase build "$docker" bash -c 'find src -type f -exec touch {} + && make dev' ||
    { tail -30 "$logs/build.log"; echo "GATE FAILED: build"; exit 1; }
check regression "$docker" python3 tests/regression.py
[[ $quick == 0 ]] || finish

reference="$PWD/build/gate-ref/$rev"
archive=build/snippets/gate/ref-$rev.tar.gz
phase reference "$docker" bash -c '
    set -euo pipefail
    submodules=(slang yaml-cpp cpp-vcd-tracer verilog-vcd-parser taxi)
    if [[ ! -e "$2/CMakeLists.txt" ]]; then
        mkdir -p "$2"
        exclusions=()
        for name in "${submodules[@]}"; do exclusions+=("--exclude=external/$name"); done
        tar "${exclusions[@]}" -xzf "$1" -C "$2"
        for name in "${submodules[@]}"; do
            [[ -e "$2/external/$name" ]] || ln -s "$PWD/external/$name" "$2/external/$name"
        done
    fi
    # Same version stamp in both binaries, so that outputs can be compared byte by byte.
    read -r _ _ version < <(grep MATE_VERSION_STRING build/dev/generated/mate_version.h)
    version=${version:1:-1}
    cd "$2"
    cmake --preset dev -DMATE_VERSION="$version"
    cmake --build --preset dev --parallel 8
' bash "$archive" "$reference" ||
    { tail -30 "$logs/reference.log"; echo "GATE FAILED: reference"; exit 1; }

old_manifest="$reference/tests/regression_tests.txt"
check manifest python3 "$here/check_manifest.py" "$old_manifest" tests/regression_tests.txt "$changed"
# Designs that are PASS in both; dfg_diff.py does not take names with a :variant.
designs=$(awk '$1 !~ /^#/ && $2 == "PASS" { split($1, p, ":"); if (NR == FNR) old[p[1]]; else if (p[1] in old && !seen[p[1]]++) print p[1] }' \
    "$old_manifest" tests/regression_tests.txt | paste -sd, -)
[[ -n $designs ]] || { echo "GATE FAILED: no common PASS designs"; exit 1; }
compare dfg "$docker" python3 tools/dfg_diff.py --keep --skip-mateir --tests "$designs" --a "$reference/build/dev/mate" --b build/dev/mate
compare fail-outputs "$docker" python3 "$here/compare_failures.py" "$reference/build/dev/mate" build/dev/mate "$old_manifest"
check fuzz "$docker" python3 tools/fuzz/check.py
# After the fuzz check, so that the load drops while this mostly serial phase runs: perf_ibex.sh waits for a quiet machine.
compare generated-cpp "$docker" python3 "$here/compare_outputs.py" "$reference" \
    ibex_core,ibex_top,apb_gpio,func_test,struct_field_dq_flop,unpacked_array_port_packed_shape,enum_local_test

# The reference time does not change: measure it once.
if [[ ! -s $reference/perf_median ]]; then
    check perf-reference scripts/perf_ibex.sh --mate "$reference/build/dev/mate"
    awk '/^median:/ {print $2 + 0}' "$logs/perf-reference.log" >"$reference/perf_median"
fi
check perf scripts/perf_ibex.sh
awk -v ref="$(cat "$reference/perf_median")" '/^median:/ {work = $2 + 0}
    END { if (!ref || !work) { print "perf: no measurement"; exit 1 }
          printf "perf: reference %.2f s, work %.2f s, %+.1f%%\n", ref, work, 100 * (work / ref - 1)
          exit work > 1.1 * ref }' "$logs/perf.log" || failed+=(perf-limit)
finish
