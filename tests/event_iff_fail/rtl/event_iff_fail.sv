module event_iff_fail (
    input logic clk, en, d,
    output logic q
);
    always_ff @(posedge clk iff en) q <= d;
endmodule
