module flop_slices_generate_overlap_fail (
    input  logic        clk,
    input  logic [15:0] d,
    output logic [15:0] q
);
    // Neighboring iterations overlap by 4 bits (q[7:4] written by b=0 and b=1).
    for (genvar b = 0; b < 3; b++) begin : g
        always_ff @(posedge clk) q[b*4+:8] <= d[b*4+:8];
    end
endmodule
