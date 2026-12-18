#!/usr/bin/env python3
"""Run regression tests defined in a plain-text manifest."""
import argparse
import json
import os
import shlex
import shutil
import signal
import subprocess
import sys
import threading
from collections import defaultdict
from concurrent.futures import ThreadPoolExecutor, as_completed
from datetime import datetime
from pathlib import Path

TESTS_DIR = Path(__file__).resolve().parent
REPO_ROOT = TESTS_DIR.parent
MANIFEST = TESTS_DIR / "regression_tests.txt"
DFG_API_GUARD = TESTS_DIR / "check_dfg_api_surface.py"
MODULE_NODE_API_GUARD = TESTS_DIR / "check_module_node_api_surface.py"
LANG_METADATA_CHECK = TESTS_DIR / "check_lang_metadata.py"
ASSERTION_WARNINGS_CHECK = TESTS_DIR / "check_assertion_warnings.py"
sys.path.insert(0, str(TESTS_DIR))
from check_ir_roundtrip import check_roundtrip  # noqa: E402
import check_mateq  # noqa: E402
# (summary step key, binary under build/<preset>/, display name)
UNIT_TEST_BINARIES = [
    ("fixed_value_diff_test", "mate-fixed-value-diff-test", "FixedValue differential test"),
    ("pass_unit_test", "mate-pass-unit-test", "Pass unit tests"),
    ("bit_vector_value_test", "mate-bit-vector-value-test", "BitVectorValue unit tests"),
]

GREEN = "\033[32m"
RED = "\033[31m"
RESET = "\033[0m"

LOGS_ROOT = REPO_ROOT / "test-results" / "regression"


def load_test_cases():
    """Load test cases from the manifest.

    Manifest format:
      - blank lines and lines starting with '#' are ignored
      - PASS entries: <test-name> PASS [key=value ...]
        keys: dir=<test dir> (default: the name; lets several entries share
        one test dir), require=<stdout sentinel> (must appear in the sim
        output), plusargs=<a,b,...> (comma-separated, passed as PLUSARGS)
      - FAIL entries: <test-name> FAIL <expected-substring> [ && <expected-substring> ...]
    """
    if not MANIFEST.exists():
        raise RuntimeError(f"Manifest not found: {MANIFEST}")

    cases = []
    seen = set()

    for lineno, raw_line in enumerate(MANIFEST.read_text().splitlines(), start=1):
        line = raw_line.strip()
        if not line or line.startswith("#"):
            continue

        parts = line.split(maxsplit=2)
        options = {}
        if len(parts) >= 2 and parts[1] == "PASS" and len(parts) == 3:
            for field in parts[2].split():
                key, sep, value = field.partition("=")
                if not sep or not value or key not in {"dir", "require", "plusargs"}:
                    raise RuntimeError(
                        f"{MANIFEST}:{lineno}: invalid PASS option '{field}', "
                        f"expected dir=, require= or plusargs="
                    )
                if key in options:
                    raise RuntimeError(f"{MANIFEST}:{lineno}: duplicate option '{key}'")
                options[key] = value
            parts = parts[:2]
        if len(parts) < 2:
            raise RuntimeError(
                f"{MANIFEST}:{lineno}: expected '<test-name> PASS' or "
                f"'<test-name> FAIL <expected-substring>'"
            )

        name, expected = parts[0], parts[1]
        dir_name = options.get("dir", name)
        test_dir = TESTS_DIR / dir_name

        if name in seen:
            raise RuntimeError(f"{MANIFEST}:{lineno}: duplicate test entry for '{name}'")
        if not test_dir.is_dir():
            raise RuntimeError(f"{MANIFEST}:{lineno}: unknown test directory '{dir_name}'")
        if expected not in {"PASS", "FAIL"}:
            raise RuntimeError(
                f"{MANIFEST}:{lineno}: invalid expected result '{expected}', expected PASS or FAIL"
            )

        if expected == "PASS":
            if not (test_dir / "work" / "verilator" / "Makefile").exists():
                raise RuntimeError(
                    f"{MANIFEST}:{lineno}: PASS test '{dir_name}' is missing work/verilator/Makefile"
                )
            cases.append(
                {
                    "name": name,
                    "dir": dir_name,
                    "kind": "simulate",
                    "require": options.get("require"),
                    "plusargs": options.get("plusargs", "").replace(",", " "),
                }
            )
        else:
            if len(parts) != 3 or not parts[2].strip():
                raise RuntimeError(
                    f"{MANIFEST}:{lineno}: FAIL entries require an expected error substring"
                )
            cases.append(
                {
                    "name": name,
                    "dir": name,
                    "kind": "expected_failure",
                    "expected_error": parts[2].strip(),
                }
            )

        seen.add(name)

    return cases


