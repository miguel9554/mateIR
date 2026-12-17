---
name: mateq
description: Use mateq to inspect compiled Verilog or SystemVerilog in MateIR. Find instances, ports, and flops, trace drivers and paths, inspect clock and reset crossings, count resources, or compare two compiled designs.
---

# Inspect compiled designs with mateq

Answer the user's question using `mateq` for deterministic evidence from MateIR. Choose a query, follow the returned references as needed, and explain what the results mean for the design.

## Get an IR and run a query

Use `mate --version` and `mateq --version` to identify the installed tools. Run `mateq --help` for query syntax. In the Mate compiler checkout, `build/dev/mate` and `build/dev/mateq` are alternatives when working with a development build. Follow that checkout's build instructions if they are missing.

Reuse a fully inlined `.mateir.json` for the intended design revision, top, and configuration if one exists. Otherwise, read the project's build files for the top, source order, include paths, defines, and parameter overrides. Preserve these settings when compiling. Mate also needs domain, synchronizer, and external-module inputs; see [Give mate its inputs](#give-mate-its-inputs).

Run the compile in a temporary working directory if you need to keep the target checkout untouched. Mate can also write `debug_output/` in its working directory. Resolve source and configuration paths from the target project before switching directories.

```text
mate --top <top> <frontend flags> --emit-ir design.mateir.json <sources>
mateq design.mateir.json <command> [refs...] [options]
```

## Give mate its inputs

Mate takes sources only as positional files. It has no `-f`, `-I`, `+incdir+`, `+define+`, or `-D`, and it treats a `+...` argument as a source file name. Convert a file list by putting defines in a `.svh` listed first and passing the files in order. Includes resolve relative to the including file. Mate has no `--help`; its options are in `src/main.cpp`.

Besides sources, mate needs three kinds of design metadata. Mate discovers sidecars in the directories of the source and domain files. Write them in the scratch directory, not in the target project.

| Input | Provide | If missing |
| --- | --- | --- |
| Top-level port timing | `--domains top.domains.yaml` (schema `src/domains.schema.json`; every port must be classified) | `--infer-top-domains`; keep the result with `--emit-inferred-domains FILE` |
| Synchronizer flops | `<module>.cdc.yaml` with a `synchronizer_flops:` list | `--infer-synchronizers` (ignores `.cdc.yaml` files); keep the result with `--emit-inferred-synchronizers DIR`. Without either, an unlisted crossing is a compile error |
| External (black-box) modules | `<module>.external.yaml` with `module_name:`, **and** `<module>.domains.yaml` for its ports | No inference. Make RAM and memory models (for example `tc_sram`) external: mate does not treat them as external by default |

```yaml
# tc_sram.domains.yaml, for an external single-clock SRAM
module_name: tc_sram
resets:
  rst_ni:
    polarity: negative
clock_domains:
  clk_i:
    source: clk_i
    polarity: posedge
    inputs_outputs: [req_i, we_i, addr_i, wdata_i, be_i, rdata_o]
```

State which inputs were inferred. `--infer-synchronizers` is not pattern-based: it marks every flop that samples data from another clock domain as a synchronizer. With it, `crossings` shows structure only and cannot reveal an unsynchronized crossing.

If mate rejects a construct (for example `Disallowed module member: InitialBlock` or `AlwaysLatchBlock`), report the file, line, and module. Don't edit the design's sources. Make a module external to get past the error only if it is a memory or technology-cell model, or if the user agrees.

## Choose a query

| Question | Query |
| --- | --- |
| What's in this block? | `tree`, `ports INST`, `signals INST`, `params INST`, `flops --under INST` |
| Where is an object, and what attributes does it have? | `find 'GLOB'`, then `show REF` |
| What drives this register, and what depends on it? | `expr FLOP:d`, `fanin FLOP:d`, `fanout FLOP:q` |
| Is there a structural path between two points? | `paths FROM TO` for combinational paths, `seqpaths FROM TO` to include paths through flops, `comb-io INST` for a block's input-to-output connections |
| Where do clock or reset domains cross? | `clocks`, `resets`, then `crossings` or `reset-crossings`. Inspect the destination with `expr FLOP:d`. For downstream reconvergence, switch both destinations to their outputs with `common-fanout FLOP1:q FLOP2:q`. |
| Which logic is unused or marked static? | `unused`, `const` |
| How many flops or operations are there? | `stats --group-by clock`, `stats --resources` |
| What changed between two compiled designs? | `diff OTHER_IR`, or `diff OTHER_IR --what cones` for structural cone comparison |

## Follow references and interpret results

Copy the returned `ref` into the next query. Quote globs and refs with bit ranges in the shell. Here a search for a register named `count` returns `flop:counter/count`.

```bash
ir=design.mateir.json
mateq "$ir" find count --kind flop
# Copy the matching ref from result[].ref.
flop='flop:counter/count'
mateq "$ir" show "$flop"
mateq "$ir" expr "${flop}:d"
```

Most commands default to JSON. `expr` defaults to readable SSA and accepts `--format json` for structured output. In JSON, check `result` and `truncated`. Use `--limit` and `--offset` to page through rows. If `max_reached` is true, raise the command's `--max` or narrow the query. Exit 0 means the query ran, including empty results. Exit 2 signals a usage or reference error, and exit 3 signals IR rejection.

Use the reported `loc` to read and cite relevant RTL. Explain the register's clock and reset from `show` and its next-state logic from `expr` and the RTL. State the evidence and any assumptions behind your conclusion. A structural path shows connectivity, a synchronizer annotation records a compiler fact, and a cone diff compares canonical structure. Functional activation, crossing safety, and behavioral equivalence require additional evidence.
