#!/usr/bin/env python3
"""Fuzz regression check: both standard configs over seeds 0:100, diffed against stored classes.

  tools/fuzz/check.py [--jobs 8] [--update-ref]

Runs tools/fuzz/run.py twice (build/dev/mate must be current: `make dev`):
  all         all features
  restricted  --disable dynamic,dynpart,struct
writes the per-seed classes to build/fuzz/last_{all,restricted}.txt (one `<seed> <CLASS>` per
line), compares them to the references ref_{all,restricted}.txt (build/fuzz/, or $MATE_SHARED_DIR/fuzz/ on the server) and prints every
change as `[config] seed N: OLD -> NEW`. Exit status 1 if any seed that was PASS in the reference
is not PASS now (transitions between non-PASS classes, or improvements, are printed but do not
fail). A CRASH whose message is a TIMEOUT (machine load) is re-run alone before it counts.
--update-ref overwrites the references with this run (the exit status is still computed against
the old refs); do it only for an accepted change. Kept (non-PASS) seed dirs: build/fuzz/fuzz_<seed>/
(the `restricted` run overwrites those of `all` for the same seed).
Runs from the host (re-executes itself in docker).
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
import _mate_env as env  # noqa: E402

env.ensure_docker(__file__)

ROOT = env.ROOT
FUZZ = ROOT / "build" / "fuzz"  # last_*.txt, per-seed dirs: per workspace
# Reference classifications are shared by all server workspaces when MATE_SHARED_DIR is set.
REF = Path(os.environ["MATE_SHARED_DIR"]) / "fuzz" if os.environ.get("MATE_SHARED_DIR") else FUZZ
RUN = ROOT / "tools" / "fuzz" / "run.py"
CONFIGS = {"all": [], "restricted": ["--disable", "dynamic,dynpart,struct"]}
SEEDS = range(100)
LINE = re.compile(r"^seed\s+(\d+):\s+(\w+)\s*(.*)$")


def run_fuzz(seeds, extra, jobs):
    p = subprocess.run([sys.executable, str(RUN), "--seeds", seeds, "--jobs", str(jobs), *extra],
                       cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    res = {}
    for ln in p.stdout.splitlines():
        m = LINE.match(ln)
        if m:
            res[int(m.group(1))] = (m.group(2), m.group(3))
    if p.returncode != 0 and not res:
        sys.exit(f"fuzz run.py failed (rc={p.returncode}):\n{p.stdout[-800:]}")
    return res


def classify(name, extra, jobs):
    print(f"[{name}] fuzzing seeds 0:100 ...", flush=True)
    res = run_fuzz("0:100", extra, jobs)
    missing = [s for s in SEEDS if s not in res]
    if missing:
        sys.exit(f"[{name}] run.py reported no result for seeds {missing[:10]}")
    for s in sorted(res):
        cls, msg = res[s]
        if cls == "CRASH" and "TIMEOUT" in msg:
            again = run_fuzz(str(s), extra, 1).get(s)
            if again is None:
                sys.exit(f"[{name}] rerun of timed-out seed {s} produced no result")
            print(f"[{name}] seed {s}: CRASH(timeout) re-run alone -> {again[0]}")
            res[s] = again
    return {s: res[s][0] for s in SEEDS}


def read_ref(path):
    if not path.is_file():
        sys.exit(f"missing reference {path} (create it with --update-ref after a trusted run)")
    d = {}
    for ln in path.read_text().splitlines():
        if ln.strip():
            s, c = ln.split()[:2]
            d[int(s)] = c
    if set(d) != set(SEEDS):
        sys.exit(f"{path}: expected seeds 0..99, got {len(d)} entries")
    return d


def write(path, d):
    path.write_text("".join(f"{s} {d[s]}\n" for s in sorted(d)))


def publish_ref(src, dst):
    """Atomically replace dst with a copy of src (concurrent readers never see a partial file)."""
    dst.parent.mkdir(parents=True, exist_ok=True)
    fd, tmp = tempfile.mkstemp(dir=dst.parent, prefix=dst.name + ".tmp.")  # unique even across containers
    try:
        with os.fdopen(fd, "wb") as f, open(src, "rb") as s:
            shutil.copyfileobj(s, f)
        shutil.copymode(src, tmp)
        os.replace(tmp, dst)
    except BaseException:
        if os.path.exists(tmp):
            os.unlink(tmp)
        raise


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter, epilog=__doc__)
    ap.add_argument("--jobs", type=int, default=8)
    ap.add_argument("--update-ref", action="store_true", help="overwrite the ref_*.txt references (build/fuzz/, or $MATE_SHARED_DIR/fuzz/) with this run")
    a = ap.parse_args()
    if not (ROOT / "build" / "dev" / "mate").is_file():
        sys.exit("build/dev/mate missing; run `make dev`")
    FUZZ.mkdir(parents=True, exist_ok=True)
    failed = changed = 0
    for name, extra in CONFIGS.items():
        new = classify(name, extra, a.jobs)
        write(FUZZ / f"last_{name}.txt", new)
        old = read_ref(REF / f"ref_{name}.txt")
        for s in SEEDS:
            if old[s] != new[s]:
                changed += 1
                print(f"[{name}] seed {s}: {old[s]} -> {new[s]}")
                if old[s] == "PASS":
                    failed += 1
        npass = sum(c == "PASS" for c in new.values())
        print(f"[{name}] {npass}/100 PASS")
        if a.update_ref:
            publish_ref(FUZZ / f"last_{name}.txt", REF / f"ref_{name}.txt")
    print(f"summary: {changed} transition(s), {failed} seed(s) left PASS" + ("; refs updated" if a.update_ref else ""))
    if failed:
        sys.exit(1)


if __name__ == "__main__":
    main()
