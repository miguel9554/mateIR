module const_index_div_zero_fail (
    input  logic [7:0] a,
    output logic       y
);
    assign y = a[1/0];
endmodule
