module async_reset_array_fail(input logic clk, rst_n, input logic d, output logic b);
    logic q [0:1];
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q[0] <= '0;
        else begin
            q[1] <= ~d;
            q[0] <= d;
        end
    assign b = q[1];
endmodule
