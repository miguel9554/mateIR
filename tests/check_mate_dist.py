#!/usr/bin/env python3
"""Smoke-test an unpacked Mate distribution on the host."""

import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile


def check_distribution(package):
    manifest = json.loads((package / "manifest.json").read_text(encoding="utf-8"))
    with tempfile.TemporaryDirectory(prefix="mate-dist-test-", dir="/tmp") as temp:
        work = Path(temp)
        home = work / "home"
        home.mkdir()
        bin_dir = home / ".local/bin"
        env = {**os.environ, "HOME": str(home), "PATH": f"{bin_dir}{os.pathsep}{os.defpath}"}

        def run(*argv):
            result = subprocess.run(
                argv, cwd=work, env=env, capture_output=True, text=True, timeout=30,
            )
            if result.returncode:
                raise RuntimeError(
                    f"{' '.join(map(str, argv))} exited {result.returncode}\n"
                    f"{result.stdout}{result.stderr}"
                )
            return result.stdout

        run(package / "mate-use", "install")
        for tool in ("mate", "mateq"):
            if shutil.which(tool, path=env["PATH"]) != str(bin_dir / tool):
                raise RuntimeError(f"{tool} missing from installed bin directory")
            expected = [
                f"{tool} {manifest['version']}",
                f"commit: {manifest['git_commit']}",
                f"worktree: {manifest['git_worktree']}",
                f"compiler: {manifest['mate_version']}",
                f"mateir-format: {manifest['mateir_format']}",
            ]
            if run(tool, "--version").splitlines() != expected:
                raise RuntimeError(f"{tool} --version does not match the distribution manifest")

        skill_dir = Path("skills/mateq")
        active_skill = (home / ".local/opt/mate/current" / skill_dir).resolve(strict=True)
        for agent_dir in (".agents", ".claude"):
            skill_link = home / agent_dir / skill_dir
            if not skill_link.is_symlink() or skill_link.resolve(strict=True) != active_skill:
                raise RuntimeError(f"{skill_link} does not link to the active mateq skill")
        if (active_skill / "SKILL.md").read_bytes() != (package / skill_dir / "SKILL.md").read_bytes():
            raise RuntimeError("installed mateq skill does not match the packaged skill")

        (work / "demo.sv").write_text(
            "module demo(input logic clk, input logic d, output logic q);\n"
            "    always_ff @(posedge clk) q <= d;\n"
            "endmodule\n",
            encoding="utf-8",
        )
        ir_path = "demo.mateir.json"
        run("mate", "--top", "demo", "--infer-top-domains", "--emit-ir", ir_path, "demo.sv")
        ir = json.loads((work / ir_path).read_text(encoding="utf-8"))
        if ir["mate_version"] != manifest["mate_version"] or ir["format_version"] != manifest["mateir_format"]:
            raise RuntimeError("emitted MateIR versions do not match the distribution manifest")

        stats = json.loads(run("mateq", ir_path, "stats", "--format", "json"))["result"]
        if len(stats) != 1 or stats[0]["flops"] != 1:
            raise RuntimeError(f"expected one register in mateq stats, got {stats!r}")
        found = json.loads(run("mateq", ir_path, "find", "q", "--kind", "flop", "--format", "json"))["result"]
        if found != [{"kind": "flop", "ref": "flop:demo/q"}]:
            raise RuntimeError(f"expected mateq to find demo/q, got {found!r}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("package", type=Path, help="unpacked distribution directory")
    args = parser.parse_args()
    check_distribution(args.package.resolve())
    print("Mate distribution smoke test passed")


if __name__ == "__main__":
    main()
