module flop_slices_reset_unwritten_bits_fail (
    input  logic        clk,
    input  logic        rst_n,
    input  logic [15:0] d,
    output logic [15:0] q
);
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q[11:0] <= '0; else q[11:0] <= d[11:0];
endmodule
