#!/usr/bin/env python3
"""Assert the language-metadata records of interface and port-type testcases.

Compiles two interface tests with mate (a plain compile; the frontend pipeline writes
debug_output/<top>/mateir.json unconditionally) and asserts the "lang_metadata" records in that
file: record kinds, attrs, and role->anchor bindings.

Usage: check_lang_metadata.py <mate-binary>
"""

import copy
import json
import subprocess
import sys
import tempfile
from pathlib import Path

TESTS_DIR = Path(__file__).resolve().parent


def compile_ir(mate_binary, test_name):
    rtl_dir = TESTS_DIR / test_name / "rtl"
    sources = sorted(str(p) for p in rtl_dir.glob("*.v"))
    sources += sorted(str(p) for p in rtl_dir.glob("*.sv"))
    domains = rtl_dir / f"{test_name}.domains.yaml"

    with tempfile.TemporaryDirectory(prefix=f"{test_name}_langmeta_") as tmp:
        tmp_path = Path(tmp)
        cmd = [
            str(mate_binary),
            "--top", test_name,
            "--domains", str(domains),
        ] + sources
        result = subprocess.run(cmd, cwd=tmp, capture_output=True, text=True)
        if result.returncode != 0:
            raise AssertionError(
                f"{test_name}: mate compile failed\n"
                f"stdout/stderr:\n{result.stdout}{result.stderr}"
            )
        artifact = tmp_path / "debug_output" / test_name / "mateir.json"
        if not artifact.exists():
            raise AssertionError(
                f"{test_name}: mateir.json was not written\n"
                f"stdout/stderr:\n{result.stdout}{result.stderr}"
            )
        return json.loads(artifact.read_text())


def compile_and_load(mate_binary, test_name):
    return compile_ir(mate_binary, test_name)["lang_metadata"]["records"]


def struct_packed_flags(node, out=None):
    """type_name -> set of is_packed values over every struct type anywhere in the IR."""
    if out is None:
        out = {}
    if isinstance(node, dict):
        meta = node.get("metadata")
        if isinstance(meta, dict) and meta.get("info") == "struct":
            out.setdefault(meta["type_name"], set()).add(meta["is_packed"])
        for value in node.values():
            struct_packed_flags(value, out)
    elif isinstance(node, list):
        for value in node:
            struct_packed_flags(value, out)
    return out


def check_struct_packed_flags(mate_binary):
    """is_packed follows the `packed` keyword of the typedef: false for plain structs."""
    expected = {
        "struct_field_dq_flop": {"u_t": False, "p_t": True},
        "unpacked_struct_ops": {"pair_t": False, "outer_t": False},
        "struct_typedef_collection": None,  # every struct in this test is packed
    }
    for test_name, want in expected.items():
        flags = struct_packed_flags(compile_ir(mate_binary, test_name))
        assert flags, f"{test_name}: no struct types in the IR"
        for type_name, values in flags.items():
            assert len(values) == 1, f"{test_name}: {type_name} has mixed is_packed {values}"
        if want is None:
            want = {name: True for name in flags}
        got = {name: next(iter(values)) for name, values in flags.items()}
        for name, packed in want.items():
            assert got.get(name) is packed, f"{test_name}: {name} is_packed={got.get(name)}, want {packed}"
        print(f"struct is_packed check passed: {test_name}")


def union_metadata(node, out):
    if isinstance(node, dict):
        meta = node.get("metadata")
        if isinstance(meta, dict) and meta.get("info") == "union":
            out[meta["type_name"]] = meta
        for value in node.values():
            union_metadata(value, out)
    elif isinstance(node, list):
        for value in node:
            union_metadata(value, out)
    return out


def check_union_metadata(mate_binary):
    """A union keeps kind, member names and identity in the IR."""
    unions = union_metadata(compile_ir(mate_binary, "union_packed_basic"), {})
    assert len(unions) == 1, unions
    meta = next(iter(unions.values()))
    assert [m["name"] for m in meta["members"]] == ["raw", "hl"], meta
    assert meta["type_identity"], meta
    print("union metadata check passed: union_packed_basic")


def index(records):
    """(kind, module_path, name) -> record"""
    out = {}
    for r in records:
        bindings = r.get("bindings", [])
        module_path = bindings[0]["anchor"]["module_path"] if bindings else ""
        out[(r["kind"], module_path, r["name"])] = r
    return out


