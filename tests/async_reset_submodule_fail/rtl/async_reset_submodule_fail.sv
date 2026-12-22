module async_reset_submodule_fail(input logic clk, rst_n, input logic d, output logic b);
    async_reset_child u_child(.clk, .rst_n, .d, .b);
endmodule
