// Expected leaves, in flatten order (b, m[0], m[1], in[0].{a,m[0],m[1]}, in[1].{a,m[0],m[1]}):
//   ALL = 3 3 3 3 3 3 3 3 3
//   B   = 7 3 3 3 3 3 3 3 3
//   MIX = 7 2 2 5 3 3 6 A A
`ifdef VERILATOR
    // Reference side: hand-derived literals, since '{default:} does not reach array members here.
`define DEF_ALL '{b: 4'h3, m: '{4'h3, 4'h3}, in: '{'{a: 4'h3, m: '{4'h3, 4'h3}}, '{a: 4'h3, m: '{4'h3, 4'h3}}}}
`define DEF_B '{b: 4'h7, m: '{4'h3, 4'h3}, in: '{'{a: 4'h3, m: '{4'h3, 4'h3}}, '{a: 4'h3, m: '{4'h3, 4'h3}}}}
`define DEF_MIX '{b: 4'h7, m: '{4'h2, 4'h2}, in: '{'{a: 4'h5, m: '{4'h3, 4'h3}}, '{a: 4'h6, m: '{4'hA, 4'hA}}}}
`else
`define DEF_ALL '{default: 4'h3}
`define DEF_B '{b: 4'h7, default: 4'h3}
`define DEF_MIX '{b: 4'h7, in: '{'{a: 4'h5, default: 4'h3}, '{a: 4'h6, default: 4'hA}}, default: 4'h2}
`endif
`define FLAT(p) {p.b, p.m[0], p.m[1], p.in[0].a, p.in[0].m[0], p.in[0].m[1], p.in[1].a, p.in[1].m[0], p.in[1].m[1]}

package struct_array_defaults_pkg;
    typedef struct {
        logic [3:0] a;
        logic [3:0] m [2];
    } inner_t;
    typedef struct {
        logic [3:0] b;
        logic [3:0] m [2];
        inner_t in [2];
    } payload_t;
`ifndef VERILATOR
    // Constants live in the package: the reference side cannot trace struct-array constants,
    // and in the module they would be signals the replay comparison expects on both sides.
    localparam payload_t C_ALL = `DEF_ALL;
    localparam payload_t C_B = `DEF_B;
    localparam payload_t C_MIX = `DEF_MIX;
`endif
endpackage

module struct_array_defaults (
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [35:0] o_c_all, o_c_b, o_c_mix, o_r_b, o_r_mix,
    output logic [7:0] o_c_member
);
    import struct_array_defaults_pkg::*;

`ifndef VERILATOR
    // Elaboration-time check of the constants (the reference side cannot evaluate struct constant selects).
    if (`FLAT(C_ALL) != 36'h333333333 || `FLAT(C_B) != 36'h733333333 ||
        `FLAT(C_MIX) != 36'h7225336AA) begin
        $fatal(1, "array default constant leaves");
    end
`endif

    payload_t hw_all, hw_b, hw_mix, nxt, rs_b, rs_mix;
`ifdef VERILATOR
    // Reference side: its trace code breaks on a struct assigned from a literal, so assign leaf by leaf.
    assign hw_all.b = d[7] ? 4'h3 : 4'h7;
    assign hw_all.m[0] = d[7] ? 4'h3 : 4'h3;
    assign hw_all.m[1] = d[7] ? 4'h3 : 4'h3;
    assign hw_all.in[0].a = d[7] ? 4'h3 : 4'h3;
    assign hw_all.in[0].m[0] = d[7] ? 4'h3 : 4'h3;
    assign hw_all.in[0].m[1] = d[7] ? 4'h3 : 4'h3;
    assign hw_all.in[1].a = d[7] ? 4'h3 : 4'h3;
    assign hw_all.in[1].m[0] = d[7] ? 4'h3 : 4'h3;
    assign hw_all.in[1].m[1] = d[7] ? 4'h3 : 4'h3;
    assign hw_b.b = d[7] ? 4'h7 : 4'h7;
    assign hw_b.m[0] = d[7] ? 4'h3 : 4'h2;
    assign hw_b.m[1] = d[7] ? 4'h3 : 4'h2;
    assign hw_b.in[0].a = d[7] ? 4'h3 : 4'h5;
    assign hw_b.in[0].m[0] = d[7] ? 4'h3 : 4'h3;
    assign hw_b.in[0].m[1] = d[7] ? 4'h3 : 4'h3;
    assign hw_b.in[1].a = d[7] ? 4'h3 : 4'h6;
    assign hw_b.in[1].m[0] = d[7] ? 4'h3 : 4'hA;
    assign hw_b.in[1].m[1] = d[7] ? 4'h3 : 4'hA;
    assign hw_mix.b = d[7] ? 4'h7 : 4'h3;
    assign hw_mix.m[0] = d[7] ? 4'h2 : 4'h3;
    assign hw_mix.m[1] = d[7] ? 4'h2 : 4'h3;
    assign hw_mix.in[0].a = d[7] ? 4'h5 : 4'h3;
    assign hw_mix.in[0].m[0] = d[7] ? 4'h3 : 4'h3;
    assign hw_mix.in[0].m[1] = d[7] ? 4'h3 : 4'h3;
    assign hw_mix.in[1].a = d[7] ? 4'h6 : 4'h3;
    assign hw_mix.in[1].m[0] = d[7] ? 4'hA : 4'h3;
    assign hw_mix.in[1].m[1] = d[7] ? 4'hA : 4'h3;
`else
    always_comb begin
        if (d[7]) begin
            hw_all = `DEF_ALL;
            hw_b = `DEF_B;
            hw_mix = `DEF_MIX;
        end else begin
            hw_all = `DEF_B;
            hw_b = `DEF_MIX;
            hw_mix = `DEF_ALL;
        end
    end
`endif

    always_comb begin
        nxt.b = d[3:0];
        nxt.m[0] = d[7:4];
        nxt.m[1] = d[3:0] + 4'h1;
        nxt.in[0].a = d[7:4] + 4'h2;
        nxt.in[0].m[0] = d[3:0] + 4'h3;
        nxt.in[0].m[1] = d[7:4] + 4'h4;
        nxt.in[1].a = d[3:0] + 4'h5;
        nxt.in[1].m[0] = d[7:4] + 4'h6;
        nxt.in[1].m[1] = d[3:0] + 4'h7;
    end

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) rs_b <= `DEF_B;
        else rs_b <= nxt;
    end
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) rs_mix <= `DEF_MIX;
        else rs_mix <= nxt;
    end

    assign o_c_all = `FLAT(hw_all) ^ {9{d[3:0]}};
    assign o_c_b = `FLAT(hw_b) ^ {9{d[7:4]}};
    assign o_c_mix = `FLAT(hw_mix) ^ {9{d[3:0]}};
    assign o_r_b = `FLAT(rs_b);
`ifdef VERILATOR
    // Reference side: it cannot evaluate struct constant member selects.
    assign o_c_member = {4'h2, 4'hA} ^ d;
`else
    assign o_c_member = {C_MIX.m[1], C_MIX.in[1].m[0]} ^ d;
`endif
    assign o_r_mix = `FLAT(rs_mix);
endmodule