def filter_cases_by_name(cases, names):
    """Filter cases to the requested test names."""
    if not names:
        return cases

    requested = set(names)
    selected = [case for case in cases if case["name"] in requested]
    found = {case["name"] for case in selected}
    missing = sorted(requested - found)
    if missing:
        raise RuntimeError(f"unknown test name(s): {', '.join(missing)}")
    return selected

# Per-test guards: a runaway simulation once grew to ~25 GB and hung the host.
# Configured from --timeout / --mem-limit-gb in main(). Limits apply to every
# child process tree started via run_guarded (inside the container when run
# through scripts/docker-run.sh, since this script itself runs there).
GUARD = {"timeout": 300.0, "mem_bytes": 4 << 30}
MEMORY_ERROR_MARKERS = (
    "std::bad_alloc",
    "Cannot allocate memory",
    "virtual memory exhausted",
    "out of memory",
    "Out of memory",
    "MemoryError",
)


def _capped(cmd):
    """Prefix cmd with prlimit so the cap is applied by exec, not preexec_fn
    (preexec_fn in a forked child is deadlock-prone with live pool threads)."""
    if not GUARD["mem_bytes"]:
        return cmd
    prlimit = shutil.which("prlimit")
    if prlimit is None:
        raise RuntimeError("prlimit not found; cannot apply --mem-limit-gb")
    return [prlimit, f"--as={GUARD['mem_bytes']}", "--", *cmd]


def run_guarded(cmd, **kwargs):
    """subprocess.run replacement with wall-clock timeout and memory cap.

    The child runs in its own session; on timeout the whole process group is
    killed. Returns a CompletedProcess (stdout/stderr as text). Timeout gives
    returncode -999 and a "[regression] TIMEOUT" line; hitting the address
    space cap (detected from allocation-failure messages) appends
    "[regression] MEMORY". RLIMIT_AS is skipped when GUARD["mem_bytes"] is 0
    (set for --build sanitized: ASan reserves terabytes of virtual memory).
    """
    proc = subprocess.Popen(
        _capped(cmd),
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        start_new_session=True,
        **kwargs,
    )
    try:
        out, err = proc.communicate(timeout=GUARD["timeout"])
    except subprocess.TimeoutExpired:
        os.killpg(proc.pid, signal.SIGKILL)
        try:
            out, err = proc.communicate(timeout=10)
        except subprocess.TimeoutExpired:
            out, err = "", "[regression] pipes still held by a grandchild after kill\n"
        err = (err or "") + (
            f"\n[regression] TIMEOUT: killed after {GUARD['timeout']:.0f} s\n"
        )
        return subprocess.CompletedProcess(cmd, -999, out, err)
    # Reap any stragglers left in the group.
    try:
        os.killpg(proc.pid, signal.SIGKILL)
    except ProcessLookupError:
        pass
    if proc.returncode != 0 and GUARD["mem_bytes"]:
        text = (out or "") + (err or "")
        if any(m in text for m in MEMORY_ERROR_MARKERS):
            err = (err or "") + (
                f"\n[regression] MEMORY: child failed under the "
                f"{GUARD['mem_bytes'] >> 30} GB address-space cap\n"
            )
        elif proc.returncode == -signal.SIGSEGV:
            err = (err or "") + "\n[regression] CRASH: child died with SIGSEGV\n"
    return subprocess.CompletedProcess(cmd, proc.returncode, out, err)


