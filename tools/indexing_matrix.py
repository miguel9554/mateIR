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
    lo: int = 0  # lowest index of the selected dimension
    ascending: bool = False
    others: tuple = ()  # (target, value) pairs driving what the selection does not reach

    def index(self, i):
        return self.lo + i

    def selector(self, name, selector):
        """The form's selector, written with this shape's declared indices."""
        if name.startswith("runtime"):
            return selector
        if name == "out_of_bounds":
            return selector
        if name == "index":
            return str(self.index(1))
        if name == "range":
            left, right = (1, 2) if self.ascending else (2, 1)
            return f"{self.index(left)}:{self.index(right)}"
        return f"{self.index(1)}+:2" if name == "indexed_up" else f"{self.index(2)}-:2"

    def position(self, index):
        """Element position, from the low end, of the bits of d it starts with."""
        reverse = self.ascending and not self.unpacked
        return self.count - 1 - (index - self.lo) if reverse else index - self.lo

    @property
    def value(self):
        return "v" + self.member

    def observe(self, count):
        if not self.unpacked:
            return self.value
        return "{" + ", ".join(f"{self.value}[{self.index(i)}]" for i in range(count - 1, -1, -1)) + "}"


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
    Shape("vector_ascending", "logic [0:3] v;", "logic", 1, ascending=True),
    Shape("vector_offset", "logic [7:4] v;", "logic", 1, lo=4),
    Shape("packed_dimensions_ascending", "logic [0:3][7:0] v;", "logic [7:0]", 8, ascending=True),
    Shape("packed_struct_array_ascending", "word_t [0:3] v;", "word_t", 8, ascending=True),
    Shape("packed_struct_array_offset", "word_t [7:4] v;", "word_t", 8, lo=4),
    Shape("unpacked_array_ascending", "logic [7:0] v [0:3];", "logic [7:0]", 8, unpacked=True,
          ascending=True),
    Shape("unpacked_array_offset", "logic [7:0] v [7:4];", "logic [7:0]", 8, unpacked=True, lo=4),
    Shape("unpacked_struct_array_ascending", "word_t v [2:5];", "word_t", 8, unpacked=True,
          lo=2, ascending=True),
    Shape("member_below_unpacked_array", "vec_t v [1:0];", "logic [7:0]", 8, member="[1].a",
          others=(("v[0]", "'0"),)),
    Shape("member_below_packed_array", "word_t [1:0] v;", "logic", 1, member="[1].data",
          others=(("v[1].tag", "d[31:28]"), ("v[0]", "d[27:20]"))),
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
CONSUMERS = ("read", "write", "flop_write", "constant", "constant_write", "input_port", "output_port")

TYPEDEFS = """
package matrix_types;
    typedef struct packed {logic [3:0] tag, data;} word_t;
    typedef union packed {logic [7:0] bits; word_t word;} union_t;
    typedef enum logic [7:0] { ZERO = 0, ONE = 1 } enum_t;
    typedef struct packed {logic [3:0][7:0] a;} vec_t;
endpackage
"""

def constant_oracle(shape, indices, write):
    """Verilator folds these functions wrongly or not at all; the constant arguments are
    fixed, so compare the resulting elements. `indices` is the selection, left to right."""
    d = 0xA1B2C3D4
    mask = (1 << shape.width) - 1
    elements = [(d >> (p * shape.width)) & mask for p in range(shape.count)]
    positions = [shape.position(i) for i in indices]
    if not write:
        selected = 0
        for p in positions:
            selected = (selected << shape.width) | elements[p]
        return f"{len(indices) * shape.width}'h{selected:X}"
    for k, p in enumerate(positions):
        if shape.unpacked and len(indices) > 1:
            elements[p] = (d >> (((p + 2) % shape.count) * shape.width)) & mask
        else:
            elements[p] = (d >> (16 + (len(indices) - 1 - k) * shape.width)) & mask
    value = sum(e << (p * shape.width) for p, e in enumerate(elements))
    return f"{shape.count * shape.width}'h{value:X}"


