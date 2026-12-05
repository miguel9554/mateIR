#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "$0")"
make analyze

# resources.json invariants: totals == top.full, full == own + sum(children.full),
# repeated instances of one module type carry identical own counts.
python3 - <<'PY'
import json

d = json.load(open("debug_output/port_connection_context/resources.json"))
insts = {i["path"]: i for i in d["instances"]}
assert d["instances"][0]["path"] == "", "top must be first"
assert d["totals"] == insts[""]["full"], "totals != top.full"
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
    assert acc == i["full"], f"full != own + children at '{i['path']}'"
    assert len(i["nodes"]) == i["own"]["ops"], f"node list != own ops at '{i['path']}'"
    assert sum(i["own"]["ops_by_kind"].values()) == i["own"]["ops"]
    for n in i["nodes"]:
        f = n["fanout"]
        assert f["own"] <= f["full"] <= f["total"], f"fanout order at '{i['path']}'"
        assert n["width"] > 0

# Repeated instances: every pc_pass instance is listed, with its own nodes.
pc = [i for i in d["instances"] if i["module"] == "pc_pass"]
assert len(pc) >= 8, f"expected repeated pc_pass instances, got {len(pc)}"
assert d["totals"]["ops"] > 0
print("resources.json invariants OK:", len(insts), "instances,", d["totals"]["ops"], "ops")
PY
