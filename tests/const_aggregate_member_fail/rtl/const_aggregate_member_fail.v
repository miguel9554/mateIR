module const_aggregate_member_fail (
    input wire clk,
    input wire rst_n
);
    localparam int A = 3;
    localparam int K = A.N;
endmodule
