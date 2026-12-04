// FAIL: the gated clock reaches the second external's clock input through model
// logic (an AND with a model flop): a generated clock, unsupported in the DPI
// model.
module external_clock_through_logic_fail (
    input  logic       clk_i,
    input  logic       rst_n,
    input  logic       en,
    input  logic [7:0] dg,
    output logic [7:0] r_o
);
    logic       en_q;
    logic       gclk;
    logic       c2;
    logic [7:0] r_q;

    always_ff @(posedge clk_i or negedge rst_n) begin
        if (!rst_n) en_q <= 1'b0;
        else        en_q <= en;
    end

    ext_clkgate u_cg (.clk_i(clk_i), .en_i(en_q), .clk_o(gclk));
    assign c2 = gclk & en_q;
    ext_reg     u_r  (.clk_i(c2), .d_i(dg), .q_o(r_q));

    assign r_o = r_q;
endmodule
