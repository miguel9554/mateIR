module elab_fatal_fail (
    input wire clk,
    input wire rst_n
);
    localparam int N = -23;
    if (N < 0) begin : invalid
        $fatal(2, "negative \
value %0d in %m", N);
    end
endmodule
