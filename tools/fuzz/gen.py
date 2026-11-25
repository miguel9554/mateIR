#!/usr/bin/env python3
"""Seeded random SystemVerilog design generator for the MATE differential fuzzer.

One design per seed: a handful of signals (packed N-D, unpacked array of packed,
packed struct), each either a flop or a combinational signal, driven by always_ff /
always_comb / assign with static and dynamic selects. Everything is deterministic in
(seed, enabled features).

Invariants kept by construction (so Verilator and MATE should agree):
  - dynamic indices are always in range: `lo + (src & (n-1))` or `lo + (src >= n ? 0 : src)`
  - every flop has a reset or is fully written every clock; every comb signal is fully
    driven (static tiling first, partial overrides after)
  - comb signals only read inputs, flops, and earlier comb signals (no loops)
  - several blocks / generate iterations only write disjoint static tiles of a flop

Usage: python tools/fuzz/gen.py --seed 3 [--disable dynamic,genloop]
"""
import argparse
import random
from dataclasses import dataclass

FEATURES = {
    "ndim":       "packed signals with 2-4 dims (off: 1 dim)",
    "dimstyle":   "ascending and non-zero-based dims (off: [n-1:0] only)",
    "unpacked":   "unpacked arrays of packed",
    "struct":     "packed structs",
    "bitsel":     "element/bit selects",
    "rangesel":   "[m:n] selects",
    "pluspart":   "[b +: c] selects",
    "minuspart":  "[b -: c] selects",
    "dynamic":    "dynamic element/bit indices (kept in range)",
    "dynpart":    "dynamic bases for +: / -: (needs dynamic)",
    "chained":    "chained selects q[i][j][k]",
    "multiblock": "one flop written by several always_ff blocks (disjoint tiles)",
    "genloop":    "generate-for loops writing one element each",
    "asyncreset": "async-reset flops (off: only reset-less flops)",
    "noreset":    "flops without reset (fully written every clock)",
    "alwayscomb": "always_comb signals",
    "assign":     "assign-driven signals",
    "ifcase":     "if / case statements",
    "concat":     "concat / replication",
    "arith":      "arithmetic / logic / ternary ops",
}

DYN_SRC = ["idx", "a[3:0]", "w[7:4]", "(idx ^ a[3:0])"]


@dataclass
class Dim:
    lo: int
    n: int
    asc: bool

    @property
    def hi(self):
        return self.lo + self.n - 1

    def decl(self):
        return f"[{self.lo}:{self.hi}]" if self.asc else f"[{self.hi}:{self.lo}]"


def prod(dims):
    p = 1
    for d in dims:
        p *= d.n
    return p


@dataclass
class Region:
    base: str
    dims: list


@dataclass
class Sig:
    name: str
    kind: str          # packed | struct | unpacked
    regions: list
    decl: str
    width: int
    is_flop: bool
    unpacked_n: int = 0
    flat: str = ""     # expression giving the whole signal as a flat vector


