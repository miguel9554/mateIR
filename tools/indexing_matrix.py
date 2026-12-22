#!/usr/bin/env python3
"""Compare generated SystemVerilog access paths against Verilator and a Mate baseline."""

import argparse
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass
from itertools import product
from pathlib import Path
import shutil
import tempfile

import _mate_env as env

env.ensure_docker(__file__)
import probe


@dataclass(frozen=True)
class Shape:
    name: str
    declaration: str
    element: str
    width: int
    count: int = 4
    member: str = ""
    unpacked: bool = False
    illegal: bool = False

    @property
    def value(self):
        return "v" + self.member

    def observe(self, count):
        if not self.unpacked:
            return self.value
        return "{" + ", ".join(f"{self.value}[{i}]" for i in range(count - 1, -1, -1)) + "}"


TYPES = (
    Shape("vector", "logic [3:0] v;", "logic", 1),
    Shape("packed_dimensions", "logic [3:0][7:0] v;", "logic [7:0]", 8),
    Shape("packed_struct", "word_t v;", "logic", 1, 8),
    Shape("packed_struct_array", "word_t [3:0] v;", "word_t", 8),
    Shape("packed_union", "union_t v;", "logic", 1, 8),
    Shape("packed_union_array", "union_t [3:0] v;", "union_t", 8),
    Shape("packed_enum_array", "enum_t [3:0] v;", "enum_t", 8),
    Shape("enum", "enum_t v;", "logic", 1, 8),
    Shape("unpacked_array", "logic [7:0] v [3:0];", "logic [7:0]", 8, unpacked=True),
    Shape("unpacked_struct", "struct {logic [7:0] a;} v;", "logic", 1, 8, illegal=True),
    Shape("unpacked_struct_array", "word_t v [3:0];", "word_t", 8, unpacked=True),
    Shape("unpacked_struct_array_field", "struct {logic [7:0] a [3:0];} v;",
          "logic [7:0]", 8, member=".a", unpacked=True),
    Shape("packed_struct_vector_array_field", "struct packed {logic [3:0][7:0] a;} v;",
          "logic [7:0]", 8, member=".a"),
    Shape("packed_struct_struct_array_field", "struct packed {word_t [3:0] a;} v;",
          "word_t", 8, member=".a"),
)
FORMS = (
    ("index", "1", (1,)),
    ("runtime_index", "i", (1,)),
    ("range", "2:1", (2, 1)),
    ("indexed_up", "1+:2", (2, 1)),
    ("runtime_indexed_up", "i+:2", (2, 1)),
    ("indexed_down", "2-:2", (2, 1)),
    ("runtime_indexed_down", "i-:2", (2, 1)),
)
CONSUMERS = ("read", "write", "constant", "constant_write", "input_port", "output_port")

TYPEDEFS = """
package matrix_types;
    typedef struct packed {logic [3:0] tag, data;} word_t;
    typedef union packed {logic [7:0] bits; word_t word;} union_t;
    typedef enum logic [7:0] { ZERO = 0, ONE = 1 } enum_t;
endpackage
"""

def constant_oracle(shape, indices, write):
    # Verilator cannot fold some functions assigning into aggregates. The
    # generated constant arguments are fixed, so compare the resulting bytes.
    d = 0xA1B2C3D4
    if write:
        low_bit = min(indices) * 8
        mask = (1 << (len(indices) * 8)) - 1
        value = (d & ~(mask << low_bit)) | (((d >> 16) & mask) << low_bit)
        return f"32'h{value:08X}"
    selected = (d >> (min(indices) * 8)) & ((1 << (len(indices) * 8)) - 1)
    return f"{len(indices) * 8}'h{selected:X}"


