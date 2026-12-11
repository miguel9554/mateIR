#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "$0")"
make stats

# 'noop' means "mate is already built"; it maps to the dev build directory.
build_preset="${STATIC_BUILD_TARGET:-dev}"
[ "$build_preset" = noop ] && build_preset=dev
"$(cd ../../../.. && pwd)/build/$build_preset/mateq" port_connection_context.mateir.json \
    stats --resources --limit 1000000 > debug_output/mateq_resources.json

# mateq stats --resources invariants: totals == top.full, full == own + sum(children.full),
# repeated instances of one module type carry identical own counts.
python3 - <<'PY'
import json

d = json.load(open("debug_output/mateq_resources.json"))["result"]
insts = {i["ref"]: i for i in d["instances"]}
top = "inst:" + d["top"]
assert d["instances"][0]["ref"] == top, "top must be first"
assert d["totals"] == insts[top]["full"], "totals != top.full"
assert len(insts) == len(d["instances"]), "duplicate instance paths"

def add(a, b):
    r = {k: a[k] + b[k] for k in ("flops", "flop_bits", "ops", "consts")}
    k = dict(a["ops_by_kind"])
    for n, v in b["ops_by_kind"].items():
        k[n] = k.get(n, 0) + v
    r["ops_by_kind"] = k
    return r

for i in d["instances"]:
    acc = i["own"]
    for c in i["children"]:
        acc = add(acc, insts[c]["full"])
    assert acc == i["full"], f"full != own + children at '{i['ref']}'"
    assert len(i["nodes"]) == i["own"]["ops"], f"node list != own ops at '{i['ref']}'"
    assert sum(i["own"]["ops_by_kind"].values()) == i["own"]["ops"]
    for n in i["nodes"]:
        f = n["fanout"]
        assert f["own"] <= f["full"] <= f["total"], f"fanout order at '{i['ref']}'"
        assert n["width"] > 0
        assert "operand_widths" not in n, "operand_widths must be gone"
        op, w = n["op"], n["width"]
        need = {
            "EQ": ["operand_width"], "LT": ["operand_width"], "LE": ["operand_width"],
            "GT": ["operand_width"], "GE": ["operand_width"], "SLT": ["operand_width"],
            "SLE": ["operand_width"], "SGT": ["operand_width"], "SGE": ["operand_width"],
            "SHL": ["shamt_width"], "SHR": ["shamt_width"], "ASR": ["shamt_width"],
            "MUX": ["sel_width", "arms", "has_default"],
            "CONCAT": ["parts"], "SLICE": ["src_width"],
        }.get(op, ["operand_width"] if op.startswith("REDUCTION_") else [])
        base = {"id", "op", "width", "fanout"}
        assert set(n) == base | set(need), f"keys for {op}: {sorted(n)}"
        if op.startswith("REDUCTION_") or op in ("EQ", "LT", "LE", "GT", "GE", "SLT", "SLE", "SGT", "SGE"):
            assert w == 1
        if op == "CONCAT":
            assert sum(n["parts"]) == w
        if op == "MUX":
            assert isinstance(n["has_default"], bool) and n["arms"] >= 1

# Repeated instances: every pc_pass instance is listed, with its own nodes.
pc = [i for i in d["instances"] if i["module"] == "pc_pass"]
assert len(pc) >= 8, f"expected repeated pc_pass instances, got {len(pc)}"
assert d["totals"]["ops"] > 0
print("stats --resources invariants OK:", len(insts), "instances,", d["totals"]["ops"], "ops")
PY
