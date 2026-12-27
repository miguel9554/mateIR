# Documentation

| Where | What |
|---|---|
| `docs/*.md` | Specs and reference: how mate works, or is designed to work. Kept up to date with the code |
| `docs/scratch/` | Plans, handoffs, investigations and design notes. A record of the work, not kept up to date |

- [Type system](type_system.md): how SystemVerilog types are represented.
- [Functions](functions.md): constant calls, inlining, `/ % **`, lifetime.
- [mateq](mateq_spec.md): the MateIR query CLI.
- [Verilator bugs](verilator_bugs/README.md): possible Verilator errors we ran into, to analyse and report upstream later.

Next to the code: [replay](../src/replay/replay.md), [DPI recording format](../src/abi/dpi_recording_format.md).

A spec says at the top whether it is implemented. Change it in the same commit as the behaviour it describes. The current plan is
`docs/scratch/plan.md`.

The IEEE 1800-2023 PDF is copyrighted: keep it as `docs/1800-2023.pdf`, which git ignores.
