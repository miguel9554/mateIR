module async_reset_child(input logic clk, rst_n, input logic d, output logic b);
    if (1) begin : g_reg
        logic q;
        always_ff @(posedge clk or negedge rst_n)
            if (!rst_n) begin end
            else q <= d;
        assign b = q;
    end
endmodule
