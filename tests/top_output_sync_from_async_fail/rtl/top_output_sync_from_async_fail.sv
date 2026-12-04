// q_comb is declared synchronous to clk but is a combinational function of the
// async input a.
module top_output_sync_from_async_fail (input logic clk, input logic a, input logic d, output logic q, output logic q_comb);
    always_ff @(posedge clk) q <= d;
    assign q_comb = a;
endmodule