def roles(record):
    return {b["role"]: (b["anchor"]["entity"], b["anchor"]["name"])
            for b in record["bindings"]}


def check_iface_params(records):
    by_key = index(records)

    for inst in ("b12", "b16"):
        r = by_key[("sv.interface_instance", "", inst)]
        assert r["attrs"] == {"interface": "bus_if", "array_dims": ""}, r["attrs"]
        assert roles(r) == {
            "member:gain": ("module_node", f"{inst}.gain"),
            "member:data": ("module_node", f"{inst}.data"),
            "member:valid": ("module_node", f"{inst}.valid"),
            "param:W": ("param", f"{inst}.W"),
            "param:DATA_W": ("param", f"{inst}.DATA_W"),
        }, roles(r)

    for path, modport in (("u_p12", "producer"), ("u_p16", "producer"),
                          ("u_chk", "consumer")):
        r = by_key[("sv.interface_port", path, "bus")]
        assert r["attrs"] == {"interface": "bus_if", "modport": modport, "array_dims": ""}, r["attrs"]
        assert roles(r) == {
            "member:gain": ("module_node", "bus.gain"),
            "member:data": ("module_node", "bus.data"),
            "member:valid": ("module_node", "bus.valid"),
            "param:W": ("param", "bus.W"),
            "param:DATA_W": ("param", "bus.DATA_W"),
        }, roles(r)

    assert len(records) == 5, f"expected 5 records, got {len(records)}"


def check_struct_top_ports(records):
    by_key = index(records)

    r = by_key[("sv.interface_port", "", "m_my_if")]
    assert r["attrs"] == {"interface": "my_if", "modport": "master", "array_dims": ""}, r["attrs"]
    assert roles(r) == {
        "member:my_value": ("module_node", "m_my_if.my_value"),
    }, roles(r)

    r = by_key[("sv.interface_port", "", "_my_modport_if")]
    assert r["attrs"] == {"interface": "my_modport_if", "modport": "master", "array_dims": ""}, r["attrs"]
    assert roles(r) == {
        "member:my_value": ("module_node", "_my_modport_if.my_value"),
        "param:W": ("param", "_my_modport_if.W"),
    }, roles(r)

    for port in ("in_s", "out_s"):
        r = by_key[("sv.port_type", "", port)]
        assert r["attrs"] == {"type": "struct_top_ports_pkg::payload_t"}, r["attrs"]
        assert roles(r) == {"port": ("module_node", port)}, roles(r)

    assert len(records) == 4, f"expected 4 records, got {len(records)}"


def path_str(path):
    return "".join(f".{e['name']}" if e["kind"] == "field" else f"[{e['value']}]" for e in path)


def module_flops(module):
    """name -> (declaration dict, leaf path string) for the flops of one module JSON."""
    out = {}
    for f in module["flops"]:
        decl = module["flop_declarations"][f["declaration"]]
        (leaf,) = f["aggregate_leaves"]
        out[f["name"]] = (decl, path_str(leaf["path"]), leaf["path"])
        assert decl["name"] + path_str(leaf["path"]) == f["name"], (decl["name"], f["name"])
    return out


def struct_meta(decl):
    meta = decl["type"]["metadata"]
    assert meta["info"] == "struct", decl
    return meta


