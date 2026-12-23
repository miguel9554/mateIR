# Handoff (2026-12-17) — DPI recording/replay + canonical VCD work

Read in this order:
1. CLAUDE.md (repo rules, build server workflow).
2. docs/scratch/plan_vcd_canonical.md — finished plan: canonical VCD, strict compare, FST; decisions and open items.
3. docs/scratch/plan_dpi_recording.md — finished plan: recording + replay + query; all decisions and
   measurements (history; read the "Recording model" and Status sections).
4. src/replay/replay.md and src/abi/dpi_recording_format.md — how replay/query/recording work.
5. docs/scratch/dpi_perf_status.md, docs/scratch/dpi_glue_explained.html — DPI model performance background.

## State (2026-12-17)
- docs/scratch/plan_vcd_canonical.md is FINISHED and merged: main fast-forwarded d5d5a57 -> 2c2e5fa at the user's request. NOT pushed.
  Commits: 3ed7af3 TB fixes, 5861449 unpacked structs, 887d99f flop declarations/iface dims, e2b8fb9 canonical VCD +
  strict compare + regression.py --vcd, fdc1328 old tracer removed, f80a347 test gaps, f2dd19d C6 check, 2c2e5fa FST.
- The user's own work is on branch cheshire-frontend (checked out in the main checkout), already merged with main.
- Server SSD (Kingston A400) is slow on sustained writes (docs/disk_health_brief.md): time with output to /dev/null or /dev/shm.

## Next actions (2026-12-17)
- DONE: cheshire-frontend fast-forwarded to c590e581 (merge of main ebb4bd11 + comparator rule C7). Not pushed. main is still
  2c2e5fa: it does NOT have C7 or the Cheshire work.
- RUNNING: separate background session "cheshire" (id 88e5799f, worktree .claude/worktrees/cheshire-finish) finishes the
  Cheshire work from docs/scratch/cheshire/next_agent_prompt.md. Don't duplicate it. Its state: docs/scratch/cheshire/HANDOFF.md there.
- Future: MateIR should keep procedural-block/static-subroutine scopes with their signals, then remove C7 (replay.md).
- Worktree cheshire-merge is fully merged; deletion needs the user's OK.
- Not tested: an FST in an external viewer; any simulator other than Verilator. Open items: docs/scratch/plan_vcd_canonical.md.

## Environment gotchas
- Laptop has no rsync on PATH: export MATE_RSYNC=/home/miguel/dev/asic/compiler/build/tools-local/rsync
  before scripts/remote.sh (also from worktrees). scripts/ref_build.sh fails when run from a worktree.
- Server rules: long runs as scripts/remote.sh --job + one --wait; touch edited sources inside
  jobs (rsync keeps mtimes); "No route to host" -> /usr/local/bin/wake-server.
- docs/ is gitignored: plans live only locally.
- User rules: never add AI co-author lines to commits; never push without explicit permission.

## Known open items (from the finished plan)
- Record-on overhead ~14.4% (remaining lever: SV-side per-timestep record DPI calls).
- Compile time +9% vs pre-recording main (record-mode codegen always emitted); cfg3 +3.4%.
- Replay merge buffers all segment text in memory (~VCD size).