def run_clean(name):
    """Run make clean for a test case in its verilator work dir."""
    work_dir = TESTS_DIR / name / "work" / "verilator"
    # DPI=1 selects the clean recipe that also removes the generated DPI dir.
    subprocess.run(
        ["make", "clean", "DPI=1"],
        cwd=work_dir,
        capture_output=True,
        text=True,
    )


def run_static_check(name, build_target):
    """Run a test's work/static/regression.sh, if it has one.

    Returns None if the test has no such script (nothing to require).
    Some tests carry a hand-written static check (e.g. domain/CDC
    classification or top-domain inference) alongside the standard
    simulation-based validation; that check is not a substitute for
    simulation and must keep passing.
    """
    static_work_dir = TESTS_DIR / name / "work" / "static"
    regression_script = static_work_dir / "regression.sh"
    if not regression_script.exists():
        return None
    env = os.environ.copy()
    # The tree is built once upfront; avoid racing cmake in parallel tests.
    env["STATIC_BUILD_TARGET"] = "noop"
    env.setdefault("STATIC_BUILD_PRESET", build_target)
    result = run_guarded(
        ["bash", str(regression_script)],
        cwd=static_work_dir,
        env=env,
    )
    output = result.stdout + result.stderr
    return result.returncode == 0, output


def run_simulate(name, build_target, plusargs="", require=None):
    """Run the Verilator-vs-DPI simulation recipe for a PASS test."""
    work_dir = TESTS_DIR / name / "work" / "verilator"
    # Opt-in recording (MATE_REGRESSION_RECORD_DIR=<dir>): the DPI model also writes its
    # +MATE_DPI_RECORD stream; the run fails unless tools/dpi_record_dump.py decodes it to
    # the END record.
    record_dir = os.environ.get("MATE_REGRESSION_RECORD_DIR")
    record_path = None
    if record_dir:
        Path(record_dir).mkdir(parents=True, exist_ok=True)
        record_path = Path(record_dir).resolve() / f"{name}.rec"
        record_path.unlink(missing_ok=True)
        plusargs = f"{plusargs} +MATE_DPI_RECORD={record_path}".strip()
    # DPI_BUILD_TARGET=noop prevents each per-test sub-make from re-invoking
    # cmake on the shared build directory, which would race when tests run in
    # parallel; the tree is built once upfront. DPI_BUILD_PRESET still selects
    # which prebuilt build dir (dev or sanitized) the test uses.
    result = run_guarded(
        [
            "make",
            "simulate",
            "DPI=1",
            "DPI_BUILD_TARGET=noop",
            f"DPI_BUILD_PRESET={build_target}",
            *([f"PLUSARGS={plusargs}"] if plusargs else []),
        ],
        cwd=work_dir,
    )
    output = result.stdout + result.stderr
    # The Verilator DPI harness reports a value mismatch via $fatal(1) in a
    # `final` block, which does NOT set a non-zero process exit code, so the
    # `make` return code only reflects build/elaboration failures. Judge the
    # actual DPI-vs-RTL comparison by the checker's sentinel line instead.
    if result.returncode != 0:
        return False, output
    if "DPI and RTL mismatched" in output:
        return False, output
    if "PASS: 100% match" not in output:
        return False, output + (
            "\n[regression] DPI checker PASS sentinel not found; "
            "treating as failure.\n"
        )
    if require and require not in output:
        return False, output + (
            f"\n[regression] required sentinel '{require}' not found; "
            "treating as failure.\n"
        )
    if record_path is not None:
        if not record_path.exists():
            return False, output + f"\n[regression] no recording written at {record_path}\n"
        dump = subprocess.run(
            [sys.executable, str(REPO_ROOT / "tools" / "dpi_record_dump.py"), "--summary", str(record_path)],
            capture_output=True, text=True,
        )
        if dump.returncode != 0:
            return False, output + (
                f"\n[regression] recording {record_path} did not decode to END "
                f"(rc={dump.returncode}): {dump.stdout}{dump.stderr}\n"
            )
    return True, output


