// An async top input drives en_i of an external whose sidecar declares en_i
// synchronous to clk_i: the design gives the input a different domain.
module external_input_async_fail (input logic clk, input logic a, input logic d, output logic q);
    logic g;
    ext_clkgate u1 (.clk_i(clk), .en_i(a), .clk_o(g));
    always_ff @(posedge g) q <= d;
endmodule
