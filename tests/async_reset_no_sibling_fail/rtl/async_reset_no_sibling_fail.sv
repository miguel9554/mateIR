module async_reset_no_sibling_fail(input logic clk, rst_n, input logic d, output logic b = 1'b0);
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) begin end
        else b <= d;
endmodule
