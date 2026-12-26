from difflib import diff_bytes, unified_diff
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile


reference, designs = sys.argv[1:]
root = Path.cwd()
builds = (Path(reference) / "build/dev", root / "build/dev")


def ir_fingerprint(ir):
    value = 0xCBF29CE484222325
    for byte in ir.read_bytes():
        value = ((value ^ byte) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return f"{value:016x}".encode()


HASH_STAMPS = re.compile(
    rb'(options\.ir_hash = "|metadata\.record_info = \{[^\n]*, ")[a-f0-9]{16}(?=")'
)


def align_codegen_fingerprint(path, fingerprint):
    def check_stamp(match):
        if not match[0].endswith(fingerprint):
            raise RuntimeError(f"{path}: generated IR fingerprint is incorrect")
        return match[1] + b"<verified IR fingerprint>"

    return HASH_STAMPS.sub(check_stamp, path.read_bytes())


def compare(design):
    vdir = root / "tests" / design / "work/verilator"
    with tempfile.TemporaryDirectory(prefix="gate-output-", dir=root / "build") as tmp:
        generated = Path(tmp) / "generated"
        expected = Path(tmp) / "expected"
        fingerprints = {}
        for side, build in zip(("a", "b"), builds):
            ir, = (root / "build/dfg_diff" / design / side / "debug_output").glob("*/mateir.json")
            dry = subprocess.check_output(
                ["make", "-n", "-B", "DPI=1", "GENERATE_TB=0", "DPI_BUILD_TARGET=noop",
                 f"PROJECT_ROOT={root}", f"BUILD_DIR={build}", "../../rtl/generated/.stamp"],
                cwd=vdir, text=True,
            )
            command = next(line for line in dry.replace("\\\n", " ").splitlines()
                           if "--dpi-lib" in line)
            command = command.replace(f"../../rtl/generated/{design}.mateir.json", str(ir))
            command = command.replace("../../rtl/generated", str(generated))
            generated.mkdir()
            subprocess.run(command, shell=True, check=True, cwd=vdir)
            fingerprints[side] = ir_fingerprint(ir)
            files = {path.relative_to(generated) for path in generated.rglob("*.cpp")}
            if not files:
                raise RuntimeError(f"{design}: no generated C++")
            if side == "a":
                shutil.move(generated, expected)
                continue
            if files != {path.relative_to(expected) for path in expected.rglob("*.cpp")}:
                raise RuntimeError(f"{design}: generated C++ file sets differ")
            identical = True
            for name in sorted(files):
                new = align_codegen_fingerprint(generated / name, fingerprints["b"])
                old = align_codegen_fingerprint(expected / name, fingerprints["a"])
                if old != new:
                    print(f"{design}: generated C++ differs in {name}", flush=True)
                    sys.stdout.buffer.writelines(diff_bytes(
                        unified_diff, old.splitlines(keepends=True), new.splitlines(keepends=True),
                        b"reference", b"work",
                    ))
                    identical = False
            if identical:
                print(f"{design}: DPI C++ byte-identical ({len(files)} files)", flush=True)
            return identical


results = []
for design in designs.split(","):
    try:
        results.append(compare(design))
    except (RuntimeError, ValueError, OSError, StopIteration, subprocess.CalledProcessError) as error:
        print(f"{design}: {error}", flush=True)
        results.append(False)
raise SystemExit(not all(results))
