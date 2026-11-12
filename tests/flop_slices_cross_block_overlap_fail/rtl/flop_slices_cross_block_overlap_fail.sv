module flop_slices_cross_block_overlap_fail (
    input  logic        clk,
    input  logic [15:0] d,
    output logic [15:0] q
);
    always_ff @(posedge clk) q[7:0] <= d[7:0];
    always_ff @(posedge clk) q[11:4] <= d[11:4];
endmodule