def run_validate(name, build_target, plusargs="", require=None):
    """Run a PASS test's full validation.

    The pass condition is: (static check, if the test has one) AND (the
    mode-appropriate simulation run). A static regression.sh check (domain/CDC
    classification, top-domain inference, etc.) is informative but does not
    exercise simulation, so it augments rather than replaces the simulate step.
    """
    static_result = run_static_check(name, build_target)
    if static_result is not None:
        static_ok, static_output = static_result
        if not static_ok:
            return False, "=== static check (work/static/regression.sh) ===\n" + static_output

    sim_ok, sim_output = run_simulate(name, build_target, plusargs, require)
    if static_result is not None:
        output = (
            "=== static check (work/static/regression.sh) ===\n" + static_output +
            "\n=== simulate check ===\n" + sim_output
        )
        return sim_ok, output
    return sim_ok, sim_output


def ensure_simulator(build_target):
    """Build the requested simulator before running tests."""
    result = subprocess.run(
        ["make", "-C", str(REPO_ROOT), build_target],
        capture_output=True,
        text=True,
    )
    output = result.stdout + result.stderr
    return result.returncode == 0, output


def run_unit_test_binary(build_target, binary):
    """Run a C++ unit test binary; it exits non-zero on failure."""
    test_binary = REPO_ROOT / "build" / build_target / binary
    result = subprocess.run(
        [str(test_binary)],
        capture_output=True,
        text=True,
    )
    output = result.stdout + result.stderr
    return result.returncode == 0, output


def run_lang_metadata_check(mate_binary):
    """Assert the language-metadata sidecar artifact for interface tests."""
    result = subprocess.run(
        [sys.executable, str(LANG_METADATA_CHECK), str(mate_binary)],
        capture_output=True,
        text=True,
    )
    output = result.stdout + result.stderr
    return result.returncode == 0, output


def run_assertion_warnings_check(mate_binary):
    """Assert the exact list of skipped-assertion warnings for tests/assert_skip."""
    result = subprocess.run(
        [sys.executable, str(ASSERTION_WARNINGS_CHECK), str(mate_binary)],
        capture_output=True,
        text=True,
    )
    output = result.stdout + result.stderr
    return result.returncode == 0, output


def run_dfg_api_guard():
    """Run source-level API guard checks before build/test."""
    result = subprocess.run(
        [sys.executable, str(DFG_API_GUARD)],
        capture_output=True,
        text=True,
    )
    output = result.stdout + result.stderr
    return result.returncode == 0, output

def run_module_node_api_guard():
    """Run module-node source-level API guard checks before build/test."""
    result = subprocess.run(
        [sys.executable, str(MODULE_NODE_API_GUARD)],
        capture_output=True,
        text=True,
    )
    output = result.stdout + result.stderr
    return result.returncode == 0, output


SANITIZER_ENV = {
    "ASAN_OPTIONS": "symbolize=1,detect_leaks=0,abort_on_error=1",
    "UBSAN_OPTIONS": "print_stacktrace=1,halt_on_error=1",
}


