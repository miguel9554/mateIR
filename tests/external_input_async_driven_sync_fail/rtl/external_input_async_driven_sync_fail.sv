// a_i is declared async by the external's sidecar, but is driven by a clk-synchronous flop.
module external_input_async_driven_sync_fail (input logic clk, input logic d, output logic q);
    logic g, z, x1;
    always_ff @(posedge clk) x1 <= d;
    ext_box u1 (.clk_i(clk), .x_i(x1), .y_i(x1), .a_i(x1), .clk_o(g), .z_o(z));
    always_ff @(posedge g) q <= z;
endmodule
