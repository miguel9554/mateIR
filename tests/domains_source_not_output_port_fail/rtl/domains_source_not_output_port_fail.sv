// The top domain's source names an INPUT port of an external instance, not an
// output: only an external instance's output can be a clock source.
module domains_source_not_output_port_fail (input logic clk, input logic en, input logic d, output logic q);
    logic g, en_q;
    always_ff @(posedge clk) begin en_q <= en; q <= d; end
    ext_clkgate u1 (.clk_i(clk), .en_i(en_q), .clk_o(g));
endmodule
