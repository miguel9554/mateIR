module async_reset_active_high_fail(input logic clk, rst, input logic d, output logic b);
    always_ff @(posedge clk or posedge rst)
        if (rst) begin end
        else b <= d;
endmodule