def run_expected_failure(name, expected, mate_binary, build_target):
    """Run an expected-failure compile test. Returns (success, output).

    A plain `mate` invocation (no mode flag) runs the full frontend pipeline,
    which is where every expected failure originates; no simulation harness
    is needed.
    """
    test_dir = TESTS_DIR / name
    extra_args_path = test_dir / "custom-sim.args"
    extra_args = shlex.split(extra_args_path.read_text()) if extra_args_path.exists() else []

    rtl_sources = sorted(str(p) for p in test_dir.joinpath("rtl").glob("*.v"))
    rtl_sources += sorted(str(p) for p in test_dir.joinpath("rtl").glob("*.sv"))
    domain_file = test_dir / "rtl" / f"{name}.domains.yaml"

    cmd = [str(mate_binary), "--top", name]
    if domain_file.exists():
        cmd.append("--domains")
        cmd.append(str(domain_file))
    cmd.extend(extra_args)
    cmd.extend(rtl_sources)

    env = os.environ.copy()
    if build_target == "sanitized":
        env.update(SANITIZER_ENV)
    result = run_guarded(
        cmd,
        cwd=test_dir,
        env=env,
    )
    output = result.stdout + result.stderr
    ok = result.returncode != 0 and all(part in output for part in expected.split(" && "))
    return ok, output


DIR_LOCKS = defaultdict(threading.Lock)


def run_case(case, build_target, mate_binary):
    """Run a single test case. Returns (name, ok, output)."""
    name = case["name"]
    if case["kind"] == "simulate":
        # Entries sharing a test dir share its work/ dirs: run them one at a time.
        with DIR_LOCKS[case["dir"]]:
            run_clean(case["dir"])
            ok, output = run_validate(
                case["dir"], build_target, case["plusargs"], case["require"]
            )
            if ok:
                # The compile above wrote debug_output/<top>/mateir.json: load it with --ir,
                # re-emit it and require byte equality (one extra mate load per test).
                work_dir = TESTS_DIR / case["dir"] / "work" / "verilator"
                rt_ok, rt_output = check_roundtrip(
                    mate_binary, name, work_dir,
                    run=lambda cmd, cwd: run_guarded(cmd, cwd=cwd),
                )
                ok = rt_ok
                output += "\n=== IR round-trip check ===\n" + rt_output + "\n"
    else:
        ok, output = run_expected_failure(name, case["expected_error"], mate_binary, build_target)
    return name, ok, output


def make_run_logs_dir(build):
    """Create a fresh directory for one regression invocation's logs."""
    stamp = datetime.now().strftime("%Y%m%d-%H%M%S")
    run_logs_dir = LOGS_ROOT / f"{stamp}-{build}"
    run_logs_dir.mkdir(parents=True, exist_ok=False)
    latest = LOGS_ROOT / "latest"
    if latest.exists() or latest.is_symlink():
        if latest.is_dir() and not latest.is_symlink():
            shutil.rmtree(latest)
        else:
            latest.unlink()
    latest.symlink_to(run_logs_dir.name)
    return run_logs_dir


def write_text_log(path, title, output, *, ok=None, metadata=None):
    """Write a text log with lightweight metadata header."""
    lines = [title]
    if ok is not None:
        lines.append(f"result: {'PASS' if ok else 'FAIL'}")
    if metadata:
        for key, value in metadata.items():
            lines.append(f"{key}: {value}")
    lines.append("")
    text = "\n".join(lines)
    if output:
        text += output
        if not output.endswith("\n"):
            text += "\n"
    path.write_text(text)


def write_summary(run_logs_dir, summary):
    """Persist machine-readable regression results."""
    summary_path = run_logs_dir / "summary.json"
    summary_path.write_text(json.dumps(summary, indent=2, sort_keys=True) + "\n")


