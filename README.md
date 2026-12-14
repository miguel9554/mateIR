# 🧉 Mate IR

Mate is an IR and compiler stack for synchronous hardware. Its core
representation, `MateIR`, models RTL as hardware structure rather than as an
event-driven simulator program: module hierarchy, ports, flops, global clock and
reset registries, and combinational dataflow are first-class parts of the IR.

The current frontend compiles a supported subset of SystemVerilog into
`MateIR`. The main consumers today are:

- a static analysis tool for inspecting the compiled design and validating
  clock/reset/domain facts;
- a DPI simulation backend that emits a SystemVerilog replacement module, a DPI
  package, and a native static library for use from Verilator or another
  SystemVerilog simulator.

## MateIR

`MateIR` is the project boundary between frontends and consumers. It contains
the top `Module` hierarchy, global clock/reset registries, and source metadata.
Each `Module` owns its ports, internal module nodes, flops, combinational DFG,
and submodule hierarchy.

The important hardware concepts are native to the IR:

- **Clock domains** are global registry entries with source signal and edge
  polarity.
- **Reset domains** are global registry entries with source signal and active
  polarity.
- **Flops** carry clock/reset domain IDs, reset values, and D/Q bindings.
- **Combinational logic** is represented as a DFG and checked for invalid
  dependency cycles.
- **Hierarchy** is preserved so consumers can reason about the structural design
  as well as the flattened data dependencies used by analysis and codegen.

The DFG is not the source of truth for module structure. Consumers that need
ports, signals, or flops should iterate the `Module` data structures and their
bindings.

## SystemVerilog Compiler

The SystemVerilog frontend accepts synchronous RTL and lowers it to `MateIR`.
The supported subset is intentionally hardware-oriented:

- sequential logic is represented as edge-triggered flops from `always_ff` or
  equivalent edge-triggered `always` blocks;
- combinational logic comes from `always_comb` and continuous assignments;
- packages, parameters, generate constructs, packed structs, arrays, hierarchy,
  and module instantiation are supported where they lower to the synchronous
  model;
- event-driven simulation constructs, latches, tri-state behavior, and
  unsupported dynamic SystemVerilog features are rejected.

Top-level clock, reset, synchronous input, and asynchronous input facts are
provided by a `.domains.yaml` sidecar or inferred with `--infer-top-domains`.
Intentional CDC synchronizer flops are provided by `.cdc.yaml` sidecars or
inferred with `--infer-synchronizers`.

Example compile:

```bash
scripts/docker-run.sh make dev

scripts/docker-run.sh ./build/dev/mate \
    --top counter_top \
    --domains tests/counter_top/rtl/counter_top.domains.yaml \
    tests/counter_top/rtl/counter.v \
    tests/counter_top/rtl/counter_top.v
```

Example with inferred top domains:

```bash
scripts/docker-run.sh ./build/dev/mate \
    --top counter_top \
    --infer-top-domains \
    --emit-inferred-domains counter_top.inferred.domains.yaml \
    tests/counter_top/rtl/counter.v \
    tests/counter_top/rtl/counter_top.v
```

Useful compiler flags:

- `--top <module>` selects the top module and is required for multi-file
  designs.
- `--domains <file>` loads top-level domain facts.
- `--infer-top-domains` infers top-level clock/reset/input domains instead of
  loading `--domains`.
- `--infer-synchronizers` infers CDC synchronizer flops instead of loading
  `.cdc.yaml` sidecars.
- `--params K=V,...` overrides top-level parameters.
- `--dump-passes` emits debug DFG artifacts under `debug_output/<top>/`.

## Static Analysis

`mateq` answers questions about a compiled design: hierarchy, ports, flops,
clock/reset domains, fanin/fanout, paths, crossings, unused logic, cone diffs and
resource counts. It loads the `MateIR` file written by `mate --emit-ir`.

Run it directly:

```bash
scripts/docker-run.sh ./build/dev/mate \
    --top counter_top \
    --domains tests/counter_top/rtl/counter_top.domains.yaml \
    --emit-ir counter_top.mateir.json \
    tests/counter_top/rtl/counter.v \
    tests/counter_top/rtl/counter_top.v
scripts/docker-run.sh ./build/dev/mateq counter_top.mateir.json tree
```

Run a test's static check:

```bash
scripts/docker-run.sh make -C tests/counter_top/work/static stats
```

Helpful flags:

- `--debug-nodes <module:node,...>` asks frontend debug dumps to focus on
  selected nodes.

## DPI Simulation Backend

The DPI backend turns compiled `MateIR` into simulator-ready artifacts:

- `<top>_dpi.sv`: a generated SystemVerilog module with the same external port
  shape as the compiled top, backed by DPI calls;
- `<top>_dpi_pkg.sv`: a generated package containing DPI imports and helper
  declarations;
- `<top>_dpi.a`: a native static library containing the generated C++ model and
  DPI glue.

Generate those artifacts with `--dpi-lib`:

```bash
scripts/docker-run.sh ./build/dev/mate \
    --dpi-lib \
    --top counter_top \
    --domains tests/counter_top/rtl/counter_top.domains.yaml \
    --output-dir tests/counter_top/rtl/generated \
    --module-name counter_top_dpi \
    --function-prefix mate_counter_top \
    --dpi-out-lib tests/counter_top/rtl/generated/counter_top_dpi.a \
    --dpi-include-dirs "$(pwd)/src,$(pwd)/external/slang/external/ieee1800" \
    --dpi-link-libs "$(pwd)/build/dev/libmate-abi-native.a" \
    tests/counter_top/rtl/counter.v \
    tests/counter_top/rtl/counter_top.v
```