def check_flop_declarations(mate_binary):
    # Packed struct flop split per field.
    ir = compile_ir(mate_binary, "struct_flop_reset")
    flops = module_flops(ir["top"])
    assert set(flops) == {"reg_s.data", "reg_s.valid"}, set(flops)
    decl, _, path = flops["reg_s.data"]
    assert decl["name"] == "reg_s" and struct_meta(decl)["is_packed"] is True
    assert [f["name"] for f in struct_meta(decl)["fields"]] == ["data", "valid"]
    assert path == [{"kind": "field", "name": "data"}], path
    assert flops["reg_s.valid"][0] is decl or flops["reg_s.valid"][0] == decl
    assert len(ir["top"]["flop_declarations"]) == 1

    # Unpacked and packed struct flops (fields named d / q / e).
    ir = compile_ir(mate_binary, "struct_field_dq_flop")
    flops = module_flops(ir["top"])
    for base, packed in (("us_a", False), ("us_n", False), ("ps_a", True), ("ps_n", True)):
        for field in ("d", "q", "e"):
            decl, _, path = flops[f"{base}.{field}"]
            assert decl["name"] == base, decl["name"]
            assert struct_meta(decl)["is_packed"] is packed, (base, packed)
            assert path == [{"kind": "field", "name": field}], path

    # Plain flop array, array of structs, packed-struct array, scalar flops, interface array member.
    ir = compile_ir(mate_binary, "flop_decl_shapes")
    flops = module_flops(ir["top"])
    for i in range(3):
        decl, _, path = flops[f"arr[{i}]"]
        assert decl["name"] == "arr" and decl["type"]["unpacked_dims"] == [{"left": 0, "right": 2}], decl
        assert decl["type"]["kind"] == "integer" and decl["type"]["width"] == 8, decl
        assert path == [{"kind": "index", "value": i}], path
    for i in range(2):
        for field in ("d", "v"):
            decl, _, path = flops[f"sarr[{i}].{field}"]
            assert decl["name"] == "sarr" and decl["type"]["unpacked_dims"] == [{"left": 0, "right": 1}], decl
            assert struct_meta(decl)["is_packed"] is False
            assert path == [{"kind": "index", "value": i}, {"kind": "field", "name": field}], path
    for i in (0, 1):
        for field in ("d", "v"):
            decl, _, path = flops[f"parr[{i}].{field}"]
            assert decl["name"] == "parr" and decl["type"]["unpacked_dims"] == [{"left": 1, "right": 0}], decl
            assert struct_meta(decl)["is_packed"] is True
            assert path == [{"kind": "index", "value": i}, {"kind": "field", "name": field}], path
    decl, _, path = flops["mem_q"]
    assert decl["name"] == "mem_q" and decl["type"]["kind"] == "integer" and path == [], (decl, path)
    assert set(flops) == {f"arr[{i}]" for i in range(3)} | {f"sarr[{i}].{f}" for i in range(2) for f in "dv"} \
        | {f"parr[{i}].{f}" for i in range(2) for f in "dv"} | {"mem_q", "mem_v_q"}, set(flops)

    # Member arrays: instance dims are the leading unpacked dims; a plain array member has none.
    by_key = index(ir["lang_metadata"]["records"])
    rec = by_key[("sv.interface_instance", "", "mem")]
    assert rec["attrs"] == {"interface": "arr_member_if", "array_dims": ""}, rec["attrs"]
    assert ir["top"]["nodes"][[n["name"] for n in ir["top"]["nodes"]].index("mem.data")]["type"]["unpacked_dims"] \
        == [{"left": 0, "right": 1}]

    ir = compile_ir(mate_binary, "iface_array")
    rec = index(ir["lang_metadata"]["records"])[("sv.interface_instance", "", "bus")]
    assert rec["attrs"] == {"interface": "arr_if", "array_dims": "[0:1]"}, rec["attrs"]
    node = next(n for n in ir["top"]["nodes"] if n["name"] == "bus.data")
    assert node["type"]["unpacked_dims"] == [{"left": 0, "right": 1}], node["type"]
    print("flop declaration / interface array dims checks passed")
    return ir