class Gen:
    def __init__(self, seed, disabled=()):
        self.seed = seed
        self.rng = random.Random(seed)
        self.disabled = set(disabled)
        self.sigs = []
        self.lines = []
        self.nblock = 0

    def f(self, name):
        return name not in self.disabled

    def hexlit(self, w):
        return f"{w}'h{self.rng.getrandbits(w):x}"

    # ---- signal declarations -------------------------------------------------
    def rand_dims(self, max_bits):
        r = self.rng
        nd = r.randint(2, 4) if self.f("ndim") and r.random() < 0.6 else 1
        dims = []
        for _ in range(nd):
            n = r.randint(2, 4 if nd > 1 else 8)
            asc = self.f("dimstyle") and r.random() < 0.3
            lo = r.choice([0, 0, 1, 2, 5]) if self.f("dimstyle") else 0
            dims.append(Dim(lo, n, asc))
        while prod(dims) > max_bits and len(dims) > 1:
            dims.pop()
        while prod(dims) > max_bits:
            dims[0].n -= 1
        return dims

    def dims_decl(self, dims):
        return "".join(d.decl() for d in dims)

    def make_sig(self, name, is_flop):
        r = self.rng
        kinds = ["packed"] * 3
        if self.f("unpacked"):
            kinds.append("unpacked")
        if self.f("struct"):
            kinds.append("struct")
        kind = r.choice(kinds)
        if kind == "packed":
            dims = self.rand_dims(64)
            w = prod(dims)
            return Sig(name, kind, [Region(name, dims)], f"logic {self.dims_decl(dims)} {name};",
                       w, is_flop, flat=name)
        if kind == "unpacked":
            dims = self.rand_dims(24)
            n = r.randint(2, 4)
            w = prod(dims)
            rng_txt = r.choice([f"[0:{n-1}]", f"[{n}]"])
            regions = [Region(f"{name}[{i}]", dims) for i in range(n)]
            flat = "{" + ", ".join(f"{name}[{i}]" for i in range(n)) + "}"
            return Sig(name, kind, regions, f"logic {self.dims_decl(dims)} {name} {rng_txt};",
                       w * n, is_flop, unpacked_n=n, flat=flat)
        # packed struct
        fields = []
        regions = []
        total = 0
        for i in range(r.randint(2, 3)):
            dims = self.rand_dims(24)
            fields.append(f"        logic {self.dims_decl(dims)} f{i};")
            regions.append(Region(f"{name}.f{i}", dims))
            total += prod(dims)
        decl = (f"typedef struct packed {{\n" + "\n".join(fields) + f"\n    }} {name}_t;\n"
                f"    {name}_t {name};")
        return Sig(name, kind, regions, decl, total, is_flop, flat=name)

    # ---- selects ---------------------------------------------------------------
    def dynidx(self, lo, count):
        if count <= 1:
            return str(lo)
        src = self.rng.choice(DYN_SRC)
        # no `%`: mate requires constant operands for MOD
        if count & (count - 1) == 0:
            e = f"({src} & {count - 1})"
        else:
            e = f"({src} >= {count} ? 0 : {src})"
        return e if lo == 0 else f"({lo} + {e})"

    def part_forms(self):
        return [k for k, n in (("range", "rangesel"), ("plus", "pluspart"),
                               ("minus", "minuspart")) if self.f(n)]

    def static_part(self, d, x, y, forms):
        """Select of elements x..y (x<=y, absolute indices) of dim d with a random enabled form."""
        form = self.rng.choice(forms)
        c = y - x + 1
        if form == "range":
            return f"[{x}:{y}]" if d.asc else f"[{y}:{x}]"
        if form == "plus":
            return f"[{x} +: {c}]"
        return f"[{y} -: {c}]"

    def gen_select(self, base, dims, dyn_ok):
        """Random select chain on base; returns (expr, width)."""
        r = self.rng
        max_elems = r.randint(1, 3) if self.f("chained") else 1
        forms = self.part_forms()
        cur, i, elems = base, 0, 0
        while True:
            d = dims[i]
            rest = prod(dims[i + 1:])
            terms = []
            if forms and d.n >= 2:
                terms += ["part"] * 3
            if i > 0 or r.random() < 0.15 or (not forms and not self.f("bitsel")):
                terms.append("whole")
            can_elem = self.f("bitsel") and elems < max_elems
            choice = r.choice(["elem"] * 3 + terms) if can_elem else (r.choice(terms) if terms else "whole")
            dyn = dyn_ok and self.f("dynamic") and r.random() < 0.4
            if choice == "elem":
                idx = self.dynidx(d.lo, d.n) if dyn else str(d.lo + r.randrange(d.n))
                cur += f"[{idx}]"
                elems += 1
                i += 1
                if i == len(dims):
                    return cur, 1
                continue
            if choice == "whole":
                return cur, prod(dims[i:])
            c = r.randint(1, d.n)
            if dyn and self.f("dynpart") and r.random() < 0.7:
                form = r.choice([k for k in forms if k != "range"] or ["none"])
                if form == "plus":
                    return f"{cur}[{self.dynidx(d.lo, d.n - c + 1)} +: {c}]", c * rest
                if form == "minus":
                    return f"{cur}[{self.dynidx(d.lo + c - 1, d.n - c + 1)} -: {c}]", c * rest
            x = d.lo + r.randrange(d.n - c + 1)
            return cur + self.static_part(d, x, x + c - 1, forms), c * rest

    def pick_region(self, sig, dyn_ok):
        r = self.rng
        reg = r.choice(sig.regions)
        if sig.kind == "unpacked" and dyn_ok and self.f("dynamic") and r.random() < 0.4:
            return Region(f"{sig.name}[{self.dynidx(0, sig.unpacked_n)}]", reg.dims)
        return reg

    def tile(self, base, dims, depth=0):
        """Exact static partition of base (with remaining dims) into [(lvalue, width)]."""
        r = self.rng
        d, rest = dims[0], dims[1:]
        forms = self.part_forms()
        opts = ["whole"]
        if d.n >= 2:
            if self.f("bitsel") and d.n <= 4 and (depth == 0 or self.f("chained")):
                opts += ["elems"] * 2
            if forms:
                opts += ["runs"] * 2
        ch = r.choice(opts)
        if ch == "whole":
            return [(base, prod(dims))]
        if ch == "elems":
            out = []
            for k in range(d.n):
                nb = f"{base}[{d.lo + k}]"
                out += self.tile(nb, rest, depth + 1) if rest else [(nb, 1)]
            return out
        cuts = sorted(r.sample(range(1, d.n), r.randint(0, min(2, d.n - 1))))
        edges = [0] + cuts + [d.n]
        rw = prod(rest)
        return [(base + self.static_part(d, d.lo + a, d.lo + b - 1, forms), (b - a) * rw)
                for a, b in zip(edges, edges[1:])]

    def tile_sig(self, sig):
        out = []
        for reg in sig.regions:
            out += self.tile(reg.base, reg.dims)
        return out

    # ---- expressions -----------------------------------------------------------
    def readable(self, cur):
        """Signals readable by the signal currently being generated (cur)."""
        out = []
        for s in self.sigs:
            if s is cur:
                if cur.is_flop:
                    out.append(s)
            elif s.is_flop or self.sigs.index(s) < self.sigs.index(cur):
                out.append(s)
        return out

    def leaf(self, w, cur):
        r = self.rng
        k = r.random()
        if k < 0.15:
            return self.hexlit(w)
        if k < 0.35:
            if w <= 32:
                o = r.randint(0, 32 - w)
                return f"{r.choice('aw')}[{o + w - 1}:{o}]"
            return f"{w}'({{{r.choice('aw')}, {r.choice('aw')}}})"
        cands = self.readable(cur)
        if not cands:
            return f"{w}'(a)"
        sig = r.choice(cands)
        reg = self.pick_region(sig, True)
        e, _ = self.gen_select(reg.base, reg.dims, True)
        return f"{w}'({e})"

    def expr(self, w, cur, depth=2):
        r = self.rng
        if depth <= 0 or r.random() < 0.25:
            return self.leaf(w, cur)
        ops = ["leaf"]
        if self.f("arith"):
            ops += ["bin"] * 3 + ["un", "tern", "shift"]
        if self.f("concat"):
            ops += ["cat", "rep"]
        op = r.choice(ops)
        if op == "bin":
            o = r.choice(["+", "-", "^", "&", "|", "*"])
            return f"({self.expr(w, cur, depth-1)} {o} {self.expr(w, cur, depth-1)})"
        if op == "un":
            return f"(~{self.expr(w, cur, depth-1)})"
        if op == "shift":
            return f"({self.expr(w, cur, depth-1)} {r.choice(['<<', '>>'])} {r.randint(0, 3)})"
        if op == "tern":
            return f"({self.cond()} ? {self.expr(w, cur, depth-1)} : {self.expr(w, cur, depth-1)})"
        if op == "cat" and w >= 2:
            a = r.randint(1, w - 1)
            return f"{{{self.expr(a, cur, depth-1)}, {self.expr(w - a, cur, depth-1)}}}"
        if op == "rep":
            divs = [k for k in range(2, min(w, 4) + 1) if w % k == 0]
            if divs:
                k = r.choice(divs)
                return f"{{{k}{{{self.expr(w // k, cur, depth-1)}}}}}"
        return self.leaf(w, cur)

    def cond(self):
        r = self.rng
        k = r.randrange(4)
        if k == 0:
            return f"a[{r.randint(0, 31)}]"
        if k == 1:
            return f"(idx > 4'd{r.randint(0, 15)})"
        if k == 2:
            return f"(w[3:0] == 4'd{r.randint(0, 15)})"
        return f"(a[7:0] < w[7:0])"

    # ---- statements --------------------------------------------------------------
    def write(self, lv, w, op, cur, ind):
        return f"{ind}{lv} {op} {self.expr(w, cur)};"

    def partial_write(self, sig, op, ind):
        reg = self.pick_region(sig, True)
        lv, w = self.gen_select(reg.base, reg.dims, True)
        return self.write(lv, w, op, sig, ind)

    def extras(self, sig, op, ind):
        """Random conditional / dynamic partial overrides, placed after the full write."""
        r = self.rng
        out = []
        for _ in range(r.randint(0, 2)):
            k = r.random()
            if self.f("ifcase") and k < 0.35:
                out.append(f"{ind}if ({self.cond()}) begin")
                out.append(self.partial_write(sig, op, ind + "    "))
                if r.random() < 0.5:
                    out.append(f"{ind}end else begin")
                    out.append(self.partial_write(sig, op, ind + "    "))
                out.append(f"{ind}end")
            elif self.f("ifcase") and k < 0.6:
                out.append(f"{ind}case (idx[1:0])")
                for v in range(r.randint(1, 3)):
                    out.append(f"{ind}    2'd{v}: begin")
                    out.append(self.partial_write(sig, op, ind + "        "))
                    out.append(f"{ind}    end")
                out.append(f"{ind}    default: begin")
                out.append(self.partial_write(sig, op, ind + "        "))
                out.append(f"{ind}    end")
                out.append(f"{ind}endcase")
            else:
                out.append(self.partial_write(sig, op, ind))
        return out

    # ---- drivers ---------------------------------------------------------------
    def reset_stmts(self, units, ind):
        return [f"{ind}{lv} <= {self.hexlit(w)};" for lv, w in units]

    def ff_block(self, sig, reset_units, body, style, label=None):
        """always_ff with the signal's chosen reset style."""
        out = []
        if style == "async":
            out.append("    always_ff @(posedge clk or negedge rst_n)")
        else:
            out.append("    always_ff @(posedge clk)")
        if style == "none":
            out.append("    begin")
            out += body
            out.append("    end")
        else:
            out.append("        if (!rst_n) begin")
            out += self.reset_stmts(reset_units, "            ")
            out.append("        end else begin")
            out += body
            out.append("        end")
        return out

    def add_init(self, sig):
        """Declaration initializer so Verilator and the DPI model agree before the first clock."""
        init = "'{default: '0}" if sig.kind == "unpacked" else "'0"
        sig.decl = sig.decl.rstrip(";") + f" = {init};"

    def gen_flop(self, sig):
        r = self.rng
        # mate rejects a declared reset signal used as data, so synchronous reset is not
        # generated: flops are async-reset or have no reset at all.
        styles = []
        if self.f("asyncreset"):
            styles += ["async"] * 2
        if self.f("noreset") or not styles:
            styles.append("none")
        style = r.choice(styles)
        if style == "none":
            self.add_init(sig)
        units = self.tile_sig(sig)
        genloop_ok = (self.f("genloop") and sig.kind == "packed" and sig.regions[0].dims[0].n >= 2)
        mode = "single"
        if self.f("multiblock") and (len(units) >= 2 or genloop_ok):
            mode = r.choice(["single", "multi", "multi"])
            if genloop_ok and r.random() < 0.5:
                mode = "gen"
        if mode == "gen":
            d = sig.regions[0].dims[0]
            rest = sig.regions[0].dims[1:]
            w = prod(rest)
            lv = f"{sig.name}[{d.lo} + gi]" if d.lo else f"{sig.name}[gi]"
            self.lines.append(f"    for (genvar gi = 0; gi < {d.n}; gi++) begin : g_{sig.name}")
            body = [f"            {lv} <= ({self.expr(w, sig)} ^ {w}'(gi));"]
            for ln in self.ff_block(sig, [(lv, w)], body, style):
                self.lines.append("    " + ln)
            self.lines.append("    end")
            return
        if mode == "multi":
            nb = min(r.randint(2, 3), len(units))
            groups = [[] for _ in range(nb)]
            order = list(range(len(units)))
            r.shuffle(order)
            for k, ui in enumerate(order):
                groups[k % nb].append(units[ui])
            for g in groups:
                body = []
                for lv, w in g:
                    st = self.write(lv, w, "<=", sig, "            ")
                    if style != "none" and self.f("ifcase") and r.random() < 0.3:
                        body.append(f"            if ({self.cond()})")
                        st = "    " + st
                    body.append(st)
                self.lines += self.ff_block(sig, g, body, style)
            return
        # single block: full tiling, then overrides
        body = []
        for lv, w in units:
            st = self.write(lv, w, "<=", sig, "            ")
            if style != "none" and self.f("ifcase") and r.random() < 0.25:
                body.append(f"            if ({self.cond()})")
                st = "    " + st
            body.append(st)
        body += self.extras(sig, "<=", "            ")
        self.lines += self.ff_block(sig, units, body, style)

    def gen_comb(self, sig):
        r = self.rng
        modes = []
        if self.f("assign"):
            modes += ["assign"]
        if self.f("alwayscomb"):
            modes += ["comb"]
        if not modes:
            modes = ["assign"]
        mode = r.choice(modes)
        units = self.tile_sig(sig)
        if mode == "assign":
            if self.f("genloop") and sig.kind == "packed" and sig.regions[0].dims[0].n >= 2 \
                    and r.random() < 0.4:
                d = sig.regions[0].dims[0]
                w = prod(sig.regions[0].dims[1:])
                lv = f"{sig.name}[{d.lo} + gi]" if d.lo else f"{sig.name}[gi]"
                self.lines.append(f"    for (genvar gi = 0; gi < {d.n}; gi++) begin : g_{sig.name}")
                self.lines.append(f"        assign {lv} = ({self.expr(w, sig)} ^ {w}'(gi));")
                self.lines.append("    end")
                return
            for lv, w in units:
                self.lines.append(f"    assign {lv} = {self.expr(w, sig)};")
            return
        self.lines.append("    always_comb begin")
        for lv, w in units:
            self.lines.append(self.write(lv, w, "=", sig, "        "))
        self.lines += self.extras(sig, "=", "        ")
        self.lines.append("    end")

    # ---- top -------------------------------------------------------------------
    def generate(self):
        r = self.rng
        nflop, ncomb = r.randint(2, 4), r.randint(1, 3)
        for i in range(ncomb + nflop):
            self.sigs.append(self.make_sig(f"{'c' if i < ncomb else 'q'}{i}", i >= ncomb))
        # comb signals come first in self.sigs so "earlier comb" ordering is by list index
        head = [f"// fuzz seed {self.seed}; disabled features: {','.join(sorted(self.disabled)) or '-'}",
                f"module fuzz_{self.seed} ("]
        ports = ["    input wire clk", "    input wire rst_n", "    input wire [31:0] a",
                 "    input wire [31:0] w", "    input wire [3:0] idx"]
        ports += [f"    output wire [{s.width - 1}:0] o_{s.name}" for s in self.sigs]
        head.append(",\n".join(ports))
        head.append(");")
        for s in self.sigs:
            self.lines.append(f"    // {s.name}: {'flop' if s.is_flop else 'comb'} {s.kind}")
            (self.gen_flop if s.is_flop else self.gen_comb)(s)
        decls = ["    " + s.decl for s in self.sigs]
        outs = [f"    assign o_{s.name} = {s.flat};" for s in self.sigs]
        body = ["    /* verilator lint_off ASCRANGE */"] + decls + ["    /* verilator lint_on ASCRANGE */"]
        text = "\n".join(head + body + self.lines + outs + ["endmodule", ""])
        names = ["a", "w", "idx"] + [f"o_{s.name}" for s in self.sigs]
        yaml = (f"module_name: fuzz_{self.seed}\n\nresets:\n  rst_n:\n    polarity: negative\n\n"
                f"clock_domains:\n  clk:\n    source: clk\n    polarity: posedge\n    inputs_outputs: [{', '.join(names)}]\n")
        return text, yaml