The generated static library is self-contained apart from the simulator process
that links it. Verilator does not need to compile the generated C++ sources
itself; it only needs the generated SystemVerilog files on the source list and
the archive passed through linker flags.

### Using the Artifacts with Verilator

1. Build Mate and the ABI support library:

```bash
scripts/docker-run.sh make dev
```

2. Generate the DPI artifacts with `mate --dpi-lib`, as shown above.

3. Add the generated SystemVerilog package and module to the Verilator source
   list before the testbench instantiates the DPI-backed module.

4. Link the generated archive into the Verilator executable:

```bash
verilator --timing --cc --exe --build --main \
    --top-module tb \
    -Itests/counter_top/rtl \
    -LDFLAGS "$(pwd)/tests/counter_top/rtl/generated/counter_top_dpi.a" \
    tests/counter_top/rtl/generated/counter_top_dpi_pkg.sv \
    tests/counter_top/rtl/generated/counter_top_dpi.sv \
    tests/counter_top/tb/tb.sv
```

In the repository test harness, this flow is wrapped by the Verilator work
directories:

```bash
scripts/docker-run.sh make -C tests/counter_top/work/verilator simulate DPI=1
```

The harness regenerates the DPI package/module/archive, builds the Verilator
binary, runs it, and checks the DPI-backed model against the RTL testbench.

## Building

The canonical environment is the repository Docker image:

```bash
scripts/docker-build.sh
scripts/docker-run.sh make dev
```

The wrapper expects the `mate-dev:latest` image. Native builds use the same
targets:

```bash
make dev
make sanitized
make debug
make release
```

Slang is vendored as a submodule. If the local Slang install is missing or stale,
rebuild it before building Mate:

```bash
bash scripts/build_slang.sh
```

## Local Mate releases

The `0.0.x` Linux releases bundle `mate`, `mateq`, and the skill for RTL
compilation and static analysis. DPI simulation still uses the checkout build.
The example below builds `0.0.2` on the LAN server and fetches its Linux x86-64
archive. This workflow works without a Git tag or publishing a release.

```bash
scripts/remote.sh --job mate-dist-002 scripts/job_phase.sh dist \
  scripts/docker-run.sh env CMAKE_BUILD_PARALLEL_LEVEL=8 make dist VERSION=0.0.2
scripts/remote.sh --wait mate-dist-002
scripts/remote.sh --fetch build/dist/mate-0.0.2-linux-x86_64.tar.gz
```

From the compiler checkout on the host, unpack the archive and test the tools
before activating them. The test installs into a temporary home and compiles
and queries a small design outside the checkout.

```bash
tar -xzf build/dist/mate-0.0.2-linux-x86_64.tar.gz -C build/dist
python3 tests/check_mate_dist.py build/dist/mate-0.0.2-linux-x86_64
build/dist/mate-0.0.2-linux-x86_64/mate-use install
```

If `make` is available on the host, `make install VERSION=0.0.2` also installs the
already unpacked release. Python 3 is required for `mate-use`. With
`~/.local/bin` on `PATH`, `mate`, `mateq`, and `mate-use` work from any checkout.
The installer stores releases under `~/.local/opt/mate/versions/` and selects
one with the `~/.local/opt/mate/current` symlink. Starting with `0.0.2`, the
installer links the active skill into `~/.agents/skills/mateq` for Codex and
`~/.claude/skills/mateq` for Claude Code. In an RTL checkout, invoke `$mateq`
in Codex or `/mateq` in Claude Code.

`mate-use list` marks the active release with `*`. After installing a newer
release, run `mate-use 0.0.1` to roll back. Run `mate-use uninstall 0.0.1` to
remove that version. If it is active and another version is installed, switch
first. Removing the sole release also removes its managed links. If you roll
back to `0.0.1` and later remove it as the sole release, run
`build/dist/mate-0.0.2-linux-x86_64/mate-use uninstall 0.0.1` from the checkout
to remove both skill links.

Use a new version number for changed builds. Packaging refuses to overwrite an
existing staging directory or archive, and installation rejects different
contents for an already installed version.

The release label, compiler identity, and MateIR format are separate fields in
`manifest.json` and the tools' `--version` output. The compiler identity is
source-derived by default. `mate --ir` checks both identity and format, while
`mateq` checks format so it can query IR from other compatible builds. The
manifest records the Git commit and whether the build used a dirty worktree.
A dirty release may contain changes beyond the recorded commit.

## Regression

Run the regression (Verilator vs generated DPI model for PASS tests, plain
`mate` compile for FAIL tests):

```bash
scripts/docker-run.sh python tests/regression.py
```

Run it under ASan/UBSan (mate, the generated DPI model, and the Verilator
link are all sanitized):

```bash
scripts/docker-run.sh python tests/regression.py --build sanitized
```

Additional API-surface checks:

```bash
scripts/docker-run.sh python tests/check_dfg_api_surface.py
scripts/docker-run.sh python tests/check_module_node_api_surface.py
```

## Debug Artifacts

Compiler debug output is written under `debug_output/<top>/`, usually inside a
test work directory. Common artifacts include per-pass DFG `.json` and `.dot`
files, `mateir.json` (the final MateIR), and flop snapshots around domain and flop passes.

Prefer the repository inspection tools over ad hoc scripts:

```bash
tools/dfg_inspect.py
build/dev/mateq
tools/vcd_inspect.py
```
