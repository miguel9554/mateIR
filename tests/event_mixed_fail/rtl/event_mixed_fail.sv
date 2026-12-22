module event_mixed_fail (
    input logic clk, d,
    output logic q
);
    always @(d or posedge clk) q <= d;
endmodule
