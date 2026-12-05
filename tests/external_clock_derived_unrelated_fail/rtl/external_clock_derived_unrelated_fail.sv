// A derived clock crossing into an UNRELATED clock without a synchronizer is a CDC error.
module external_clock_derived_unrelated_fail (
    input  logic       clk_i,
    input  logic       clk2,
    input  logic       en,
    output logic [7:0] p_o,
    output logic [7:0] q_o
);
    logic       en_q, gclk;
    logic [7:0] p, q;

    always_ff @(posedge clk_i) en_q <= en;

    ext_clkgate u_cg (.clk_i(clk_i), .en_i(en_q), .clk_o(gclk));

    always_ff @(posedge gclk) p <= p + 8'd1;
    // The derived clock is synchronous to clk_i only: crossing into the
    // unrelated clk2 still needs a synchronizer.
    always_ff @(posedge clk2) q <= p;

    assign p_o = p;
    assign q_o = q;
endmodule
