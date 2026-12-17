#!/usr/bin/env python3
"""FST output of mate-replay ('mate-replay fst') against the canonical VCD ('mate-replay vcd') of the same recording.

Run inside the dev container (scripts/docker-run.sh), after 'make dev'. Used by tests/check_dpi_replay.py (suite) and
runnable alone on a retained suite case directory (run.rec, model.mateir.json, mate-replay):

  python tests/check_fst_replay.py check ART_DIR [--threads 1 16] [--keep]
  python tests/check_fst_replay.py selftest ART_DIR        # tampered value / time / alias / range must FAIL the comparison
  python tests/check_fst_replay.py signals ART_DIR [--repeat 200] [--load]   # the signal checks repeated (races between a signal and the publish)
  python tests/check_fst_replay.py sweep ART_DIR           # free-space sweep on the dedicated small tmpfs (MATE_SMALL_TMPFS, default /mate-small)
  python tests/check_fst_replay.py bench ART_DIR --out DIR [--threads 1 16]   # size, wall time, peak RSS (VCD and FST)
  python tests/check_fst_replay.py reader      # builds and prints the path of the FST -> VCD text decoder (fst-reader FILE.fst)

The FST is decoded by tests/fst_reader.cpp, built here against the fstapi of the Verilator install (the one
mate-replay writes with; the container has no fst2vcd / GTKWave, so there is no independent reader). The comparison
covers the timescale, every scope (name, kind), every declaration (name, kind, width, range), the alias partition
(variables sharing one id) and every value transition (ordered per timestamp and per variable; a write of the value
a variable already has is ignored, and so is the order between different variables at one timestamp).
"""
import argparse
import filecmp
import itertools
import os
import resource
import shutil
import signal
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
_READER_LOCK = threading.Lock()
# A dedicated small tmpfs for the free-space checks: scripts/docker-run.sh mounts one (--tmpfs) at /mate-small.
_READBACK_DONE = False
SMALL_TMPFS = Path(os.environ.get("MATE_SMALL_TMPFS", "/mate-small"))


class NotApplicable(RuntimeError):
    """The case has nothing this check can work on (e.g. no alias group for the tamper self-test)."""


def build_reader():
    """Builds (once per source change) the FST decoder against Verilator's fstapi; returns its path."""
    out_dir = REPO_ROOT / "build" / "fst-reader"
    exe = out_dir / "fst-reader"
    src = Path(__file__).with_name("fst_reader.cpp")
    with _READER_LOCK:
        if exe.exists() and exe.stat().st_mtime >= src.stat().st_mtime:
            return exe
        root = subprocess.run(["verilator", "--getenv", "VERILATOR_ROOT"], capture_output=True, text=True, check=True).stdout.strip()
        inc = Path(root) / "include" / "gtkwave"
        csrc = [inc / n for n in ("fstapi.c", "fastlz.c", "lz4.c")]
        missing = [str(p) for p in csrc if not p.exists()]
        if missing:
            raise RuntimeError(f"Verilator's fstapi sources are missing: {missing}")
        out_dir.mkdir(parents=True, exist_ok=True)
        tmp = out_dir / f"fst-reader.{os.getpid()}.{threading.get_ident()}"
        objs = []
        for c in csrc:
            obj = out_dir / (c.stem + f".{os.getpid()}.o")
            subprocess.run(["cc", "-O2", "-w", "-DHAVE_LIBPTHREAD", "-DHAVE_FSEEKO=1", "-DHAVE_ALLOCA_H=1", "-c", str(c), "-o", str(obj)], check=True)
            objs.append(str(obj))
        subprocess.run(["c++", "-std=c++20", "-O2", "-I", str(inc), str(src), *objs, "-lz", "-pthread", "-o", str(tmp)], check=True)
        for o in objs:
            os.unlink(o)
        os.replace(tmp, exe)
        return exe


# ---------------------------------------------------------------- comparison

def header(lines):
    """Parses a VCD header (mate-replay's or the FST reader's) up to $enddefinitions.
    Returns (timescale, scopes{path: kind}, declarations{path: (kind, width, range)}, alias partition, codes{code: (name, width)})."""
    lines = iter(lines)
    stack, scopes, declarations, aliases = [], {}, {}, {}
    timescale = None
    for line in lines:
        fields = line.split()
        if not fields:
            continue
        while fields[-1] != "$end":
            fields.extend(next(lines).split())
        tag, *args, _ = fields
        if tag == "$scope":
            kind, name = args
            stack.append(name)
            path = tuple(stack)
            if path in scopes:
                raise ValueError(f"duplicate scope {path}")
            scopes[path] = kind
        elif tag == "$upscope":
            stack.pop()
        elif tag == "$var":
            kind, width, code, name, *range_tokens = args
            path = (*stack, name)
            if path in declarations:
                raise ValueError(f"duplicate declaration {path}")
            declarations[path] = (kind, int(width), "".join(range_tokens))
            aliases.setdefault(code, []).append(path)
        elif tag == "$timescale":
            timescale = "".join(args)
        elif tag == "$enddefinitions":
            if stack or not timescale or not declarations:
                raise ValueError("incomplete VCD header")
            codes = {}
            for code, paths in aliases.items():
                name = min(paths)
                width = declarations[name][1]
                if any(declarations[p][1] != width for p in paths):
                    raise ValueError(f"aliases of {name} differ in width")
                codes[code] = (name, width)
            return timescale, scopes, declarations, {tuple(sorted(p)) for p in aliases.values()}, codes
        elif tag not in ("$date", "$version", "$comment"):
            raise ValueError(f"unexpected VCD header directive {tag}")
    raise ValueError("missing $enddefinitions")