def source(shape, form, consumer):
    name, selector, positions = form
    selector = shape.selector(name, selector)
    indices = positions if name == "out_of_bounds" else tuple(
        sorted((shape.index(i) for i in positions), reverse=not shape.ascending))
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
        initializer = [f"{shape.value}[{shape.index(i)}] = d[{i * shape.width} +: {shape.width}];"
                       for i in range(shape.count)]
    if shape.illegal:
        initializer = ["v.a = d[7:0];"]
    initializer += [f"{target_name} = {value};" for target_name, value in shape.others]
    init = " ".join(initializer)
    replacement = f"{width}'(d[31:16])"
    if shape.element == "enum_t" and count == 1:
        replacement = "enum_t'(d[23:16])"
    if unpacked_slice:
        # Other elements' bits, so that the write changes the value.
        replacement = "'{" + ", ".join(
            f"d[{(shape.position(i) + 2) % shape.count * shape.width} +: {shape.width}]"
            for i in indices) + "}"
    observe = shape.observe(shape.count)
    if shape.illegal:
        observe = "v.a"
    viewed = target
    slice_copy = ""
    if unpacked_slice:
        # A slice is read through an array of its shape: mate has no streaming operator.
        slice_copy = f"{shape.element} part [1:0];"
        viewed = "{part[1], part[0]}"
        init_copy = f" part = {target};"
    if consumer == "flop_write":
        flop_init = " ".join(line.replace(" = ", " <= ", 1) for line in initializer)
        logic = (f"{shape.declaration} always_ff @(posedge clk) begin {flop_init} "
                 f"if (d[0]) {target} <= {replacement}; end assign result = {observe};")
    elif consumer in ("read", "write"):
        update = "" if consumer == "read" else f"{target} = {replacement};"
        expression = viewed if consumer == "read" else observe
        copy = init_copy if unpacked_slice and consumer == "read" else ""
        declare = slice_copy if copy else ""
        logic = f"{shape.declaration} {declare} always_comb begin {init} {update}{copy} result = {expression}; end"
    elif consumer in ("constant", "constant_write"):
        update = "" if consumer == "constant" else f"{target} = {replacement};"
        expression = viewed if consumer == "constant" else observe
        if shape.name == "enum":
            init = "v = enum_t'(d[7:0]);"
        oracle = (
            shape.name == "packed_struct_vector_array_field"
            or shape.name == "packed_struct_struct_array_field" and name in ("index", "runtime_index", "range")
            or shape.name in ("unpacked_struct_array", "unpacked_struct_array_field") and count == 1
            or count > 1 and (shape.unpacked or shape.element == "word_t")
            or shape.name.startswith("unpacked_struct_array") or shape.others
        )
        logic = f"""
    function automatic logic [{result_width - 1}:0] eval(input logic [31:0] d, input int i);
        {shape.declaration}
        {slice_copy if consumer == "constant" else ""}
        {init}
        {update}
        {init_copy if unpacked_slice and consumer == "constant" else ""}
        return {expression};
    endfunction
    localparam logic [{result_width - 1}:0] folded = eval(32'hA1B2C3D4, {shape.index(2 if 'down' in name else 1)});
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
        outside += [f"assign {target_name} = {value};" for target_name, value in shape.others]
        if not shape.illegal:
            for i in range(shape.count):
                if shape.index(i) not in indices:
                    fill = f"d[{i * shape.width} +: {shape.width}]"
                    if shape.element == "enum_t":
                        fill = f"enum_t'({fill})"
                    outside.append(f"assign {shape.value}[{shape.index(i)}] = {fill};")
        logic = (f"{shape.declaration} sub u(.x(d[{width - 1}:0]), .y({target}));"
                 f" {' '.join(outside)} assign result = {observe};")
    index = f"{shape.index(2 if 'down' in name else 1)} + int'(idx)"
    if unpacked_slice and runtime and consumer in ("read", "write", "flop_write", "input_port"):
        # Verilator 5.046 rejects unpacked slices of nonconstant bounds. Both
        # driven base values have an in-bounds window. A constant slice with
        # endpoints in declaration order has the same positional assignment.
        direction = -1 if name == "runtime_indexed_down" else 1
        first_base = shape.index(2 if direction < 0 else 1)
        reads = consumer in ("read", "input_port")
        arms = []
        for base in range(first_base, first_base + 2):
            end = base + direction * (count - 1)
            left, right = sorted((base, end), reverse=not shape.ascending)
            selected = f"{shape.value}[{left}:{right}]"
            if reads:
                statement = f"part = {selected};"
            else:
                op = "<=" if consumer == "flop_write" else "="
                statement = f"{selected} {op} {replacement};"
            arms.append(f"32'd{base}: {statement}")
        default = "part = '{default: 'x};" if reads else ";"
        case = f"case (i) {' '.join(arms)} default: {default} endcase"
        if consumer == "read":
            reference = logic.replace(init_copy, " " + case, 1)
        elif consumer == "input_port":
            reference = (f"{shape.declaration} {slice_copy} always_comb begin {init} {case} end "
                         "sub u(.x(part), .y(result));")
        else:
            op = "<=" if consumer == "flop_write" else "="
            reference = logic.replace(f"{target} {op} {replacement};", case, 1)
        logic = f"`ifdef VERILATOR\n{reference}\n`else\n{logic}\n`endif"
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
