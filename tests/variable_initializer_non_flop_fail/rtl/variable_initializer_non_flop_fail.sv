module variable_initializer_non_flop_fail (
    input  logic       clk,
    input  logic [3:0] a,
    input  logic [3:0] b,
    output logic [3:0] y
);
    // A variable initializer is a one-time initial value, not a continuous
    // assign; it is only supported on flops.
    logic [3:0] x = a ^ b;
    always_comb y = x;
endmodule
