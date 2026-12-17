module const_aggregate_ternary_type_fail (
    input wire clk,
    input wire rst_n
);
    localparam int A[2] = '{1, 2};
    localparam int B[3] = '{1, 2, 3};
    localparam int K[2] = 1'b1 ? A : B;
endmodule
