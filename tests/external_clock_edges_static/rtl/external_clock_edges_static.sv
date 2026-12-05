// Two instances of one external clock gate used at opposite edges: a posedge
// flop on u1.clk_o and a negedge flop on u2.clk_o, both exposed at top outputs
// in their own clock domains. dp/dn are top inputs synchronous to those clocks.
module external_clock_edges_static (
    input  logic clk,
    input  logic rst_n,
    input  logic en,
    input  logic d,
    input  logic dp,
    input  logic dn,
    output logic q,
    output logic r,
    output logic a_o,
    output logic b_o
);
    logic g1, g2, a, b, en_q;
    always_ff @(posedge clk) begin en_q <= en; q <= d; end
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) r <= 1'b0;
        else        r <= d;
    end
    ext_clkgate u1 (.clk_i(clk), .en_i(en_q), .clk_o(g1));
    ext_clkgate u2 (.clk_i(clk), .en_i(en_q), .clk_o(g2));
    leafp la (.clk(g1), .rst_n(rst_n), .d(dp ^ a), .q(a));
    leafn lb (.clk(g2), .rst_n(rst_n), .d(dn ^ b), .q(b));
    assign a_o = a;
    assign b_o = b;
endmodule
