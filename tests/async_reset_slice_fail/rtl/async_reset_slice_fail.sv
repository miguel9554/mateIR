module async_reset_slice_fail(input logic clk, rst_n, input logic [7:0] d, output logic [7:0] b);
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) begin end
        else b[3:0] <= d[3:0];

    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) b[7:4] <= '0;
        else b[7:4] <= d[7:4];
endmodule
