module async_reset_cross_slice_fail(input logic clk, rst_n, input logic [7:0] d, output logic [7:0] b);
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) begin
            b[3:0] <= b[7:4];
            b[7:4] <= '0;
        end else begin
            b[3:0] <= d[3:0];
            b[7:4] <= d[7:4];
        end
endmodule
