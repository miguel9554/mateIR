---
name: mateq
description: Query the compiled design (MateIR) with build/dev/mateq - hierarchy, ports, flops, domains, fanin/fanout, paths, clock and reset crossings, unused/const logic, cone diffs, resource stats. Use this for any question about what the compiled design contains.
---

mateq loads a serialized MateIR and prints deterministic answers (stored attributes and graph traversals). It does not interpret them. `mateq --help` lists every command and option; this file only says how to get an IR, how to read results and which chains answer common questions.

## 1. Get an IR

- A test's static IR: `make -C tests/<name>/work/static <name>.mateir.json` (the file is written next to the makefile). `make -C tests/<name>/work/static stats` builds it and prints per-clock counts.
- Any design: `build/dev/mate --top <top> <frontend flags> --emit-ir out.json <sources>` with the same frontend flags as the build (`--domains`, `--infer-top-domains`, `--params`, ...).
- Query: `build/dev/mateq <ir.json> <command> [refs] [options] [--format json|text] [--limit N --offset M]`. Heavy runs go through `scripts/remote.sh`.

## 2. Refs and envelope

Every object in a result has a `ref` that can be passed back as input:

```
inst:soc_top.u_dma.u_fifo            port:soc_top.u_dma.u_fifo/wr_data
flop:soc_top.u_dma.u_fifo/wr_ptr     flop:...:q / :d   sig:.../full@[7:4]   clock:0   reset:1
```

```
mateq soc.mateir.json flops --under inst:soc_top.u_dma --group-by clock,reset
{"schema":"mateq/1","ir":{...},"query":{...normalized request...},"result":[...],"truncated":false,"total":N,"limit":200,"offset":0}
```

A truncated result sets `"truncated": true`; page with `--limit/--offset`. Exit 0 answered (empty is an answer), 2 usage or ref not found, 3 IR rejected.

## 3. Structural rule

Report paths and cones as structural facts. Never state that a path is functionally active, a crossing is safe, or two cones are equivalent; the words "identical canonical cone" and "differs" are the strongest claims mateq makes. Annotations (synchronizer flops and their origin) are what the compiler stored, not a verdict.

## 4. Recipes

- CDC review: `crossings`, then `expr` on each crossing's destination d; `common-fanout` on the destinations for reconvergence.
- RDC review: `reset-crossings` (`--to none` for flops without a reset).
- Explain a register: `show flop:X`, `expr flop:X:d`, `fanin flop:X:d --depth 1`.
- Refactor review: `diff --what cones` between the two IRs (build each with `mate --emit-ir`).
- Block overview: `tree`, `stats --group-by clock`, `ports INST`, `flops --group-by clock,reset`.
- Dead logic: `unused`, `const`. Comb loops across blocks: `comb-io`. Latency: `seqpaths`. Impact: `fanout`.

## 5. Citing

Quote the `loc` from results and read those RTL lines before describing what the logic means.
