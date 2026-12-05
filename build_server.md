# Build server: images and regressions

As of 2026-11-16.

## Overview

The LAN build server at `192.168.0.10` can build the `mate-*` images and run
the full regression. None of it needs root.

The one constraint is in `scripts/docker-run.sh`:

```sh
-v "$(pwd)":"$(pwd)"
```

That bind mount resolves on the machine running the Docker daemon. So the
source tree must live on the server. Pointing the local Docker CLI at the server
(`DOCKER_HOST=ssh://...`) is not enough to run tests.

The workflow: rsync the working tree to the server, then build and test there
over SSH.

## Server facts

Checked over SSH on 2026-11-16.

| Item | Value |
| --- | --- |
| Host | `192.168.0.10`, Arch Linux, SSH user `miguel`, key auth |
| CPU / RAM | 8 cores / 21 GB (about 20 GB available). The laptop has 14 cores / 30 GB |
| Docker | 29.9.3. `miguel` is in the `docker` group, so no sudo |
| Docker data root | `/mnt/ssd/docker`, with 347 GB free on `/mnt/ssd` |
| Root disk | 13 GB free (84% used). Nothing persistent goes there |
| Registry | `192.168.0.10:5000`, plain HTTP, no auth. Port 5000 is reserved |
| Tools | `git`, `rsync`, `python3` installed |
| UID | 1000 on both machines, so `--user $(id -u)` file ownership matches |
| Workspace | legacy `/mnt/ssd/build/mateir`; now `/mnt/ssd/build/mate-ws/ws/<name>` (see Workspaces) |

## 1. Sync the tree to the server

Run this from the repo root on the laptop:

```sh
rsync -a --delete \
  --exclude build/ --exclude debug_output/ \
  --exclude '**/obj_dir' --exclude '**/sim_build' \
  ./ miguel@192.168.0.10:/mnt/ssd/build/mateir/
```

- `rsync` carries uncommitted changes, and the server needs no GitHub key.
- `build/` is excluded because CMake caches absolute paths. The server keeps
  its own `build/`, so the first `make dev` there is a full build.
- Re-run the sync before each build or regression. It only sends what changed.
- Submodules (`external/slang`, `external/taxi`, ...) come along as plain files.

## 2. Build the images

Build on the server, inside the synced tree. That way the build context is
local to the server and nothing large crosses SSH.

```sh
ssh miguel@192.168.0.10 'cd /mnt/ssd/build/mateir && scripts/docker-build.sh'
```

`scripts/docker-build.sh` builds the image chain only where an image is missing:

1. `mate-slang:latest` from `Dockerfile.slang` (compiles fmt and slang)
2. `mate-verilator:latest` from `Dockerfile.verilator` (based on `verilator/verilator:v5.046`)
3. `mate-dev:latest` from `Dockerfile` (clang-18, cmake, poetry deps)

To force a rebuild of a base image, run `scripts/build_slang_image.sh` or
`scripts/build_verilator_image.sh` directly. Every stage downloads from the
internet (`--network=host`), so the server needs outbound access.

### Do not build over `DOCKER_HOST` from the laptop

`DOCKER_HOST=ssh://miguel@192.168.0.10 scripts/docker-build.sh` works, but it
uploads the whole context on every build. `.dockerignore` excludes only
`build/`, `sim_build`, `obj_dir` and `debug_output`, which still leaves about
3.1 GB (`external/ibex`, `out_new/`, logs, tarballs). The Dockerfiles only
need `external/slang`, `scripts/build_slang.sh`, `pyproject.toml` and
`poetry.lock`. Tightening `.dockerignore` would help in both workflows.

### Optional: publish to the registry

The scripts tag images only as `mate-*:latest`. Registry rules require a real
version tag, so tag with the git short SHA as well:

```sh
ssh miguel@192.168.0.10 'cd /mnt/ssd/build/mateir && SHA=$(git rev-parse --short HEAD) &&
  for img in mate-slang mate-verilator mate-dev; do
    docker tag $img:latest localhost:5000/$img:$SHA &&
    docker tag $img:latest localhost:5000/$img:latest &&
    docker push localhost:5000/$img:$SHA &&
    docker push localhost:5000/$img:latest
  done'
curl -s http://192.168.0.10:5000/v2/_catalog
```

- The images hold no secrets. Do not push `Dockerfile.claude` images until
  they have been checked for credentials.
- The SHA tag describes the commit, not uncommitted changes in the synced tree.
- Pulling on the laptop needs `"insecure-registries": ["192.168.0.10:5000"]`
  in `/etc/docker/daemon.json`. That file does not exist locally yet, and
  creating it needs root. Neither workflow in this doc needs the pull.

## 3. Run the regression

```sh
ssh miguel@192.168.0.10 'cd /mnt/ssd/build/mateir &&
  scripts/docker-run.sh make dev &&
  scripts/docker-run.sh python tests/regression.py'
```

- `tests/regression.py` defaults to `-j $(nproc)`, which is 8 on the server.
- For one test:
  `scripts/docker-run.sh make -C tests/<name>/work/verilator simulate DPI=1`.
- Judge results by the `PASS: 100% match` sentinel in the output, not exit
  codes. See `CLAUDE.md`.
- For long runs, use `nohup` or `tmux` so a dropped SSH session doesn't kill
  the regression, and write output to a log under the synced tree.

To read the results on the laptop, copy the logs back:

```sh
rsync -a miguel@192.168.0.10:/mnt/ssd/build/mateir/<run-logs-dir>/ ./server-run-logs/
```

