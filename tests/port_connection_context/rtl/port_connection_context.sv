// IEEE 1800-2023 23.3.3: a port connection is a continuous assignment. An input actual is sized
// in the port's type context and converted to it (truncate, or extend by the actual's sign); an
// output port value is converted to the net (extend by the PORT's sign).

// verilator lint_off WIDTH

module pc_pass #(parameter IW = 8, parameter OW = 8) (
    input  wire [IW-1:0] x,
    output wire [OW-1:0] y
);
    assign y = x;
endmodule

module pc_sgn_in #(parameter IW = 8, parameter OW = 8) (
    input  wire signed [IW-1:0] x,
    output wire        [OW-1:0] y
);
    assign y = x;
endmodule

module pc_out_s4 (
    input  wire [3:0]        d,
    output wire signed [3:0] q
);
    assign q = d;
endmodule

module pc_out_u4 (
    input  wire [3:0] d,
    output wire [3:0] q
);
    assign q = d;
endmodule

module pc_out_s2 (
    input  wire [1:0]        d,
    output wire signed [1:0] q
);
    assign q = d;
endmodule

module pc_out_u2 (
    input  wire [1:0] d,
    output wire [1:0] q
);
    assign q = d;
endmodule

// Implicit connections (.x, .*) need equal widths (23.3.2.3 / 23.3.2.4): no conversion applies.
module pc_imp8 (
    input  wire [7:0] a8,
    input  wire [7:0] b8,
    output wire [7:0] sum
);
    assign sum = a8 + b8;
endmodule

module pc_wc (
    input  wire [7:0]        a8,
    input  wire signed [3:0] sa4,
    output wire [7:0]        wsum
);
    assign wsum = a8 ^ {sa4, sa4};
endmodule

typedef struct packed {
    logic [3:0] hi;
    logic [3:0] lo;
} pc_pair_t;

module port_connection_context (
    input  wire              clk,
    input  wire              rst_n,
    input  wire [7:0]        a8,
    input  wire [7:0]        b8,
    input  wire signed [3:0] sa4,
    input  wire [3:0]        d4,
    input  wire [1:0]        d2,
    output reg  [8:0]        add9_o,
    output reg  [7:0]        trunc4_o,
    output reg  [7:0]        sext_in_o,
    output reg  [7:0]        same8_o,
    output reg  [7:0]        param8_o,
    output reg  [7:0]        out_s4_o,
    output reg  [7:0]        out_u4_o,
    output reg  [7:0]        sel_trunc_o,
    output reg  [7:0]        sel_zext_o,
    output reg  [7:0]        sel_sext_o,
    output reg  [8:0]        carry_chain_o,
    output reg  [7:0]        sub_o,
    output reg  [7:0]        cond_o,
    output reg  [7:0]        imp_named_o,
    output reg  [7:0]        imp_wild_o,
    output reg  [7:0]        ps_o,
    output reg  [7:0]        pss_o,
    output reg  [7:0]        psf_o
);
    wire [8:0] add9_w;
    wire [7:0] trunc4_w, sext_in_w, same8_w, param8_w, out_s4_w, out_u4_w;
    wire [7:0] v, zv, sv;
    wire [8:0] carry_w;
    wire [7:0] sub_w, cond_w;

    // 9-bit port: the sum is evaluated at 9 bits, so the carry survives (0x80+0x80 = 0x100)
    pc_pass #(.IW(9), .OW(9)) u_add9 (.x(a8 + b8), .y(add9_w));
    // 4-bit port: an 8-bit actual is truncated
    pc_pass #(.IW(4), .OW(8)) u_trunc (.x(a8), .y(trunc4_w));
    // unsigned 8-bit port: a signed 4-bit actual is sign-extended by its own sign
    pc_pass #(.IW(8), .OW(8)) u_sext (.x(sa4), .y(sext_in_w));
    // equal widths
    pc_pass #(.IW(8), .OW(8)) u_same (.x(a8), .y(same8_w));
    // parameterised port width
    pc_pass #(.IW(8), .OW(8)) u_param (.x(a8 - b8), .y(param8_w));
    // signed port, signed actual: the extension is by sign
    pc_sgn_in #(.IW(8), .OW(8)) u_sgn (.x(sa4), .y(sub_w));
    // chain with a conditional, wider than both arms
    pc_pass #(.IW(9), .OW(9)) u_cond (.x(d2[0] ? a8 + b8 : a8), .y(carry_w));
    pc_pass #(.IW(8), .OW(8)) u_cond8 (.x(d2[1] ? sa4 : d4), .y(cond_w));

    // output port into a wider net: extended by the port's sign
    pc_out_s4 u_os4 (.d(d4), .q(out_s4_w));
    pc_out_u4 u_ou4 (.d(d4), .q(out_u4_w));

    // output port into part selects
    pc_out_u4 u_sel_trunc (.d(d4), .q(v[5:3]));
    pc_pass #(.IW(3), .OW(3)) u_v_lo (.x(a8[2:0]), .y(v[2:0]));
    pc_pass #(.IW(2), .OW(2)) u_v_hi (.x(a8[7:6]), .y(v[7:6]));

    pc_out_u2 u_sel_zext (.d(d2), .q(zv[7:4]));
    pc_pass #(.IW(4), .OW(4)) u_zv_lo (.x(d4), .y(zv[3:0]));

    pc_out_s2 u_sel_sext (.d(d2), .q(sv[7:4]));
    pc_pass #(.IW(4), .OW(4)) u_sv_lo (.x(d4), .y(sv[3:0]));

    // .x and .* with matching widths
    wire [7:0] sum, wsum;
    pc_imp8 u_imp (.a8, .b8, .sum);
    pc_wc   u_wc  (.*);

    // scalar output port into a packed-struct net: equal width, and a signed 4-bit port
    // sign-extended into the 8-bit struct
    pc_pair_t ps, ps_s;
    pc_pass #(.IW(8), .OW(8)) u_ps (.x(a8 ^ b8), .y(ps));
    pc_out_s4 u_ps_s (.d(d4), .q(ps_s));

    // Registered outputs: some with async reset, some without.
    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            add9_o        <= '0;
            trunc4_o      <= '0;
            sext_in_o     <= '0;
            same8_o       <= '0;
            param8_o      <= '0;
            out_s4_o      <= '0;
            out_u4_o      <= '0;
        end else begin
            add9_o        <= add9_w;
            trunc4_o      <= trunc4_w;
            sext_in_o     <= sext_in_w;
            same8_o       <= same8_w;
            param8_o      <= param8_w;
            out_s4_o      <= out_s4_w;
            out_u4_o      <= out_u4_w;
        end
    end

    always @(posedge clk) begin
        sel_trunc_o   <= v;
        sel_zext_o    <= zv;
        sel_sext_o    <= sv;
        carry_chain_o <= carry_w;
        sub_o         <= sub_w;
        cond_o        <= cond_w;
        imp_named_o   <= sum;
        imp_wild_o    <= wsum;
        ps_o          <= ps;
        pss_o         <= ps_s;
        psf_o         <= {ps.lo, ps.hi};
    end
endmodule
