module flop_slices_mixed_reset_order_fail (
    input  logic        clk,
    input  logic        rst_n,
    input  logic [15:0] d,
    output logic [15:0] q
);
    always_ff @(negedge rst_n or posedge clk)
        if (!rst_n) q[7:0] <= '0; else q[7:0] <= d[7:0];
    always_ff @(posedge clk) q[15:8] <= d[15:8];
endmodule