def parse_value(line, codes):
    """(code, name, normalized bits) of a VCD value line."""
    ch = line[0]
    if ch in "bB":
        bits, code = line[1:].split()
        bits = bits.lower()
    elif ch in "01xXzZ":
        bits, code = ch.lower(), line[1:].strip()
    else:
        raise ValueError(f"unexpected VCD value line {line!r}")
    name, width = codes[code]
    if not bits or len(bits) > width or set(bits) - set("01xz"):
        raise ValueError(f"invalid VCD value {bits!r} for {name} ({width} bits)")
    if len(bits) < width:
        bits = bits.rjust(width, bits[0] if bits[0] in "xz" else "0")
    return code, name, bits


def transitions(lines, codes):
    """Yields (tick, {name: [values]}) per timestamp that changes something, with writes of the current value removed."""
    last = {code: "x" * width for code, (_, width) in codes.items()}
    tick, pending = 0, {}
    for line in lines:
        line = line.strip()
        if not line or line in ("$dumpvars", "$end"):
            continue
        if line[0] == "#":
            nxt = int(line[1:])
            if nxt < tick:
                raise ValueError(f"timestamp decreased from {tick} to {nxt}")
            if nxt != tick and pending:
                yield tick, pending
                pending = {}
            tick = nxt
            continue
        code, name, bits = parse_value(line, codes)
        if last[code] != bits:
            pending.setdefault(name, []).append(bits)
            last[code] = bits
    if pending:
        yield tick, pending


def compare(vcd, decoded, allow_empty=False):
    """Raises ValueError on the first difference; returns (declarations, ids, transitions compared).
    A comparison of zero transitions is an error unless allow_empty (a window without any change)."""
    vcd, decoded = iter(vcd), iter(decoded)
    v_time, v_scopes, v_decls, v_alias, v_codes = header(vcd)
    f_time, f_scopes, f_decls, f_alias, f_codes = header(decoded)
    if v_time != f_time:
        raise ValueError(f"timescale differs: VCD {v_time}, FST {f_time}")
    for label, a, b in (("scope", v_scopes, f_scopes), ("declaration", v_decls, f_decls)):
        if a != b:
            key = next(k for k in sorted(a.keys() | b.keys()) if a.get(k) != b.get(k))
            raise ValueError(f"{label} {key} differs: VCD {a.get(key)}, FST {b.get(key)}")
    if v_alias != f_alias:
        only = (v_alias - f_alias) or (f_alias - v_alias)
        raise ValueError(f"alias groups differ, e.g. {min(only)} (VCD-only {len(v_alias - f_alias)}, FST-only {len(f_alias - v_alias)})")
    count = 0
    for v, f in itertools.zip_longest(transitions(vcd, v_codes), transitions(decoded, f_codes)):
        if v is None or f is None or v[0] != f[0]:
            raise ValueError(f"transition timestamps differ: VCD {v and v[0]}, FST {f and f[0]}")
        if v[1] != f[1]:
            key = next(k for k in sorted(v[1].keys() | f[1].keys()) if v[1].get(k) != f[1].get(k))
            raise ValueError(f"{'/'.join(key)} differs at {v[0]}: VCD {v[1].get(key)}, FST {f[1].get(key)}")
        count += sum(map(len, v[1].values()))
    if count == 0 and not allow_empty:
        raise ValueError("no value transition was compared")
    return len(v_decls), len(v_codes), count


def decode(reader, fst):
    """Popen of the FST decoder; use as a context manager and iterate .stdout."""
    return subprocess.Popen([str(reader), str(fst)], stdout=subprocess.PIPE, text=True, bufsize=1 << 20)


def compare_files(reader, vcd_path, fst_path, allow_empty=False):
    with open(vcd_path) as vcd, decode(reader, fst_path) as dec:
        try:
            result = compare(vcd, dec.stdout, allow_empty)
        finally:
            dec.stdout.close()
        if dec.wait():
            raise RuntimeError(f"the FST reader rejected {fst_path}")
    return result


# ---------------------------------------------------------------- replay runs

