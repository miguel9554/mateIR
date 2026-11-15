"""Shared plumbing for the review tools (probe.py, dfg_diff.py, fuzz/check.py).

- ensure_docker(): the tools run inside the mate-dev image (pyslang, verilator, the toolchain
  the binaries were built with). Called from the host it re-executes the calling script
  through scripts/docker-run.sh + `poetry run python`; inside the container it is a no-op.
- ref_mate(rev): path of the cached dev `mate` for a git rev (scripts/ref_build.sh).
- run(): subprocess with a timeout that kills the whole process group.
"""
import os
import signal
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DPI_LIBS = ("libmate-abi-native.a", "libmate-tracer.a", "libmate-vcd-tracer.a")


def in_docker():
    return Path("/opt/slang").is_dir()  # the mate-dev image ships slang here; /.dockerenv is unreliable (agent sandboxes are containers too)


def ensure_docker(script):
    """Re-exec `script` (a __file__) inside docker when called from the host."""
    if in_docker():
        return
    os.chdir(ROOT)  # docker-run.sh mounts $(pwd) only
    os.execv(str(ROOT / "scripts" / "docker-run.sh"),
             ["docker-run.sh", "poetry", "run", "python", str(Path(script).resolve()), *sys.argv[1:]])


def ref_mate(rev):
    """Build (or reuse) the dev binary for `rev`; return its absolute path."""
    p = subprocess.run([str(ROOT / "scripts" / "ref_build.sh"), rev], cwd=ROOT,
                       stdout=subprocess.PIPE, text=True)
    if p.returncode != 0:
        sys.exit(f"ref_build.sh {rev} failed (see its stderr above)")
    path = p.stdout.strip().splitlines()[-1]
    if not Path(path).is_file():
        sys.exit(f"ref_build.sh {rev} printed '{path}', which does not exist")
    return path


def run(cmd, cwd, timeout, env=None):
    """Run cmd; returns (rc, combined output). rc == -999 means timeout (group killed)."""
    p = subprocess.Popen(cmd, cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                         text=True, start_new_session=True, env=env)
    try:
        out, _ = p.communicate(timeout=timeout)
    except subprocess.TimeoutExpired:
        os.killpg(p.pid, signal.SIGKILL)
        out, _ = p.communicate()
        return -999, (out or "") + "\nTIMEOUT"
    try:
        os.killpg(p.pid, signal.SIGKILL)
    except ProcessLookupError:
        pass
    return p.returncode, out
