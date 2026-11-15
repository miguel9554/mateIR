/* verilator lint_off WIDTHTRUNC */
/* verilator lint_off WIDTHEXPAND */
/* verilator lint_off ENUMVALUE */
// Range and indexed part-selects of a packed array whose element is wider than one bit and
// whose low index is 0 (enum array, byte array): RHS, localparam, LHS and output-port target.
// The range result is a packed array keeping the index numbering; +: / -: results are flat.
module ps_rng_child #(parameter W = 1) (input wire [W-1:0] d, output wire [W-1:0] q);
    assign q = ~d;
endmodule

module packed_array_range_select (
    input wire clk,
    input wire rst_n,
    input wire [63:0] in,
    output reg [19:0] o_rhs,
    output reg [7:0] o_lhs,
    output reg [7:0] o_port,
    output reg [47:0] o_plain
);
    typedef enum logic [1:0] {A = 2'd0, B = 2'd1, C = 2'd2, D = 2'd3} e_t;
    reg [63:0] r_in;
    always @(posedge clk or negedge rst_n)
        if (!rst_n) r_in <= 64'h0; else r_in <= in;

    // RHS on a signal
    e_t [3:0] ed;
    assign ed = r_in[7:0];
    wire [3:0] rhs1 = ed[2:1];
    wire [3:0] rhs2 = ed[1+:2];
    wire [1:0] rhs3 = ed[2:1][1];
    // localparam
    localparam e_t [3:0] EP = 8'b11_01_10_00;
    localparam logic [3:0] lp1 = EP[2:1];
    localparam logic [3:0] lp2 = EP[1+:2];
    localparam logic [1:0] lp3 = EP[2:1][1];
    // LHS: range select next to an element write at index 0
    e_t [3:0] eb;
    assign eb[0] = e_t'(r_in[9:8]);
    assign eb[2:1] = r_in[15:12];
    assign eb[3] = e_t'(r_in[17:16]);
    // output-port target (a 2-bit-element array: a port cannot be connected to an enum without a cast)
    logic [3:0][1:0] ec;
    ps_rng_child #(.W(2)) u0(.d(r_in[19:18]), .q(ec[0]));
    ps_rng_child #(.W(4)) u1(.d(r_in[23:20]), .q(ec[2:1]));
    ps_rng_child #(.W(2)) u2(.d(r_in[25:24]), .q(ec[3]));
    // byte array with low index 0
    logic [3:0][7:0] pv;
    assign pv = r_in[63:32];
    logic [3:0][7:0] pw;
    assign pw[0] = r_in[7:0];
    assign pw[2:1] = r_in[31:16];
    assign pw[3] = r_in[15:8];
    logic [3:0][7:0] px;
    ps_rng_child #(.W(8)) v0(.d(r_in[39:32]), .q(px[0]));
    ps_rng_child #(.W(16)) v1(.d(r_in[55:40]), .q(px[2:1]));
    ps_rng_child #(.W(8)) v2(.d(r_in[63:56]), .q(px[3]));

    always @(posedge clk or negedge rst_n)
        if (!rst_n) o_rhs <= 0; else o_rhs <= {rhs1, rhs2, rhs3, lp1, lp2, lp3};
    always @(posedge clk) o_lhs <= eb;
    always @(posedge clk or negedge rst_n)
        if (!rst_n) o_port <= 0; else o_port <= ec;
    always @(posedge clk) o_plain <= {pv[2:1], pw[2:1][1], px[2:1][2], px[1+:2][8], pw[0+:2][3:0]};
endmodule
