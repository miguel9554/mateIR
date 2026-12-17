#!/usr/bin/env python3
"""Assert the exact list of "assertion skipped" warnings mate prints for tests/assert_skip.

One warning per assertion node in the source: not per instance, generate iteration or inlined
call, and one per assertion even when two come from the same macro expansion. The expected list
is tests/assert_skip/expected_warnings.txt (one `<file>:<line>:<col>: assertion skipped (<form>)`
per line, file as a basename); regenerate it with --update after reviewing the change.

Usage: check_assertion_warnings.py <mate-binary> [--update]
"""

import subprocess
import sys
import tempfile
from pathlib import Path

TESTS_DIR = Path(__file__).resolve().parent
TEST = "assert_skip"
EXPECTED = TESTS_DIR / TEST / "expected_warnings.txt"


def actual_warnings(mate_binary):
    rtl_dir = TESTS_DIR / TEST / "rtl"
    sources = sorted(str(p) for p in rtl_dir.glob("*.sv"))
    with tempfile.TemporaryDirectory(prefix=f"{TEST}_warn_") as tmp:
        cmd = [str(mate_binary), "--top", TEST, "--domains", str(rtl_dir / f"{TEST}.domains.yaml")]
        result = subprocess.run(cmd + sources, cwd=tmp, capture_output=True, text=True)
    if result.returncode != 0:
        raise AssertionError(f"{TEST}: mate compile failed\n{result.stdout}{result.stderr}")
    lines = []
    for line in (result.stdout + result.stderr).splitlines():
        if not line.startswith("WARNING: ") or "assertion skipped" not in line:
            continue
        body = line[len("WARNING: "):]
        path, _, rest = body.partition(".sv:")
        lines.append(f"{Path(path).name}.sv:{rest.split(';')[0]}")
    return lines


def main():
    mate_binary = Path(sys.argv[1]).resolve()
    actual = actual_warnings(mate_binary)
    if "--update" in sys.argv:
        EXPECTED.write_text("\n".join(actual) + "\n")
        print(f"wrote {len(actual)} warnings to {EXPECTED}")
        return 0
    expected = EXPECTED.read_text().splitlines()
    if actual != expected:
        print(f"{TEST}: assertion warnings differ: {len(actual)} actual, {len(expected)} expected")
        for line in sorted(set(actual) - set(expected)):
            print(f"  unexpected: {line}")
        for line in sorted(set(expected) - set(actual)):
            print(f"  missing:    {line}")
        if sorted(actual) == sorted(expected):
            print("  (same lines, different order or count)")
        return 1
    print(f"{TEST}: {len(actual)} assertion warnings as expected")
    return 0


if __name__ == "__main__":
    sys.exit(main())
