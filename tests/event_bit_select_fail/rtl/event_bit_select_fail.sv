module event_bit_select_fail (
    input logic [1:0] clks,
    input logic i, d,
    output logic q
);
    always_ff @(posedge clks[i]) q <= d;
endmodule
