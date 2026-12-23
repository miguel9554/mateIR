module runtime_index_comb_unassigned_fail (
    input logic clk, i, d,
    output logic q
);
    logic v [0:1];
    always_comb begin
        v[0] = d;
        v[i] = d;
    end
    always_ff @(posedge clk) q <= v[0];
endmodule