`summary.json` sits in the regression's run-logs directory.

## Gotchas, cleanup and rules

- After builds, run `docker builder prune -f` and `docker image prune -f` on
  the server. Never run `docker system prune -a --volumes`.
- Never touch the `registry` container or anything under `/mnt/ssd/registry`.
- Keep everything under `/mnt/ssd`. The root disk and `/home` are small.
- ccache is persistent: `docker-run.sh` bind-mounts `${MATE_CCACHE_DIR:-$HOME/.cache/mate-ccache}`
  as `/ccache`; `remote.sh` sets `MATE_CCACHE_DIR=/mnt/ssd/build/ccache` on the server (root disk is
  small). CMakeLists.txt uses ccache as the C++ launcher when it is found.
- `rsync --delete` also deletes server-only files in the tree. Keep logs you
  want under an excluded path, or copy them back first.
- `docker-build.sh` ends by copying slang into `external/slang-install/` for
  host-side LSP. On the server that copy is harmless but unused.
- Anything that needs root (daemon config, packages, firewall) goes to the user.

## Open questions

- How long a full regression takes on 8 cores vs the laptop's 14. Expect it to
  be slower; the benefit is a free laptop.
- Whether ibex-sized tests fit in 21 GB RAM at `-j 8`. If not, use `-j 4`.
- Whether to tighten `.dockerignore` now.
- Whether to push images to the registry on every image rebuild.

## Job workflow

Added 2026-11-17. `scripts/remote.sh` runs long work as detached jobs so agents never poll:

```sh
scripts/remote.sh --job accept bash -c 'scripts/job_phase.sh build scripts/docker-run.sh make dev'
scripts/remote.sh --wait accept --timeout 3600   # one ssh session; exit code = job's
scripts/remote.sh --jobs | --log <name> | --fetch-job <name> | --tree
```

- Job files live in `build/jobs/<name>/` on the server: `log`, `status` (`running`, exit code or
  `lost`), `start`, `end`, `tree`, `phases`, `pid`. `build/` is excluded from the main rsync and the
  snippets sync only touches `build/snippets/`, so `--delete` never removes `build/jobs`.
- A job is detached with `setsid nohup`; it survives SSH drops. `--job` refuses (exit 3) if the
  same name is still running, and does so before syncing so the running job's tree is not changed.
- `scripts/job_phase.sh <phase> <cmd...>` logs `PHASE <name> start/end rc= secs=`; `--wait`
  prints the summary.
- `tree` = HEAD + sha256(`git diff HEAD`) + untracked files under tests/ and src/ with hashes.
  A reviewer reruns acceptance only if `--tree` differs from the job's recorded tree.
- `perf_ibex.sh` waits for other mate-dev containers to finish and the load to drop below 2.0.

## Workspaces (concurrent agents)

Added 2026-12-05. Every checkout syncs into its own server dir, so agents no longer clobber each other.

- Workspace dir: `/mnt/ssd/build/mate-ws/ws/<name>` (`MATE_REMOTE_BASE` moves the base). `<name>` is
  `$MATE_REMOTE_WS` if set, else `<checkout dirname>-<8 hex of sha256(realpath)>`. `MATE_REMOTE_DIR`
  still overrides the full dir (trailing slashes stripped; shared ref/fuzz state ignores it and always
  lives in `MATE_REMOTE_SHARED_DIR`, default `<base>/shared`). `scripts/remote.sh --tree` prints `WORKSPACE <name> <dir>`.
- Per workspace: the synced tree, `build/` (incl. `build/dev`), test work dirs, `build/jobs/`.
  `--job/--wait/--log/--jobs/--fetch-job/--fetch` act on the caller's workspace; `--jobs --all` lists
  every workspace's jobs.
- A per-workspace flock (`<dir>.lock` on the server) is held during sync + foreground command or job
  start; a second caller gets "workspace is busy" (exit 4). A sync (also `--job`) is refused with exit 3
  while a detached job runs in that workspace; `--no-sync` commands, `--wait` and `--log` still work.
- Shared by all workspaces, in `<base>/shared` (`MATE_SHARED_DIR`, also visible inside docker via
  `docker-run.sh`): `ref/<hash>/` (`scripts/ref_build.sh`: per-rev flock, build elsewhere, atomic
  rename), `fuzz/ref_{all,restricted}.txt` (`tools/fuzz/check.py`, atomic replace). ccache stays at
  `MATE_REMOTE_CCACHE_DIR` (`/mnt/ssd/build/ccache`); `docker-run.sh` sets `CCACHE_BASEDIR` to the
  repo root (and `CCACHE_NOHASHDIR=1` on the server) so workspaces share hits. Without
  `MATE_SHARED_DIR` (local runs) everything stays under `build/`.
- A job counts as running only if `status` is `running` and its `pid` is alive with a cmdline containing
  that job's `run.sh`. To clear a truly stale job that still blocks syncs: `echo lost > <ws>/build/jobs/<name>/status`
  (or `rm -rf` that job dir) on the server.
- Lock failures: "busy" is exit 4; an ssh/flock failure while taking the lock is exit 5.
- Housekeeping: `--workspaces` (size, last use, job running); `--rm-workspace <name>` refuses while a
  job runs or the lock is held. Nothing is deleted automatically.
- Migration: the old `/mnt/ssd/build/mateir` is never touched automatically. Run
  `scripts/remote.sh --migrate-shared` once to copy its `build/ref/*` and `build/fuzz/ref_*.txt` into
  the shared state (skips what already exists; the legacy dir is only read). Delete it by hand later.
