module async_reset_omitted_fail(input logic clk, rst_n, input logic d, output logic a, b);
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) a <= '0;
        else begin
            a <= d;
            b <= ~d;
        end
endmodule