TB = """module uut_tb(
    uut_if.master _if
);
    logic [31:0] lfsr;

    initial begin
        _if.clk = 1'b0;
        forever #5ns _if.clk = ~_if.clk;
    end

    initial begin
        _if.rst_n = 1'b1;
        #1ns _if.rst_n = 1'b0;
        #12ns _if.rst_n = 1'b1;
    end

    initial begin
        repeat (400) @(posedge _if.clk);
        $finish;
    end

    always @(posedge _if.clk) begin
        if (!_if.rst_n) begin
            lfsr <= 32'hACE1_2468;
            _if.a <= 32'h0;
            _if.w <= 32'h0;
            _if.idx <= 4'h0;
        end else begin
            lfsr <= tb_pkg::next_lfsr(tb_pkg::next_lfsr(tb_pkg::next_lfsr(lfsr)));
            _if.a <= lfsr;
            _if.w <= {lfsr[15:0], lfsr[31:16]} ^ 32'h5A5A_C3C3;
            _if.idx <= lfsr[27:24];
        end
    end
endmodule
"""


def generate(seed, disabled=()):
    """Returns (rtl_text, domains_yaml, tb_text)."""
    rtl, yaml = Gen(seed, disabled).generate()
    return rtl, yaml, TB


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--seed", type=int, default=0)
    ap.add_argument("--disable", default="", help="comma-separated features to turn off")
    ap.add_argument("--list-features", action="store_true")
    args = ap.parse_args()
    if args.list_features:
        for k, v in FEATURES.items():
            print(f"{k:12s} {v}")
        return
    dis = [x for x in args.disable.split(",") if x]
    bad = [x for x in dis if x not in FEATURES]
    if bad:
        raise SystemExit(f"unknown features: {bad}")
    print(generate(args.seed, dis)[0])


if __name__ == "__main__":
    main()
