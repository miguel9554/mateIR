---
name: read-hierarchy
description: Inspect the hierarchy in the mateir.json produced by the compiler. Use this when debugging module structure, ports, flops, clock or reset domain usage, or finding a signal or flop across hierarchy. Prefer tools/hierarchy_inspect.py.
---

Use `tools/hierarchy_inspect.py`.

Location:
- `tests/<name>/work/*/debug_output/<top>/mateir.json` (the final MateIR)
- `tests/<name>/rtl/generated/<top>.mateir.json` (the copy the DPI build consumed)
- any file written by `mate --emit-ir <path>`

Useful commands:
- `python3 tools/hierarchy_inspect.py <file> tree`
- `python3 tools/hierarchy_inspect.py <file> module <path>`
- `python3 tools/hierarchy_inspect.py <file> flops <path>`
- `python3 tools/hierarchy_inspect.py <file> inputs <path>`
- `python3 tools/hierarchy_inspect.py <file> outputs <path>`
- `python3 tools/hierarchy_inspect.py <file> signals <path>`
- `python3 tools/hierarchy_inspect.py <file> find <name>`
- `python3 tools/hierarchy_inspect.py <file> clocks`
- `python3 tools/hierarchy_inspect.py <file> stats`

Path rules:
- use dot-separated instance paths
- the root name is optional

The tool turns the IR's module nodes into inputs / outputs / signals lists and computes `sync_kind`,
`signed` and decimal reset / initial values. Use this skill before reading raw IR JSON directly.
