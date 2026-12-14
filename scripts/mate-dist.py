#!/usr/bin/env python3
"""Build and stage the Linux Mate command-line distribution."""

import json
import os
from pathlib import Path
import platform
import re
import subprocess
import sys
import tarfile
import tempfile


def read_version(executable, release):
    output = subprocess.check_output([executable, "--version"], text=True)
    label, *details = output.splitlines()
    if label != f"{executable.name} {release}":
        raise ValueError(f"{executable} reported {label!r}, expected release {release}")
    return dict(line.split(": ", 1) for line in details)


def build_distribution(destination, release):
    destination.parent.mkdir(parents=True, exist_ok=True)
    archive = destination.parent / f"{destination.name}.tar.gz"
    if any(path.exists() or path.is_symlink() for path in (destination, archive)):
        raise ValueError(f"{destination} or its archive already exists")

    subprocess.run(["cmake", "--preset", "release", f"-DMATE_RELEASE_VERSION={release}"], check=True)
    subprocess.run(["cmake", "--build", "--preset", "release", "--target", "mate", "mateq"], check=True)
    with tempfile.TemporaryDirectory(prefix=".dist-", dir=destination.parent) as temp:
        stage = Path(temp) / destination.name
        subprocess.run([
            "cmake", "--install", "build/release", "--prefix", stage, "--component", "mate-dist",
        ], check=True)
        info = read_version(stage / "bin/mate", release)
        if info != read_version(stage / "bin/mateq", release):
            raise ValueError("mate and mateq report different version information")
        manifest = {
            "version": release,
            "git_commit": info["commit"],
            "git_worktree": info["worktree"],
            "mate_version": info["compiler"],
            "mateir_format": int(info["mateir-format"]),
            "platform": "linux",
            "arch": platform.machine(),
        }
        (stage / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
        staged_archive = Path(temp) / archive.name
        with tarfile.open(staged_archive, "w:gz") as bundle:
            bundle.add(stage, arcname=destination.name)
        stage.rename(destination)
        staged_archive.rename(archive)
    print(f"Packaged {archive}")


def main():
    try:
        release = os.getenv("VERSION", "")
        if not re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+(?:-[a-zA-Z0-9-]+(?:\.[a-zA-Z0-9-]+)*)?", release):
            raise ValueError("set VERSION to a release version such as 0.0.1")
        if platform.system() != "Linux":
            raise ValueError("Mate distributions currently support Linux")
        os.chdir(Path(__file__).resolve().parents[1])
        destination = Path("build/dist") / f"mate-{release}-linux-{platform.machine()}"
        if sys.argv[1:] == ["build"]:
            build_distribution(destination, release)
        elif sys.argv[1:] == ["install"]:
            if not (destination / "mate-use").is_file():
                raise ValueError(f"missing staged release {destination}. Run make dist VERSION={release} first.")
            subprocess.run([destination / "mate-use", "install"], check=True)
        else:
            raise ValueError("expected build or install")
    except (KeyError, OSError, ValueError, subprocess.SubprocessError) as error:
        print(f"mate-dist: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
