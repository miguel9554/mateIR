// The top domain names external output u1.clk_o as its clock source, but the
// external's sidecar lists clk_o as data synchronous to clk_i. Nothing uses the
// domain as a clock, and it must still be rejected.
module external_clock_data_source_fail (input logic clk, input logic en, input logic d, output logic q);
    logic g, en_q;
    always_ff @(posedge clk) begin en_q <= en; q <= d; end
    ext_clkgate u1 (.clk_i(clk), .en_i(en_q), .clk_o(g));
endmodule
