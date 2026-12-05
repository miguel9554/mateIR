// en_i is declared synchronous to clk_i, but is driven by a flop on clk2.
module external_input_other_clock_fail (input logic clk, input logic clk2, input logic b, input logic d, output logic q);
    logic g, b_q;
    always_ff @(posedge clk2) b_q <= b;
    ext_clkgate u1 (.clk_i(clk), .en_i(b_q), .clk_o(g));
    always_ff @(posedge g) q <= d;
endmodule
