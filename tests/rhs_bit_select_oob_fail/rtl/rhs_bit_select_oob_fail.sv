module rhs_bit_select_oob_fail (
    input  logic [7:0] a,
    output logic       b
);
    assign b = a[9];
endmodule
