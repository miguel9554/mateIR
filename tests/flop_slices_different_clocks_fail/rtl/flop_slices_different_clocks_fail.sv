module flop_slices_different_clocks_fail (
    input  logic        clk,
    input  logic        clk2,
    input  logic [15:0] d,
    output logic [15:0] q
);
    always_ff @(posedge clk) q[7:0] <= d[7:0];
    always_ff @(posedge clk2) q[15:8] <= d[15:8];
endmodule
