#!/usr/bin/env python3
"""MateIR JSON round-trip check.

Loads the IR file a test's build wrote and its DPI codegen consumed
(<test>/rtl/generated/<top>.mateir.json) with `mate --ir`, writes it back with `--emit-ir` and
requires the two files to be
byte-identical. A reader that drops or alters any field, or a writer that is not a function of the
IR alone, fails here.

Usage: check_ir_roundtrip.py <mate-binary> <test-name> <work-dir>
"""

import filecmp
import json
import subprocess
import sys
import tempfile
from pathlib import Path


def _plain_run(cmd, cwd):
    return subprocess.run(cmd, cwd=cwd, capture_output=True, text=True)


def _check_flop_declarations(module, path):
    """Every flop of every module names a flop_declarations entry whose name + leaf path is its name."""
    decls = module["flop_declarations"]
    for f in module["flops"]:
        if not isinstance(f.get("declaration"), int) or not 0 <= f["declaration"] < len(decls):
            return f"module '{path}': flop '{f['name']}' has no valid declaration"
        suffix = "".join(
            f".{e['name']}" if e["kind"] == "field" else f"[{e['value']}]"
            for e in f["aggregate_leaves"][0]["path"])
        if decls[f["declaration"]]["name"] + suffix != f["name"]:
            return f"module '{path}': flop '{f['name']}' != declaration '{decls[f['declaration']]['name']}' + path '{suffix}'"
    for sub in module["submodules"]:
        problem = _check_flop_declarations(sub, f"{path}.{sub['instance_name']}" if path else sub["instance_name"])
        if problem:
            return problem
    return None


def check_roundtrip(mate_binary, test_name, work_dir, run=_plain_run):
    """Returns (ok, output). `run(cmd, cwd)` returns a CompletedProcess with text stdout/stderr
    (regression passes its guarded runner)."""
    gen_dir = Path(work_dir) / ".." / ".." / "rtl" / "generated"
    artifacts = sorted(gen_dir.glob("*.mateir.json"))
    if len(artifacts) != 1:
        return False, (
            f"{test_name}: expected exactly one {gen_dir}/*.mateir.json, "
            f"found {len(artifacts)}: {[str(a) for a in artifacts]}"
        )
    original = artifacts[0]
    with tempfile.TemporaryDirectory(prefix=f"{test_name}_irrt_") as tmp:
        rewritten = Path(tmp) / "roundtrip.json"
        result = run([str(mate_binary), "--ir", str(original), "--emit-ir", str(rewritten)], tmp)
        if result.returncode != 0:
            return False, (
                f"{test_name}: IR round-trip: mate --ir {original} failed "
                f"(exit {result.returncode})\n{result.stdout[-2000:]}{result.stderr[-4000:]}"
            )
        if not rewritten.exists():
            return False, f"{test_name}: IR round-trip: --emit-ir wrote no file"
        problem = _check_flop_declarations(json.loads(original.read_text())["top"], "")
        if problem:
            return False, f"{test_name}: IR flop declarations: {problem}"
        if not filecmp.cmp(original, rewritten, shallow=False):
            return False, (
                f"{test_name}: IR round-trip MISMATCH: {original} differs from the re-emitted IR "
                f"(kept at {original}; cmp it against a fresh --ir/--emit-ir run)"
            )
    return True, f"{test_name}: IR round-trip identical ({original.stat().st_size} bytes)"


def main():
    if len(sys.argv) != 4:
        print(__doc__)
        return 2
    ok, output = check_roundtrip(sys.argv[1], sys.argv[2], sys.argv[3])
    print(output)
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
