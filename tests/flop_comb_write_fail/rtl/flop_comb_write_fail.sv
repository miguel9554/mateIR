module flop_comb_write_fail (
    input  logic clk,
    input  logic a,
    output logic q
);
    always_ff @(posedge clk) q <= a;
    always_comb begin
        q = a;
    end
endmodule