def run_vcd_flavour(args, cases):
    """tests/regression.py --vcd: see tests/check_dpi_replay.py (vcd_flavour)."""
    import time
    sys.modules.setdefault("regression", sys.modules[__name__])  # check_dpi_replay imports this module by name
    import check_dpi_replay as C

    print("Building simulator...", flush=True)
    ok, output = ensure_simulator(args.build)
    if not ok:
        print(f"{RED}Failed to build simulator{RESET}")
        print(output)
        return 1
    sim_cases = [case for case in cases if case["kind"] == "simulate"]
    if not sim_cases:
        print(f"{RED}--vcd selected zero simulate cases: nothing was compared{RESET}")
        return 1
    vargs = argparse.Namespace(out=args.vcd_out, jobs=max(1, args.jobs), threads=2, keep=False, cycles=args.vcd_cycles,
                               full_cycles=False, test=None, build=args.build,
                               filtered=bool(args.tests))
    print(f"VCD flavour: {len(sim_cases)} PASS tests, {vargs.jobs} worker(s), long cases capped at {vargs.cycles} cycles", flush=True)
    t0 = time.time()
    rc = C.vcd_flavour(vargs, sim_cases)
    print(f"VCD flavour wall time: {time.time() - t0:.0f} s; exit code {rc}")
    return rc


