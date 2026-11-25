module external_clock_role_conflict_fail (input logic clk, input logic en, input logic d, output logic q, output logic q2);
    logic en_q, g1, g2, a;
    always_ff @(posedge clk) begin en_q <= en; q <= d; q2 <= g2; end
    ext_clkgate u1 (.clk_i(clk), .en_i(en_q), .clk_o(g1));
    ext_clkgate u2 (.clk_i(clk), .en_i(en_q), .clk_o(g2));
    leafp la (.clk(g1), .d(a), .q(a));
endmodule