def source(shape, form, consumer):
    name, selector, indices = form
    runtime = name.startswith("runtime")
    count = len(indices)
    width = shape.width * count
    full_width = shape.width * shape.count
    target = f"{shape.value}[{selector}]"
    unpacked_slice = shape.unpacked and count > 1
    result_width = full_width if consumer in ("write", "constant_write", "output_port") else width
    child = ""
    initializer = [f"{shape.value} = d[{full_width - 1}:0];"]
    if shape.unpacked:
        initializer = [f"{shape.value}[{i}] = d[{i * shape.width} +: {shape.width}];"
                       for i in range(shape.count)]
    if shape.illegal:
        initializer = ["v.a = d[7:0];"]
    init = " ".join(initializer)
    replacement = f"{width}'(d[31:16])"
    if shape.element == "enum_t" and count == 1:
        replacement = "enum_t'(d[23:16])"
    if unpacked_slice:
        replacement = "'{" + ", ".join(f"d[{i * shape.width} +: {shape.width}]" for i in indices) + "}"
    observe = shape.observe(shape.count)
    if shape.illegal:
        observe = "v.a"
    viewed = target
    if unpacked_slice:
        viewed = "{>>{" + target + "}}"
    if consumer in ("read", "write"):
        update = "" if consumer == "read" else f"{target} = {replacement};"
        expression = viewed if consumer == "read" else observe
        logic = f"{shape.declaration} always_comb begin {init} {update} result = {expression}; end"
    elif consumer in ("constant", "constant_write"):
        update = "" if consumer == "constant" else f"{target} = {replacement};"
        expression = viewed if consumer == "constant" else observe
        if shape.name == "enum":
            init = "v = enum_t'(d[7:0]);"
        oracle = (
            shape.name == "packed_struct_vector_array_field"
            or shape.name == "packed_struct_struct_array_field" and name in ("index", "runtime_index", "range")
            or shape.name in ("unpacked_struct_array", "unpacked_struct_array_field") and count == 1
        )
        logic = f"""
    function automatic logic [{result_width - 1}:0] eval(input logic [31:0] d, input int i);
        {shape.declaration}
        {init}
        {update}
        return {expression};
    endfunction
    localparam logic [{result_width - 1}:0] folded = eval(32'hA1B2C3D4, {2 if 'down' in name else 1});
"""
        if oracle:
            literal = constant_oracle(shape, indices, consumer == "constant_write")
            logic = (f"`ifdef VERILATOR\n"
                     f"    localparam logic [{result_width - 1}:0] folded = {literal};\n"
                     f"`else\n{logic}`endif\n")
        logic += "assign result = folded;"
    elif consumer == "input_port":
        port = f"logic [{width - 1}:0] x" if not unpacked_slice else f"{shape.element} x [1:0]"
        child_value = "{x[1], x[0]}" if unpacked_slice else "x"
        child = (f"module sub import matrix_types::*; (input {port}, output logic [{width - 1}:0] y);"
                 f" assign y = {child_value}; endmodule")
        logic = f"{shape.declaration} always_comb begin {init} end sub u(.x({target}), .y(result));"
    else:
        port = f"logic [{width - 1}:0] y" if not unpacked_slice else f"{shape.element} y [1:0]"
        if shape.element in ("word_t", "union_t", "enum_t") and not unpacked_slice:
            port = f"{shape.element} " + ("y" if count == 1 else "[1:0] y")
        drive = "assign y = x;"
        if unpacked_slice:
            drive = f"assign y[1] = x[{width - 1}:{shape.width}]; assign y[0] = x[{shape.width - 1}:0];"
        child = f"module sub import matrix_types::*; (input logic [{width - 1}:0] x, output {port}); {drive} endmodule"
        outside = []
        if not shape.illegal and shape.name != "packed_struct":
            for i in range(shape.count):
                if i not in indices:
                    fill = f"d[{i * shape.width} +: {shape.width}]"
                    if shape.element == "enum_t":
                        fill = f"enum_t'({fill})"
                    outside.append(f"assign {shape.value}[{i}] = {fill};")
        logic = (f"{shape.declaration} sub u(.x(d[{width - 1}:0]), .y({target}));"
                 f" {' '.join(outside)} assign result = {observe};")
    index = "1 + int'(idx)" if "down" not in name else "2 + int'(idx)"
    return TYPEDEFS + f"""
module matrix import matrix_types::*; (
    input logic clk, input logic [31:0] d, input logic idx, output logic [{result_width - 1}:0] q
);
    {"wire [31:0] i = " + index + ";" if runtime else ""}
    logic [{result_width - 1}:0] result;
    {logic}
    always_ff @(posedge clk) q <= result;
endmodule
{child}
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--baseline", type=Path, required=True, help="path to the baseline mate binary")
    parser.add_argument("--mate", type=Path, default=env.ROOT / "build/dev/mate")
    parser.add_argument("--jobs", type=int, default=4)
    parser.add_argument("--match", default="", help="only run cell names containing this text")
    args = parser.parse_args()
    work = env.ROOT / "build"
    work.mkdir(exist_ok=True)
    cells = [(shape, form, consumer) for shape, form, consumer in product(TYPES, FORMS, CONSUMERS)
             if consumer != "output_port" or not form[0].startswith("runtime")]
    # Verilator wraps some out-of-bounds indices. Mate must reject constant index 9 for [3:0].
    cells.append((TYPES[0], ("out_of_bounds", "9", (9,)), "read"))

    with tempfile.TemporaryDirectory(prefix="indexing-matrix-", dir=work) as tmp:
        directory = Path(tmp)

        def run(cell):
            shape, form, consumer = cell
            key = f"{shape.name}/{form[0]}/{consumer}"
            if args.match not in key:
                return None
            folder = directory / key
            folder.mkdir(parents=True)
            sv = folder / "case.sv"
            sv.write_text(source(shape, form, consumer))
            statuses = []
            for label, binary in (("baseline", args.baseline), ("current", args.mate)):
                scratch = folder / label / "matrix"
                probe.scaffold(scratch, sv, "matrix", None, 24)
                statuses.append(probe.flow(scratch, "matrix", binary, 240))
            shutil.rmtree(folder)
            return key, *statuses

        improved = []
        regressed = []
        outcomes = Counter()
        with ThreadPoolExecutor(args.jobs) as workers:
            for result in workers.map(run, cells):
                if result is None:
                    continue
                key, before, after = result
                print(f"{key}: {before} -> {after}", flush=True)
                outcomes[before.split()[0], after.split()[0]] += 1
                if "out_of_bounds" in key:
                    if not after.startswith("MATE_ERROR") or "Packed index 9 out of bounds" not in after:
                        regressed.append(key)
                elif before == "PASS" and after != "PASS":
                    regressed.append(key)
                elif after.startswith(("MISMATCH", "BUILD_FAIL")) and before.split()[0] != after.split()[0]:
                    regressed.append(key)  # an error that became a silent wrong value or a broken model
                elif before != "PASS" and after == "PASS":
                    improved.append(key)
        print(f"Improved ({len(improved)}): " + ", ".join(improved))
        print(f"Regressed ({len(regressed)}): " + ", ".join(regressed))
        print("Outcomes: " + ", ".join(
            f"{before} -> {after}: {count}" for (before, after), count in sorted(outcomes.items())))
        return bool(regressed)


if __name__ == "__main__":
    raise SystemExit(main())
