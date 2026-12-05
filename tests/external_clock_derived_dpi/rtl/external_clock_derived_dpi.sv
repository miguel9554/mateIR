// Root-domain flops (a) and flops on clocks derived from it by two external
// gates cross in both directions with NO synchronizer declared: a derived clock
// is synchronous to its root (a -> p1, p1 -> p2, p2 -> a). The negedge use of
// u_cg1's output (n1) is an independent clock: n1 and n1s are declared
// synchronizers (.cdc.yaml). u_cg1's output is used at both edges (p1 posedge,
// n1 negedge); u_cg2 is a sibling gate whose enable is combinational logic of
// two model flops; u_cg1's enable is a plain model flop.
module external_clock_derived_dpi (
    input  logic       clk_i,
    input  logic       rst_n,
    input  logic       en_a,
    input  logic       en_b,
    output logic [7:0] a_o,
    output logic [7:0] p1_o,
    output logic [7:0] n1_o,
    output logic [7:0] p2_o
);
    logic       en_a_q, en_b_q;
    logic       g1, g2;
    logic [7:0] a, p1, n1, n1s, p2;

    always_ff @(posedge clk_i or negedge rst_n) begin
        if (!rst_n) begin
            en_a_q <= 1'b0;
            en_b_q <= 1'b0;
            a      <= 8'h01;
        end else begin
            en_a_q <= en_a;
            en_b_q <= en_b;
            a      <= a + n1s + p2;     // derived -> root (n1s: synchronized)
        end
    end

    ext_clkgate u_cg1 (.clk_i(clk_i), .en_i(en_a_q), .clk_o(g1));
    ext_clkgate u_cg2 (.clk_i(clk_i), .en_i(en_a_q ^ en_b_q), .clk_o(g2));

    always_ff @(posedge g1 or negedge rst_n) begin
        if (!rst_n) p1 <= 8'd0;
        else        p1 <= a + 8'd3;      // root -> derived
    end
    // No async reset.
    always_ff @(negedge g1) n1 <= p1 + a;  // independent negedge clock (sync flop)
    always_ff @(posedge clk_i) n1s <= n1;  // independent -> root (sync flop)
    always_ff @(posedge g2) p2 <= a ^ p1;  // root + sibling derived clocks

    assign a_o  = a;
    assign p1_o = p1;
    assign n1_o = n1;
    assign p2_o = p2;
endmodule
