module flop_slices_different_reset_edge_fail (
    input  logic        clk,
    input  logic        rst_n,
    input  logic [15:0] d,
    output logic [15:0] q
);
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q[7:0] <= '0; else q[7:0] <= d[7:0];
    always_ff @(posedge clk or posedge rst_n)
        if (rst_n) q[15:8] <= '0; else q[15:8] <= d[15:8];
endmodule
