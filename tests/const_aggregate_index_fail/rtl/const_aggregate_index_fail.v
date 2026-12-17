module const_aggregate_index_fail (
    input wire clk,
    input wire rst_n
);
    localparam int A[2:1] = '{1, 2};
    localparam int K = A[0];
endmodule
