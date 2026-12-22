module async_reset_self_fail(input logic clk, rst_n, input logic d, output logic b);
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) b <= b;
        else b <= d;
endmodule