def replay(art, fmt, out, threads, rec=None, extra=()):
    """Runs mate-replay vcd|fst; returns wall seconds. Raises on a failure."""
    t0 = time.monotonic()
    p = subprocess.run([str(art / "mate-replay"), fmt, str(rec or art / "run.rec"), "--ir", str(art / "model.mateir.json"),
                        "-o", str(out), "--threads", str(threads), *map(str, extra)], capture_output=True, text=True)
    if p.returncode != 0:
        raise RuntimeError(f"mate-replay {fmt} failed (rc {p.returncode}): {p.stderr[-1500:]}")
    return time.monotonic() - t0


def last_tick(vcd):
    with open(vcd, "rb") as f:
        f.seek(0, os.SEEK_END)
        f.seek(max(0, f.tell() - (1 << 16)))
        ticks = [int(l[1:]) for l in f.read().decode(errors="replace").splitlines() if l.startswith("#")]
    if not ticks:
        raise ValueError(f"{vcd}: no timestamp")
    return ticks[-1]


def leftovers(directory):
    return sorted(p.name for p in Path(directory).iterdir() if p.name.startswith(".mate-fst-"))


def check_destinations(art, work):
    """Rejected and failing targets leave nothing behind; an existing regular file is replaced."""
    mate = [str(art / "mate-replay"), "fst", str(art / "run.rec"), "--ir", str(art / "model.mateir.json"), "--threads", "1", "-o"]
    d = work / "dest"
    d.mkdir()
    (d / "dir").mkdir()
    os.symlink("nowhere", d / "link")
    os.mkfifo(d / "fifo")
    cases = [("/dev/null", "regular file"), (str(d / "dir"), "regular file"), (str(d / "link"), "regular file"),
             (str(d / "fifo"), "regular file"), (str(d / "missing" / "x.fst"), "temporary directory")]
    for target, text in cases:
        p = subprocess.run(mate + [target], capture_output=True, text=True, timeout=300)
        if p.returncode == 0 or text not in p.stderr:
            raise RuntimeError(f"FST target {target} was not rejected with '{text}' (rc {p.returncode}): {p.stderr[-300:]}")
    if leftovers(d) or sorted(x.name for x in d.iterdir()) != ["dir", "fifo", "link"]:
        raise RuntimeError(f"a rejected FST target left files behind: {sorted(x.name for x in d.iterdir())}")
    old = d / "old.fst"
    old.write_text("not an fst")
    replay(art, "fst", old, 1)
    if old.read_bytes()[:4] == b"not " or leftovers(d):
        raise RuntimeError("an existing regular FST target was not replaced cleanly")
    # a bad recording/IR pairing fails before anything is created
    bad = d / "bad.fst"
    p = subprocess.run([str(art / "mate-replay"), "fst", str(art / "run.rec"), "--ir", str(art / "run.rec"), "-o", str(bad)],
                       capture_output=True, text=True, timeout=300)
    if p.returncode == 0 or bad.exists() or leftovers(d):
        raise RuntimeError("a failed FST run left a target or a temporary directory behind")


def small_tmpfs():
    """(path, None) of the dedicated small tmpfs, or (None, why there is none)."""
    p = SMALL_TMPFS
    if not p.is_dir() or not os.access(p, os.W_OK):
        return None, f"no writable {p}"
    st = os.statvfs(p)
    if st.f_blocks * st.f_frsize > (64 << 20):
        return None, f"{p} is larger than 64 MB"
    fstype = None
    for line in Path("/proc/self/mounts").read_text().splitlines():
        f = line.split()
        if len(f) > 2 and f[1] == str(p):
            fstype = f[2]
    if fstype != "tmpfs":
        return None, f"{p} is not a mounted tmpfs"
    return p, None


def free_bytes(path):
    st = os.statvfs(path)
    return st.f_bavail * st.f_frsize