def check_inconsistent_rejected(mate_binary):
    """mate --ir must throw on inconsistent flop declarations and array_dims."""
    ir = compile_ir(mate_binary, "flop_decl_shapes")

    def mutate_flop(name, fn):
        bad = copy.deepcopy(ir)
        fn(bad["top"], next(f for f in bad["top"]["flops"] if f["name"] == name))
        return bad

    def swap_decl_type(top, f):
        top["flop_declarations"][f["declaration"]]["type"]["unpacked_dims"] = [{"left": 0, "right": 3}]

    def bad_path(top, f):
        f["aggregate_leaves"][0]["path"] = [{"kind": "index", "value": 1}, {"kind": "field", "name": "d"}]

    def field_for_index(top, f):
        f["aggregate_leaves"][0]["path"] = [{"kind": "field", "name": "x"}]

    def bad_leaf_type(top, f):
        f["type"]["width"] = 7

    def missing_leaf(top, f):
        top["flops"].remove(f)

    def bad_index(top, f):
        f["declaration"] = 99

    def swapped_decl(top, f):
        f["declaration"] = next(i for i, d in enumerate(top["flop_declarations"]) if d["name"] == "sarr")

    cases = {
        "declaration type grew": (mutate_flop("arr[0]", swap_decl_type), "is missing leaf"),
        "path does not match leaf": (mutate_flop("sarr[0].d", bad_path), "leaf path does not resolve"),
        "field path in array": (mutate_flop("arr[1]", field_for_index), "leaf path does not resolve"),
        "leaf type mismatch": (mutate_flop("arr[2]", bad_leaf_type), "type does not match"),
        "missing leaf": (mutate_flop("arr[2]", missing_leaf), "is missing leaf"),
        "declaration index out of range": (mutate_flop("arr[0]", bad_index), "out of range"),
        "leaf of another declaration": (mutate_flop("arr[0]", swapped_decl), "is not a leaf of declaration"),
    }
    bad = copy.deepcopy(ir)
    del bad["top"]["flops"][0]["declaration"]
    cases["missing declaration key"] = (bad, "declaration")
    bad = copy.deepcopy(ir)
    next(r for r in bad["lang_metadata"]["records"] if r["kind"] == "sv.interface_instance")["attrs"]["array_dims"] = "[0:1]"
    cases["array_dims not leading dims of members"] = (bad, "not the leading unpacked dims")
    bad = copy.deepcopy(ir)
    next(r for r in bad["lang_metadata"]["records"] if r["kind"] == "sv.interface_instance")["attrs"]["array_dims"] = "0:1"
    cases["malformed array_dims"] = (bad, "malformed array_dims")
    bad = copy.deepcopy(ir)
    del next(r for r in bad["lang_metadata"]["records"] if r["kind"] == "sv.interface_instance")["attrs"]["array_dims"]
    cases["missing array_dims"] = (bad, "missing attr 'array_dims'")

    # Control: the unmodified IR loads.
    with tempfile.TemporaryDirectory(prefix="flop_decl_reject_") as tmp:
        def load(doc, label):
            path = Path(tmp) / (label.replace(" ", "_") + ".json")
            path.write_text(json.dumps(doc))
            return subprocess.run([str(mate_binary), "--ir", str(path), "--emit-ir", str(path) + ".out"],
                                  cwd=tmp, capture_output=True, text=True)

        ok = load(ir, "control")
        assert ok.returncode == 0, f"control IR failed to load:\n{ok.stdout}{ok.stderr}"
        for label, (doc, want) in cases.items():
            res = load(doc, label)
            assert res.returncode != 0, f"inconsistent IR accepted: {label}"
            assert want in res.stderr + res.stdout, f"{label}: expected '{want}' in:\n{res.stdout}{res.stderr}"
            print(f"rejected as expected: {label}")


def check_interface_array_dims(mate_binary):
    for test_name, path, port in (
        ("taxi_arrayed_interface_port_fail", "u_child", "m_bus"),
        ("module_type_params", "u_iface", "in_if"),
    ):
        by_key = index(compile_and_load(mate_binary, test_name))
        record = by_key[("sv.interface_port", path, port)]
        assert record["attrs"]["array_dims"] == "[0:1]", record

    by_key = index(compile_and_load(mate_binary, "iface_array_dims"))
    for name, dims in (("busd", "[3:0]"), ("busn", "[5:4]"), ("bus2", "[0:1][0:2]")):
        record = by_key[("sv.interface_instance", "", name)]
        assert record["attrs"]["array_dims"] == dims, record


def main() -> int:
    if len(sys.argv) != 2:
        print(__doc__, file=sys.stderr)
        return 1
    mate_binary = Path(sys.argv[1]).resolve()

    for test_name, check in (
        ("iface_params", check_iface_params),
        ("struct_top_ports", check_struct_top_ports),
    ):
        records = compile_and_load(mate_binary, test_name)
        check(records)
        print(f"lang_metadata check passed: {test_name}")

    check_struct_packed_flags(mate_binary)
    check_union_metadata(mate_binary)
    check_flop_declarations(mate_binary)
    check_interface_array_dims(mate_binary)
    check_inconsistent_rejected(mate_binary)

    print("Language-metadata artifact checks passed.")
    return 0


if __name__ == "__main__":
    main_result = main()
    sys.exit(main_result)