def main():
    parser = argparse.ArgumentParser(description="Run regression tests.")
    parser.add_argument(
        "-j",
        "--jobs",
        type=int,
        default=os.cpu_count() or 1,
        help="Number of tests to run in parallel (default: number of CPUs)",
    )
    parser.add_argument(
        "--build",
        choices=("dev", "sanitized"),
        default="dev",
        help="Build preset to use for mate and helper tools (default: dev)",
    )
    parser.add_argument(
        "--test",
        action="append",
        dest="tests",
        help="Run only the named manifest test. May be passed more than once.",
    )
    parser.add_argument(
        "--timeout",
        type=float,
        default=300.0,
        help="Per-subprocess wall-clock timeout in seconds (default: 300)",
    )
    parser.add_argument(
        "--mem-limit-gb",
        type=float,
        default=4.0,
        help="Per-subprocess address-space cap in GB, 0 disables "
        "(default: 4; always disabled for --build sanitized, ASan reserves "
        "huge virtual memory)",
    )
    parser.add_argument(
        "--vcd",
        action="store_true",
        help="VCD flavour instead of the port regression: for every PASS test record the run, reconstruct the VCD "
        "(mate-replay) and compare it strictly with the Verilator VCD (tests/check_dpi_replay.py; exceptions in "
        "tests/dpi_replay_exceptions.cfg); long cases are capped at --vcd-cycles cycles",
    )
    parser.add_argument("--vcd-cycles", type=int, default=50000, help="--vcd: cycle cap of long cases (default: 50000)")
    parser.add_argument("--vcd-out", default=str(REPO_ROOT / "build" / "regression_vcd"), help="--vcd: artifact directory")
    args = parser.parse_args()
    GUARD["timeout"] = args.timeout
    GUARD["mem_bytes"] = 0 if args.build == "sanitized" else int(args.mem_limit_gb * (1 << 30))
    mate_binary = REPO_ROOT / "build" / args.build / "mate"
    run_logs_dir = make_run_logs_dir(args.build)
    test_logs_dir = run_logs_dir / "tests"
    test_logs_dir.mkdir(parents=True, exist_ok=True)
    summary = {
        "build": args.build,
        "jobs": args.jobs,
        "run_logs_dir": str(run_logs_dir.relative_to(REPO_ROOT)),
        "selected_tests": [],
        "steps": {},
        "tests": {},
    }

    try:
        cases = load_test_cases()
    except RuntimeError as exc:
        print(f"{RED}{exc}{RESET}")
        sys.exit(1)
    try:
        selected = filter_cases_by_name(cases, args.tests)
        if args.vcd and args.tests:
            # A requested base test also covers its simulation variants in the VCD flavour.
            base_dirs = {case["dir"] for case in selected if case["name"] == case["dir"]}
            selected_names = {case["name"] for case in selected}
            selected = [case for case in cases if case["name"] in selected_names
                        or (case["kind"] == "simulate" and case["dir"] in base_dirs)]
        cases = selected
    except RuntimeError as exc:
        print(f"{RED}{exc}{RESET}")
        sys.exit(1)

    if not cases:
        print("No test cases found.")
        sys.exit(1)

    if args.vcd:
        sys.exit(run_vcd_flavour(args, cases))

    summary["selected_tests"] = [case["name"] for case in cases]
    print(f"Writing regression logs under {run_logs_dir.relative_to(REPO_ROOT)}", flush=True)

    print("Checking DFG API guardrails...", flush=True)
    ok, output = run_dfg_api_guard()
    summary["steps"]["dfg_api_guard"] = {
        "log": str((run_logs_dir / "dfg_api_guard.log").relative_to(REPO_ROOT)),
        "ok": ok,
    }
    write_text_log(
        run_logs_dir / "dfg_api_guard.log",
        "DFG API guard",
        output,
        ok=ok,
        metadata={"step": "dfg_api_guard"},
    )
    if not ok:
        write_summary(run_logs_dir, summary)
        print(f"{RED}DFG API guard failed{RESET}")
        print(output)
        sys.exit(1)

    print("Checking module-node API guardrails...", flush=True)
    ok, output = run_module_node_api_guard()
    summary["steps"]["module_node_api_guard"] = {
        "log": str((run_logs_dir / "module_node_api_guard.log").relative_to(REPO_ROOT)),
        "ok": ok,
    }
    write_text_log(
        run_logs_dir / "module_node_api_guard.log",
        "Module-node API guard",
        output,
        ok=ok,
        metadata={"step": "module_node_api_guard"},
    )
    if not ok:
        write_summary(run_logs_dir, summary)
        print(f"{RED}Module-node API guard failed{RESET}")
        print(output)
        sys.exit(1)

    print("Building simulator...", flush=True)
    ok, output = ensure_simulator(args.build)
    summary["steps"]["build_simulator"] = {
        "log": str((run_logs_dir / "build_simulator.log").relative_to(REPO_ROOT)),
        "ok": ok,
    }
    write_text_log(
        run_logs_dir / "build_simulator.log",
        "Build simulator",
        output,
        ok=ok,
        metadata={"build": args.build, "step": "build_simulator"},
    )
    if not ok:
        write_summary(run_logs_dir, summary)
        print(f"{RED}Failed to build simulator{RESET}")
        print(output)
        sys.exit(1)

    for step, binary, display_name in UNIT_TEST_BINARIES:
        print(f"Running {display_name}...", flush=True)
        ok, output = run_unit_test_binary(args.build, binary)
        summary["steps"][step] = {
            "log": str((run_logs_dir / f"{step}.log").relative_to(REPO_ROOT)),
            "ok": ok,
        }
        write_text_log(
            run_logs_dir / f"{step}.log",
            display_name,
            output,
            ok=ok,
            metadata={"binary": binary, "step": step},
        )
        if not ok:
            write_summary(run_logs_dir, summary)
            print(f"{RED}{display_name} failed{RESET}")
            print(output)
            sys.exit(1)

    print("Checking language-metadata sidecar artifacts...", flush=True)
    ok, output = run_lang_metadata_check(mate_binary)
    summary["steps"]["lang_metadata_check"] = {
        "log": str((run_logs_dir / "lang_metadata_check.log").relative_to(REPO_ROOT)),
        "ok": ok,
    }
    write_text_log(
        run_logs_dir / "lang_metadata_check.log",
        "Language-metadata artifact check",
        output,
        ok=ok,
        metadata={"step": "lang_metadata_check"},
    )
    if not ok:
        write_summary(run_logs_dir, summary)
        print(f"{RED}Language-metadata artifact check failed{RESET}")
        print(output)
        sys.exit(1)

    print("Checking skipped-assertion warnings...", flush=True)
    ok, output = run_assertion_warnings_check(mate_binary)
    summary["steps"]["assertion_warnings_check"] = {
        "log": str((run_logs_dir / "assertion_warnings_check.log").relative_to(REPO_ROOT)),
        "ok": ok,
    }
    write_text_log(
        run_logs_dir / "assertion_warnings_check.log",
        "Skipped-assertion warnings check",
        output,
        ok=ok,
        metadata={"step": "assertion_warnings_check"},
    )
    if not ok:
        write_summary(run_logs_dir, summary)
        print(f"{RED}Skipped-assertion warnings check failed{RESET}")
        print(output)
        sys.exit(1)

    # mateq golden check: once per run, builds its own IRs (work/static) so it does not depend on
    # test ordering or on the per-test work dirs being clean. Runs only the cases whose test is
    # selected (all of them without --test).
    mateq_tests = sorted(set(check_mateq.case_tests(check_mateq.load_cases()))
                         & {case["dir"] for case in cases})
    if mateq_tests:
        print("Checking mateq golden outputs...", flush=True)
        ok, output = check_mateq.run_checks(
            args.build, tests_filter=set(mateq_tests),
            run=lambda cmd, cwd: run_guarded(cmd, cwd=cwd),
        )
        summary["steps"]["mateq_check"] = {
            "log": str((run_logs_dir / "mateq_check.log").relative_to(REPO_ROOT)),
            "ok": ok,
        }
        write_text_log(
            run_logs_dir / "mateq_check.log",
            "mateq golden check",
            output,
            ok=ok,
            metadata={"step": "mateq_check", "tests": ",".join(mateq_tests)},
        )
        if not ok:
            write_summary(run_logs_dir, summary)
            print(f"{RED}mateq golden check failed{RESET}")
            print(output)
            sys.exit(1)

    jobs = max(1, args.jobs)
    print(f"Running {len(cases)} tests with {jobs} worker(s)...", flush=True)

    results = {}
    completed = 0
    total = len(cases)
    with ThreadPoolExecutor(max_workers=jobs) as executor:
        futures = {
            executor.submit(run_case, case, args.build, mate_binary): case
            for case in cases
        }
        for future in as_completed(futures):
            name, ok, output = future.result()
            results[name] = (ok, output)
            test_log_path = test_logs_dir / f"{name}.log"
            case = futures[future]
            metadata = {
                "kind": case["kind"],
                "test": name,
            }
            if case["kind"] == "expected_failure":
                metadata["expected_error"] = case["expected_error"]
            write_text_log(
                test_log_path,
                f"Regression test {name}",
                output,
                ok=ok,
                metadata=metadata,
            )
            summary["tests"][name] = {
                "kind": case["kind"],
                "log": str(test_log_path.relative_to(REPO_ROOT)),
                "ok": ok,
            }
            if case["kind"] == "expected_failure":
                summary["tests"][name]["expected_error"] = case["expected_error"]
            completed += 1
            status = f"{GREEN}PASS{RESET}" if ok else f"{RED}FAIL{RESET}"
            print(f"  [{completed}/{total}] {status}  {name}", flush=True)

    # Print failure details first
    failures = [(n, out) for n, (ok, out) in results.items() if not ok]
    if failures:
        print("\n--- Failure details ---")
        for name, output in failures:
            print(f"\n=== {name} ===")
            lines = output.strip().splitlines()
            for line in lines[-30:]:
                print(f"  {line}")

    # Print summary table last
    case_names = [case["name"] for case in cases]
    max_name = max(len(n) for n in case_names)
    sep = "+" + "-" * (max_name + 2) + "+" + "-" * 8 + "+"
    print()
    print(sep)
    print(f"| {'Test'.ljust(max_name)} | Result |")
    print(sep)
    for name in case_names:
        ok = results[name][0]
        if ok:
            status = f" {GREEN}PASS{RESET} "
        else:
            status = f" {RED}FAIL{RESET} "
        print(f"| {name.ljust(max_name)} |{status}|")
    print(sep)

    passed = sum(1 for ok, _ in results.values() if ok)
    total = len(results)
    summary["passed"] = passed
    summary["total"] = total
    write_summary(run_logs_dir, summary)
    print(f"\n{passed}/{total} passed")

    sys.exit(0 if passed == total else 1)


if __name__ == "__main__":
    main()