def check_free_space_sweep(art, work, tmp, full_vcd, log=print):
    """A FST written with less and less free space on the filesystem of OUT: EVERY free-space setting, one page at a time from
    0 to a few pages past the first one that succeeds, must either fail with a nonzero exit and leave the previous good target
    byte for byte untouched and no temporary directory, or produce a file that decodes to exactly the VCD of the recording.
    (fstapi writes the hierarchy last and does not check its writes: a truncated file can look like an empty one.)
    Two windows: a narrow one (little value data next to the declarations of the whole design), and one without any change
    (the hierarchy is nearly the whole file)."""
    end = last_tick(full_vcd)
    narrow = ["--from", end // 3, "--to", end // 3 + max(1, end // 200)]
    other = ["--from", 2 * end // 3, "--to", 2 * end // 3 + max(1, end // 200)]  # a valid FST that differs from the result
    empty = ["--from", end + 100, "--to", end + 200]
    runs = [sweep_window(art, work, tmp, "narrow window", narrow, other, False, log),
            sweep_window(art, work, tmp, "window without changes", empty, other, True, log)]
    return " + ".join(runs)


def sweep_window(art, work, tmp, label, win, other, allow_empty, log):
    reader = build_reader()
    tag = label.split()[0]
    vcd = work / f"sweep_{tag}.vcd"
    replay(art, "vcd", vcd, 1, extra=win)
    good = work / f"sweep_good_{tag}.fst"
    replay(art, "fst", good, 1, extra=win)
    size = good.stat().st_size
    previous = work / "sweep_previous.fst"
    replay(art, "fst", previous, 1, extra=other)
    old_bytes = previous.read_bytes()
    page = os.statvfs(tmp).f_frsize
    step = page * max(1, -(-size // page) // 600)  # one page, unless the FST is huge (then sampled; said in the log)
    failed = succeeded = 0
    first_ok = None
    free = 0
    while True:
        d = Path(tempfile.mkdtemp(prefix="sweep-", dir=tmp))
        try:
            target = d / "target.fst"
            target.write_bytes(old_bytes)
            avail = free_bytes(d)
            if free > avail:
                raise RuntimeError(f"the small tmpfs ({avail} B free with the previous target) is too small for this FST ({size} B): "
                                   f"no free-space setting up to {free} B succeeded")
            if avail - free:
                with open(d / "fill", "wb") as f:
                    os.posix_fallocate(f.fileno(), 0, avail - free)
            if free_bytes(d) != free:
                raise RuntimeError(f"could not set the free space to {free} B (got {free_bytes(d)} B)")
            try:
                p = subprocess.run([str(art / "mate-replay"), "fst", str(art / "run.rec"), "--ir", str(art / "model.mateir.json"),
                                    "--threads", "1", "-o", str(target), *map(str, win)], capture_output=True, text=True, timeout=120)
            except subprocess.TimeoutExpired:
                raise RuntimeError(f"{label}, free space {free} B: the FST run did not end in 120 s (hang on a full filesystem?)") from None
            names = sorted(x.name for x in d.iterdir())
            expected = ["fill", "target.fst"] if avail - free else ["target.fst"]
            if names != expected:
                raise RuntimeError(f"{label}, free space {free} B: rc {p.returncode}, the directory holds {names} instead of {expected}")
            if p.returncode != 0:
                failed += 1
                if target.read_bytes() != old_bytes:
                    raise RuntimeError(f"{label}, free space {free} B: the FST run failed (rc {p.returncode}) but changed the previous target")
                if p.returncode > 0 and not p.stderr.strip():
                    raise RuntimeError(f"{label}, free space {free} B: the FST run failed (rc {p.returncode}) without a message")
            else:
                succeeded += 1
                first_ok = free if first_ok is None else first_ok
                if target.read_bytes() == old_bytes:
                    raise RuntimeError(f"{label}, free space {free} B: rc 0 but the previous target was not replaced")
                try:
                    compare_files(reader, vcd, target, allow_empty)
                except (ValueError, RuntimeError) as e:
                    raise RuntimeError(f"{label}, free space {free} B: rc 0 but the FST does not decode to the VCD ({str(e)[:200]})") from e
        finally:
            shutil.rmtree(d, ignore_errors=True)
        if first_ok is not None and free >= first_ok + 8 * step:
            break
        free += step
    if not failed or first_ok is None:
        raise RuntimeError(f"{label}: the sweep did not cover both outcomes ({failed} failed, {succeeded} succeeded)")
    log(f"  FST free-space sweep, {label}: good file {size} B, {failed + succeeded} runs, free space 0..{free} B in steps of {step} B: "
        f"{failed} failed cleanly (previous target untouched, nothing left), {succeeded} decoded completely; first success at {first_ok} B")
    return f"{failed + succeeded} runs"


def check_empty_window(art, work, vcd, log=print):
    """A window without any value change: the VCD is a valid header-only file, and so must be the FST (same declarations,
    no value changes of its own). fstapi forces the initial all-x value of every variable at time 0, which is no change."""
    reader = build_reader()
    end = last_tick(vcd)
    win = ["--from", end + 100, "--to", end + 200]
    ev, ef = work / "empty.vcd", work / "empty.fst"
    replay(art, "vcd", ev, 1, extra=win)
    replay(art, "fst", ef, 1, extra=win)
    decls, ids, count = compare_files(reader, ev, ef, allow_empty=True)
    if count:
        raise RuntimeError(f"the empty window produced {count} transitions")
    log(f"  FST empty window: no transitions, {decls} declarations, {ids} ids (header equal to the VCD's)")


def run_signalled(art, target, sig=None, preexec=None, limit=None, tries=40):
    """Runs 'mate-replay fst -o target' (one thread); once its temporary directory exists, sends sig. Returns (rc, stderr, sent):
    sent says that the process was still running when the signal was sent (the run is short; callers retry)."""
    parent = Path(target).parent
    cmd = [str(art / "mate-replay"), "fst", str(art / "run.rec"), "--ir", str(art / "model.mateir.json"), "--threads", "1", "-o", str(target)]

    def pre():
        if limit is not None:
            resource.setrlimit(resource.RLIMIT_FSIZE, (limit, limit))
        if preexec:
            preexec()
    p = subprocess.Popen(cmd, stderr=subprocess.PIPE, text=True, preexec_fn=pre)
    sent = False
    deadline = time.monotonic() + 120
    while sig is not None and p.poll() is None and time.monotonic() < deadline:
        if any(x.name.startswith(".mate-fst-") for x in os.scandir(parent)):
            if p.poll() is None:
                os.kill(p.pid, sig)
                sent = p.poll() is None
            break
        time.sleep(0.0002)
    _, err = p.communicate(timeout=300)
    return p.returncode, err, sent


def check_signals(art, work, vcd, sanitized, size, log=print):
    """Cleanup on the way out: SIGHUP / SIGSEGV while writing, SIGHUP ignored at start (nohup), a file size limit with SIGXFSZ
    default and ignored. Every dying run leaves no temporary directory and the previous target untouched."""
    reader = build_reader()
    d = work / "signals"
    d.mkdir()
    target = d / "target.fst"
    old = b"previous good target"

    def clean(what, rc, err, expect_rc=None):
        target_ok = target.read_bytes() == old
        names = sorted(x.name for x in d.iterdir())
        if names != ["target.fst"] or not target_ok:
            raise RuntimeError(f"{what}: rc {rc}: left {names}{'' if target_ok else ' and changed the previous target'}: {err[-200:]}")

    def killed(what, sig, expect_msg=None):
        # The run takes ~10 ms: on a loaded machine the signal can land after the rename that publishes the new FST and before
        # the process exits. A run killed by the signal leaves either the previous target untouched (hit while writing: the case
        # this proves) or a complete new FST that decodes to exactly the VCD (hit after publishing: retried); nothing else,
        # and no temporary directory in either case.
        late = 0
        for _ in range(200):
            target.write_bytes(old)
            rc, err, sent = run_signalled(art, target, sig)
            if sent and rc == -sig:
                names = sorted(x.name for x in d.iterdir())
                if names != ["target.fst"]:
                    raise RuntimeError(f"{what}: rc {rc}: left {names}: {err[-200:]}")
                if target.read_bytes() != old:
                    try:
                        compare_files(reader, vcd, target)
                    except (RuntimeError, ValueError) as e:
                        raise RuntimeError(f"{what}: the target was replaced by something that is not the complete FST: {e}")
                    late += 1
                    continue
                if expect_msg and expect_msg not in err:
                    raise RuntimeError(f"{what}: stderr lacks '{expect_msg}': {err[-300:]}")
                return rc
            if rc != 0:
                raise RuntimeError(f"{what}: unexpected rc {rc}: {err[-300:]}")
        raise RuntimeError(f"{what}: no signal hit the replay while it was writing in 200 tries ({late} landed after publishing)")
    killed("SIGHUP while writing", signal.SIGHUP)
    if sanitized:
        crash = "skipped under ASan (its own SEGV handler stays)"
    else:
        killed("SIGSEGV while writing", signal.SIGSEGV, "crashed while writing the FST output")
        crash = "SIGSEGV message + cleanup"
    # nohup: SIGHUP ignored at start stays ignored; the run completes and the file decodes
    ignore = lambda: signal.signal(signal.SIGHUP, signal.SIG_IGN)
    for _ in range(5):
        target.write_bytes(old)
        rc, err, sent = run_signalled(art, target, signal.SIGHUP, preexec=ignore)
        if rc != 0:
            raise RuntimeError(f"SIGHUP ignored at start: the run ended with rc {rc}: {err[-300:]}")
        if sorted(x.name for x in d.iterdir()) != ["target.fst"]:
            raise RuntimeError("SIGHUP ignored at start: files left behind")
        compare_files(reader, vcd, target)
    # a file size limit (ulimit -f): SIGXFSZ default kills with a message; ignored, the writes fail (EFBIG) and the run must fail
    limit = max(64, size // 2)  # below what the run writes, however small the FST is
    target.write_bytes(old)
    rc, err, _ = run_signalled(art, target, limit=limit)
    if rc != -signal.SIGXFSZ or "file size limit" not in err:
        raise RuntimeError(f"ulimit -f {limit}: expected death by SIGXFSZ with a message, got rc {rc}: {err[-300:]}")
    clean("ulimit -f (SIGXFSZ)", rc, err)
    rc, err, _ = run_signalled(art, target, limit=limit, preexec=lambda: signal.signal(signal.SIGXFSZ, signal.SIG_IGN))
    if rc == 0:
        raise RuntimeError(f"ulimit -f {limit} with SIGXFSZ ignored: the run reported success")
    clean("ulimit -f (SIGXFSZ ignored)", rc, err)
    log(f"  FST signals: SIGHUP / {crash}; SIGHUP ignored at start completes; ulimit -f {limit}: SIGXFSZ message, "
        f"and ignored -> rc {rc}; nothing left behind, previous target untouched")


def signals_only(art, repeat, load):
    """check_signals 'repeat' times on one case, under CPU load (one busy process per CPU) when asked."""
    art = Path(art).resolve()
    busy = [subprocess.Popen([sys.executable, "-c", "while True: pass"]) for _ in range(os.cpu_count() or 4)] if load else []
    try:
        with tempfile.TemporaryDirectory(prefix="fst-signals-", dir=art) as w:
            work = Path(w)
            replay(art, "vcd", work / "full.vcd", 1)
            replay(art, "fst", work / "full.fst", 1)
            size = (work / "full.fst").stat().st_size
            for i in range(repeat):
                sub = work / f"r{i}"
                sub.mkdir()
                check_signals(art, sub, work / "full.vcd", False, size, log=lambda *a: None)
                shutil.rmtree(sub)
        return f"{repeat} runs of the signal checks{' under load' if load else ''}"
    finally:
        for p in busy:
            p.kill()


def sweep_only(art):
    art = Path(art).resolve()
    tmp, why = small_tmpfs()
    if tmp is None:
        raise RuntimeError(f"no dedicated small tmpfs: {why}")
    with tempfile.TemporaryDirectory(prefix="fst-sweep-", dir=art) as w:
        work = Path(w)
        replay(art, "vcd", work / "full.vcd", 1)
        return check_free_space_sweep(art, work, tmp, work / "full.vcd")


def check_case(art, threads=(1, 16), keep=False, log=print, destinations=False, sweep=False, sanitized=False, skipped=None):
    """VCD/FST equality on a retained case directory: full run at every thread count, a window, a window without changes and
    a truncated recording. destinations: also the target, signal and size-limit checks; sweep: also the free-space sweep on
    the dedicated small tmpfs (when there is none, the reason is appended to 'skipped': callers must show it).
    Returns a one-line summary; raises on any difference."""
    art = Path(art).resolve()
    reader = build_reader()
    summary = []
    with tempfile.TemporaryDirectory(prefix="fst-check-", dir=art) as tmp:
        work = Path(tmp)
        vcd1 = work / "full.vcd"
        for i, n in enumerate(threads):
            vcd = vcd1 if i == 0 else work / f"full_{n}.vcd"
            tv = replay(art, "vcd", vcd, n)
            if i:
                if not filecmp.cmp(vcd1, vcd, shallow=False):
                    raise RuntimeError(f"VCD differs between {threads[0]} and {n} threads")
                vcd.unlink()
            fst = work / f"full_{n}.fst"
            tf = replay(art, "fst", fst, n)
            decls, ids, count = compare_files(reader, vcd1, fst)
            log(f"  FST full, {n} thread(s): {fst.stat().st_size} B in {tf:.2f}s (VCD {vcd1.stat().st_size} B in {tv:.2f}s): "
                f"{decls} declarations, {ids} ids, {count} transitions equal")
            summary.append(f"{n}t:{count}")
            if i + 1 < len(threads):
                fst.unlink()
        # a window in the middle of the run
        end = last_tick(vcd1)
        if end < 3:
            raise RuntimeError(f"run too short for a window (last tick {end})")
        win = ["--from", end // 3, "--to", 2 * end // 3]
        wv, wf = work / "win.vcd", work / "win.fst"
        replay(art, "vcd", wv, threads[-1], extra=win)
        replay(art, "fst", wf, threads[-1], extra=win)
        decls, ids, count = compare_files(reader, wv, wf)
        log(f"  FST window [{win[1]}, {win[3]}]: {count} transitions equal")
        summary.append(f"window:{count}")
        check_empty_window(art, work, vcd1, log)
        summary.append("empty-window")
        # a recording cut in the middle of its records (a torn tail: the complete records are replayed)
        rec = art / "run.rec"
        cut = work / "cut.rec"
        data = rec.read_bytes()
        head = 20 + int.from_bytes(data[12:20], "little")  # fixed header + header body (src/abi/dpi_recording_format.md)
        cut.write_bytes(data[: head + (len(data) - head) * 3 // 5])
        tv_, tf_ = work / "cut.vcd", work / "cut.fst"
        replay(art, "vcd", tv_, 2, rec=cut)
        replay(art, "fst", tf_, 2, rec=cut)
        decls, ids, count = compare_files(reader, tv_, tf_)
        log(f"  FST truncated recording: {count} transitions equal")
        summary.append(f"truncated:{count}")
        if destinations:
            check_destinations(art, work)
            log("  FST targets: non-regular rejected, existing file replaced, nothing left behind")
            check_signals(art, work, vcd1, sanitized, (work / f"full_{threads[-1]}.fst").stat().st_size, log)
            summary.append("signals")
        if sweep:
            tmp, why = small_tmpfs()
            if tmp is None:
                note = f"free-space sweep SKIPPED: {why} (run through scripts/docker-run.sh, which mounts /mate-small)"
                log("  " + note)
                if skipped is None:
                    raise RuntimeError(note)
                skipped.append(note)
            else:
                summary.append("sweep:" + check_free_space_sweep(art, work, tmp, vcd1, log))
        if keep:
            for f in work.iterdir():
                shutil.move(str(f), str(art / f.name))
    return " ".join(summary)


# ---------------------------------------------------------------- tamper self-test

def tamper_candidates(lines):
    """Line indices of: a true value transition in the middle, a timestamp with room and changes, the alias/range declarations."""
    _, _, decls, _, codes = header(iter(lines))
    end = next(i for i, l in enumerate(lines) if l.startswith("$enddefinitions"))
    last = {c: "x" * w for c, (_, w) in codes.items()}
    trans, stamps, cur = [], [], None
    for i in range(end + 1, len(lines)):
        l = lines[i].strip()
        if not l or l in ("$dumpvars", "$end"):
            continue
        if l[0] == "#":
            cur = i
            continue
        code, _, bits = parse_value(l, codes)
        if last[code] != bits:
            last[code] = bits
            trans.append(i)
            if cur is not None and (not stamps or stamps[-1] != cur):
                stamps.append(cur)
    return end, trans, stamps


def selftest(art, log=print):
    """A tampered VCD must fail the comparison against the FST: value, time, alias split/merge, range."""
    art = Path(art).resolve()
    reader = build_reader()
    with tempfile.TemporaryDirectory(prefix="fst-self-", dir=art) as tmp:
        work = Path(tmp)
        replay(art, "vcd", work / "a.vcd", 1)
        replay(art, "fst", work / "a.fst", 1)
        vcd = (work / "a.vcd").read_text().splitlines()
        with decode(reader, work / "a.fst") as dec:
            fst = dec.stdout.read().splitlines()
            if dec.wait():
                raise RuntimeError("the FST reader rejected the FST")
        compare(vcd, fst)
        end, trans, stamps = tamper_candidates(vcd)
        if not trans or not stamps:
            raise NotApplicable("no value transition to tamper with")

        def flip(bits):
            return bits[:-1] + ("1" if bits[-1] == "0" else "0")

        def value(ls):
            i = trans[len(trans) // 2]
            l = ls[i]
            if l[0] == "b":
                bits, code = l[1:].split()
                ls[i] = f"b{flip(bits)} {code}"
            else:
                ls[i] = ("1" if l[0] == "0" else "0") + l[1:]

        def time(ls):
            for s in stamps[len(stamps) // 2:]:
                t = int(ls[s][1:])
                nxt = next((int(x[1:]) for x in ls[s + 1:] if x.startswith("#")), None)
                if nxt is None or nxt > t + 1:
                    ls[s] = f"#{t + 1}"
                    return
            raise RuntimeError("no timestamp with room to move")

        groups = {}
        for i, l in enumerate(vcd[:end]):
            if l.startswith("$var"):
                f = l.split()
                groups.setdefault(f[3], []).append(i)

        def alias_split(ls):
            i = next((g[1] for g in groups.values() if len(g) > 1), None)
            if i is None:
                raise RuntimeError("no alias group in this case")
            f = ls[i].split()
            f[3] = "~~~~~~"
            ls[i] = " ".join(f)

        def alias_merge(ls):
            by_width = {}
            for code, g in groups.items():
                if len(g) == 1:
                    by_width.setdefault(vcd[g[0]].split()[2], []).append(g[0])
            pair = next((v[:2] for v in by_width.values() if len(v) > 1), None)
            if pair is None:
                raise RuntimeError("no two singleton variables of one width")
            f = ls[pair[1]].split()
            f[3] = ls[pair[0]].split()[3]
            ls[pair[1]] = " ".join(f)

        def rng(ls):
            i = next((i for i in range(end) if ls[i].startswith("$var") and "[" in ls[i]), None)
            if i is None:
                raise RuntimeError("no ranged variable in this case")
            ls[i] = ls[i].replace("[", "[1", 1)

        # every tampering needs its material; a case without it is not a failure of the self-test, the caller picks another
        if not any(len(g) > 1 for g in groups.values()):
            raise NotApplicable("no alias group")
        if sum(1 for g in groups.values() if len(g) == 1) < 2 or not any(
                len([g for g in groups.values() if len(g) == 1 and vcd[g[0]].split()[2] == w]) > 1
                for w in {vcd[g[0]].split()[2] for g in groups.values() if len(g) == 1}):
            raise NotApplicable("no two singleton variables of one width")
        if not any(vcd[i].startswith("$var") and "[" in vcd[i] for i in range(end)):
            raise NotApplicable("no ranged variable")
        for label, fn in (("value", value), ("time", time), ("alias split", alias_split), ("alias merge", alias_merge), ("range", rng)):
            t = list(vcd)
            fn(t)
            try:
                compare(t, fst)
            except ValueError as e:
                log(f"  tampered {label}: rejected ({str(e)[:100]})")
            else:
                raise RuntimeError(f"a tampered {label} compares clean")
    readback_names(log)
    return "5 tamperings rejected, read-back name/range/timescale refused"


def readback_names(log=print):
    """finish() must refuse a file whose names, range or timescale differ from what was declared (tests/fst_readback_test.cpp,
    a small program linked with libmate-replay.a: no switch in the shipped tool). Built once per process."""
    global _READBACK_DONE
    with _READER_LOCK:
        _readback_names(log)


def _readback_names(log):
    global _READBACK_DONE
    if _READBACK_DONE:
        return
    build = REPO_ROOT / "build" / "dev"
    libs = [build / n for n in ("libmate-replay.a", "libmate-rtl-runtime.a", "libmate-mateir.a", "libmate-bit-vector-value.a")]
    missing = [str(p) for p in libs if not p.exists()]
    if missing:
        raise RuntimeError(f"readback names test: {missing} missing (make dev first)")
    with tempfile.TemporaryDirectory(prefix="fst-readback-") as t:
        exe = Path(t) / "fst_readback_test"
        subprocess.run(["c++", "-std=c++20", "-O1", "-I", str(REPO_ROOT / "src"), str(Path(__file__).with_name("fst_readback_test.cpp")),
                        *map(str, libs), "-lz", "-pthread", "-o", str(exe)], check=True)
        work = Path(t) / "w"
        work.mkdir()
        p = subprocess.run([str(exe), str(work)], capture_output=True, text=True)
        if p.returncode or not p.stdout.rstrip().endswith("PASS"):
            raise RuntimeError(f"readback names test failed:\n{p.stdout}{p.stderr}")
        log("  read-back refuses a changed name, range and timescale: " + "; ".join(l[5:] for l in p.stdout.splitlines() if l.startswith("ok")))
    _READBACK_DONE = True


# ---------------------------------------------------------------- benchmark

def timed(cmd):
    """(wall seconds, peak RSS kB, returncode) of a command."""
    t0 = time.monotonic()
    p = subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
    _, status, ru = os.wait4(p.pid, 0)
    wall = time.monotonic() - t0
    p.stderr.close()
    return wall, ru.ru_maxrss, os.waitstatus_to_exitcode(status)


def bench(art, out, threads):
    art = Path(art).resolve()
    out = Path(out).resolve()
    out.mkdir(parents=True, exist_ok=True)
    base = [str(art / "mate-replay")]
    tail = lambda fmt, target, n: [fmt, str(art / "run.rec"), "--ir", str(art / "model.mateir.json"), "-o", str(target), "--threads", str(n)]
    print(f"{'format':14} {'thr':>3} {'bytes':>13} {'wall s':>8} {'peak RSS MB':>12}")
    for n in threads:
        for label, fmt, target in (("vcd /dev/null", "vcd", "/dev/null"), ("vcd file", "vcd", out / "bench.vcd"), ("fst file", "fst", out / "bench.fst")):
            wall, rss, rc = timed(base + tail(fmt, target, n))
            if rc:
                raise RuntimeError(f"{label} with {n} threads failed (rc {rc})")
            size = Path(target).stat().st_size if str(target) != "/dev/null" else 0
            print(f"{label:14} {n:>3} {size:>13} {wall:>8.1f} {rss / 1024:>12.0f}", flush=True)
            if str(target) != "/dev/null":
                Path(target).unlink()


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("mode", choices=("check", "selftest", "sweep", "signals", "bench", "reader"))
    ap.add_argument("artifact", type=Path, nargs="?")
    ap.add_argument("--threads", nargs="+", type=int, default=[1, 16])
    ap.add_argument("--keep", action="store_true")
    ap.add_argument("--repeat", type=int, default=200, help="signals: number of repetitions")
    ap.add_argument("--load", action="store_true", help="signals: run one busy process per CPU meanwhile")
    ap.add_argument("--out", type=Path)
    args = ap.parse_args()
    if args.mode != "reader" and not args.artifact:
        ap.error(f"{args.mode} needs ART_DIR")
    try:
        if args.mode == "reader":
            print(build_reader())
        elif args.mode == "check":
            print("PASS FST equals VCD:", check_case(args.artifact, args.threads, args.keep, destinations=True, sweep=True))
        elif args.mode == "selftest":
            print("PASS", selftest(args.artifact))
        elif args.mode == "signals":
            print("PASS", signals_only(args.artifact, args.repeat, args.load))
        elif args.mode == "sweep":
            print("PASS", sweep_only(args.artifact))
        else:
            bench(args.artifact, args.out or args.artifact, args.threads)
    except (RuntimeError, ValueError, subprocess.CalledProcessError) as e:
        sys.exit(f"FAIL: {e}")


if __name__ == "__main__":
    main()
